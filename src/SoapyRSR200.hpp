// SoapySDR device for the Reuter RSR200(B) direct-sampling receiver.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ConfigFile.hpp"
#include "Receiver.hpp"

#include <SoapySDR/Device.hpp>
#include <SoapySDR/Types.hpp>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace rsr200 {
class ControlServer;
}

class SoapyRSR200 : public SoapySDR::Device {
public:
    // Takes over an open transport (USB, or a simulated device in the tests).
    // 'cfg' is the settings file the arguments came from (for profiles on the control port).
    SoapyRSR200(std::unique_ptr<rsr200::Transport> transport, const SoapySDR::Kwargs &args,
                const rsr200::ConfigFile *cfg = nullptr);
    ~SoapyRSR200() override;

    // Identification
    std::string getDriverKey() const override { return "rsr200"; }
    std::string getHardwareKey() const override { return "RSR200"; }
    SoapySDR::Kwargs getHardwareInfo() const override;

    // Channels
    size_t getNumChannels(const int direction) const override;
    SoapySDR::Kwargs getChannelInfo(const int direction, const size_t channel) const override;

    // Stream
    std::vector<std::string> getStreamFormats(const int direction, const size_t channel) const override;
    std::string getNativeStreamFormat(const int direction, const size_t channel, double &fullScale) const override;
    SoapySDR::ArgInfoList getStreamArgsInfo(const int direction, const size_t channel) const override;
    SoapySDR::Stream *setupStream(const int direction, const std::string &format, const std::vector<size_t> &channels,
                                  const SoapySDR::Kwargs &args) override;
    void closeStream(SoapySDR::Stream *stream) override;
    size_t getStreamMTU(SoapySDR::Stream *stream) const override;
    int activateStream(SoapySDR::Stream *stream, const int flags, const long long timeNs, const size_t numElems) override;
    int deactivateStream(SoapySDR::Stream *stream, const int flags, const long long timeNs) override;
    int readStream(SoapySDR::Stream *stream, void *const *buffs, const size_t numElems, int &flags, long long &timeNs,
                   const long timeoutUs) override;

    // Antenna
    std::vector<std::string> listAntennas(const int direction, const size_t channel) const override;
    void setAntenna(const int direction, const size_t channel, const std::string &name) override;
    std::string getAntenna(const int direction, const size_t channel) const override;

    // Gain: one element, "ATT" (+7 dB .. -28 dB in 1 dB steps)
    std::vector<std::string> listGains(const int direction, const size_t channel) const override;
    void setGain(const int direction, const size_t channel, const double value) override;
    void setGain(const int direction, const size_t channel, const std::string &name, const double value) override;
    double getGain(const int direction, const size_t channel, const std::string &name) const override;
    SoapySDR::Range getGainRange(const int direction, const size_t channel, const std::string &name) const override;
    SoapySDR::Range getGainRange(const int direction, const size_t channel) const override;

    // Frequency (the base class overloads without a name tune "RF")
    using SoapySDR::Device::setFrequency;
    using SoapySDR::Device::getFrequency;
    using SoapySDR::Device::getFrequencyRange;
    void setFrequency(const int direction, const size_t channel, const std::string &name, const double frequency,
                      const SoapySDR::Kwargs &args) override;
    double getFrequency(const int direction, const size_t channel, const std::string &name) const override;
    std::vector<std::string> listFrequencies(const int direction, const size_t channel) const override;
    SoapySDR::RangeList getFrequencyRange(const int direction, const size_t channel, const std::string &name) const override;

    // Sample rate and bandwidth
    void setSampleRate(const int direction, const size_t channel, const double rate) override;
    double getSampleRate(const int direction, const size_t channel) const override;
    std::vector<double> listSampleRates(const int direction, const size_t channel) const override;
    SoapySDR::RangeList getSampleRateRange(const int direction, const size_t channel) const override;
    double getBandwidth(const int direction, const size_t channel) const override;
    std::vector<double> listBandwidths(const int direction, const size_t channel) const override;
    SoapySDR::RangeList getBandwidthRange(const int direction, const size_t channel) const override;

    // Sensors
    std::vector<std::string> listSensors() const override;
    SoapySDR::ArgInfo getSensorInfo(const std::string &key) const override;
    std::string readSensor(const std::string &key) const override;

    // Settings
    SoapySDR::ArgInfoList getSettingInfo() const override;
    void writeSetting(const std::string &key, const std::string &value) override;
    std::string readSetting(const std::string &key) const override;

    // The control port this device opened, or 0 (off, or the port was taken).
    int controlPort() const;

private:
    // External panel in charge: the program's writes to these are ignored.
    bool panelOwns(const std::string &key) const;
    void startControl(const SoapySDR::Kwargs &args, const rsr200::ConfigFile *cfg);
    void receiverLog(rsr200::LogLevel level, const std::string &msg);

    std::atomic<bool> _external{false};                      // setting "control" = external
    std::map<std::string, std::string> _openArgs;            // serial, usb_index, ftdi_dll: to move between USB and LAN
    std::atomic<rsr200::ControlServer *> _logTarget{nullptr}; // gets the receiver's log lines
    rsr200::Receiver _rx;
    rsr200::Format _format = rsr200::Format::CF32;
    std::vector<size_t> _streamChannels{0}; // channel 1 = the second receiver (dsp_mode=dual)
    std::unique_ptr<rsr200::ControlServer> _control; // after _rx: stops before the receiver goes
};
