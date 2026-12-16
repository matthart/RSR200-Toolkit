// RSR200 USB wire protocol, from "Datenprotokolle RSR200", issue 0.52
// (K&M Burkhard Reuter, 23.07.2026, firmware 2.25). Section numbers refer to it.
//
// Only what the USB path needs. Everything is little endian.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <vector>

namespace rsr200 {

// ---- USB packet (section 2.1) ---------------------------------------------
// 4096 bytes: 32-bit packet counter, 4080 bytes of IQ, then a 4-byte header
// (temperature, GPS correction + overload bits, command number) and the
// 8 bytes of the command currently sent by the RSR200.
constexpr size_t USB_PACKET_BYTES = 4096;
constexpr size_t USB_IQ_OFFSET = 4;
constexpr size_t USB_IQ_BYTES = 4080;
constexpr size_t USB_HDR_OFFSET = 4084;
constexpr size_t USB_CMD_OFFSET = 4088;
constexpr size_t USB_CMD_BYTES = 8;

constexpr uint8_t EP_IN = 0x82;  // RSR200 -> PC
constexpr uint8_t EP_OUT = 0x02; // PC -> RSR200

inline uint32_t rd32(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
inline void wr32(uint8_t *p, uint32_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24); }
inline void wr16(uint8_t *p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }

struct PacketStatus {
    uint32_t counter = 0;
    int temperatureC = 0;       // FPGA core temperature
    bool autoAttActive = false; // temperature byte 0x80 while Auto-ATT is attenuating (3.2)
    bool gpsValid = false;      // 0x2000 = no GPS / no valid value
    int gpsRaw = 0;             // signed 14 bit: 0.5 Hz/LSB with GPS control on, 0.1 Hz/LSB with it off
    bool overload1 = false, overload2 = false;
    uint8_t commandNumber = 0;
    uint8_t command[USB_CMD_BYTES] = {0};
};

inline PacketStatus parseStatus(const uint8_t *pkt)
{
    PacketStatus s;
    s.counter = rd32(pkt);
    const uint8_t *h = pkt + USB_HDR_OFFSET;
    s.temperatureC = int8_t(h[0]);
    s.autoAttActive = (h[0] == 0x80);
    int raw = int(h[1]) | (int(h[2] & 0x3F) << 8);
    if (raw & 0x2000) raw -= 0x4000; // sign-extend 14 bits
    s.gpsRaw = raw;
    s.gpsValid = (raw != -0x2000);
    s.overload1 = (h[2] & 0x40) != 0;
    s.overload2 = (h[2] & 0x80) != 0;
    s.commandNumber = h[3];
    std::memcpy(s.command, pkt + USB_CMD_OFFSET, USB_CMD_BYTES);
    return s;
}

// ---- Commands PC -> RSR200 (section 3.3), USB lengths ----------------------
enum Cmd : uint8_t {
    CMD_ACK = 0x00,
    CMD_VERSION = 0x12,
    CMD_STREAM_START = 0x15,
    CMD_STREAM_STOP = 0x16, // never sent: stopping USB closes the transmit endpoint
    CMD_SET_LO_IP = 0xB0,
    CMD_AUTO_ATT = 0xB1,
    CMD_RESET = 0xB2,
    CMD_DATA_TRANSFER = 0xB4,
    CMD_ADC_CLOCK = 0xF2,
    CMD_VAR16 = 0xF5,
};

enum Var16 : uint8_t {
    VAR_CLK_CORRECTION = 0,
    VAR_ATT_ADC1 = 1, // 0..35 = +7 dB gain .. -28 dB (4.7); bit 7 = ADC2 the same
    VAR_ATT_ADC2 = 2,
    VAR_ANT_CTRL1 = 3, // UART word for the antenna on HF1/VHF (RLA4: direction 0..232)
    VAR_ANT_CTRL2 = 4, // same for HF2
    VAR_SWITCHES = 5,
};

// Variable 5 "Schalter" bits
enum Switch : uint8_t {
    SW_ADC2_CLK_INVERTED = 1 << 0,
    SW_ADC1_VHF = 1 << 1,      // 0 = HF1
    SW_ADC2_HF2 = 1 << 2,      // 0 = ADC2 parallel to ADC1's input
    SW_PWR1_ON = 1 << 3,       // remote power HF1/VHF
    SW_PWR1_CONTROL = 1 << 4,  // 0 = plain +12 V
    SW_PWR2_ON = 1 << 5,       // remote power HF2
    SW_PWR2_CONTROL = 1 << 6,
    SW_VHF_PREAMP = 1 << 7,
};

// "Datenübertragung Einstellen" DSP mode, bits 0-1
enum DspMode : uint8_t {
    DSP_SEPARATE = 0, // port mode must be 2-channel
    DSP_PARALLEL = 1,
    DSP_SERIAL = 2,   // ADC2 clock must be inverted; bit 3 = upper sideband
    DSP_DIVERSITY = 3,
};
constexpr uint8_t DSP_UPPER_SIDEBAND = 1 << 3;

enum Interface : uint8_t { IF_USB = 1, IF_LAN = 2, IF_DSP_ONLY = 3 };

// Port mode byte: bits 0-2 decimation exponent D (rate 2^(D+1), D = 0..5),
// bit 3 channel select, bit 4 two channels, bit 5 16-bit samples (0 = 24 bit).
inline uint8_t portMode(unsigned decimExp, bool secondAdc, bool twoChannels, bool bits16)
{
    return uint8_t((decimExp & 7) | (secondAdc ? 0x08 : 0) | (twoChannels ? 0x10 : 0) | (bits16 ? 0x20 : 0));
}

typedef std::vector<uint8_t> Bytes;

inline Bytes cmdHead(uint32_t number, uint8_t cmd, size_t len)
{
    Bytes b(len, 0);
    wr32(b.data(), number);
    b[4] = cmd;
    return b;
}

inline Bytes cmdVersion(uint32_t n) { return cmdHead(n, CMD_VERSION, 8); }

inline Bytes cmdStreamStartUsb(uint32_t n)
{
    Bytes b = cmdHead(n, CMD_STREAM_START, 8);
    b[5] = 2; // USB
    return b;
}

// clock10 = ADC clock in 0.1 MHz (700 .. 2000)
inline Bytes cmdAdcClock(uint32_t n, unsigned clock10, bool gpsControlOff)
{
    Bytes b = cmdHead(n, CMD_ADC_CLOCK, 8);
    b[5] = uint8_t(clock10 & 0xFF);
    b[6] = uint8_t(((clock10 >> 8) & 0x7F) | (gpsControlOff ? 0x80 : 0));
    return b;
}

// channel: 0 = LO channel 1, 1 = LO channel 2, 2 = both
inline Bytes cmdSetLo(uint32_t n, uint8_t channel, int32_t hz)
{
    Bytes b = cmdHead(n, CMD_SET_LO_IP, 12);
    b[5] = channel;
    wr32(&b[6], uint32_t(hz));
    return b;
}

// Diversity: channel 2 is multiplied by magnitude (1/8192 per LSB, 8192 = 1.0)
// and turned by phase (0x8000 = -180 deg .. 0x7FFF = +180 deg) before it is
// added to channel 1 (3.3, "Generatoren", channel 9).
constexpr uint8_t LO_CHANNEL_MIX2 = 9;
inline Bytes cmdMixCh2(uint32_t n, uint16_t magnitude, int16_t phase)
{
    Bytes b = cmdHead(n, CMD_SET_LO_IP, 12);
    b[5] = LO_CHANNEL_MIX2;
    wr16(&b[6], magnitude);
    wr16(&b[8], uint16_t(phase));
    return b;
}

inline Bytes cmdVar16(uint32_t n, uint8_t var, uint16_t value)
{
    Bytes b = cmdHead(n, CMD_VAR16, 12);
    b[5] = var;
    wr16(&b[6], value);
    return b;
}

inline Bytes cmdDataTransfer(uint32_t n, uint8_t iface, uint8_t portModeByte, uint8_t dspModeByte)
{
    Bytes b = cmdHead(n, CMD_DATA_TRANSFER, 12);
    b[5] = iface;
    b[6] = portModeByte;
    b[7] = dspModeByte;
    return b;
}

// threshold 0 = off, 1..5 = -6 .. -30 dB; holdClocks in ADC clock cycles;
// gains in 1/1024 (6461 = the nominal 16 dB of the attenuator).
inline Bytes cmdAutoAtt(uint32_t n, uint8_t threshold, uint32_t holdClocks, uint16_t gain1, uint16_t gain2)
{
    Bytes b = cmdHead(n, CMD_AUTO_ATT, 16);
    b[5] = threshold;
    b[6] = uint8_t(holdClocks);
    b[7] = uint8_t(holdClocks >> 8);
    b[8] = uint8_t(holdClocks >> 16);
    wr16(&b[9], gain1);
    wr16(&b[11], gain2);
    return b;
}

// ---- Replies RSR200 -> PC (section 3.2) ------------------------------------
struct Reply {
    uint8_t command = 0;   // 0 = plain acknowledgement, otherwise the command replied to
    uint8_t data[3] = {0}; // special acknowledgement data
    uint32_t pcNumber = 0; // command number of the PC command; 0 = generated by the RSR200
    // Version report (command 0x12) has no PC number: serial and firmware instead.
    uint32_t serial = 0;
    uint32_t firmware = 0; // e.g. 0x0225
};

inline Reply parseReply(const uint8_t *cmd8)
{
    Reply r;
    r.command = cmd8[0];
    std::memcpy(r.data, cmd8 + 1, 3);
    if (r.command == CMD_VERSION) {
        r.serial = uint32_t(cmd8[1]) | uint32_t(cmd8[2]) << 8 | uint32_t(cmd8[3]) << 16;
        r.firmware = rd32(cmd8 + 4);
    } else {
        r.pcNumber = rd32(cmd8 + 4);
    }
    return r;
}

// ---- IQ sample layout (sections 2.1.1 - 2.1.4) -----------------------------
struct Layout {
    bool bits16 = false;
    bool twoChannels = false;
    size_t bytesPerValue() const { return bits16 ? 2 : 3; }
    size_t bytesPerFrame() const { return bytesPerValue() * 2 * (twoChannels ? 2 : 1); }
    size_t samplesPerPacket() const { return USB_IQ_BYTES / bytesPerFrame(); } // 1020, 680, 510, 340
};

inline int32_t rd24s(const uint8_t *p)
{
    int32_t v = int32_t(p[0]) | int32_t(p[1]) << 8 | int32_t(p[2]) << 16;
    return (v & 0x800000) ? v - 0x1000000 : v;
}
inline int32_t rd16s(const uint8_t *p) { return int16_t(uint16_t(p[0]) | uint16_t(p[1]) << 8); }

// Reads sample `index` of channel `ch` (0 or 1) from the IQ area of a packet,
// as integers at the stream's own bit width.
inline void readIQ(const uint8_t *iq, const Layout &l, size_t index, unsigned ch, int32_t &i, int32_t &q)
{
    const size_t bpv = l.bytesPerValue();
    const uint8_t *p = iq + index * l.bytesPerFrame() + (l.twoChannels ? ch * 2 * bpv : 0);
    if (l.bits16) { i = rd16s(p); q = rd16s(p + 2); }
    else { i = rd24s(p); q = rd24s(p + 3); }
}

} // namespace rsr200
