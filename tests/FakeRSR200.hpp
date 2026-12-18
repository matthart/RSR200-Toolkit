// A simulated RSR200 on USB, for the tests. The file that includes it must
// define `static int failures` first.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "RSR200Protocol.hpp"
#include "Transport.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace rsr200 {

// A simulated RSR200 on USB.
class FakeRSR200 : public Transport {
public:
    std::mutex m;
    std::vector<Bytes> received;  // every command written
    uint8_t portMode = 0x03;      // after reset: decimation 16, 1 channel, 24 bit
    uint8_t dspMode = 1;
    uint16_t switches = 0, att1 = 0, att2 = 0, antCtrl1 = 0xFFFF, antCtrl2 = 0xFFFF;
    uint16_t mixMag = 0;
    int16_t mixPhase = 0;
    int mixCount = 0;
    int32_t lo = 0, lo1 = 0, lo2 = 0; // last LO, and per channel
    unsigned clock10 = 1250;
    std::atomic<bool> skipCounter{false};
    std::atomic<bool> answer{true};
    // Packets made between two pauses. On Windows the shortest sleep is 1 to
    // 15 ms, not 50 µs, so the LAN simulation (128+ packets a block) asks for
    // a whole block at a time, or a block would take seconds.
    std::atomic<int> packetsPerPause{1};

    void start(PacketHandler onPacket, ErrorHandler) override
    {
        _on = onPacket;
        _run = true;
        _t = std::thread([this] { loop(); });
    }
    void stop() override
    {
        _run = false;
        if (_t.joinable()) _t.join();
    }
    ~FakeRSR200() override { stop(); }
    std::string describe() const override { return "simulated RSR200"; }

    bool write(const Bytes &c, std::string &) override
    {
        std::lock_guard<std::mutex> lock(m);
        received.push_back(c);
        if (c.size() % 4 != 0) std::printf("FAIL command length %zu not a multiple of 4\n", c.size()), failures++;
        const uint32_t n = rd32(c.data());
        uint8_t reply[8] = {0};
        bool has = true;
        switch (c[4]) {
        case CMD_VERSION: reply[0] = 0x12; reply[1] = 25; reply[2] = 0; reply[3] = 0; wr32(reply + 4, 0x0225); break;
        case CMD_ADC_CLOCK: clock10 = c[5] | (c[6] & 0x7F) << 8; reply[0] = 0xF2; reply[1] = c[5]; reply[2] = c[6]; wr32(reply + 4, n); break;
        case CMD_SET_LO_IP:
            if (c[5] == 9) { mixMag = uint16_t(c[6] | c[7] << 8); mixPhase = int16_t(uint16_t(c[8] | c[9] << 8)); mixCount++; }
            else {
                lo = int32_t(rd32(&c[6]));
                if (c[5] == 0 || c[5] == 2) lo1 = lo;
                if (c[5] == 1 || c[5] == 2) lo2 = lo;
            }
            reply[0] = 0xB0; reply[1] = c[5]; reply[2] = 0; wr32(reply + 4, n); break;
        case CMD_VAR16: {
            uint16_t v = uint16_t(c[6] | c[7] << 8);
            if (c[5] == VAR_SWITCHES) switches = v;
            if (c[5] == VAR_ATT_ADC1) att1 = v;
            if (c[5] == VAR_ATT_ADC2) att2 = v;
            if (c[5] == VAR_ANT_CTRL1) antCtrl1 = v;
            if (c[5] == VAR_ANT_CTRL2) antCtrl2 = v;
            reply[0] = 0xF5; reply[1] = c[5]; reply[2] = c[6]; reply[3] = c[7]; wr32(reply + 4, n); break;
        }
        case CMD_DATA_TRANSFER: portMode = c[6]; dspMode = c[7]; reply[0] = 0xB4; reply[1] = 0; wr32(reply + 4, n); break;
        case CMD_AUTO_ATT: reply[0] = 0xB1; reply[1] = 0; wr32(reply + 4, n); break;
        default: has = false;
        }
        if (has && answer) {
            std::memcpy(_cmd, reply, 8);
            _cmdNum = uint8_t(_cmdNum == 255 ? 1 : _cmdNum + 1);
        }
        return true;
    }

    Bytes last(uint8_t cmd)
    {
        std::lock_guard<std::mutex> lock(m);
        for (auto it = received.rbegin(); it != received.rend(); ++it)
            if ((*it)[4] == cmd) return *it;
        return {};
    }

private:
    void loop()
    {
        uint8_t pkt[USB_PACKET_BYTES];
        uint64_t sample = 0;
        while (_run) {
            uint8_t pm, cmdNum, cmd[8];
            {
                std::lock_guard<std::mutex> lock(m);
                pm = portMode; cmdNum = _cmdNum; std::memcpy(cmd, _cmd, 8);
            }
            Layout l;
            l.bits16 = (pm & 0x20) != 0;
            l.twoChannels = (pm & 0x10) != 0;
            std::memset(pkt, 0, sizeof(pkt));
            if (skipCounter.exchange(false)) _counter++;
            wr32(pkt, _counter++);
            uint8_t *iq = pkt + USB_IQ_OFFSET;
            for (size_t k = 0; k < l.samplesPerPacket(); k++, sample++) {
                for (unsigned ch = 0; ch < (l.twoChannels ? 2u : 1u); ch++) {
                    int32_t i = int32_t(sample % 1000) + int32_t(ch) * 2000, q = -i;
                    if (!l.bits16) { i *= 256; q *= 256; }
                    uint8_t *p = iq + k * l.bytesPerFrame() + ch * 2 * l.bytesPerValue();
                    for (size_t b = 0; b < l.bytesPerValue(); b++) {
                        p[b] = uint8_t(uint32_t(i) >> (8 * b));
                        p[l.bytesPerValue() + b] = uint8_t(uint32_t(q) >> (8 * b));
                    }
                }
            }
            pkt[USB_HDR_OFFSET] = 45;                     // 45 C
            pkt[USB_HDR_OFFSET + 1] = 6;                  // GPS raw 6
            pkt[USB_HDR_OFFSET + 2] = 0x40;               // overload channel 1
            pkt[USB_HDR_OFFSET + 3] = cmdNum;
            std::memcpy(pkt + USB_CMD_OFFSET, cmd, 8);
            _on(pkt);
            if (++_sincePause >= packetsPerPause) {
                _sincePause = 0;
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
        }
    }

    PacketHandler _on;
    std::thread _t;
    std::atomic<bool> _run{false};
    uint32_t _counter = 1000;
    int _sincePause = 0;
    uint8_t _cmdNum = 7;
    uint8_t _cmd[8] = {0x00, 0, 0, 0, 0, 0, 0, 0};
};

} // namespace rsr200
