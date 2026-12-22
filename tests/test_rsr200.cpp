// Tests the RSR200 device against a simulated receiver that speaks the USB
// protocol of "Datenprotokolle RSR200" V0.52. Runs on any OS.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConfigFile.hpp"
#include "ControlServer.hpp"
#include "SoapyRSR200.hpp"

#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Formats.hpp>
#include <SoapySDR/Logger.hpp>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET test_socket;
#define TEST_CLOSE closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int test_socket;
#define TEST_CLOSE close
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

using namespace rsr200;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#include "FakeRSR200.hpp"
#include "FakeLanRSR200.hpp"

// openTransport (LanTransport.cpp) falls back to USB; there is none here.
namespace rsr200 {
std::unique_ptr<Transport> openUsb(const std::string &, int, const std::string &) { throw std::runtime_error("no USB in the test"); }
} // namespace rsr200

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

    CHECK(programName() == "test_rsr200");
    CHECK(configPath("none").empty());
    CHECK(configPath("/tmp/x.conf") == "/tmp/x.conf");
    CHECK(configPath("").find("rsr200.conf") != std::string::npos || configPath("").empty());
    CHECK(!loadConfig("/nonexistent/rsr200.conf").found);
    {
        const char *path = "test_rsr200_section.conf";
        FILE *f = std::fopen(path, "wb");
        std::fputs("ftdi_dll = x\n[welle-io]\ninput1 = vhf\n[rsr200_server]\ninput1 = hf1\n", f);
        std::fclose(f);
        ConfigFile w = loadConfig(path, "welle-io");
        CHECK(w.found && w.values["input1"] == "vhf" && w.values["ftdi_dll"] == "x");
        ConfigFile t = loadConfig(path, "RSR200_SERVER.exe");
        CHECK(t.values["input1"] == "hf1");
#ifdef _WIN32
        _putenv_s("RSR200_SECTION", "welle-io");
#else
        setenv("RSR200_SECTION", "welle-io", 1);
#endif
        CHECK(loadConfig(path).values["input1"] == "vhf");
#ifdef _WIN32
        _putenv_s("RSR200_SECTION", "");
#else
        unsetenv("RSR200_SECTION");
#endif
        std::remove(path);
    }
}

static void testProfiles()
{
    const std::string text =
        "ant1 = rla4\n"
        "gain1 = -5\n"
        "\n"
        "# my evening setup\n"
        "[profile Evening DX]\n"
        "ant1 = 12v\n"
        "rla4_dir1 = 45   ; north-east\n"
        "gain1 = 0\n"
        "\n"
        "[rsr200_server]\n"
        "profile = evening dx\n"
        "gain1 = 3\n"
        "\n"
        "[Profile VHF]\n"
        "input1 = vhf\n";
    ConfigFile c = parseConfig(text, "rsr200_server");
    CHECK(c.profiles.size() == 2 && c.profiles[0] == "Evening DX" && c.profiles[1] == "VHF");
    CHECK(c.startupProfile == "evening dx" && c.loadedProfile == "Evening DX");
    // common lines, then the profile, then the program section
    CHECK(c.values["ant1"] == "12v" && c.values["rla4_dir1"] == "45" && c.values["gain1"] == "3");
    CHECK(c.values.count("profile") == 0 && c.values.count("input1") == 0);
    ConfigFile o = parseConfig(text, "onair");
    CHECK(o.loadedProfile.empty() && o.values["ant1"] == "rla4");
    CHECK(parseConfig("profile = nope\n", "x").warnings.size() == 1);

    CHECK(checkProfileName("Evening DX").empty() && !checkProfileName("a;b").empty() && !checkProfileName("").empty() &&
          !checkProfileName("x|y").empty() && !checkProfileName(" x").empty());

    // Save over an existing profile: only its section changes, comments stay
    std::string t2 = setProfileSection(text, "evening DX", {{"ant1", "off"}, {"gain2", "-3"}});
    ConfigFile c2 = parseConfig(t2, "rsr200_server");
    CHECK(c2.profiles.size() == 2 && c2.profiles[0] == "evening DX");
    CHECK(c2.values["ant1"] == "off" && c2.values["gain2"] == "-3" && c2.values.count("rla4_dir1") == 0);
    CHECK(t2.find("# my evening setup") != std::string::npos && t2.find("[rsr200_server]\ngain1") == std::string::npos);
    CHECK(t2.find("gain1 = 3") != std::string::npos);
    // A new one goes at the end
    std::string t3 = setProfileSection(text, "Night", {{"ant1", "rla4"}});
    CHECK(parseConfig(t3, "x").profiles.size() == 3 && t3.substr(t3.size() - 28) == "[profile Night]\nant1 = rla4\n");
    // Rename: section and "profile =" lines
    std::string t4 = renameProfileSection(text, "EVENING dx", "Grey line");
    ConfigFile c4 = parseConfig(t4, "rsr200_server");
    CHECK(c4.profiles[0] == "Grey line" && c4.loadedProfile == "Grey line" && c4.values["rla4_dir1"] == "45");
    // Delete: the section and the line that picks it
    std::string t5 = removeProfileSection(text, "evening dx");
    ConfigFile c5 = parseConfig(t5, "rsr200_server");
    CHECK(c5.profiles.size() == 1 && c5.startupProfile.empty() && c5.values["ant1"] == "rla4" && c5.warnings.empty());
    CHECK(t5.find("# my evening setup") != std::string::npos);
    // Startup profile per program section
    std::string t6 = setSectionKey(text, "onair", "profile", "VHF");
    CHECK(parseConfig(t6, "onair").values["input1"] == "vhf");
    std::string t7 = setSectionKey(t6, "rsr200_server", "profile", "");
    CHECK(parseConfig(t7, "rsr200_server").loadedProfile.empty() && parseConfig(t7, "rsr200_server").values["gain1"] == "3");
    // CRLF files stay CRLF
    std::string crlf = setProfileSection("a = 1\r\n", "P", {{"b", "2"}});
    CHECK(crlf == "a = 1\r\n\r\n[profile P]\r\nb = 2\r\n");
}

// --- Control port hosted by the driver (docs/control-protocol.md) ----------

static test_socket controlConnect(int port)
{
    test_socket t = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(uint16_t(port));
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::connect(t, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
        TEST_CLOSE(t);
        return test_socket(-1);
    }
    return t;
}

static void controlSend(test_socket s, const std::string &line)
{
    const std::string l = line + "\n";
    ::send(s, l.data(), int(l.size()), 0);
}

// Reads lines until one starts with 'until' (returned) or 3 s pass ("").
static std::string controlRead(test_socket s, const std::string &until, std::string *seen = nullptr)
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
        if (ch == '\r') continue;
        if (ch != '\n') { line += ch; continue; }
        if (seen) *seen += line + "\n";
        if (line.compare(0, until.size(), until) == 0) return line;
        line.clear();
    }
    return "";
}

static void testControlPort()
{
    const int port = 55611;
    auto f = std::unique_ptr<FakeRSR200>(new FakeRSR200());
    FakeRSR200 *fk = f.get();
    SoapyRSR200 d(std::move(f), {{"control_port", std::to_string(port)}, {"ant1", "12v"}});
    CHECK(d.controlPort() == port);
    CHECK(d.readSetting("control") == "host");
    CHECK(d.getSettingInfo().front().key == "control");

    test_socket s = controlConnect(port);
    CHECK(s != test_socket(-1));
    if (s == test_socket(-1)) return;
    CHECK(controlRead(s, "RSR200 ").find("RSR200 1") == 0);

    // This program in control: the panel sees the values but cannot change them
    std::string seen;
    controlSend(s, "get control antenna ant1");
    CHECK(!controlRead(s, "ok", &seen).empty());
    CHECK(seen.find("control=host") != std::string::npos);
    CHECK(seen.find("ant1=12v") != std::string::npos);
    controlSend(s, "set antenna=HF2");
    CHECK(controlRead(s, "error").find("control=host") != std::string::npos);
    CHECK(d.getAntenna(SOAPY_SDR_RX, 0) == "HF1");

    // The program hands over: the panel's writes go through, the program's are ignored
    d.writeSetting("control", "external");
    CHECK(d.readSetting("control") == "external");
    CHECK(!controlRead(s, "state control=external").empty());
    controlSend(s, "set antenna=HF2");
    CHECK(!controlRead(s, "ok").empty());
    CHECK(d.getAntenna(SOAPY_SDR_RX, 0) == "HF2");
    d.setAntenna(SOAPY_SDR_RX, 0, "HF1"); // the program's own value: ignored
    CHECK(d.getAntenna(SOAPY_SDR_RX, 0) == "HF2");
    d.writeSetting("ant2", "off");
    controlSend(s, "set gain2=-5");
    CHECK(!controlRead(s, "ok").empty());
    d.setGain(SOAPY_SDR_RX, 0, 7);
    CHECK(d.readSetting("gain2") == "-5");
    CHECK((fk->att2 & 0x7F) == 12);
    d.writeSetting("adc_clock", "100.0"); // the sample rate stays the program's
    CHECK(fk->clock10 == 1000);
    controlSend(s, "set control=host");
    CHECK(controlRead(s, "error").find("read-only") != std::string::npos);

    // Back to the program
    d.writeSetting("control", "host");
    d.setAntenna(SOAPY_SDR_RX, 0, "HF1");
    CHECK(d.getAntenna(SOAPY_SDR_RX, 0) == "HF1");
    bool threw = false;
    try { d.writeSetting("control", "nobody"); } catch (const std::exception &) { threw = true; }
    CHECK(threw);
    TEST_CLOSE(s);

    // The panel page is built in
    test_socket h = controlConnect(port);
    CHECK(h != test_socket(-1));
    if (h != test_socket(-1)) {
        const std::string req = "GET / HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n\r\n";
        ::send(h, req.data(), int(req.size()), 0);
        std::string page;
        char buf[4096];
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (page.find("</html>") == std::string::npos && std::chrono::steady_clock::now() < end) {
            int n = int(::recv(h, buf, sizeof(buf), 0));
            if (n <= 0) break;
            page.append(buf, size_t(n));
        }
        CHECK(page.compare(0, 15, "HTTP/1.1 200 OK") == 0);
        CHECK(page.find("<title>RSR200 control panel</title>") != std::string::npos);
        CHECK(page.find("</html>") != std::string::npos);
        TEST_CLOSE(h);
    }

    // A second receiver cannot get the same port: it runs without one
    auto f2 = std::unique_ptr<FakeRSR200>(new FakeRSR200());
    SoapySDR::setLogLevel(SOAPY_SDR_ERROR);
    SoapyRSR200 d2(std::move(f2), {{"control_port", std::to_string(port)}});
    SoapySDR::setLogLevel(SOAPY_SDR_WARNING);
    CHECK(d2.controlPort() == 0);
    auto f3 = std::unique_ptr<FakeRSR200>(new FakeRSR200());
    SoapyRSR200 d3(std::move(f3), {{"control_port", "off"}, {"control", "external"}});
    CHECK(d3.controlPort() == 0 && d3.readSetting("control") == "external");
}

// LAN: the same receiver behind the TCP port, blocks of 130560 samples
static void testLan()
{
    FakeLanRSR200 lan;
    std::unique_ptr<Transport> t;
    try {
        t = openLan("127.0.0.1:" + std::to_string(lan.port));
    } catch (const std::exception &e) {
        std::printf("FAIL LAN open: %s\n", e.what());
        failures++;
        return;
    }
    CHECK(t->interfaceId() == IF_LAN);
    CHECK(t->describe().find("LAN 127.0.0.1") == 0);
    SoapyRSR200 dev(std::move(t), {{"control_port", "off"}});
    CHECK(dev.getHardwareInfo()["serial"] == "0025");
    CHECK(dev.getHardwareInfo()["connection"].find("LAN") == 0);
    Bytes dt = lan.lastLan(CMD_DATA_TRANSFER);
    CHECK(dt.size() == 9 && dt[5] == IF_LAN);
    CHECK(lan.lastSize == 0); // 7.8 MSps 24 bit: 1 channel 24 bit
    dev.setFrequency(SOAPY_SDR_RX, 0, 7.1e6);
    CHECK(lan.usb.lo == 7100000);
    CHECK(lan.lastLan(CMD_SET_LO_IP).size() == 11);
    dev.setGain(SOAPY_SDR_RX, 0, -10);
    CHECK(lan.usb.att1 == (17 | 0x80));
    CHECK(lan.lastLan(CMD_VAR16).size() == 9);

    // 16 bit: a new stream with size 7 after the mode change
    dev.writeSetting("bits", "16");
    CHECK(lan.lastSize == 7 && (lan.usb.portMode & 0x20));
    auto *st = dev.setupStream(SOAPY_SDR_RX, SOAPY_SDR_CS16, {0}, {});
    dev.activateStream(st, 0, 0, 0);
    std::vector<int16_t> b(2 * 3000);
    size_t got = 0;
    int flags;
    long long tt;
    for (int tries = 0; got < 3000 && tries < 200; tries++) {
        void *bp[1] = {b.data() + 2 * got};
        int r = dev.readStream(st, bp, 3000 - got, flags, tt, 200000);
        if (r > 0) got += size_t(r);
    }
    CHECK(got == 3000);
    bool ok = true;
    for (size_t k = 1; k < got && ok; k++) ok = b[2 * k] == (b[2 * (k - 1)] + 1) % 1000 && b[2 * k + 1] == -b[2 * k];
    CHECK(ok);

    // A lost block is an overflow and counts its 128 packets
    lan.dropBlock = true;
    bool overflow = false;
    for (int tries = 0; tries < 400 && !overflow; tries++) {
        void *bp[1] = {b.data()};
        overflow = dev.readStream(st, bp, 2000, flags, tt, 200000) == SOAPY_SDR_OVERFLOW;
    }
    CHECK(overflow);
    CHECK(dev.readSensor("lost_packets") == "128");
    dev.deactivateStream(st, 0, 0);
    dev.closeStream(st);

    // Moving a running receiver from USB to LAN and back (the panel's USB / LAN choice)
    {
        FakeLanRSR200 lan2;
        auto usbOwned = std::unique_ptr<FakeRSR200>(new FakeRSR200());
        Receiver rx(std::move(usbOwned), {{"frequency", "3600000"}, {"ant1", "rla4"}, {"rla4_dir1", "90"}}, [](LogLevel, const std::string &) {});
        CHECK(rx.connection() == "simulated RSR200");
        CHECK(receiverRelink(rx, "127.0.0.1:" + std::to_string(lan2.port), {}) == "");
        CHECK(rx.connection().find("LAN 127.0.0.1") == 0);
        CHECK(lan2.usb.lo == 3600000 && lan2.usb.antCtrl1 == 116 && lan2.lastLan(CMD_DATA_TRANSFER)[5] == IF_LAN);
        CHECK(receiverControlState(rx)["lan"] == "127.0.0.1:" + std::to_string(lan2.port));
        rx.setFrequency(7.1e6);
        CHECK(lan2.usb.lo == 7100000);
        const std::string e = receiverRelink(rx, "off", {}); // no USB here: stays on LAN and says so
        CHECK(e.find("still on LAN") != std::string::npos);
        CHECK(rx.connection().find("LAN") == 0);
    }

    // Two channels 16 bit: size 15
    dev.setAntenna(SOAPY_SDR_RX, 0, "HF2");
    CHECK(lan.lastSize == 15 && (lan.usb.portMode & 0x10) && lan.usb.dspMode == DSP_SEPARATE);
}

int main()
{
    SoapySDR::setLogLevel(SOAPY_SDR_WARNING);
    testProtocolHelpers();
    testConfigFile();
    testProfiles();
    testControlPort();
    testLan();

    auto fakeOwned = std::unique_ptr<FakeRSR200>(new FakeRSR200());
    FakeRSR200 *fake = fakeOwned.get();
    SoapyRSR200 dev(std::move(fakeOwned), {{"adc_clock", "120.0"}, {"control_port", "off"}});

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

    // Sensors; overload stays false for a moment after a change (relays, ATT)
    CHECK(dev.readSensor("overload") == "false");
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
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

    // Two receivers: a stream with channels 0 and 1 switches to dsp_mode=dual,
    // channel 1 has its own frequency, and both channels come out
    CHECK(dev.getNumChannels(SOAPY_SDR_RX) == 2);
    st = dev.setupStream(SOAPY_SDR_RX, SOAPY_SDR_CS16, {0, 1}, {});
    CHECK(dev.readSetting("dsp_mode") == "dual" && fake->dspMode == DSP_SEPARATE && (fake->portMode & 0x10));
    dev.setFrequency(SOAPY_SDR_RX, 0, 3.6e6);
    dev.setFrequency(SOAPY_SDR_RX, 1, 7.1e6);
    CHECK(fake->lo1 == 3600000 && fake->lo2 == 7100000);
    CHECK(dev.getFrequency(SOAPY_SDR_RX, 1) == 7.1e6 && dev.getFrequency(SOAPY_SDR_RX, 0) == 3.6e6);
    dev.setGain(SOAPY_SDR_RX, 1, -3);
    CHECK(dev.readSetting("gain2") == "-3" && fake->att2 == 10);
    dev.activateStream(st, 0, 0, 0);
    {
        std::vector<int16_t> b1(2 * 1500), b2(2 * 1500);
        size_t n2 = 0;
        for (int tries = 0; n2 < 1500 && tries < 100; tries++) {
            void *bb[] = {b1.data() + 2 * n2, b2.data() + 2 * n2};
            ret = dev.readStream(st, bb, 1500 - n2, flags, t, 100000);
            if (ret > 0) n2 += size_t(ret);
        }
        CHECK(n2 == 1500);
        bool both = true;
        for (size_t k = 0; k < n2 && both; k++)
            both = b1[2 * k] >= 0 && b1[2 * k] < 1000 && b2[2 * k] >= 2000 && b2[2 * k] < 3000 && b2[2 * k] - b1[2 * k] == 2000;
        CHECK(both);
        CHECK(!dev.readSensor("level2").empty());
    }
    dev.deactivateStream(st, 0, 0);
    dev.closeStream(st);
    dev.setGain(SOAPY_SDR_RX, 1, -5);
    dev.writeSetting("dsp_mode", "separate"); // as before: HF2 alone, so HF1 below goes back to parallel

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
        SoapyRSR200 d2(std::move(f2), {{"antenna_power", "true"}, {"vhf_preamp", "true"}, {"gain", "-3"}, {"control_port", "off"}});
        CHECK(fk->switches == (SW_PWR1_ON | SW_VHF_PREAMP));
        CHECK(fk->att1 == (10 | 0x80));
        CHECK(d2.readSetting("antenna_power") == "true");
    }
    {
        auto f3 = std::unique_ptr<FakeRSR200>(new FakeRSR200());
        FakeRSR200 *fk = f3.get();
        SoapyRSR200 d3(std::move(f3), {{"ant1", "rla4"}, {"rla4_dir1", "30"}, {"dsp_mode", "diversity"}, {"input2", "hf2"},
                                       {"div_magnitude", "2"}, {"div_phase", "45"}, {"gain2", "-10"}, {"control_port", "off"}});
        CHECK(fk->switches == (SW_ADC2_HF2 | SW_PWR1_ON | SW_PWR1_CONTROL));
        CHECK(fk->antCtrl1 == 39);
        CHECK(fk->dspMode == DSP_DIVERSITY && fk->mixMag == 16384 && fk->mixPhase == 8192);
        CHECK(fk->att1 == 7 && fk->att2 == 17);
    }
    {
        // antenna_power follows the selected input: HF2 -> control unit 2
        auto f4 = std::unique_ptr<FakeRSR200>(new FakeRSR200());
        FakeRSR200 *fk = f4.get();
        SoapyRSR200 d4(std::move(f4), {{"antenna", "HF2"}, {"antenna_power", "true"}, {"control_port", "off"}});
        CHECK(fk->switches == (SW_ADC2_HF2 | SW_PWR2_ON));
    }

    {
        // A program without driver settings (FoxSDR): settings come from the file
        // as device arguments; its own setAntenna/setGain calls must keep them.
        auto f5 = std::unique_ptr<FakeRSR200>(new FakeRSR200());
        FakeRSR200 *fk = f5.get();
        std::string added;
        ConfigValues args = mergeConfig({{"driver", "rsr200"}, {"serial", "0025"}, {"control_port", "off"}},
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
