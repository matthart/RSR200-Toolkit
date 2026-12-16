// Tests the RSR200 device against a simulated receiver that speaks the USB
// protocol of "Datenprotokolle RSR200" V0.52. Runs on any OS.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConfigFile.hpp"
#include "SoapyRSR200.hpp"

#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Formats.hpp>
#include <SoapySDR/Logger.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

using namespace rsr200;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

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
    int32_t lo = 0;
    unsigned clock10 = 1250;
    std::atomic<bool> skipCounter{false};
    std::atomic<bool> answer{true};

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
            else lo = int32_t(rd32(&c[6]));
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
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
    }

    PacketHandler _on;
    std::thread _t;
    std::atomic<bool> _run{false};
    uint32_t _counter = 1000;
    uint8_t _cmdNum = 7;
    uint8_t _cmd[8] = {0x00, 0, 0, 0, 0, 0, 0, 0};
};

static void testProtocolHelpers()
{
    uint8_t pkt[USB_PACKET_BYTES] = {0};
    wr32(pkt, 0xDEADBEEF);
    pkt[USB_HDR_OFFSET] = 0xF6;     // -10 C
    pkt[USB_HDR_OFFSET + 1] = 0x00; // GPS raw 0x2000 = invalid, plus overload ch2
    pkt[USB_HDR_OFFSET + 2] = 0x20 | 0x80;
    PacketStatus s = parseStatus(pkt);
    CHECK(s.counter == 0xDEADBEEF);
    CHECK(s.temperatureC == -10);
    CHECK(!s.gpsValid);
    CHECK(!s.overload1 && s.overload2);
    pkt[USB_HDR_OFFSET + 1] = 0xFF; pkt[USB_HDR_OFFSET + 2] = 0x3F; // -1
    CHECK(parseStatus(pkt).gpsRaw == -1);

    Bytes c = cmdAdcClock(5, 1663, true);
    CHECK(c.size() == 8 && c[4] == 0xF2 && c[5] == (1663 & 0xFF) && c[6] == ((1663 >> 8) | 0x80));
    c = cmdSetLo(9, 2, -1000);
    CHECK(c.size() == 12 && c[5] == 2 && int32_t(rd32(&c[6])) == -1000);
    CHECK(portMode(3, false, false, true) == 0x23);
    CHECK(portMode(5, true, true, false) == 0x1D);
    Layout l; l.bits16 = false; l.twoChannels = true;
    CHECK(l.samplesPerPacket() == 340);
    l.twoChannels = false; CHECK(l.samplesPerPacket() == 680);
    l.bits16 = true; CHECK(l.samplesPerPacket() == 1020);
}

static void testConfigFile()
{
    const std::string text =
        "# RSR200 settings\n"
        "ant1 = rla4\n"
        "  rla4_dir1=90   ; comment\n"
        "Gain1 = -5\n"
        "\n"
        "[cascade]\n"
        "vhf_preamp = true\n"
        "[OnAir.exe]\n"
        "ant1 = off\n"
        "[*]\n"
        "iq_swap = true\n"
        "broken line\n";
    ConfigFile fox = parseConfig(text, "cascade");
    CHECK(fox.values.size() == 5);
    CHECK(fox.values["ant1"] == "rla4" && fox.values["rla4_dir1"] == "90" && fox.values["gain1"] == "-5");
    CHECK(fox.values["vhf_preamp"] == "true" && fox.values["iq_swap"] == "true");
    CHECK(fox.warnings.size() == 1);
    ConfigFile onair = parseConfig(text, "onair");
    CHECK(onair.values["ant1"] == "off" && onair.values.count("vhf_preamp") == 0);
    ConfigFile other = parseConfig(text, "");
    CHECK(other.values.size() == 4 && other.values["ant1"] == "rla4");

    std::string added;
    ConfigValues merged = mergeConfig({{"driver", "rsr200"}, {"ant1", "12v"}}, fox, added);
    CHECK(merged["ant1"] == "12v" && merged["rla4_dir1"] == "90" && merged["driver"] == "rsr200");
    CHECK(added.find("ant1") == std::string::npos && added.find("rla4_dir1=90") != std::string::npos);

    CHECK(configPath("none").empty());
    CHECK(configPath("/tmp/x.conf") == "/tmp/x.conf");
    CHECK(configPath("").find("rsr200.conf") != std::string::npos || configPath("").empty());
    CHECK(!loadConfig("/nonexistent/rsr200.conf").found);
}

int main()
{
    SoapySDR::setLogLevel(SOAPY_SDR_WARNING);
    testProtocolHelpers();
    testConfigFile();

    auto fakeOwned = std::unique_ptr<FakeRSR200>(new FakeRSR200());
    FakeRSR200 *fake = fakeOwned.get();
    SoapyRSR200 dev(std::move(fakeOwned), {{"adc_clock", "120.0"}});

    // Open sequence
    CHECK(dev.getHardwareInfo()["serial"] == "0025");
    CHECK(dev.getHardwareInfo()["firmware"] == "2.25");
    CHECK(fake->clock10 == 1200);
    CHECK(fake->portMode == 0x03);   // decimation 16, 24 bit (7.5 MSps fits USB)
    CHECK(fake->dspMode == DSP_PARALLEL);
    CHECK(fake->att1 == (7 | 0x80)); // 0 dB, ADC2 the same
    CHECK(std::fabs(dev.getSampleRate(SOAPY_SDR_RX, 0) - 7.5e6) < 1);

    // Sample rates: ADC clock / 2 .. / 64
    auto rates = dev.listSampleRates(SOAPY_SDR_RX, 0);
    CHECK(rates.size() == 6 && std::fabs(rates.front() - 1.875e6) < 1 && std::fabs(rates.back() - 60e6) < 1);
    dev.setSampleRate(SOAPY_SDR_RX, 0, 59e6); // nearest: /2 = 60 MSps, 16 bit (24 bit would be 360 MB/s)
    CHECK((fake->portMode & 0x07) == 0 && (fake->portMode & 0x20));
    dev.setSampleRate(SOAPY_SDR_RX, 0, 2e6);
    CHECK((fake->portMode & 0x07) == 5 && !(fake->portMode & 0x20));

    // Exact rates by moving the ADC clock
    dev.writeSetting("auto_clock", "true");
    dev.setSampleRate(SOAPY_SDR_RX, 0, 2.048e6); // 2.048 * 64 = 131.072 MHz -> 131.1
    CHECK(fake->clock10 == 1311 && (fake->portMode & 0x07) == 5);
    CHECK(std::fabs(dev.getSampleRate(SOAPY_SDR_RX, 0) - 131.1e6 / 64) < 1);
    dev.writeSetting("auto_clock", "false");
    dev.writeSetting("adc_clock", "125");
    CHECK(fake->clock10 == 1250);

    // Frequency, gain, antenna
    dev.setFrequency(SOAPY_SDR_RX, 0, 7.1e6);
    CHECK(fake->lo == 7100000 && fake->last(CMD_SET_LO_IP)[5] == 2);
    dev.setGain(SOAPY_SDR_RX, 0, -10);
    CHECK(fake->att1 == (17 | 0x80));
    CHECK(dev.getGain(SOAPY_SDR_RX, 0, "ATT") == -10);
    dev.setGain(SOAPY_SDR_RX, 0, 50); // clamps to +7
    CHECK(fake->att1 == (0 | 0x80));
    dev.setAntenna(SOAPY_SDR_RX, 0, "VHF");
    CHECK(fake->switches == SW_ADC1_VHF);
    dev.writeSetting("vhf_preamp", "true");
    CHECK(fake->switches == (SW_ADC1_VHF | SW_VHF_PREAMP));
    dev.writeSetting("vhf_preamp", "false");
    dev.writeSetting("dsp_mode", "serial_upper");
    CHECK(fake->switches == (SW_ADC1_VHF | SW_ADC2_CLK_INVERTED) && fake->dspMode == (DSP_SERIAL | DSP_UPPER_SIDEBAND));
    dev.writeSetting("dsp_mode", "parallel");

    // Sensors
    CHECK(dev.readSensor("temperature") == "45");
    CHECK(dev.readSensor("overload") == "true");
    CHECK(std::fabs(std::stod(dev.readSensor("gps_correction")) - 3.0) < 1e-9);

    // Stream, 1 channel 24 bit -> CF32
    dev.setAntenna(SOAPY_SDR_RX, 0, "HF1");
    dev.setSampleRate(SOAPY_SDR_RX, 0, 7.8125e6);
    auto *st = dev.setupStream(SOAPY_SDR_RX, SOAPY_SDR_CF32, {0}, {});
    CHECK(dev.activateStream(st, 0, 0, 0) == 0);
    std::vector<float> buf(2 * 5000);
    void *bp[1] = {buf.data()};
    int flags; long long t;
    size_t got = 0;
    int ret = 0;
    for (int tries = 0; got < 5000 && tries < 100; tries++) {
        bp[0] = buf.data() + 2 * got;
        ret = dev.readStream(st, bp, 5000 - got, flags, t, 100000);
        if (ret > 0) got += size_t(ret);
    }
    CHECK(got == 5000);
    bool ok = true;
    for (size_t k = 1; k < got; k++) {
        float i0 = buf[2 * (k - 1)] * 8388608.0f / 256.0f, i1 = buf[2 * k] * 8388608.0f / 256.0f;
        float q1 = buf[2 * k + 1] * 8388608.0f / 256.0f;
        if (!(std::fabs(i1 - std::fmod(i0 + 1, 1000)) < 0.01 && std::fabs(q1 + i1) < 0.01)) { ok = false; break; }
    }
    CHECK(ok);

    // A gap in the packet counter shows up as one overflow
    fake->skipCounter = true;
    bool sawOverflow = false;
    for (int tries = 0; tries < 200 && !sawOverflow; tries++) {
        bp[0] = buf.data();
        sawOverflow = dev.readStream(st, bp, 1000, flags, t, 100000) == SOAPY_SDR_OVERFLOW;
    }
    CHECK(sawOverflow);
    CHECK(dev.readSensor("lost_packets") == "1");

    // HF2 uses separate mode, two channels on the wire, channel 2 delivered, as CS16
    dev.deactivateStream(st, 0, 0);
    dev.closeStream(st);
    dev.setAntenna(SOAPY_SDR_RX, 0, "HF2");
    CHECK(fake->switches == SW_ADC2_HF2 && fake->dspMode == DSP_SEPARATE && (fake->portMode & 0x10));
    CHECK(fake->att2 == 7 && fake->att1 == 0);  // own attenuators; channel 2 still at 0 dB
    CHECK(fake->mixMag == 8192 && fake->mixPhase == 0); // separate mode routes channel 2 through the mixer at 1.0
    dev.setGain(SOAPY_SDR_RX, 0, -5);           // gain now means channel 2
    CHECK(fake->att2 == 12 && fake->att1 == 0);
    CHECK(dev.readSetting("gain1") == "7" && dev.readSetting("gain2") == "-5");
    st = dev.setupStream(SOAPY_SDR_RX, SOAPY_SDR_CS16, {0}, {});
    dev.activateStream(st, 0, 0, 0);
    std::vector<int16_t> sbuf(2 * 2000);
    bp[0] = sbuf.data();
    got = 0;
    for (int tries = 0; got < 2000 && tries < 100; tries++) {
        bp[0] = sbuf.data() + 2 * got;
        ret = dev.readStream(st, bp, 2000 - got, flags, t, 100000);
        if (ret > 0) got += size_t(ret);
    }
    CHECK(got == 2000);
    ok = true;
    for (size_t k = 0; k < got; k++) {
        int i = sbuf[2 * k], q = sbuf[2 * k + 1];
        if (i < 2000 || i >= 3000 || q != -i) { ok = false; std::printf("sample %zu: %d %d\n", k, i, q); break; }
    }
    CHECK(ok);
    dev.deactivateStream(st, 0, 0);
    dev.closeStream(st);

    // A missing reply is retried once with a new number and then given up
    fake->answer = false;
    auto before = fake->received.size();
    dev.setFrequency(SOAPY_SDR_RX, 0, 1e6);
    CHECK(fake->received.size() == before + 2);
    fake->answer = true;

    // Per-channel antenna control, RLA4 direction
    dev.setAntenna(SOAPY_SDR_RX, 0, "HF1");
    CHECK(fake->dspMode == DSP_PARALLEL && !(fake->portMode & 0x10));
    dev.writeSetting("ant1", "rla4");
    CHECK(fake->switches == (SW_PWR1_ON | SW_PWR1_CONTROL) && fake->antCtrl1 == 0);
    dev.writeSetting("rla4_dir1", "90");
    CHECK(fake->antCtrl1 == 116);
    CHECK(dev.readSetting("rla4_dir1") == "90.0");
    dev.writeSetting("rla4_dir1", "180");
    CHECK(fake->antCtrl1 == 232);
    dev.writeSetting("ant2", "12v");
    CHECK(fake->switches == (SW_PWR1_ON | SW_PWR1_CONTROL | SW_PWR2_ON) && fake->antCtrl2 == 0xFFFF);
    dev.writeSetting("ant2", "rla4");
    dev.writeSetting("rla4_dir2", "45");
    CHECK(fake->switches == (SW_PWR1_ON | SW_PWR1_CONTROL | SW_PWR2_ON | SW_PWR2_CONTROL) && fake->antCtrl2 == 58);
    CHECK(dev.readSetting("antenna_power") == "true");
    dev.writeSetting("ant1", "off");
    dev.writeSetting("ant2", "off");
    CHECK(fake->switches == 0);

    // Diversity: one stream, channel 2 from HF2 with magnitude and phase, own attenuators
    dev.writeSetting("gain1", "-2");
    CHECK(fake->att1 == (9 | 0x80)); // parallel: linked
    dev.writeSetting("input2", "hf2");
    CHECK(fake->att1 == 9 && fake->att2 == 12); // own input: own attenuators
    dev.writeSetting("dsp_mode", "diversity");
    CHECK(fake->dspMode == DSP_DIVERSITY && !(fake->portMode & 0x10));
    CHECK(fake->switches == SW_ADC2_HF2);
    CHECK(fake->att1 == 9 && fake->att2 == 12);
    CHECK(fake->mixMag == 8192 && fake->mixPhase == 0);
    dev.writeSetting("div_magnitude", "0.5");
    dev.writeSetting("div_phase", "-90");
    CHECK(fake->mixMag == 4096 && fake->mixPhase == -16384);
    dev.writeSetting("div_phase", "180");
    CHECK(fake->mixPhase == 32767);
    dev.writeSetting("input2", "ch1");
    CHECK(fake->switches == 0);
    CHECK(dev.readSetting("div_input2") == "ch1");
    dev.writeSetting("input2", "hf2");
    CHECK(dev.getGain(SOAPY_SDR_RX, 0, "ATT") == -2); // channel 1 is delivered
    dev.setFrequency(SOAPY_SDR_RX, 0, 3.6e6);
    CHECK(fake->lo == 3600000 && fake->last(CMD_SET_LO_IP)[5] == 2);
    int mixBefore = fake->mixCount;
    dev.writeSetting("dsp_mode", "parallel");
    CHECK(fake->dspMode == DSP_PARALLEL && fake->switches == SW_ADC2_HF2 && fake->att1 == 9);
    CHECK(fake->mixCount == mixBefore);
    dev.writeSetting("input2", "ch1");
    CHECK(fake->switches == 0 && fake->att1 == (9 | 0x80));

    // Channel 1 on VHF via its own setting, channel 2 alone
    dev.writeSetting("input1", "vhf");
    CHECK(fake->switches == SW_ADC1_VHF && dev.getAntenna(SOAPY_SDR_RX, 0) == "VHF");
    dev.writeSetting("dsp_mode", "separate");
    CHECK(fake->dspMode == DSP_SEPARATE && (fake->portMode & 0x10));
    CHECK(dev.getAntenna(SOAPY_SDR_RX, 0) == "VHF"); // channel 2 still on channel 1's input
    dev.writeSetting("input2", "hf2");
    CHECK(dev.getAntenna(SOAPY_SDR_RX, 0) == "HF2");
    dev.setAntenna(SOAPY_SDR_RX, 0, "HF1");
    CHECK(fake->switches == 0 && fake->dspMode == DSP_PARALLEL && dev.readSetting("input2") == "ch1");
    mixBefore = fake->mixCount;
    dev.writeSetting("div_phase", "10"); // stored, sent only in diversity
    CHECK(fake->mixCount == mixBefore);
    CHECK(dev.readSetting("div_phase") == "10.00");

    // Never sends Stream Stop (it would close the RSR200's USB transmit endpoint)
    CHECK(fake->last(CMD_STREAM_STOP).empty());

    // Settings in the device string are applied when it opens
    {
        auto f2 = std::unique_ptr<FakeRSR200>(new FakeRSR200());
        FakeRSR200 *fk = f2.get();
        SoapyRSR200 d2(std::move(f2), {{"antenna_power", "true"}, {"vhf_preamp", "true"}, {"gain", "-3"}});
        CHECK(fk->switches == (SW_PWR1_ON | SW_VHF_PREAMP));
        CHECK(fk->att1 == (10 | 0x80));
        CHECK(d2.readSetting("antenna_power") == "true");
    }
    {
        auto f3 = std::unique_ptr<FakeRSR200>(new FakeRSR200());
        FakeRSR200 *fk = f3.get();
        SoapyRSR200 d3(std::move(f3), {{"ant1", "rla4"}, {"rla4_dir1", "30"}, {"dsp_mode", "diversity"}, {"input2", "hf2"},
                                       {"div_magnitude", "2"}, {"div_phase", "45"}, {"gain2", "-10"}});
        CHECK(fk->switches == (SW_ADC2_HF2 | SW_PWR1_ON | SW_PWR1_CONTROL));
        CHECK(fk->antCtrl1 == 39);
        CHECK(fk->dspMode == DSP_DIVERSITY && fk->mixMag == 16384 && fk->mixPhase == 8192);
        CHECK(fk->att1 == 7 && fk->att2 == 17);
    }
    {
        // antenna_power follows the selected input: HF2 -> control unit 2
        auto f4 = std::unique_ptr<FakeRSR200>(new FakeRSR200());
        FakeRSR200 *fk = f4.get();
        SoapyRSR200 d4(std::move(f4), {{"antenna", "HF2"}, {"antenna_power", "true"}});
        CHECK(fk->switches == (SW_ADC2_HF2 | SW_PWR2_ON));
    }

    {
        // A program without driver settings (FoxSDR): settings come from the file
        // as device arguments; its own setAntenna/setGain calls must keep them.
        auto f5 = std::unique_ptr<FakeRSR200>(new FakeRSR200());
        FakeRSR200 *fk = f5.get();
        std::string added;
        ConfigValues args = mergeConfig({{"driver", "rsr200"}, {"serial", "0025"}},
                                        parseConfig("ant1=rla4\nrla4_dir1=90\n", "cascade"), added);
        SoapyRSR200 d5(std::move(f5), args);
        d5.setAntenna(SOAPY_SDR_RX, 0, "HF1");
        d5.setGain(SOAPY_SDR_RX, 0, 0);
        d5.setSampleRate(SOAPY_SDR_RX, 0, 2e6);
        CHECK(fk->switches == (SW_PWR1_ON | SW_PWR1_CONTROL));
        CHECK(fk->antCtrl1 == 116);
    }

    std::printf(failures ? "%d FAILURE(S)\n" : "all tests passed\n", failures);
    return failures ? 1 : 0;
}
