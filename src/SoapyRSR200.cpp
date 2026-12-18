// SoapySDR device for the Reuter RSR200(B): a thin layer over rsr200::Receiver.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "SoapyRSR200.hpp"
#include "ControlServer.hpp"
#include "Version.hpp"

#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Formats.hpp>
#include <SoapySDR/Logger.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

using namespace rsr200;

static void soapyLog(LogLevel level, const std::string &msg)
{
    SoapySDR::LogLevel l = level == LOG_ERROR ? SOAPY_SDR_ERROR
                           : level == LOG_WARNING ? SOAPY_SDR_WARNING
                           : level == LOG_INFO ? SOAPY_SDR_INFO : SOAPY_SDR_DEBUG;
    SoapySDR::log(l, msg);
}

static std::string argOf(const SoapySDR::Kwargs &args, const char *key)
{
    auto it = args.find(key);
    return it == args.end() ? std::string() : it->second;
}

// "external" or "host" from the setting / argument "control"; other words for them too.
static bool parseControl(const std::string &v, bool &external)
{
    std::string l = v;
    std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (l == "external" || l == "panel" || l == "external panel") external = true;
    else if (l == "host" || l == "program" || l == "this program" || l == "onair") external = false;
    else return false;
    return true;
}

SoapyRSR200::SoapyRSR200(std::unique_ptr<Transport> transport, const SoapySDR::Kwargs &args, const ConfigFile *cfg)
    : _rx(std::move(transport), Args(args.begin(), args.end()),
          [this](LogLevel level, const std::string &msg) { receiverLog(level, msg); })
{
    bool external = false;
    const std::string c = argOf(args, "control");
    if (!c.empty() && !parseControl(c, external))
        SoapySDR::logf(SOAPY_SDR_WARNING, "RSR200: control=%s unknown (host or external)", c.c_str());
    _external = external;
    startControl(args, cfg);
}

SoapyRSR200::~SoapyRSR200()
{
    _logTarget = nullptr;
    _control.reset(); // no more calls into the receiver from the panel
}

void SoapyRSR200::receiverLog(LogLevel level, const std::string &msg)
{
    soapyLog(level, msg);
    if (level == LOG_DEBUG) return;
    if (ControlServer *c = _logTarget.load())
        c->log((level == LOG_ERROR ? "ERROR: " : level == LOG_WARNING ? "WARNING: " : "") + msg);
}

// The control port (docs/control-protocol.md) for the external panel:
// control_port=<port> (default 55590, off = none), control_address=<address>
// (default 127.0.0.1), panel_dir=<folder> with the panel's web files.
void SoapyRSR200::startControl(const SoapySDR::Kwargs &args, const ConfigFile *cfg)
{
    for (const char *k : {"serial", "usb_index", "ftdi_dll"})
        if (args.count(k)) _openArgs[k] = args.at(k);
    const std::string cport = argOf(args, "control_port");
    if (cport == "off" || cport == "0" || cport == "false" || cport == "none") return;
    const int port = cport.empty() ? CONTROL_DEFAULT_PORT : std::atoi(cport.c_str());
    std::string address = argOf(args, "control_address");
    if (address.empty()) address = "127.0.0.1";

    ControlServer::Host h;
    h.name = programName();
    if (h.name.empty()) h.name = "soapysdr";
    if (cfg) {
        h.configPath = cfg->path;
        h.section = cfg->section;
        h.loadedProfile = cfg->loadedProfile;
    }
    h.profileKeys = receiverProfileKeys();
    h.state = [this]() {
        Args s = receiverControlState(_rx);
        s["control"] = _external ? "external" : "host";
        s["dual_streams"] = "true"; // channel 1 of the stream is the second receiver
        return s;
    };
    // The server only calls this while control=external.
    h.set = [this](const std::string &key, const std::string &value) {
        if (key == "lan") return receiverRelink(_rx, value, _openArgs);
        return receiverControlSet(_rx, key, value);
    };

    _control.reset(new ControlServer(std::move(h), soapyLog));
    _control->setWebRoot(argOf(args, "panel_dir"));
    std::string err;
    if (!_control->start(address, port, err)) {
        // A second receiver, or a second program with the driver: the first one has the port.
        SoapySDR::logf(SOAPY_SDR_WARNING, "RSR200: control port %s:%d: %s; no control panel for this receiver",
                       address.c_str(), port, err.c_str());
        _control.reset();
        return;
    }
    _logTarget = _control.get();
    SoapySDR::logf(SOAPY_SDR_INFO, "RSR200: control panel at http://%s:%d/ (control=%s)",
                   address == "0.0.0.0" ? "127.0.0.1" : address.c_str(), _control->port(), _external ? "external" : "host");
}

int SoapyRSR200::controlPort() const { return _control ? _control->port() : 0; }

bool SoapyRSR200::panelOwns(const std::string &key) const
{
    if (!_external) return false;
    // What the panel sets; the ADC clock, sample width and exact rates follow the program's sample rate.
    static const char *const extra[] = {"antenna", "antenna_power", "div_input2", "gain"};
    for (const char *k : extra)
        if (key == k) return true;
    const auto &keys = receiverProfileKeys();
    return std::find(keys.begin(), keys.end(), key) != keys.end();
}

SoapySDR::Kwargs SoapyRSR200::getHardwareInfo() const
{
    SoapySDR::Kwargs info;
    char sn[16];
    std::snprintf(sn, sizeof(sn), "%04u", unsigned(_rx.serial()));
    info["serial"] = sn;
    info["firmware"] = _rx.firmwareText();
    info["driver_version"] = RSR200_VERSION;
    info["connection"] = _rx.connection();
    info["protocol"] = "Datenprotokolle RSR200 V0.52";
    return info;
}

// Channel 0 is what the RSR200 delivers in every mode. Channel 1 is the second
// receiver of dsp_mode=dual (two receivers: CH2 on its own frequency); a
// stream that asks for it switches to that mode.
size_t SoapyRSR200::getNumChannels(const int direction) const { return direction == SOAPY_SDR_RX ? 2 : 0; }

SoapySDR::Kwargs SoapyRSR200::getChannelInfo(const int, const size_t channel) const
{
    if (channel == 1) return {{"name", "RSR200 channel 2 (two receivers)"}};
    return {{"name", "RSR200 channel 1"}};
}

// Stream

std::vector<std::string> SoapyRSR200::getStreamFormats(const int, const size_t) const { return {SOAPY_SDR_CF32, SOAPY_SDR_CS16}; }

std::string SoapyRSR200::getNativeStreamFormat(const int, const size_t, double &fullScale) const
{
    fullScale = 32768;
    return SOAPY_SDR_CS16;
}

SoapySDR::ArgInfoList SoapyRSR200::getStreamArgsInfo(const int, const size_t) const { return {}; }

SoapySDR::Stream *SoapyRSR200::setupStream(const int direction, const std::string &format, const std::vector<size_t> &channels,
                                           const SoapySDR::Kwargs &)
{
    if (direction != SOAPY_SDR_RX) throw std::runtime_error("RSR200: receive only");
    std::vector<size_t> ch = channels.empty() ? std::vector<size_t>{0} : channels;
    if (ch.size() > 2 || ch[0] > 1 || (ch.size() == 2 && (ch[1] > 1 || ch[1] == ch[0])))
        throw std::runtime_error("RSR200: channels 0 and 1");
    if (std::find(ch.begin(), ch.end(), size_t(1)) != ch.end() && !_rx.dual()) {
        SoapySDR::log(SOAPY_SDR_INFO, "RSR200: stream with channel 1: two receivers (dsp_mode=dual), channel 1 on HF2");
        _rx.writeSetting("input2", "hf2");
        _rx.writeSetting("dsp_mode", "dual");
    }
    _streamChannels = ch;
    if (format == SOAPY_SDR_CF32) _format = Format::CF32;
    else if (format == SOAPY_SDR_CS16) _format = Format::CS16;
    else throw std::runtime_error("RSR200: stream format " + format + " not supported, use CF32 or CS16");
    return reinterpret_cast<SoapySDR::Stream *>(this);
}

void SoapyRSR200::closeStream(SoapySDR::Stream *) { _rx.deactivate(); }

size_t SoapyRSR200::getStreamMTU(SoapySDR::Stream *) const { return _rx.samplesPerPacket(); }

int SoapyRSR200::activateStream(SoapySDR::Stream *, const int flags, const long long, const size_t)
{
    if (flags != 0) return SOAPY_SDR_NOT_SUPPORTED;
    _rx.activate();
    return 0;
}

int SoapyRSR200::deactivateStream(SoapySDR::Stream *, const int flags, const long long)
{
    if (flags != 0) return SOAPY_SDR_NOT_SUPPORTED;
    _rx.deactivate();
    return 0;
}

int SoapyRSR200::readStream(SoapySDR::Stream *, void *const *buffs, const size_t numElems, int &flags, long long &timeNs,
                            const long timeoutUs)
{
    flags = 0;
    timeNs = 0;
    int r;
    if (_streamChannels.size() == 1 && _streamChannels[0] == 0) r = _rx.read(buffs[0], numElems, _format, timeoutUs);
    else if (_streamChannels.size() == 1) r = _rx.read2(nullptr, buffs[0], numElems, _format, timeoutUs);
    else if (_streamChannels[0] == 0) r = _rx.read2(buffs[0], buffs[1], numElems, _format, timeoutUs);
    else r = _rx.read2(buffs[1], buffs[0], numElems, _format, timeoutUs);
    if (r == READ_TIMEOUT) return SOAPY_SDR_TIMEOUT;
    if (r == READ_OVERFLOW) return SOAPY_SDR_OVERFLOW;
    return r;
}

// Antenna, gain, frequency

// Channel 1 (second receiver): HF2, or HF1 = the same input as channel 1.
std::vector<std::string> SoapyRSR200::listAntennas(const int, const size_t channel) const
{
    if (channel == 1) return {"HF2", "HF1"};
    return Receiver::antennas();
}
void SoapyRSR200::setAntenna(const int, const size_t channel, const std::string &name)
{
    if (panelOwns("antenna")) {
        SoapySDR::logf(SOAPY_SDR_DEBUG, "RSR200: antenna %s ignored, the external panel is in control", name.c_str());
        return;
    }
    if (channel == 1) {
        if (name != "HF2" && name != "HF1") throw std::runtime_error("RSR200: channel 1 antenna " + name + " unknown (HF2, HF1)");
        _rx.writeSetting("input2", name == "HF2" ? "hf2" : "ch1");
        return;
    }
    _rx.setAntenna(name);
}
std::string SoapyRSR200::getAntenna(const int, const size_t channel) const
{
    if (channel == 1) return _rx.readSetting("input2") == "hf2" ? "HF2" : "HF1";
    return _rx.antenna();
}

std::vector<std::string> SoapyRSR200::listGains(const int, const size_t) const { return {"ATT"}; }
void SoapyRSR200::setGain(const int, const size_t channel, const double value)
{
    if (panelOwns("gain")) {
        SoapySDR::logf(SOAPY_SDR_DEBUG, "RSR200: gain %.1f ignored, the external panel is in control", value);
        return;
    }
    if (channel == 1) _rx.writeSetting("gain2", std::to_string(int(std::lround(value))));
    else _rx.setGain(value);
}

void SoapyRSR200::setGain(const int direction, const size_t channel, const std::string &name, const double value)
{
    if (name != "ATT") throw std::runtime_error("RSR200: gain element " + name + " unknown (ATT)");
    setGain(direction, channel, value);
}

double SoapyRSR200::getGain(const int, const size_t channel, const std::string &) const
{
    if (channel == 1) return std::atof(_rx.readSetting("gain2").c_str());
    return _rx.gain();
}

SoapySDR::Range SoapyRSR200::getGainRange(const int, const size_t, const std::string &) const
{
    return SoapySDR::Range(GAIN_MIN_DB, GAIN_MAX_DB, 1);
}

SoapySDR::Range SoapyRSR200::getGainRange(const int d, const size_t c) const { return getGainRange(d, c, "ATT"); }

void SoapyRSR200::setFrequency(const int, const size_t channel, const std::string &name, const double frequency, const SoapySDR::Kwargs &)
{
    if (name != "RF") throw std::runtime_error("RSR200: frequency element " + name + " unknown (RF)");
    if (channel == 1) _rx.setFrequency2(frequency);
    else _rx.setFrequency(frequency);
}

double SoapyRSR200::getFrequency(const int, const size_t channel, const std::string &) const
{
    return channel == 1 ? _rx.frequency2() : _rx.frequency();
}
std::vector<std::string> SoapyRSR200::listFrequencies(const int, const size_t) const { return {"RF"}; }

SoapySDR::RangeList SoapyRSR200::getFrequencyRange(const int, const size_t, const std::string &) const
{
    // 1 kHz to about 250 MHz (manual: HF1/HF2 up to 66 MHz, VHF from 66 MHz; higher Nyquist zones above half the ADC clock).
    return {SoapySDR::Range(0, 250e6)};
}

// Sample rate and bandwidth

void SoapyRSR200::setSampleRate(const int, const size_t, const double rate) { _rx.setSampleRate(rate); }
double SoapyRSR200::getSampleRate(const int, const size_t) const { return _rx.sampleRate(); }
std::vector<double> SoapyRSR200::listSampleRates(const int, const size_t) const { return _rx.sampleRates(); }

SoapySDR::RangeList SoapyRSR200::getSampleRateRange(const int, const size_t) const
{
    SoapySDR::RangeList out;
    if (_rx.autoClock()) {
        for (int d = int(MAX_DECIM_EXP); d >= 0; d--)
            out.push_back(SoapySDR::Range(MIN_CLOCK10 * 1e5 / double(2u << d), MAX_CLOCK10 * 1e5 / double(2u << d)));
        return out;
    }
    for (double r : _rx.sampleRates()) out.push_back(SoapySDR::Range(r, r));
    return out;
}

double SoapyRSR200::getBandwidth(const int, const size_t) const { return _rx.bandwidth(); }
std::vector<double> SoapyRSR200::listBandwidths(const int, const size_t) const { return {_rx.bandwidth()}; }

SoapySDR::RangeList SoapyRSR200::getBandwidthRange(const int, const size_t) const
{
    double b = _rx.bandwidth();
    return {SoapySDR::Range(b, b)};
}

// Sensors

std::vector<std::string> SoapyRSR200::listSensors() const
{
    return {"temperature", "gps_correction", "overload", "overload1", "overload2", "auto_att_active", "lost_packets", "dropped_packets",
            "level", "level2"};
}

SoapySDR::ArgInfo SoapyRSR200::getSensorInfo(const std::string &key) const
{
    SoapySDR::ArgInfo a;
    a.key = key;
    if (key == "temperature") { a.name = "FPGA temperature"; a.units = "C"; a.type = SoapySDR::ArgInfo::FLOAT; }
    else if (key == "gps_correction") { a.name = "GPS clock correction"; a.units = "Hz"; a.type = SoapySDR::ArgInfo::FLOAT;
        a.description = "With GPS control on: correction applied (0.5 Hz steps). Off: measured deviation (0.1 Hz steps). Empty without GPS."; }
    else if (key == "overload") { a.name = "ADC overload"; a.type = SoapySDR::ArgInfo::BOOL; }
    else if (key == "overload1") { a.name = "Overload channel 1"; a.type = SoapySDR::ArgInfo::BOOL; }
    else if (key == "overload2") { a.name = "Overload channel 2"; a.type = SoapySDR::ArgInfo::BOOL; }
    else if (key == "auto_att_active") { a.name = "Auto attenuator active"; a.type = SoapySDR::ArgInfo::BOOL; }
    else if (key == "lost_packets") { a.name = "USB packets lost"; a.type = SoapySDR::ArgInfo::INT;
        a.description = "Gaps in the RSR200's packet counter since the device was opened"; }
    else if (key == "dropped_packets") { a.name = "Packets dropped (host too slow)"; a.type = SoapySDR::ArgInfo::INT; }
    else if (key == "level" || key == "level2") { a.name = key == "level" ? "Level" : "Level channel 2 (two receivers)";
        a.units = "dBFS"; a.type = SoapySDR::ArgInfo::FLOAT; }
    return a;
}

std::string SoapyRSR200::readSensor(const std::string &key) const { return _rx.readSensor(key); }

// Settings

SoapySDR::ArgInfoList SoapyRSR200::getSettingInfo() const
{
    // In the order of the RSR200 control panel: channel 1, channel 2, then the
    // receiver. Programs such as OnAir show the list in this order, without
    // groups, so the names start with "CH1" / "CH2".
    SoapySDR::ArgInfoList l;
    SoapySDR::ArgInfo a;

    // First, so that a program that writes its settings in this order hands over
    // before it writes antenna and direction.
    a.key = "control"; a.name = "Control"; a.type = SoapySDR::ArgInfo::STRING; a.value = "host";
    a.description = "Who sets antenna, direction, ATT and diversity: this program, or the external RSR200 control panel "
                    "(http://127.0.0.1:55590/). With External panel this program's values for them are ignored.";
    a.options = {"host", "external"};
    a.optionNames = {"This program", "External panel"};
    l.push_back(a);

    auto antenna = [&](int u) {
        const std::string k = std::to_string(u);
        const std::string ch = "CH" + k;
        a = {};
        a.key = "ant" + k; a.name = ch + " antenna"; a.type = SoapySDR::ArgInfo::STRING; a.value = "off";
        a.options = {"off", "12v", "rla4"}; a.optionNames = {"Off", "+12 V", "RLA4"};
        a.description = u == 1 ? "Remote power / control on HF1 or VHF, whichever channel 1 uses (max. 200 mA). "
                                 "+12 V for any active antenna; RLA4 also sends its direction."
                               : "Remote power / control on HF2 (max. 200 mA). +12 V for any active antenna; RLA4 also sends its direction.";
        l.push_back(a);

        a = {};
        a.key = "rla4_dir" + k; a.name = ch + " RLA4 direction"; a.units = "deg"; a.type = SoapySDR::ArgInfo::FLOAT; a.value = "0.0";
        a.range = SoapySDR::Range(0, 180, 15);
        a.description = "Turns the RLA4 on this channel's input, 0..180 degrees in 15 degree steps. Only with antenna RLA4. "
                        "Reaches the antenna after about 0.1 s.";
        l.push_back(a);

        a = {};
        a.key = "gain" + k; a.name = ch + " ATT"; a.units = "dB"; a.type = SoapySDR::ArgInfo::INT; a.value = "0";
        a.range = SoapySDR::Range(GAIN_MIN_DB, GAIN_MAX_DB, 1);
        a.description = u == 1 ? "Gain of channel 1, -28 .. +7 dB. Channel 2 follows it while it shares channel 1's input in Par/SerL/SerU."
                               : "Gain of channel 2, -28 .. +7 dB. Used when channel 2 is on HF2, in diversity and in CH2 alone.";
        l.push_back(a);
    };

    // ---- Channel 1
    a = {};
    a.key = "input1"; a.name = "CH1 input"; a.type = SoapySDR::ArgInfo::STRING; a.value = "hf1";
    a.options = {"hf1", "vhf"}; a.optionNames = {"HF1 (0-66 MHz)", "VHF (66-250 MHz)"};
    l.push_back(a);

    a = {};
    a.key = "vhf_preamp"; a.name = "CH1 VHF preamp"; a.type = SoapySDR::ArgInfo::BOOL; a.value = "false";
    a.description = "About 24 dB on the VHF input.";
    l.push_back(a);

    antenna(1);

    // ---- Channel 2
    a = {};
    a.key = "input2"; a.name = "CH2 input"; a.type = SoapySDR::ArgInfo::STRING; a.value = "ch1";
    a.options = {"ch1", "hf2"}; a.optionNames = {"CH1 (same signal)", "HF2"};
    a.description = "CH1: ADC 2 gets channel 1's signal (for Par, SerL, SerU, or as a variable notch in diversity). HF2: its own input.";
    l.push_back(a);

    a = {};
    a.key = "dsp_mode"; a.name = "CH2 ADC combining"; a.type = SoapySDR::ArgInfo::STRING; a.value = "parallel";
    a.options = {"parallel", "serial_lower", "serial_upper", "diversity", "separate", "dual"};
    a.optionNames = {"Parallel (Par)", "Serial, lower sideband (SerL)", "Serial, upper sideband (SerU)",
                     "Antenna diversity (Div)", "CH2 alone (Sep)", "Two receivers (CH1 + CH2 streams)"};
    a.description = "Par adds both ADCs (about 2 dB SNR). SerL/SerU interleave them and damp the neighbouring Nyquist zone. "
                    "Div adds channel 2 with the magnitude and phase below to channel 1, to null an interferer. "
                    "CH2 alone delivers channel 2 only. Two receivers: channel 1 and channel 2 each on its own frequency, as stream channels 0 and 1.";
    l.push_back(a);

    a = {};
    a.key = "div_magnitude"; a.name = "CH2 diversity magnitude"; a.type = SoapySDR::ArgInfo::FLOAT; a.value = "1.000";
    a.range = SoapySDR::Range(0, 8, 0.001);
    a.description = "Diversity only: factor for channel 2 before it is added (1.000 = unchanged).";
    l.push_back(a);

    a = {};
    a.key = "div_phase"; a.name = "CH2 diversity phase"; a.units = "deg"; a.type = SoapySDR::ArgInfo::FLOAT; a.value = "0.00";
    a.range = SoapySDR::Range(-180, 180, 0.01);
    a.description = "Diversity only. To null a signal: same level in both channels, then turn the phase until it is weakest (near 180).";
    l.push_back(a);

    antenna(2);

    // ---- Receiver
    a = {};
    a.key = "adc_clock"; a.name = "ADC clock"; a.units = "MHz"; a.type = SoapySDR::ArgInfo::FLOAT;
    a.value = "125.0"; a.range = SoapySDR::Range(70, 200, 0.1);
    a.description = "Sample clock of both ADCs. Sets the Nyquist zones: input frequencies around multiples of it fold into the band.";
    l.push_back(a);

    a = {};
    a.key = "auto_clock"; a.name = "Exact sample rates"; a.type = SoapySDR::ArgInfo::BOOL; a.value = "false";
    a.description = "Change the ADC clock to reach the sample rate asked for. Off: only ADC clock / 2 ... / 64.";
    l.push_back(a);

    a = {};
    a.key = "bits"; a.name = "Sample width"; a.type = SoapySDR::ArgInfo::STRING; a.value = "auto";
    a.options = {"auto", "16", "24"}; a.optionNames = {"Auto", "16 bit", "24 bit"};
    a.description = "Auto uses 24 bit up to about 33 MSps and 16 bit above.";
    l.push_back(a);

    a = {};
    a.key = "auto_att"; a.name = "Auto attenuator threshold"; a.type = SoapySDR::ArgInfo::INT; a.value = "0";
    a.range = SoapySDR::Range(0, 5, 1);
    a.description = "0 = off, 1..5 = -6 .. -30 dB. When on, all data is scaled down by 12 dB.";
    l.push_back(a);

    a = {};
    a.key = "gps_control"; a.name = "GPS clock control"; a.type = SoapySDR::ArgInfo::BOOL; a.value = "true";
    a.description = "Correct the ADC clock from the built-in GPS (needs the GPS antenna).";
    l.push_back(a);

    a = {};
    a.key = "iq_swap"; a.name = "Swap I and Q"; a.type = SoapySDR::ArgInfo::BOOL; a.value = "false";
    a.description = "Mirrors the spectrum. Only if signals show up on the wrong side of the centre.";
    l.push_back(a);

    return l;
}

void SoapyRSR200::writeSetting(const std::string &key, const std::string &value)
{
    if (key == "control") {
        bool external = false;
        if (!parseControl(value, external)) throw std::runtime_error("RSR200: control " + value + " unknown (host or external)");
        if (external != _external.exchange(external)) {
            SoapySDR::logf(SOAPY_SDR_INFO, "RSR200: %s in control", external ? "external panel" : "this program");
            if (ControlServer *c = _logTarget.load()) {
                c->log(external ? "external panel in control" : "this program in control, the panel only shows the values");
                c->changed();
            }
        }
        return;
    }
    if (panelOwns(key)) {
        SoapySDR::logf(SOAPY_SDR_DEBUG, "RSR200: %s=%s ignored, the external panel is in control", key.c_str(), value.c_str());
        return;
    }
    _rx.writeSetting(key, value);
}

std::string SoapyRSR200::readSetting(const std::string &key) const
{
    if (key == "control") return _external ? "external" : "host";
    return _rx.readSetting(key);
}
