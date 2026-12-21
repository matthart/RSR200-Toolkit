// LAN transport: the RSR200's TCP server (port 55557, DP V52 sections 2.2.1
// and 4.2), shown to the Receiver as if it were USB.
//
// The RSR200 sends LAN blocks of 130560 samples (65280 for two channels at 24
// bit): IQ data, then a block counter, its complement, 8 sync bytes, the same
// 4-byte header as USB (temperature, GPS, OV, command number), a command count
// and the commands. This transport cuts each block's IQ data into 4080-byte
// pieces and hands each on as a 4096-byte USB packet with that header, one
// embedded command per packet and its own packet counter (a lost LAN block
// shows up as the packets it held). Commands go the other way: the USB form
// the Receiver builds, cut to its LAN length; "Datenübertragung" is switched
// to the LAN interface and followed by "Stream Starten" for TCP with the
// matching block size, because the RSR200 stops the LAN stream on a mode
// change (3.3). The version is read once when connecting, before streaming,
// and answered from memory afterwards.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Transport.hpp"

#include <algorithm>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET lan_socket_t;
#define LAN_CLOSE closesocket
static const lan_socket_t LAN_BAD = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <unistd.h>
typedef int lan_socket_t;
#define LAN_CLOSE close
static const lan_socket_t LAN_BAD = -1;
#endif

#include "SocketCompat.hpp"

namespace rsr200 {

namespace {

constexpr size_t LAN_SAMPLES = 130560;
const uint8_t LAN_SYNC[8] = {0x78, 0x56, 0x34, 0x12, 0xF0, 0xDE, 0xBC, 0x9A};

// Block sizes (2.2.1.1 - 2.2.1.4): IQ bytes and the whole block
struct LanLayout {
    bool two = false, bits16 = true;
    size_t iqBytes() const { return two && !bits16 ? 65280 * 12 : LAN_SAMPLES * (bits16 ? 4 : 6) * (two ? 2 : 1); }
    size_t blockBytes() const
    {
        if (bits16) return two ? 1045408 : 522704;
        return 784784; // 24 bit, one or two channels
    }
    // "Size" of Stream Starten: 7 = 1 channel 16 bit, 15 = 2 channels 16 bit, 5 = 2 channels 24 bit, else 1 channel 24 bit
    uint8_t sizeCode() const { return bits16 ? (two ? 15 : 7) : (two ? 5 : 0); }
};

// LAN length of a command by its byte 4 (3.3); 0 = not sent over LAN
size_t lanLength(uint8_t cmd)
{
    switch (cmd) {
    case CMD_VERSION: return 6;
    case CMD_STREAM_START:
    case CMD_STREAM_STOP: return 7;
    case CMD_ADC_CLOCK:
    case CMD_RESET: return 8;
    case CMD_SET_LO_IP: return 11;
    case CMD_AUTO_ATT: return 14;
    case CMD_VAR16:
    case CMD_DATA_TRANSFER: return 9;
    default: return 0;
    }
}

bool sendAll(lan_socket_t s, const uint8_t *p, size_t n)
{
    while (n > 0) {
        int k = ::send(s, reinterpret_cast<const char *>(p), int(n), socketSendFlags);
        if (k <= 0) return false;
        p += k;
        n -= size_t(k);
    }
    return true;
}

bool waitReadable(lan_socket_t s, int ms)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return ::select(int(s + 1), &set, nullptr, nullptr, &tv) > 0;
}

class LanTransport : public Transport {
public:
    LanTransport(const std::string &host, int port)
    {
#ifdef _WIN32
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) throw std::runtime_error("RSR200: WSAStartup failed");
        _wsa = true;
#endif
        addrinfo hints, *res = nullptr;
        std::memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
            cleanup();
            throw std::runtime_error("RSR200: LAN address " + host + " not found");
        }
        _s = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        bool ok = _s != LAN_BAD && configureNoSigPipe(_s) && connectWithTimeout(res->ai_addr, socklen_t(res->ai_addrlen), 3000);
        ::freeaddrinfo(res);
        if (!ok) {
            cleanup();
            throw std::runtime_error("RSR200: no connection to " + host + ":" + std::to_string(port) +
                                     " (switched on, same network, and no other program connected? The RSR200 takes one LAN client.)");
        }
        int yes = 1;
        ::setsockopt(_s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&yes), sizeof(yes));
        int big = 8 << 20; // a few blocks: the RSR200 sends up to about 900 Mbit/s
        ::setsockopt(_s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char *>(&big), sizeof(big));
        _what = "LAN " + host + ":" + std::to_string(port) + " (TCP)";

        // In case a former client left the stream running: stop it, drop what comes, then ask for the version (4.2).
        Bytes stop = cmdHead(0xFFFFFF01u, CMD_STREAM_STOP, 7);
        stop[5] = 1; // TCP
        sendAll(_s, stop.data(), stop.size());
        drain(300);
        Bytes v = cmdHead(0xFFFFFF02u, CMD_VERSION, 6);
        if (!sendAll(_s, v.data(), v.size()) || !readVersion()) {
            cleanup();
            throw std::runtime_error("RSR200: " + host + " answers, but not like an RSR200 (no version report)");
        }
    }

    ~LanTransport() override
    {
        stop();
        if (_s != LAN_BAD) {
            Bytes stopCmd = cmdHead(0xFFFFFF03u, CMD_STREAM_STOP, 7);
            stopCmd[5] = 1;
            sendAll(_s, stopCmd.data(), stopCmd.size());
        }
        cleanup();
    }

    std::string describe() const override { return _what; }
    uint8_t interfaceId() const override { return IF_LAN; }

    void start(PacketHandler onPacket, ErrorHandler onError) override
    {
        stop();
        _onPacket = std::move(onPacket);
        _onError = std::move(onError);
        _run = true;
        _thread = std::thread(&LanTransport::readLoop, this);
        // A layout to start with, so packets come; the Receiver sets its own right after.
        _layout.two = false;
        _layout.bits16 = true;
        Bytes dt = cmdHead(0xFFFFFF04u, CMD_DATA_TRANSFER, 9);
        dt[5] = IF_LAN;
        dt[6] = portMode(3, false, false, true);
        dt[7] = 1; // parallel
        std::string err;
        sendRaw(dt, err);
        startStream(err);
    }

    void stop() override
    {
        _run = false;
        if (_thread.joinable()) _thread.join();
    }

    bool write(const Bytes &command, std::string &error) override
    {
        if (command.size() < 5) { error = "command too short"; return false; }
        const uint8_t cmd = command[4];
        if (cmd == CMD_VERSION) {
            // Answered from what was read when connecting: during the stream a
            // single version packet would land in the middle of the blocks.
            uint8_t r[8];
            r[0] = CMD_VERSION;
            r[1] = uint8_t(_serial);
            r[2] = uint8_t(_serial >> 8);
            r[3] = uint8_t(_serial >> 16);
            wr32(r + 4, _firmware);
            std::lock_guard<std::mutex> lock(_cmdMutex);
            _pending.push_back(Bytes(r, r + 8));
            return true;
        }
        const size_t len = lanLength(cmd);
        if (len == 0) { error = "command not available over LAN"; return false; }
        Bytes b(command.begin(), command.begin() + long(std::min(len, command.size())));
        b.resize(len, 0);
        if (cmd == CMD_STREAM_START) return startStream(error);
        if (cmd == CMD_STREAM_STOP) b[5] = 1;
        if (cmd == CMD_DATA_TRANSFER) {
            if (b[5] == IF_USB) b[5] = IF_LAN;
            _layout.two = (b[6] & 0x10) != 0;
            _layout.bits16 = (b[6] & 0x20) != 0;
            if (!sendRaw(b, error)) return false;
            return startStream(error); // the RSR200 stopped the LAN stream for the new mode
        }
        return sendRaw(b, error);
    }

private:
    bool connectWithTimeout(const sockaddr *addr, socklen_t len, int ms)
    {
        // A plain connect: the RSR200 answers at once when it is there; the OS timeout is
        // long, so wait in select for writability on a non-blocking socket.
#ifdef _WIN32
        u_long nb = 1;
        ioctlsocket(_s, FIONBIO, &nb);
#else
        const int fl = fcntl(_s, F_GETFL, 0);
        fcntl(_s, F_SETFL, fl | O_NONBLOCK);
#endif
        int r = ::connect(_s, addr, len);
        bool ok = r == 0;
        if (!ok) {
            fd_set w;
            FD_ZERO(&w);
            FD_SET(_s, &w);
            timeval tv;
            tv.tv_sec = ms / 1000;
            tv.tv_usec = (ms % 1000) * 1000;
            if (::select(int(_s + 1), nullptr, &w, nullptr, &tv) > 0) {
                int e = 0;
                socklen_t el = sizeof(e);
                ::getsockopt(_s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&e), &el);
                ok = e == 0;
            }
        }
#ifdef _WIN32
        nb = 0;
        ioctlsocket(_s, FIONBIO, &nb);
#else
        fcntl(_s, F_SETFL, fl);
#endif
        return ok;
    }

    void cleanup()
    {
        if (_s != LAN_BAD) {
            LAN_CLOSE(_s);
            _s = LAN_BAD;
        }
#ifdef _WIN32
        if (_wsa) WSACleanup();
        _wsa = false;
#endif
    }

    void drain(int ms)
    {
        uint8_t buf[65536];
        auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < until) {
            if (!waitReadable(_s, 50)) continue;
            if (::recv(_s, reinterpret_cast<char *>(buf), sizeof(buf), 0) <= 0) return;
        }
    }

    // "Meldung Versionsnummern LAN": 12 bytes, length 12, 0x12, S/N (24 bit), firmware (32 bit)
    bool readVersion()
    {
        uint8_t r[12];
        size_t got = 0;
        auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (got < sizeof(r) && std::chrono::steady_clock::now() < until) {
            if (!waitReadable(_s, 100)) continue;
            int k = ::recv(_s, reinterpret_cast<char *>(r + got), int(sizeof(r) - got), 0);
            if (k <= 0) return false;
            got += size_t(k);
        }
        if (got < sizeof(r) || rd32(r) != 12 || r[4] != CMD_VERSION) return false;
        _serial = uint32_t(r[5]) | uint32_t(r[6]) << 8 | uint32_t(r[7]) << 16;
        _firmware = rd32(r + 8);
        return true;
    }

    bool sendRaw(const Bytes &b, std::string &error)
    {
        std::lock_guard<std::mutex> lock(_sendMutex);
        if (sendAll(_s, b.data(), b.size())) return true;
        error = "LAN send failed";
        return false;
    }

    bool startStream(std::string &error)
    {
        Bytes s = cmdHead(0xFFFFFF05u, CMD_STREAM_START, 7);
        s[5] = 1; // TCP
        s[6] = _layout.sizeCode();
        {
            std::lock_guard<std::mutex> lock(_layoutMutex);
            _expect = _layout;
            _restarted = true; // the block counter of a new stream starts anywhere
        }
        return sendRaw(s, error);
    }

    void readLoop()
    {
        std::vector<uint8_t> buf;
        buf.reserve(4 << 20);
        std::vector<uint8_t> chunk(1 << 20);
        size_t pos = 0;
        auto lastData = std::chrono::steady_clock::now();
        bool warned = false;
        while (_run) {
            if (!waitReadable(_s, 200)) {
                if (!warned && std::chrono::steady_clock::now() - lastData > std::chrono::seconds(2)) {
                    if (_onError) _onError("no data from the RSR200 over LAN for 2 s");
                    warned = true;
                }
                continue;
            }
            int k = ::recv(_s, reinterpret_cast<char *>(chunk.data()), int(chunk.size()), 0);
            if (k <= 0) {
                if (_onError) _onError("LAN connection closed by the RSR200");
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                continue;
            }
            lastData = std::chrono::steady_clock::now();
            warned = false;
            buf.insert(buf.end(), chunk.begin(), chunk.begin() + k);
            LanLayout l;
            {
                std::lock_guard<std::mutex> lock(_layoutMutex);
                l = _expect;
                if (_restarted) _haveCounter = false;
                _restarted = false;
            }
            const size_t q = l.iqBytes(), total = l.blockBytes();
            while (buf.size() - pos >= total) {
                if (std::memcmp(&buf[pos + q + 8], LAN_SYNC, 8) == 0) {
                    block(&buf[pos], l);
                    pos += total;
                    continue;
                }
                // Out of step (a mode change cut a block short): find the next sync
                auto it = std::search(buf.begin() + long(pos) + 1, buf.end(), LAN_SYNC, LAN_SYNC + 8);
                if (it == buf.end()) { pos = buf.size() > 8 ? buf.size() - 8 : pos; break; }
                const size_t s = size_t(it - buf.begin());
                if (s >= pos + q + 8) pos = s - q - 8;    // a whole block of this layout ends there
                else pos = s + 8 + (total - q - 16);      // the rest of a cut block: skip to its end
                if (pos > buf.size()) pos = buf.size();
            }
            if (pos > 0 && pos >= buf.size() / 2) {
                buf.erase(buf.begin(), buf.begin() + long(pos));
                pos = 0;
            }
        }
    }

    // One LAN block -> USB-shaped packets for the Receiver
    void block(const uint8_t *b, const LanLayout &l)
    {
        const size_t q = l.iqBytes();
        const uint8_t *t = b + q; // trailer
        const uint32_t counter = rd32(t);
        if (rd32(t + 4) != ~counter) return;
        const size_t perBlock = q / USB_IQ_BYTES;
        if (_haveCounter && counter != _lastCounter + 1) _packet += uint32_t(counter - _lastCounter - 1) * uint32_t(perBlock);
        _haveCounter = true;
        _lastCounter = counter;

        const uint8_t *h = t + 16; // temperature, GPS LSB, GPS MSB + OV, command number
        if (!_haveLanCmd || h[3] != _lanCmd) {
            const uint32_t n = rd32(h + 4);
            const uint8_t *c = h + 8, *end = b + l.blockBytes();
            std::lock_guard<std::mutex> lock(_cmdMutex);
            // Replies carry the PC's command number, so an old one in the first block does no harm
            for (uint32_t i = 0; i < n && c + 8 <= end; i++, c += 8) _pending.push_back(Bytes(c, c + 8));
            _haveLanCmd = true;
            _lanCmd = h[3];
        }
        uint8_t pkt[USB_PACKET_BYTES];
        for (size_t k = 0; k < perBlock; k++) {
            wr32(pkt, _packet++);
            std::memcpy(pkt + USB_IQ_OFFSET, b + k * USB_IQ_BYTES, USB_IQ_BYTES);
            std::memcpy(pkt + USB_HDR_OFFSET, h, 3);
            {
                std::lock_guard<std::mutex> lock(_cmdMutex);
                if (!_pending.empty() && _started) {
                    std::memcpy(_cmd, _pending.front().data(), 8);
                    _pending.pop_front();
                    if (++_usbCmd == 0) _usbCmd = 1;
                }
            }
            _started = true; // the first packet carries number 0 and no command
            pkt[USB_HDR_OFFSET + 3] = _usbCmd;
            std::memcpy(pkt + USB_CMD_OFFSET, _cmd, 8);
            if (_onPacket) _onPacket(pkt);
        }
    }

    lan_socket_t _s = LAN_BAD;
#ifdef _WIN32
    bool _wsa = false;
#endif
    std::string _what;
    uint32_t _serial = 0, _firmware = 0;
    std::thread _thread;
    std::atomic<bool> _run{false};
    PacketHandler _onPacket;
    ErrorHandler _onError;
    std::mutex _sendMutex, _layoutMutex, _cmdMutex;
    LanLayout _layout, _expect;
    std::deque<Bytes> _pending;
    uint32_t _packet = 0, _lastCounter = 0;
    bool _haveCounter = false, _haveLanCmd = false, _started = false, _restarted = false;
    uint8_t _lanCmd = 0, _usbCmd = 0;
    uint8_t _cmd[8] = {0};
};

} // namespace

std::unique_ptr<Transport> openLan(const std::string &address)
{
    std::string host = address;
    int port = 55557;
    const size_t colon = address.rfind(':');
    if (colon != std::string::npos) {
        host = address.substr(0, colon);
        port = std::atoi(address.c_str() + colon + 1);
    }
    if (host.empty()) host = "192.168.1.10";
    return std::unique_ptr<Transport>(new LanTransport(host, port));
}

std::unique_ptr<Transport> openTransport(const std::map<std::string, std::string> &args)
{
    auto arg = [&](const char *k) { auto it = args.find(k); return it == args.end() ? std::string() : it->second; };
    const std::string lan = arg("lan");
    if (!lan.empty() && lan != "off" && lan != "false") return openLan(lan == "true" || lan == "on" ? std::string() : lan);
    const std::string index = arg("usb_index");
    return openUsb(arg("serial"), index.empty() ? 0 : std::atoi(index.c_str()), arg("ftdi_dll"));
}

} // namespace rsr200
