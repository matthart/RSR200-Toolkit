// Tests rsr200_server against a simulated RSR200: header, commands and the
// 8-bit stream, as an rtl_tcp client (welle.io) sees them. Runs on any OS.
//
// SPDX-License-Identifier: GPL-3.0-or-later
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#define main rsr200_server_main
#include "../tools/rsr200_server/main.cpp"
#undef main

#include "FakeRSR200.hpp"

static FakeRSR200 *gFake = nullptr;

// Stand-ins for UsbTransport.cpp: the server opens the simulated receiver.
namespace rsr200 {
std::unique_ptr<Transport> openUsb(const std::string &, int, const std::string &)
{
    gFake = new FakeRSR200();
    return std::unique_ptr<Transport>(gFake);
}
std::vector<UsbDeviceInfo> listUsb(const std::string &) { return {}; }
} // namespace rsr200

static void sendCmd(socket_t s, uint8_t cmd, uint32_t param)
{
    uint8_t c[5] = {cmd};
    putBe32(c + 1, param);
    sendAll(s, c, sizeof(c));
}

static void testResampler()
{
    // A tone at 100 kHz at 2.048437 MSps in, 2.048 MSps out: the output must be
    // the same tone at the new rate, without a jump between blocks.
    const double fin = 2.048437e6, fout = 2.048e6, f = 100e3, pi = 3.14159265358979;
    Resampler r;
    r.setRates(fin, fout);
    std::vector<float> in(2 * 1000), out;
    size_t k = 0;
    for (int blk = 0; blk < 20; blk++) {
        for (size_t i = 0; i < 1000; i++, k++) {
            in[2 * i] = float(std::cos(2 * pi * f * k / fin));
            in[2 * i + 1] = float(std::sin(2 * pi * f * k / fin));
        }
        size_t m = 0;
        const float *o = r.process(in.data(), 1000, m);
        out.insert(out.end(), o, o + 2 * m);
    }
    const size_t n = out.size() / 2;
    CHECK(std::fabs(double(n) - 20000 * fout / fin) < 3);
    double maxErr = 0;
    for (size_t j = 10; j < n; j++) {
        // output sample j is at input position j * fin/fout, shifted by the start position 1 - 3 (history)
        double tIn = double(j) * fin / fout - 2.0;
        double e = std::hypot(out[2 * j] - std::cos(2 * pi * f * tIn / fin), out[2 * j + 1] - std::sin(2 * pi * f * tIn / fin));
        maxErr = std::max(maxErr, e);
    }
    CHECK(maxErr < 1e-3);
    if (maxErr >= 1e-3) std::printf("resampler error %g\n", maxErr);
}

static socket_t connectTo(int port)
{
    for (int i = 0; i < 100; i++) {
        socket_t t = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(uint16_t(port));
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (::connect(t, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0) return t;
        CLOSESOCK(t);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return BAD_SOCKET;
}

static void sendText(socket_t s, const std::string &t) { sendAll(s, reinterpret_cast<const uint8_t *>(t.data()), t.size()); }

// Reads lines until one starts with `until` (returned) or 3 s pass ("" then).
// Every line read is appended to `seen`.
static std::string readUntil(socket_t s, const std::string &until, std::string *seen = nullptr)
{
    std::string line;
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < end) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s, &set);
        timeval tv = {0, 100000};
        if (::select(int(s + 1), &set, nullptr, nullptr, &tv) <= 0) continue;
        char ch;
        if (::recv(s, &ch, 1, 0) != 1) return "";
        if (ch != '\n') { line += ch; continue; }
        if (seen) *seen += line + "\n";
        if (line.compare(0, until.size(), until) == 0) return line;
        line.clear();
    }
    return "";
}

// Reads one WebSocket text frame (server frames are not masked).
static std::string wsRead(socket_t s)
{
    uint8_t h[2];
    if (!recvAll(s, h, 2)) return "";
    size_t n = h[1] & 0x7F;
    if (n == 126) {
        uint8_t e[2];
        recvAll(s, e, 2);
        n = size_t(e[0]) << 8 | e[1];
    }
    std::string p(n, '\0');
    if (n) recvAll(s, reinterpret_cast<uint8_t *>(&p[0]), n);
    return p;
}

static void wsSend(socket_t s, const std::string &text)
{
    std::string f(1, char(0x81));
    f += char(0x80 | text.size()); // < 126 bytes in the tests
    const uint8_t mask[4] = {0x12, 0x34, 0x56, 0x78};
    f.append(reinterpret_cast<const char *>(mask), 4);
    for (size_t i = 0; i < text.size(); i++) f += char(text[i] ^ mask[i % 4]);
    sendText(s, f);
}

static std::string httpGet(int port, const std::string &request)
{
    socket_t s = connectTo(port);
    sendText(s, request);
    std::string r;
    char buf[4096];
    int got;
    while ((got = ::recv(s, buf, sizeof(buf), 0)) > 0) r.append(buf, size_t(got));
    CLOSESOCK(s);
    return r;
}

static void testControlPort(int cport)
{
    CHECK(base64(sha1("abc")) == "qZk+NkcGgWq6PiVxeFDCbJzQ2J0=");

    // Raw text client: greeting, state, set, error, push to a second client
    socket_t a = connectTo(cport), b = connectTo(cport);
    CHECK(a != BAD_SOCKET && b != BAD_SOCKET);
    std::string greet = readUntil(a, "RSR200 ");
    CHECK(greet.compare(0, 30, "RSR200 1 host=rsr200_server ve") == 0);
    std::string seen;
    CHECK(readUntil(a, "state serial=", &seen) == "state serial=0023" || seen.find("state serial=") != std::string::npos);
    CHECK(!readUntil(b, "RSR200 ").empty());
    sendText(a, "get control antenna link\n");
    CHECK(readUntil(a, "state control=") == "state control=external");
    CHECK(readUntil(a, "state antenna=") == "state antenna=VHF"); // 178 MHz from the rtl_tcp test
    CHECK(readUntil(a, "state link=") == "state link=usb");
    CHECK(readUntil(a, "ok") == "ok");

    sendText(a, "set antenna=HF2 rla4_dir2=90\n");
    CHECK(readUntil(a, "ok") == "ok");
    CHECK(readUntil(b, "state antenna=HF2") == "state antenna=HF2"); // pushed to the other client
    CHECK(readUntil(b, "state auto_input=false") == "state auto_input=false");
    {
        std::lock_guard<std::mutex> lock(gFake->m);
        CHECK((gFake->switches & SW_ADC2_HF2) != 0);
    }
    sendText(a, "set control=host\n");
    CHECK(readUntil(a, "error").find("read-only") != std::string::npos);
    sendText(a, "set gain1=abc\n");
    CHECK(readUntil(a, "error").compare(0, 12, "error gain1:") == 0);
    sendText(a, "set frequency=1 000 000\n"); // one pair: the value is the rest of the line
    CHECK(readUntil(a, "error") == "error frequency: not writable");
    sendText(a, "set frequency=1000000\n");
    CHECK(readUntil(a, "error") == "error frequency: not writable");
    sendText(a, "get level\n");
    std::string level = readUntil(a, "state level=");
    CHECK(level.size() > 12 && level.find('.') != std::string::npos); // dBFS while streaming
    // What the server window shows: values and log lines
    sendText(a, "get rate_requested rate_actual resampling client_gain att listen clients decimation driver_version\n");
    CHECK(readUntil(a, "state rate_requested=") == "state rate_requested=2048000");
    CHECK(readUntil(a, "state rate_actual=") == "state rate_actual=2048438"); // 131.1 MHz / 64
    CHECK(readUntil(a, "state resampling=") == "state resampling=true");
    CHECK(readUntil(a, "state client_gain=") == "state client_gain=25.4");
    CHECK(readUntil(a, "state att=") == "state att=+0"); // HF2 delivered: channel 2's ATT
    CHECK(readUntil(a, "state listen=") == "state listen=127.0.0.1:41234");
    CHECK(readUntil(a, "state clients=") == "state clients=1");
    CHECK(readUntil(a, "state decimation=") == "state decimation=64");
    CHECK(readUntil(a, "state driver_version=") == std::string("state driver_version=") + RSR200_VERSION);
    CHECK(readUntil(a, "ok") == "ok");
    sendText(a, "set packets_reset=1 auto_att_hold=50000\n");
    CHECK(readUntil(a, "ok") == "ok");
    sendText(a, "get auto_att_hold\n");
    CHECK(readUntil(a, "state auto_att_hold=") == "state auto_att_hold=50000");
    {
        socket_t l = connectTo(cport); // a new client gets the recent log
        std::string seenLog;
        readUntil(l, "log frequency 178.352000 MHz", &seenLog);
        CHECK(seenLog.find("log client 127.0.0.1 connected") != std::string::npos);
        CHECK(seenLog.find("log frequency 178.352000 MHz") != std::string::npos);
        CLOSESOCK(l);
    }
    sendText(a, "set antenna=HF1 auto_input=true\n");
    CHECK(readUntil(a, "ok") == "ok");
    CLOSESOCK(a);
    CLOSESOCK(b);

    // HTTP: the built-in page; another site's name is refused
    std::string page = httpGet(cport, "GET / HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(cport) + "\r\n\r\n");
    CHECK(page.compare(0, 15, "HTTP/1.1 200 OK") == 0 && page.find("RSR200 control") != std::string::npos);
    std::string evil = httpGet(cport, "GET / HTTP/1.1\r\nHost: evil.example:" + std::to_string(cport) + "\r\n\r\n");
    CHECK(evil.compare(0, 12, "HTTP/1.1 403") == 0);
    std::string missing = httpGet(cport, "GET /../secret HTTP/1.1\r\nHost: localhost\r\n\r\n");
    CHECK(missing.compare(0, 12, "HTTP/1.1 404") == 0);
    std::string wsEvil = httpGet(cport, "GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\nOrigin: http://evil.example\r\n\r\n");
    CHECK(wsEvil.compare(0, 12, "HTTP/1.1 403") == 0);

    // WebSocket: handshake as in RFC 6455 1.3, then the same lines
    socket_t w = connectTo(cport);
    sendText(w, "GET /ws HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(cport) + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\nOrigin: http://127.0.0.1:" + std::to_string(cport) + "\r\n\r\n");
    std::string hs;
    while (hs.find("\r\n\r\n") == std::string::npos) {
        char ch;
        if (::recv(w, &ch, 1, 0) != 1) break;
        hs += ch;
    }
    CHECK(hs.compare(0, 12, "HTTP/1.1 101") == 0 && hs.find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos);
    if (hs.compare(0, 12, "HTTP/1.1 101") != 0) std::printf("handshake: %s\n", hs.c_str());
    CHECK(wsRead(w).compare(0, 9, "RSR200 1 ") == 0);
    wsSend(w, "set dsp_mode=diversity div_phase=45");
    std::string f;
    for (int i = 0; i < 200 && f != "ok" && f.compare(0, 5, "error") != 0; i++) f = wsRead(w);
    CHECK(f == "ok");
    {
        std::lock_guard<std::mutex> lock(gFake->m);
        CHECK(gFake->dspMode != 1 && gFake->mixPhase != 0);
    }
    CLOSESOCK(w);
}

// Profiles over the control port, with a stand-in host and a settings file
static void testControlProfiles()
{
    const char *path = "test_rsr200_profiles.conf";
    FILE *f = std::fopen(path, "wb");
    std::fputs("# keep me\n[profile Day]\nant1 = off\nrla4_dir1 = 10\n\n[rsr200_server]\nprofile = Day\n", f);
    std::fclose(f);
    static std::mutex m;
    static Args st;
    st = {{"ant1", "off"}, {"rla4_dir1", "10"}, {"gain1", "0"}, {"frequency", "7000000"}};
    ControlServer::Host h;
    h.name = "test";
    h.state = [] { std::lock_guard<std::mutex> l(m); return st; };
    h.set = [](const std::string &k, const std::string &v) -> std::string {
        std::lock_guard<std::mutex> l(m);
        if (!st.count(k)) return "not writable";
        st[k] = v;
        return "";
    };
    h.configPath = path;
    h.section = "rsr200_server";
    h.profileKeys = {"ant1", "rla4_dir1"};
    h.loadedProfile = "Day";
    ControlServer server(h, nullptr);
    std::string err;
    CHECK(server.start("127.0.0.1", 0, err));
    socket_t a = connectTo(server.port());
    std::string seen;
    readUntil(a, "state rla4_dir1=", &seen);
    CHECK(seen.find("state profiles=Day\n") != std::string::npos && seen.find("state profile=Day\n") != std::string::npos);
    CHECK(seen.find("state profile_startup=Day\n") != std::string::npos && seen.find("state profile_dirty=false\n") != std::string::npos);

    // A change makes it dirty; save under a new name with a space
    sendText(a, "set rla4_dir1=90\n");
    CHECK(readUntil(a, "state profile_dirty=") == "state profile_dirty=true");
    sendText(a, "set profile_save=Evening DX\n");
    CHECK(readUntil(a, "ok") == "ok");
    CHECK(readUntil(a, "state profiles=") == "state profiles=Day|Evening DX");
    sendText(a, "get profile profile_dirty\n");
    CHECK(readUntil(a, "state profile=") == "state profile=Evening DX");
    CHECK(readUntil(a, "state profile_dirty=") == "state profile_dirty=false");
    CHECK(readUntil(a, "ok") == "ok");
    // Load the other one: the host gets its values
    sendText(a, "set profile=day\n");
    CHECK(readUntil(a, "ok") == "ok");
    {
        std::lock_guard<std::mutex> l(m);
        CHECK(st["rla4_dir1"] == "10");
    }
    sendText(a, "set profile_startup=Evening DX\n");
    CHECK(readUntil(a, "ok") == "ok");
    sendText(a, "set profile_rename=Day|Grey line\n");
    CHECK(readUntil(a, "ok") == "ok");
    sendText(a, "set profile_rename=Grey line|Evening DX\n");
    CHECK(readUntil(a, "error").find("exists already") != std::string::npos);
    sendText(a, "set profile_save=bad;name\n");
    CHECK(readUntil(a, "error").find("no ';'") != std::string::npos);
    sendText(a, "set profile_delete=Grey line\n");
    CHECK(readUntil(a, "ok") == "ok");
    sendText(a, "get profiles profile profile_startup\n");
    CHECK(readUntil(a, "state profiles=") == "state profiles=Evening DX");
    CHECK(readUntil(a, "state profile=") == "state profile=");
    CHECK(readUntil(a, "state profile_startup=") == "state profile_startup=Evening DX");

    // Band profiles: tuning into 3.5-3.8 MHz loads "Evening DX" by itself
    sendText(a, "set profile_band=Evening DX|3.5-3.8\n");
    CHECK(readUntil(a, "ok") == "ok");
    CHECK(readUntil(a, "state profile_bands=") == "state profile_bands=Evening DX=3.5-3.8");
    sendText(a, "set profile_band=Evening DX|80 m\n");
    CHECK(readUntil(a, "error").find("from-to in MHz") != std::string::npos);
    sendText(a, "set rla4_dir1=20\n");
    CHECK(readUntil(a, "ok") == "ok");
    {
        std::lock_guard<std::mutex> l(m);
        st["frequency"] = "3600000";
    }
    CHECK(readUntil(a, "state band_profile=") == "state band_profile=Evening DX");
    {
        std::lock_guard<std::mutex> l(m);
        CHECK(st["rla4_dir1"] == "90");
    }
    sendText(a, "set profile_save=Evening DX\n"); // saving keeps the band
    CHECK(readUntil(a, "ok") == "ok");
    sendText(a, "set band_auto=false\n");
    CHECK(readUntil(a, "ok") == "ok");
    CHECK(readUntil(a, "state band_auto=") == "state band_auto=false");
    CLOSESOCK(a);
    server.stop();

    std::string text;
    readConfigText(path, text);
    CHECK(text.find("# keep me") == 0);
    ConfigFile cfg = loadConfig(path, "rsr200_server");
    CHECK(cfg.loadedProfile == "Evening DX" && cfg.values["rla4_dir1"] == "90" && cfg.values["ant1"] == "off");
    CHECK(cfg.profileValues["evening dx"].count("gain1") == 0); // only the host's profile keys
    CHECK(cfg.profileValues["evening dx"]["band"] == "3.5-3.8" && cfg.values.count("band") == 0);
    CHECK(cfg.bandAuto == "false" && cfg.values.count("band_auto") == 0);
    double lo = 0, hi = 0;
    CHECK(parseBand("7000-7200 kHz", lo, hi) && lo == 7e6 && hi == 7.2e6);
    CHECK(parseBand("3,5 - 3,8 MHz", lo, hi) && lo == 3.5e6);
    CHECK(!parseBand("3.8-3.5", lo, hi) && !parseBand("40m", lo, hi));
    std::remove(path);
}

// The second port (channel 2 of two receivers) and an IQ recording
static void testSecondPortAndRecording(int port2, int cport, const std::string &recDir)
{
    socket_t s2 = connectTo(port2);
    CHECK(s2 != BAD_SOCKET);
    if (s2 == BAD_SOCKET) return;
    uint8_t header[12];
    CHECK(recvAll(s2, header, sizeof(header)));
    CHECK(std::memcmp(header, "RTL0", 4) == 0);
    sendCmd(s2, 0x01, 7100000);
    std::vector<uint8_t> data(65536);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(recvAll(s2, data.data(), data.size()));
    {
        std::lock_guard<std::mutex> lock(gFake->m);
        CHECK(gFake->dspMode == DSP_SEPARATE && (gFake->portMode & 0x10));
        CHECK(gFake->lo2 == 7100000 && gFake->lo1 == 6070000);
    }
    socket_t c = connectTo(cport);
    CHECK(c != BAD_SOCKET);
    readUntil(c, "RSR200 ");
    sendText(c, "get dual_streams client2 frequency2\n");
    CHECK(readUntil(c, "state dual_streams=") == "state dual_streams=true");
    CHECK(readUntil(c, "state client2=").compare(0, 23, "state client2=127.0.0.1") == 0);
    CHECK(readUntil(c, "state frequency2=") == "state frequency2=7100000");
    CHECK(readUntil(c, "ok") == "ok");

    sendText(c, "set record_dir=" + recDir + "\n");
    CHECK(readUntil(c, "ok") == "ok");
    sendText(c, "set record_channels=both\n");
    CHECK(readUntil(c, "ok") == "ok");
    sendText(c, "set record=true\n");
    CHECK(readUntil(c, "ok") == "ok");
    for (int i = 0; i < 6; i++) { recvAll(s2, data.data(), data.size()); std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
    sendText(c, "get record_file\n");
    std::string f = readUntil(c, "state record_file=");
    CHECK(f.find("RSR200_") != std::string::npos && f.find("kHz_RF.wav") != std::string::npos);
    readUntil(c, "ok");
    sendText(c, "set record=false\n");
    CHECK(readUntil(c, "ok") == "ok");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const std::string files = f.substr(std::string("state record_file=").size());
    const size_t bar = files.find('|');
    CHECK(bar != std::string::npos);
    const std::string path1 = files.substr(0, bar), path2 = bar == std::string::npos ? std::string() : files.substr(bar + 1);
    FILE *fp = std::fopen(path1.c_str(), "rb");
    CHECK(fp != nullptr);
    if (fp) {
        uint8_t h[44];
        CHECK(std::fread(h, 1, 44, fp) == 44);
        CHECK(std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "WAVE", 4) == 0);
        const uint32_t riff = uint32_t(h[4]) | uint32_t(h[5]) << 8 | uint32_t(h[6]) << 16 | uint32_t(h[7]) << 24;
        std::fseek(fp, 0, SEEK_END);
        const long len = std::ftell(fp);
        CHECK(len > 100000 && riff + 8 == uint32_t(len)); // the header has the final length
        CHECK(h[22] == 2 && h[34] == 16);                  // stereo, 16 bit
        std::fclose(fp);
    }
    // Channel 2's file has its own frequency in the name
    CHECK(path1.find("_6070kHz_RF.wav") != std::string::npos);
    CHECK(path2.find("RSR200-CH2_") != std::string::npos && path2.find("_7100kHz_RF.wav") != std::string::npos);
    fp = std::fopen(path2.c_str(), "rb");
    CHECK(fp != nullptr);
    if (fp) std::fclose(fp);
    std::remove(path1.c_str());
    std::remove(path2.c_str());
    CLOSESOCK(c);
    CLOSESOCK(s2);
}

int main()
{
    testResampler();
    testControlProfiles();
    const int port = 41234;
    std::thread server([&]() {
        std::string p = std::to_string(port);
        char a0[] = "rsr200_server", a1[] = "-p", a3[] = "config=none", a4[] = "control_port=41235", a5[] = "port2=41236";
        std::vector<char> a2(p.begin(), p.end());
        a2.push_back(0);
        char *argv[] = {a0, a1, a2.data(), a3, a4, a5, nullptr};
        rsr200_server_main(6, argv);
    });
    server.detach();

    socket_t s = BAD_SOCKET;
    for (int i = 0; i < 100 && s == BAD_SOCKET; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        socket_t t = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(uint16_t(port));
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (::connect(t, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0) s = t;
        else CLOSESOCK(t);
    }
    CHECK(s != BAD_SOCKET);
    if (s == BAD_SOCKET) return 1;

    uint8_t header[12];
    CHECK(recvAll(s, header, sizeof(header)));
    CHECK(std::memcmp(header, "RTL0", 4) == 0 && be32(header + 4) == 5 && be32(header + 8) == 29);
    // The fake's packets start after the header has been sent; 2.048 MSps -> ADC 131.1 MHz, /64
    CHECK(gFake && gFake->clock10 == 1311 && (gFake->portMode & 0x07) == 5 && (gFake->portMode & 0x20));

    // What welle.io sends: manual gain, a gain, the rate, a DAB frequency (5C)
    sendCmd(s, 0x08, 0);
    sendCmd(s, 0x04, 254);  // 25.4 dB -> ATT -3 dB = attenuator value 10
    sendCmd(s, 0x02, 2048000);
    sendCmd(s, 0x01, 178352000);
    sendCmd(s, 0x0e, 1);    // bias tee -> +12 V on channel 1's input

    std::vector<uint8_t> data(65536);
    CHECK(recvAll(s, data.data(), data.size()));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(recvAll(s, data.data(), data.size()));
    {
        std::lock_guard<std::mutex> lock(gFake->m);
        CHECK(gFake->lo == 178352000);
        CHECK((gFake->switches & SW_ADC1_VHF) != 0);
        CHECK((gFake->switches & SW_PWR1_ON) != 0);
        CHECK((gFake->att1 & 0x7F) == 10);
    }
    // The simulated I/Q ramps: the 8-bit stream must not be a constant
    uint8_t lo = 255, hi = 0;
    for (uint8_t v : data) { lo = std::min(lo, v); hi = std::max(hi, v); }
    CHECK(hi > lo);

    testControlPort(41235);

    // Back to HF: input HF1
    sendCmd(s, 0x01, 6070000);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    recvAll(s, data.data(), data.size());
    {
        std::lock_guard<std::mutex> lock(gFake->m);
        CHECK(gFake->lo == 6070000 && (gFake->switches & SW_ADC1_VHF) == 0);
    }
    testSecondPortAndRecording(41236, 41235, ".");
    CLOSESOCK(s);

    std::printf(failures ? "%d FAILURE(S)\n" : "all tests passed\n", failures);
    std::fflush(stdout);
    std::_Exit(failures ? 1 : 0); // the server thread runs forever
}
