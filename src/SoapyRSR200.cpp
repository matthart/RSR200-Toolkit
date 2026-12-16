// SoapySDR device for the Reuter RSR200(B): a thin layer over rsr200::Receiver.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "SoapyRSR200.hpp"
#include "Version.hpp"

#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Formats.hpp>
#include <SoapySDR/Logger.hpp>

#include <cstdio>
#include <stdexcept>

using namespace rsr200;

static void soapyLog(LogLevel level, const std::string &msg)
{
    SoapySDR::LogLevel l = level == LOG_ERROR ? SOAPY_SDR_ERROR
                           : level == LOG_WARNING ? SOAPY_SDR_WARNING
                           : level == LOG_INFO ? SOAPY_SDR_INFO : SOAPY_SDR_DEBUG;
    SoapySDR::log(l, msg);
}

SoapyRSR200::SoapyRSR200(std::unique_ptr<Transport> transport, const SoapySDR::Kwargs &args)
    : _rx(std::move(transport), Args(args.begin(), args.end()), soapyLog)
{
}

SoapyRSR200::~SoapyRSR200() = default;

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

size_t SoapyRSR200::getNumChannels(const int direction) const { return direction == SOAPY_SDR_RX ? 1 : 0; }

SoapySDR::Kwargs SoapyRSR200::getChannelInfo(const int, const size_t) const { return {{"name", "RSR200 channel 1"}}; }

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
    if (channels.size() > 1 || (channels.size() == 1 && channels[0] != 0)) throw std::runtime_error("RSR200: one channel (0)");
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
    int r = _rx.read(buffs[0], numElems, _format, timeoutUs);
    if (r == READ_TIMEOUT) return SOAPY_SDR_TIMEOUT;
    if (r == READ_OVERFLOW) return SOAPY_SDR_OVERFLOW;
    return r;
}

// Antenna, gain, frequency

std::vector<std::string> SoapyRSR200::listAntennas(const int, const size_t) const { return Receiver::antennas(); }
void SoapyRSR200::setAntenna(const int, const size_t, const std::string &name) { _rx.setAntenna(name); }
std::string SoapyRSR200::getAntenna(const int, const size_t) const { return _rx.antenna(); }

std::vector<std::string> SoapyRSR200::listGains(const int, const size_t) const { return {"ATT"}; }
void SoapyRSR200::setGain(const int, const size_t, const double value) { _rx.setGain(value); }

void SoapyRSR200::setGain(const int, const size_t, const std::string &name, const double value)
{
    if (name != "ATT") throw std::runtime_error("RSR200: gain element " + name + " unknown (ATT)");
    _rx.setGain(value);
}

double SoapyRSR200::getGain(const int, const size_t, const std::string &) const { return _rx.gain(); }

SoapySDR::Range SoapyRSR200::getGainRange(const int, const size_t, const std::string &) const
{
    return SoapySDR::Range(GAIN_MIN_DB, GAIN_MAX_DB, 1);
}

SoapySDR::Range SoapyRSR200::getGainRange(const int d, const size_t c) const { return getGainRange(d, c, "ATT"); }

void SoapyRSR200::setFrequency(const int, const size_t, const std::string &name, const double frequency, const SoapySDR::Kwargs &)
{
    if (name != "RF") throw std::runtime_error("RSR200: frequency element " + name + " unknown (RF)");
    _rx.setFrequency(frequency);
}

double SoapyRSR200::getFrequency(const int, const size_t, const std::string &) const { return _rx.frequency(); }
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
    return {"temperature", "gps_correction", "overload", "overload1", "overload2", "auto_att_active", "lost_packets", "dropped_packets"};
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
    a.options = {"parallel", "serial_lower", "serial_upper", "diversity", "separate"};
    a.optionNames = {"Parallel (Par)", "Serial, lower sideband (SerL)", "Serial, upper sideband (SerU)",
                     "Antenna diversity (Div)", "CH2 alone (Sep)"};
    a.description = "Par adds both ADCs (about 2 dB SNR). SerL/SerU interleave them and damp the neighbouring Nyquist zone. "
                    "Div adds channel 2 with the magnitude and phase below to channel 1, to null an interferer. "
                    "CH2 alone delivers channel 2 only.";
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

void SoapyRSR200::writeSetting(const std::string &key, const std::string &value) { _rx.writeSetting(key, value); }
std::string SoapyRSR200::readSetting(const std::string &key) const { return _rx.readSetting(key); }
