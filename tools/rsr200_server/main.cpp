// rsr200_server: serves the RSR200 as an rtl_tcp server, so that programs with an
// rtl_tcp input (welle.io, and many others) can use it without a driver of their own.
//
// rtl_tcp protocol: on connect the server sends 12 bytes, "RTL0", the tuner
// type and the number of tuner gains (both 32 bit big-endian). Then it streams
// interleaved unsigned 8-bit I/Q (128 = zero). The client sends 5-byte commands:
// one command byte and a 32-bit big-endian parameter.
//
// Usage: rsr200_server [-a address] [-p port] [key=value ...]
//   key=value: the same device arguments and settings as the SoapySDR driver
//   (README), e.g. ant1=rla4 vhf_preamp=true ftdi_dll=C:\RSR200\FTD3XXWU.dll.
//   The settings file rsr200.conf is read too: the section [rsr200_server], or
//   [name] with section=name (one per client program).
//
// Hub: next to the rtl_tcp client, any number of control tools (the RSR200
// control panel, a browser, scripts) connect to the control port, 55590 by
// default, and switch antenna, direction or diversity while the stream runs.
// Protocol: docs/control-protocol.md. Windows and Linux.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConfigFile.hpp"
#include "ControlServer.hpp"
#include "Receiver.hpp"
#include "Recorder.hpp"
#include "Transport.hpp"
#include "Version.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET socket_t;
#define CLOSESOCK closesocket
static const socket_t BAD_SOCKET = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int socket_t;
#define CLOSESOCK close
static const socket_t BAD_SOCKET = -1;
#endif

using namespace rsr200;

namespace {

std::mutex gLogMutex;
std::atomic<rsr200::ControlServer *> gControl{nullptr}; // gets every log line too

void logLine(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    {
        std::lock_guard<std::mutex> lock(gLogMutex);
        std::fprintf(stderr, "%s\n", buf);
        std::fflush(stderr);
    }
    if (rsr200::ControlServer *c = gControl.load()) c->log(buf);
}

void receiverLog(LogLevel level, const std::string &msg)
{
    if (level == LOG_DEBUG) return;
    logLine("%s%s", level == LOG_ERROR ? "ERROR: " : level == LOG_WARNING ? "WARNING: " : "", msg.c_str());
}

// What welle.io and other clients expect from an R820T dongle: 29 gains, 0 .. 49.6 dB.
constexpr uint32_t TUNER_R820T = 5;
constexpr uint32_t R820T_GAIN_COUNT = 29;
const double R820T_GAINS[R820T_GAIN_COUNT] = {0.0,  0.9,  1.4,  2.7,  3.7,  7.7,  8.7,  12.5, 14.4, 15.7,
                                              16.6, 19.7, 20.7, 22.9, 25.4, 28.0, 29.7, 32.8, 33.8, 36.4,
                                              37.2, 38.6, 40.2, 42.1, 43.4, 43.9, 44.5, 48.0, 49.6};

// Above this the VHF input is used, below it HF1 (unless input1 is given).
constexpr double VHF_FROM_HZ = 66e6;

struct Options {
    std::string address = "127.0.0.1";
    int port = 1234;
    Args args;
};

void usage()
{
    std::fprintf(stderr,
                 "rsr200_server %s: the Reuter RSR200 as an rtl_tcp server\n"
                 "Usage: rsr200_server [-a address] [-p port] [key=value ...]\n"
                 "  -a  address to listen on (default 127.0.0.1; 0.0.0.0 = all)\n"
                 "  -p  port (default 1234)\n"
                 "  key=value: device arguments and settings as in the SoapyRSR200 README,\n"
                 "  e.g. ant1=rla4 vhf_preamp=true ftdi_dll=C:\\RSR200\\FTD3XXWU.dll\n"
                 "  digital_gain=<dB> fixes the digital gain (default: automatic).\n"
                 "  control_port=<port> for the control panel (default 55590, off = none),\n"
                 "  control_address=<address> (default 127.0.0.1), panel_dir=<folder> with\n"
                 "  the panel's web files (default: the built-in page).\n"
                 "  section=<name> reads [name] of rsr200.conf (default [rsr200_server]),\n"
                 "  so each rtl_tcp program can have its own settings.\n"
                 "  config=<file> names the settings file (default: RSR200_CONFIG).\n"
                 "  lan=<ip>[:port] uses the RSR200's LAN port instead of USB (lan=on:\n"
                 "  192.168.1.10:55557).\n"
                 "  port2=<port>: second rtl_tcp port, channel 2 of two receivers\n"
                 "  (default: port + 1, off = none).\n"
                 "  record_dir=<folder>, record_channels=1|2|both, record_start=[YYYY-MM-DD ]HH:MM\n"
                 "  (local time), record_minutes=<n>: IQ recording as WAV (16 bit).\n",
                 RSR200_VERSION);
}

bool parseOptions(int argc, char **argv, Options &o)
{
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if ((a == "-a" || a == "-p") && i + 1 < argc) {
            std::string v = argv[++i];
            if (a == "-a") o.address = v;
            else o.port = std::atoi(v.c_str());
        } else if (a == "-h" || a == "--help" || a == "/?") {
            return false;
        } else if (a.find('=') != std::string::npos) {
            size_t eq = a.find('=');
            o.args[a.substr(0, eq)] = a.substr(eq + 1);
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", a.c_str());
            return false;
        }
    }
    return o.port > 0 && o.port < 65536;
}

std::string argOf(const Args &args, const char *key)
{
    auto it = args.find(key);
    return it == args.end() ? std::string() : it->second;
}

bool sendAll(socket_t s, const uint8_t *p, size_t n)
{
    while (n > 0) {
        int sent = ::send(s, reinterpret_cast<const char *>(p), int(std::min<size_t>(n, 1 << 20)), 0);
        if (sent <= 0) return false;
        p += sent;
        n -= size_t(sent);
    }
    return true;
}

bool recvAll(socket_t s, uint8_t *p, size_t n)
{
    while (n > 0) {
        int got = ::recv(s, reinterpret_cast<char *>(p), int(n), 0);
        if (got <= 0) return false;
        p += got;
        n -= size_t(got);
    }
    return true;
}

uint32_t be32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

void putBe32(uint8_t *p, uint32_t v)
{
    p[0] = uint8_t(v >> 24);
    p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);
    p[3] = uint8_t(v);
}

} // namespace

// What the rtl_tcp sessions, the stream and the control port share. Index 0 is
// the client of the main port (channel 1), 1 the client of the second port
// (channel 2 with two receivers).
struct Shared {
    std::atomic<bool> autoInput{true};      // HF1 below 66 MHz, VHF above
    std::atomic<bool> autoGain{true};       // digital gain set by the AGC
    std::atomic<double> digitalGainDb{30.0};
    std::mutex clientMutex;
    std::string client[2];                  // address of the rtl_tcp client, "" = none
    std::atomic<double> clientRate[2];      // sample rate the client asked for, Hz
    std::atomic<double> clientGain[2];      // the client's tuner gain, dB; < 0 = not set
    std::string listen, listen2;            // address:port of the rtl_tcp ports, set before the control port starts
    Recorder recorder;
    Shared()
    {
        for (int c = 0; c < 2; c++) {
            clientRate[c] = 0;
            clientGain[c] = -1;
        }
    }
};

// Changes the sample rate by a small factor. The ADC clock can be set in
// 0.1 MHz steps only, so 2.048 MSps comes out as 2.04844 MSps (131.1 MHz / 64).
// DAB decoders want the exact rate. Cubic (Catmull-Rom) interpolation of the
// complex samples; the history makes the blocks join without a gap.
class Resampler {
public:
    // in/out: input and output sample rate
    void setRates(double in, double out) { _step = out > 0 ? in / out : 1.0; }
    double step() const { return _step; }

    // in: n interleaved I/Q samples; out: the resampled ones
    const float *process(const float *in, size_t n, size_t &outN)
    {
        const double step = _step;
        if (std::fabs(step - 1.0) < 1e-9) {
            outN = n;
            return in;
        }
        _buf.resize((3 + n) * 2);
        std::memcpy(_buf.data(), _hist, sizeof(_hist));
        std::memcpy(_buf.data() + 6, in, n * 2 * sizeof(float));
        const size_t total = 3 + n;
        _out.clear();
        while (_pos + 2 < double(total)) {
            size_t i = size_t(_pos);
            float t = float(_pos - double(i));
            for (int c = 0; c < 2; c++) {
                float y0 = _buf[(i - 1) * 2 + c], y1 = _buf[i * 2 + c], y2 = _buf[(i + 1) * 2 + c], y3 = _buf[(i + 2) * 2 + c];
                float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
                float b = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
                float d = -0.5f * y0 + 0.5f * y2;
                _out.push_back(((a * t + b) * t + d) * t + y1);
            }
            _pos += step;
        }
        std::memcpy(_hist, _buf.data() + (total - 3) * 2, sizeof(_hist));
        _pos -= double(total - 3);
        outN = _out.size() / 2;
        return _out.data();
    }

private:
    std::atomic<double> _step{1.0};
    double _pos = 1.0;
    float _hist[6] = {0, 0, 0, 0, 0, 0};
    std::vector<float> _buf, _out;
};

// One client connection: applies its commands to the receiver. Channel 0 is
// the main port; channel 1 the second port, which gets channel 2 of two
// receivers (dsp_mode=dual): its own frequency (setFrequency2) and ATT (gain2).
class Session {
public:
    Session(Receiver &rx, Shared &shared, unsigned ch) : _rx(rx), _shared(shared), _ch(ch) {}

    // Handles one 5-byte command.
    void command(uint8_t cmd, uint32_t param)
    {
        try {
            switch (cmd) {
            case 0x01: setFrequency(double(param)); break;
            case 0x02: setRate(double(param)); break;
            case 0x03: break; // gain mode: the gain is always set by the client or the AGC below
            case 0x04: setTunerGain(int32_t(param) / 10.0); break;
            case 0x0d: // gain by index
                if (param < R820T_GAIN_COUNT) setTunerGain(R820T_GAINS[param]);
                break;
            case 0x0e: // bias tee: +12 V on the input in use
                _rx.writeSetting(_ch == 1 || _rx.antenna() == "HF2" ? "ant2" : "ant1", param ? "12v" : "off");
                logLine("%santenna power %s", prefix(), param ? "on" : "off");
                break;
            case 0x05: // frequency correction: the RSR200's clock is GPS controlled
            case 0x06: // IF gain
            case 0x07: // test mode
            case 0x08: // RTL AGC
            case 0x09: // direct sampling
            case 0x0a: // offset tuning
            case 0x0b: // RTL xtal
            case 0x0c: // tuner xtal
                break;
            default: logLine("%scommand 0x%02x (%u) ignored", prefix(), cmd, param); break;
            }
        } catch (const std::exception &e) {
            logLine("ERROR: %scommand 0x%02x: %s", prefix(), cmd, e.what());
        }
    }

    // Converts float I/Q (full scale 1.0) to unsigned 8 bit with the digital gain.
    void toU8(const float *in, size_t samples, std::vector<uint8_t> &out)
    {
        out.resize(samples * 2);
        if (!_shared.autoGain) _gainDb = _shared.digitalGainDb.load();
        float g = float(std::pow(10.0, _gainDb / 20.0) * 127.0);
        double power = 0;
        for (size_t i = 0; i < samples * 2; i++) {
            float v = in[i] * g;
            power += double(v) * v;
            long q = std::lround(v + 127.5f);
            out[i] = uint8_t(std::min(255L, std::max(0L, q)));
        }
        if (_shared.autoGain && samples > 0) {
            // Keep the RMS at about 1/5 of full scale: room for OFDM peaks,
            // well above the 8-bit noise floor. Slow, at most 1 dB per block.
            double rms = std::sqrt(power / double(samples * 2)) / 127.0;
            if (rms > 0) {
                double errDb = 20 * std::log10(0.2 / rms);
                double step = std::max(-1.0, std::min(1.0, errDb * 0.1));
                _gainDb = std::max(-10.0, std::min(80.0, _gainDb + step));
                if (_ch == 0) _shared.digitalGainDb = _gainDb; // what the panel shows
            }
        }
    }

    Resampler resampler;

    void setRate(double rate)
    {
        _shared.clientRate[_ch] = rate;
        bool other;
        {
            std::lock_guard<std::mutex> lock(_shared.clientMutex);
            other = !_shared.client[_ch ^ 1].empty();
        }
        // Both channels come at one rate: the main port's client sets it, the second follows by resampling.
        if (_ch == 0 || !other) _rx.setSampleRate(rate);
        resampler.setRates(_rx.sampleRate(), rate);
        logLine("%ssample rate %.6f MSps: the RSR200 runs at %.6f MSps%s", prefix(), rate / 1e6, _rx.sampleRate() / 1e6,
                std::fabs(resampler.step() - 1.0) > 1e-9 ? ", resampled to the exact rate" : "");
        if (std::fabs(resampler.step() - 1.0) > 0.1)
            logLine("WARNING: %sthe two clients want different rates; the second port's is resampled from the first's", prefix());
    }

    unsigned channel() const { return _ch; }

private:
    const char *prefix() const { return _ch == 1 ? "CH2: " : ""; }

    void setFrequency(double hz)
    {
        if (_ch == 1) {
            _rx.setFrequency2(hz);
            logLine("CH2: frequency %.6f MHz", hz / 1e6);
            return;
        }
        if (_shared.autoInput && _rx.antenna() != "HF2") {
            bool vhf = hz >= VHF_FROM_HZ;
            if (vhf != (_rx.readSetting("input1") == "vhf")) {
                _rx.writeSetting("input1", vhf ? "vhf" : "hf1");
                logLine("input %s", vhf ? "VHF" : "HF1");
            }
        }
        _rx.setFrequency(hz);
        logLine("frequency %.6f MHz%s", hz / 1e6, hz > 250e6 ? " (above the RSR200's range of about 250 MHz)" : "");
    }

    // The client's tuner gain 0 .. 49.6 dB sets the ATT, -28 .. +7 dB.
    void setTunerGain(double dB)
    {
        double att = std::max(double(GAIN_MIN_DB), std::min(double(GAIN_MAX_DB), GAIN_MIN_DB + dB));
        if (_ch == 1) _rx.writeSetting("gain2", std::to_string(int(std::round(att))));
        else _rx.setGain(std::round(att));
        _shared.clientGain[_ch] = dB;
        logLine("%sgain %.1f dB -> ATT %+d dB", prefix(), dB, int(std::round(att)));
    }

    Receiver &_rx;
    Shared &_shared;
    const unsigned _ch;
    double _gainDb = 30.0;
};

// A connected rtl_tcp client: the stream thread converts the samples and
// queues them, the client's own thread sends them.
struct Client {
    Client(Receiver &rx, Shared &shared, unsigned ch, socket_t s) : session(rx, shared, ch), sock(s) {}
    Session session;
    socket_t sock;
    std::atomic<bool> alive{true};
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::vector<uint8_t>> queue;
    bool lagging = false;

    // From the stream thread: n interleaved float pairs of the client's channel.
    void push(const float *iq, size_t n, double rxRate)
    {
        const double want = session.resampler.step() > 0 ? rxRate / session.resampler.step() : rxRate;
        (void)want;
        size_t m2 = 0;
        const float *res = session.resampler.process(iq, n, m2);
        std::vector<uint8_t> out;
        session.toU8(res, m2, out);
        std::lock_guard<std::mutex> lock(m);
        if (queue.size() >= 64) { // about 0.5 s behind: drop rather than fall further behind
            if (!lagging) logLine("WARNING: %sclient too slow, samples dropped", session.channel() == 1 ? "CH2: " : "");
            lagging = true;
            return;
        }
        lagging = false;
        queue.push_back(std::move(out));
        cv.notify_one();
    }
};

// The control port's view of rsr200_server: the receiver's keys plus
// auto_input, digital_gain, the clients and the recorder.
ControlServer::Host controlHost(Receiver &rx, Shared &shared, const ConfigFile &cfg, const Args &args)
{
    Args openArgs;
    for (const char *k : {"serial", "usb_index", "ftdi_dll"})
        if (args.count(k)) openArgs[k] = args.at(k);
    ControlServer::Host h;
    h.name = "rsr200_server";
    h.configPath = cfg.path;
    h.section = cfg.section;
    h.loadedProfile = cfg.loadedProfile;
    h.profileKeys = receiverProfileKeys();
    h.profileKeys.push_back("auto_input"); // after the inputs, which turn it off
    h.profileKeys.push_back("digital_gain");
    h.state = [&rx, &shared]() {
        Args s = receiverControlState(rx);
        s["control"] = "external"; // rsr200_server has no GUI of its own: the panel is in charge
        s["dual_streams"] = "true"; // the second port gets channel 2 of two receivers
        s["auto_input"] = shared.autoInput ? "true" : "false";
        char b[32];
        std::snprintf(b, sizeof(b), "%.1f", shared.digitalGainDb.load());
        s["digital_gain"] = shared.autoGain ? "auto" : b;
        s["digital_gain_db"] = b;
        s["listen"] = shared.listen;
        s["listen2"] = shared.listen2;
        {
            std::lock_guard<std::mutex> lock(shared.clientMutex);
            s["client"] = shared.client[0];
            s["client2"] = shared.client[1];
            s["clients"] = std::to_string(int(!shared.client[0].empty()) + int(!shared.client[1].empty()));
            const bool connected = !shared.client[0].empty();
            std::snprintf(b, sizeof(b), "%.0f", shared.clientRate[0].load());
            s["rate_requested"] = connected && shared.clientRate[0] > 0 ? b : "";
            std::snprintf(b, sizeof(b), "%.1f", shared.clientGain[0].load());
            s["client_gain"] = connected && shared.clientGain[0] >= 0 ? b : "";
            s["resampling"] = connected && shared.clientRate[0] > 0 && std::fabs(shared.clientRate[0] - rx.sampleRate()) > 0.5 ? "true" : "false";
            std::snprintf(b, sizeof(b), "%.0f", shared.clientRate[1].load());
            s["rate_requested2"] = !shared.client[1].empty() && shared.clientRate[1] > 0 ? b : "";
        }
        Recorder &r = shared.recorder;
        s["record"] = r.on() ? "true" : "false";
        s["record_channels"] = r.channels();
        s["record_dir"] = r.dir();
        s["record_file"] = r.file();
        std::snprintf(b, sizeof(b), "%.0f", r.seconds());
        s["record_seconds"] = b;
        s["record_bytes"] = std::to_string(r.bytes());
        s["record_start"] = r.startAt();
        std::snprintf(b, sizeof(b), "%g", r.minutes());
        s["record_minutes"] = b;
        s["record_error"] = r.error();
        return s;
    };
    h.set = [&rx, &shared, openArgs](const std::string &key, const std::string &value) -> std::string {
        if (key == "lan") return receiverRelink(rx, value, openArgs);
        if (key == "auto_input") {
            if (value != "true" && value != "false") return "true or false";
            shared.autoInput = value == "true";
            return "";
        }
        if (key == "digital_gain") {
            if (value == "auto") {
                shared.autoGain = true;
                return "";
            }
            char *end = nullptr;
            double v = std::strtod(value.c_str(), &end);
            if (end == value.c_str() || *end) return "auto or dB";
            shared.autoGain = false;
            shared.digitalGainDb = std::max(-10.0, std::min(80.0, v));
            return "";
        }
        Recorder &r = shared.recorder;
        if (key == "record") {
            if (value != "true" && value != "false") return "true or false";
            if (value == "true") r.start();
            else r.stop();
            logLine(value == "true" ? "recording on" : "recording stopped");
            return "";
        }
        if (key == "record_channels") return r.setChannels(value);
        if (key == "record_dir") {
            if (r.on()) return "stop the recording first";
            r.setDir(value);
            return "";
        }
        if (key == "record_start") {
            std::string e = r.setStartAt(value);
            if (e.empty()) logLine(value.empty() ? "no scheduled recording" : "recording scheduled for %s", r.startAt().c_str());
            return e;
        }
        if (key == "record_minutes") return r.setMinutes(value);
        if (key == "adc_clock" || key == "auto_clock") return "set by the rtl_tcp client's sample rate";
        std::string e = receiverControlSet(rx, key, value);
        // The panel chose the input: no more switching by frequency.
        if (e.empty() && (key == "antenna" || key == "input1" || key == "input2" || key == "dsp_mode")) shared.autoInput = false;
        return e;
    };
    return h;
}

socket_t listenOn(const std::string &address, int port)
{
    socket_t listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == BAD_SOCKET) return BAD_SOCKET;
    int yes = 1;
    ::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes), sizeof(yes));
    sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(uint16_t(port));
    if (::inet_pton(AF_INET, address.c_str(), &addr.sin_addr) != 1 ||
        ::bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || ::listen(listener, 1) != 0) {
        CLOSESOCK(listener);
        return BAD_SOCKET;
    }
    return listener;
}

// The clients of both ports, for the stream thread.
struct Clients {
    std::mutex m;
    std::shared_ptr<Client> c[2];
    std::shared_ptr<Client> get(unsigned ch)
    {
        std::lock_guard<std::mutex> lock(m);
        return c[ch];
    }
    bool any()
    {
        std::lock_guard<std::mutex> lock(m);
        return c[0] || c[1];
    }
};

// Accepts one client at a time on a port and serves it until it goes away.
void servePort(Receiver &rx, Shared &shared, Clients &clients, socket_t listener, unsigned ch)
{
    int yes = 1;
    for (;;) {
        sockaddr_in peer;
        socklen_t peerLen = sizeof(peer);
        socket_t sock = ::accept(listener, reinterpret_cast<sockaddr *>(&peer), &peerLen);
        if (sock == BAD_SOCKET) continue;
        char peerText[64] = "?";
        ::inet_ntop(AF_INET, &peer.sin_addr, peerText, sizeof(peerText));
        const char *pre = ch == 1 ? "CH2: " : "";
        logLine("%sclient %s connected", pre, peerText);
        ::setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&yes), sizeof(yes));
        if (ch == 1 && !rx.dual()) {
            try {
                rx.writeSetting("input2", "hf2"); // its own antenna; the panel can put it on CH1's input
                rx.writeSetting("dsp_mode", "dual");
                logLine("CH2: two receivers (dsp_mode=dual): the main port gets channel 1 (HF1/VHF), this one channel 2 (HF2)");
            } catch (const std::exception &e) {
                logLine("ERROR: %s", e.what());
            }
        }

        uint8_t header[12] = {'R', 'T', 'L', '0'};
        putBe32(header + 4, TUNER_R820T);
        putBe32(header + 8, R820T_GAIN_COUNT);
        auto client = std::make_shared<Client>(rx, shared, ch, sock);
        {
            std::lock_guard<std::mutex> lock(shared.clientMutex);
            shared.client[ch] = peerText;
        }
        client->session.setRate(ch == 1 && shared.clientRate[0] > 0 ? shared.clientRate[0].load() : 2.048e6);
        client->alive = sendAll(sock, header, sizeof(header));
        {
            std::lock_guard<std::mutex> lock(clients.m);
            clients.c[ch] = client;
        }

        std::thread commands([client]() {
            uint8_t c[5];
            while (client->alive && recvAll(client->sock, c, sizeof(c))) client->session.command(c[0], be32(c + 1));
            client->alive = false;
            client->cv.notify_all();
        });
        while (client->alive) {
            std::vector<uint8_t> out;
            {
                std::unique_lock<std::mutex> lock(client->m);
                client->cv.wait_for(lock, std::chrono::milliseconds(200), [&] { return !client->queue.empty() || !client->alive; });
                if (client->queue.empty()) continue;
                out = std::move(client->queue.front());
                client->queue.pop_front();
            }
            if (!sendAll(sock, out.data(), out.size())) client->alive = false;
        }
        {
            std::lock_guard<std::mutex> lock(clients.m);
            clients.c[ch].reset();
        }
#ifdef _WIN32
        ::shutdown(sock, SD_BOTH);
#else
        ::shutdown(sock, SHUT_RDWR);
#endif
        CLOSESOCK(sock);
        commands.join();
        {
            std::lock_guard<std::mutex> lock(shared.clientMutex);
            shared.client[ch].clear();
            shared.clientGain[ch] = -1;
            shared.clientRate[ch] = 0;
        }
        logLine("%sclient %s disconnected", pre, peerText);
    }
}

// The stream: runs while a client is connected or a recording wants it, and
// hands every block to the clients and the recorder.
void streamLoop(Receiver &rx, Shared &shared, Clients &clients)
{
    const size_t block = 16384;
    std::vector<float> iq1(block * 2), iq2(block * 2);
    bool active = false;
    auto lastWarn = std::chrono::steady_clock::time_point();
    for (;;) {
        const std::time_t now = std::time(nullptr);
        shared.recorder.tick(now);
        std::string note = shared.recorder.takeNote();
        if (!note.empty()) logLine("%s", note.c_str());
        const bool need = clients.any() || shared.recorder.wantsStream(now);
        try {
            if (need && !active) {
                rx.activate();
                active = true;
            } else if (!need && active) {
                rx.deactivate();
                active = false;
            }
        } catch (const std::exception &e) {
            logLine("ERROR: %s", e.what());
        }
        if (!active) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        const bool dual = rx.dual();
        int n = rx.read2(iq1.data(), dual ? iq2.data() : nullptr, block, Format::CF32, 200000);
        if (n == READ_TIMEOUT) continue;
        if (n == READ_OVERFLOW) {
            auto t = std::chrono::steady_clock::now();
            if (t - lastWarn > std::chrono::seconds(5)) logLine("WARNING: samples lost (USB too slow)");
            lastWarn = t;
            continue;
        }
        if (n <= 0) continue;
        const double rate = rx.sampleRate();
        if (auto c = clients.get(0)) c->push(iq1.data(), size_t(n), rate);
        if (auto c = clients.get(1)) c->push(dual ? iq2.data() : iq1.data(), size_t(n), rate);
        shared.recorder.write(iq1.data(), dual ? iq2.data() : nullptr, size_t(n), rate, rx.frequency(), rx.frequency2());
    }
}

// Where recordings go by default: "recordings" next to the settings file's
// folder (C:\radio\RSR200\config -> C:\radio\RSR200\recordings), else here.
std::string defaultRecordDir(const ConfigFile &cfg)
{
    std::string p = cfg.path;
    size_t slash = p.find_last_of("/\\");
    if (p.empty() || slash == std::string::npos) return "recordings";
    std::string dir = p.substr(0, slash);
    size_t up = dir.find_last_of("/\\");
    std::string last = up == std::string::npos ? dir : dir.substr(up + 1);
    for (auto &c : last) c = char(std::tolower(uint8_t(c)));
    if (last == "config" && up != std::string::npos) dir = dir.substr(0, up);
    return dir + (p.find('\\') != std::string::npos ? "\\recordings" : "/recordings");
}


int main(int argc, char **argv)
{
    Options opt;
    if (!parseOptions(argc, argv, opt)) {
        usage();
        return 2;
    }
    logLine("rsr200_server %s", RSR200_VERSION);

    // section=<name>: one section per rtl_tcp client, e.g. [welle-io] on VHF and
    // [rsr200_server] (the default, the exe's name) for the others.
    ConfigFile cfg = loadConfig(configPath(argOf(opt.args, "config")), argOf(opt.args, "section"));
    std::string added;
    Args args = mergeConfig(opt.args, cfg, added);
    if (cfg.found) {
        for (const auto &w : cfg.warnings) logLine("WARNING: %s, %s", cfg.path.c_str(), w.c_str());
        std::string sec = effectiveSection(argOf(opt.args, "section"));
        logLine("settings file %s, section [%s]%s: %s", cfg.path.c_str(), sec.c_str(),
                cfg.loadedProfile.empty() ? "" : (", profile \"" + cfg.loadedProfile + "\"").c_str(),
                added.empty() ? "nothing to add" : added.c_str());
    }
    // rtl_tcp clients ask for exact rates such as 2.048 MSps: move the ADC clock.
    if (!args.count("auto_clock")) args["auto_clock"] = "true";
    // 8 bit go out; 16 bit on USB are plenty and halve the USB load.
    if (!args.count("bits")) args["bits"] = "16";

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        logLine("ERROR: WSAStartup failed");
        return 1;
    }
#else
    std::signal(SIGPIPE, SIG_IGN); // a client that goes away must not end the server
#endif
    static Shared shared; // static: the port threads outlive main's scope in the tests
    shared.autoInput = argOf(args, "input1").empty() && argOf(args, "antenna").empty();
    if (!argOf(args, "auto_input").empty()) shared.autoInput = argOf(args, "auto_input") == "true";
    {
        std::string dg = argOf(args, "digital_gain");
        if (!dg.empty() && dg != "auto") {
            shared.autoGain = false;
            shared.digitalGainDb = std::atof(dg.c_str());
        }
    }
    shared.recorder.setDir(argOf(args, "record_dir").empty() ? defaultRecordDir(cfg) : argOf(args, "record_dir"));
    if (!argOf(args, "record_channels").empty()) shared.recorder.setChannels(argOf(args, "record_channels"));
    if (!argOf(args, "record_minutes").empty()) shared.recorder.setMinutes(argOf(args, "record_minutes"));
    if (!argOf(args, "record_start").empty()) {
        std::string e = shared.recorder.setStartAt(argOf(args, "record_start"));
        if (!e.empty()) logLine("WARNING: record_start: %s", e.c_str());
        else logLine("recording scheduled for %s", shared.recorder.startAt().c_str());
    }

    static std::unique_ptr<Receiver> rx;
    try {
        auto transport = openTransport(args);
        rx.reset(new Receiver(std::move(transport), args, receiverLog));
    } catch (const std::exception &e) {
        logLine("ERROR: %s", e.what());
        return 1;
    }
    logLine("RSR200 serial %04u, firmware %s, %s", unsigned(rx->serial()), rx->firmwareText().c_str(), rx->connection().c_str());

    shared.listen = opt.address + ":" + std::to_string(opt.port);
    // The second port, for channel 2 of two receivers: port2=<port> (default main port + 1, off = none)
    const std::string p2 = argOf(args, "port2");
    const int port2 = p2 == "off" || p2 == "0" ? 0 : p2.empty() ? opt.port + 1 : std::atoi(p2.c_str());
    if (port2 > 0) shared.listen2 = opt.address + ":" + std::to_string(port2);

    // Control port for the panel and other tools, next to the rtl_tcp client
    static std::unique_ptr<ControlServer> control;
    const std::string cport = argOf(args, "control_port");
    if (cport != "off" && cport != "0" && cport != "false") {
        int p = cport.empty() ? CONTROL_DEFAULT_PORT : std::atoi(cport.c_str());
        std::string caddr = argOf(args, "control_address");
        if (caddr.empty()) caddr = "127.0.0.1";
        control.reset(new ControlServer(controlHost(*rx, shared, cfg, args), receiverLog));
        control->setWebRoot(argOf(args, "panel_dir"));
        std::string err;
        if (control->start(caddr, p, err)) {
            gControl = control.get();
            logLine("control port %s:%d - open http://%s:%d/ for the control panel", caddr.c_str(), control->port(),
                    caddr == "0.0.0.0" ? "127.0.0.1" : caddr.c_str(), control->port());
        } else {
            logLine("WARNING: control port: %s; running without it", err.c_str());
            control.reset();
        }
    }

    socket_t listener = listenOn(opt.address, opt.port);
    if (listener == BAD_SOCKET) {
        logLine("ERROR: cannot listen on %s:%d (is another rtl_tcp server running?)", opt.address.c_str(), opt.port);
        return 1;
    }
    logLine("listening on %s:%d - in welle.io choose rtl_tcp with this address and port", opt.address.c_str(), opt.port);
    static Clients clients;
    if (port2 > 0) {
        socket_t l2 = listenOn(opt.address, port2);
        if (l2 == BAD_SOCKET) {
            logLine("WARNING: cannot listen on %s:%d for channel 2 (port2=off turns it off)", opt.address.c_str(), port2);
            shared.listen2.clear();
        } else {
            logLine("channel 2 (two receivers) on %s:%d", opt.address.c_str(), port2);
            std::thread([l2]() { servePort(*rx, shared, clients, l2, 1); }).detach();
        }
    }
    std::thread([]() { streamLoop(*rx, shared, clients); }).detach();
    servePort(*rx, shared, clients, listener, 0);
    return 0;
}
