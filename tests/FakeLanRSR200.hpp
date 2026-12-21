// A simulated RSR200 on LAN (TCP server, DP V52 2.2.1 and 4.2), for the
// tests: the USB simulation behind it makes the samples and answers, and this
// class packs them into LAN blocks. Include FakeRSR200.hpp and the socket
// headers first.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "FakeRSR200.hpp"
#include "SocketCompat.hpp"

namespace rsr200 {

class FakeLanRSR200 {
public:
    FakeRSR200 usb;                 // the receiver behind the LAN port
    std::vector<Bytes> lanReceived; // commands as they came over LAN
    std::atomic<int> streamStarts{0};
    std::atomic<int> lastSize{-1};
    std::atomic<bool> dropBlock{false}; // leave out one block (a counter gap)
    int port = 0;

    FakeLanRSR200()
    {
#ifdef _WIN32
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
#endif
        _listen = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a;
        std::memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(_listen, reinterpret_cast<sockaddr *>(&a), sizeof(a));
        socklen_t len = sizeof(a);
        ::getsockname(_listen, reinterpret_cast<sockaddr *>(&a), &len);
        port = ntohs(a.sin_port);
        ::listen(_listen, 1);
        _run = true;
        _t = std::thread([this] { serve(); });
    }

    ~FakeLanRSR200()
    {
        _run = false;
        usb.stop();
#ifdef _WIN32
        ::shutdown(_listen, SD_BOTH);
        if (_client != INVALID_SOCKET) ::shutdown(_client, SD_BOTH);
#else
        ::shutdown(_listen, SHUT_RDWR);
        if (_client >= 0) ::shutdown(_client, SHUT_RDWR);
#endif
        if (_t.joinable()) _t.join();
        closeSock(_listen);
    }

    Bytes lastLan(uint8_t cmd)
    {
        std::lock_guard<std::mutex> lock(usb.m);
        for (auto it = lanReceived.rbegin(); it != lanReceived.rend(); ++it)
            if ((*it)[4] == cmd) return *it;
        return {};
    }

private:
#ifdef _WIN32
    typedef SOCKET sock;
    static void closeSock(sock s) { closesocket(s); }
    sock _listen = INVALID_SOCKET, _client = INVALID_SOCKET;
#else
    typedef int sock;
    static void closeSock(sock s) { close(s); }
    sock _listen = -1, _client = -1;
#endif

    void sendAllBytes(const uint8_t *p, size_t n)
    {
        std::lock_guard<std::mutex> lock(_sendMutex);
        while (n > 0) {
            int k = ::send(_client, reinterpret_cast<const char *>(p), int(n), socketSendFlags);
            if (k <= 0) return;
            p += k;
            n -= size_t(k);
        }
    }

    void serve()
    {
        _client = ::accept(_listen, nullptr, nullptr);
        if (!_run || !configureNoSigPipe(_client)) return;
        usb.packetsPerPause = 256; // about a block per pause (see FakeRSR200)
        usb.start([this](const uint8_t *pkt) { onPacket(pkt); }, nullptr);
        std::vector<uint8_t> in;
        uint8_t buf[256];
        while (_run) {
            int k = ::recv(_client, reinterpret_cast<char *>(buf), sizeof(buf), 0);
            if (k <= 0) break;
            in.insert(in.end(), buf, buf + k);
            while (in.size() >= 5) {
                size_t len = 0;
                switch (in[4]) {
                case CMD_VERSION: len = 6; break;
                case CMD_STREAM_START: case CMD_STREAM_STOP: len = 7; break;
                case CMD_ADC_CLOCK: case CMD_RESET: len = 8; break;
                case CMD_SET_LO_IP: len = 11; break;
                case CMD_AUTO_ATT: len = 14; break;
                case CMD_VAR16: case CMD_DATA_TRANSFER: len = 9; break;
                default:
                    std::printf("FAIL LAN: unknown command 0x%02X\n", in[4]);
                    failures++;
                    in.clear();
                }
                if (len == 0 || in.size() < len) break;
                Bytes c(in.begin(), in.begin() + long(len));
                in.erase(in.begin(), in.begin() + long(len));
                handle(c);
            }
        }
    }

    void handle(const Bytes &c)
    {
        {
            std::lock_guard<std::mutex> lock(usb.m);
            lanReceived.push_back(c);
        }
        const uint8_t cmd = c[4];
        if (cmd == CMD_VERSION) {
            if (_streaming) { std::printf("FAIL LAN: version asked while streaming\n"); failures++; }
            uint8_t r[12] = {12, 0, 0, 0, 0x12, 25, 0, 0};
            wr32(r + 8, 0x0225);
            sendAllBytes(r, sizeof(r));
            return;
        }
        if (cmd == CMD_STREAM_START) {
            if (c[5] != 1) { std::printf("FAIL LAN: stream start port %u\n", c[5]); failures++; }
            lastSize = c[6];
            streamStarts++;
            std::lock_guard<std::mutex> lock(_blockMutex);
            _iq.clear();
            _streaming = true;
            return;
        }
        if (cmd == CMD_STREAM_STOP) {
            _streaming = false;
            return;
        }
        if (cmd == CMD_DATA_TRANSFER) {
            if (c[5] != IF_LAN) { std::printf("FAIL LAN: data transfer to interface %u\n", c[5]); failures++; }
            _streaming = false; // the RSR200 stops the LAN stream on a mode change
        }
        Bytes u = c;
        u.resize((c.size() + 3) / 4 * 4, 0); // the USB form of the command
        std::string e;
        usb.write(u, e);
    }

    // USB packets in, LAN blocks out
    void onPacket(const uint8_t *pkt)
    {
        std::lock_guard<std::mutex> lock(_blockMutex);
        if (!_streaming) return;
        uint8_t pm;
        {
            std::lock_guard<std::mutex> l(usb.m);
            pm = usb.portMode;
        }
        const bool two = (pm & 0x10) != 0, b16 = (pm & 0x20) != 0;
        const int want = b16 ? (two ? 15 : 7) : (two ? 5 : 0);
        if ((lastSize == 7 || lastSize == 15 || lastSize == 5 ? lastSize.load() : 0) != want) return; // wrong size asked: the real one sends nothing useful
        const size_t q = b16 ? (two ? 1044480 : 522240) : 783360;
        const size_t total = b16 ? (two ? 1045408 : 522704) : 784784;
        _iq.insert(_iq.end(), pkt + USB_IQ_OFFSET, pkt + USB_IQ_OFFSET + USB_IQ_BYTES);
        std::memcpy(_hdr, pkt + USB_HDR_OFFSET, 4);
        if (_hdr[3] != _lastCmdNum) {
            _cmds.push_back(Bytes(pkt + USB_CMD_OFFSET, pkt + USB_CMD_OFFSET + 8));
            _lastCmdNum = _hdr[3];
        }
        if (_iq.size() < q) return;
        std::vector<uint8_t> b(total, 0);
        std::memcpy(b.data(), _iq.data(), q);
        _iq.clear();
        uint8_t *t = b.data() + q;
        wr32(t, _blockCounter);
        wr32(t + 4, ~_blockCounter);
        _blockCounter++;
        const uint8_t sync[8] = {0x78, 0x56, 0x34, 0x12, 0xF0, 0xDE, 0xBC, 0x9A};
        std::memcpy(t + 8, sync, 8);
        std::memcpy(t + 16, _hdr, 4);
        if (!_cmds.empty()) _lanCmdNum++;
        t[19] = _lanCmdNum;
        wr32(t + 20, uint32_t(_cmds.size()));
        for (size_t i = 0; i < _cmds.size() && 24 + 8 * (i + 1) <= total - q; i++) std::memcpy(t + 24 + 8 * i, _cmds[i].data(), 8);
        _cmds.clear();
        if (dropBlock.exchange(false)) return;
        sendAllBytes(b.data(), b.size());
    }

    std::thread _t;
    std::atomic<bool> _run{false}, _streaming{false};
    std::mutex _sendMutex, _blockMutex;
    std::vector<uint8_t> _iq;
    std::vector<Bytes> _cmds;
    uint8_t _hdr[4] = {0};
    uint8_t _lastCmdNum = 7, _lanCmdNum = 0;
    uint32_t _blockCounter = 50;
};

} // namespace rsr200
