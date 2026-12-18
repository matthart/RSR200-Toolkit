// Controls one RSR200 and buffers its IQ samples. No dependency on any SDR
// framework: the SoapySDR driver and the SDR++ source module both use it.
// Protocol: "Datenprotokolle RSR200" issue 0.52 (firmware 2.25).
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "RSR200Protocol.hpp"
#include "Transport.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace rsr200 {

enum LogLevel { LOG_DEBUG, LOG_INFO, LOG_WARNING, LOG_ERROR };
typedef std::function<void(LogLevel, const std::string &)> LogFunction;
typedef std::map<std::string, std::string> Args;

enum class Format { CF32, CS16 };

constexpr int READ_TIMEOUT = -1;
constexpr int READ_OVERFLOW = -4;

constexpr unsigned MIN_CLOCK10 = 700, MAX_CLOCK10 = 2000; // ADC clock 70.0 .. 200.0 MHz
constexpr unsigned MAX_DECIM_EXP = 5;                     // decimation 2 .. 64
constexpr int GAIN_MIN_DB = -28, GAIN_MAX_DB = 7;

class Receiver {
public:
    // Opens the RSR200 behind `transport`: waits for its packets, reads the
    // version and puts it into a known state. Keys of `args` are the setting
    // keys (see writeSetting) plus "antenna" and "gain". Throws std::runtime_error.
    Receiver(std::unique_ptr<Transport> transport, const Args &args, LogFunction log);
    ~Receiver();

    Receiver(const Receiver &) = delete;
    Receiver &operator=(const Receiver &) = delete;

    uint32_t serial() const { return _serial; }
    uint32_t firmware() const { return _firmware; }   // e.g. 0x0225
    std::string firmwareText() const;                 // "2.25"
    std::string connection() const
    {
        std::lock_guard<std::mutex> lock(_transportMutex);
        return _transport->describe();
    }
    // Moves to another link (USB <-> LAN) while running: closes the old one,
    // starts the new one and sends every setting again. Throws when the new
    // link delivers nothing; the receiver is then on the new, silent link.
    void replaceTransport(std::unique_ptr<Transport> transport);

    // What is received: "HF1", "VHF" (channel 1) or "HF2" (channel 2 alone).
    // HF1/VHF set channel 1's input; HF2 sets channel 2 to HF2 and dsp_mode to separate.
    static std::vector<std::string> antennas() { return {"HF1", "VHF", "HF2"}; }
    void setAntenna(const std::string &name);
    std::string antenna() const;

    // Gain = the attenuator of the channel that is delivered (channel 2 for HF2,
    // else channel 1), -28 .. +7 dB in 1 dB steps. gain1/gain2 settings set each.
    void setGain(double dB);
    double gain() const;

    void setFrequency(double hz);
    double frequency() const;
    // dsp_mode=dual (two receivers): channel 2 has a frequency of its own. In
    // the other modes it follows channel 1. Setting "frequency2" (Hz) too.
    void setFrequency2(double hz);
    double frequency2() const;

    // Sample rate = ADC clock / 2^(1..6). With auto_clock the ADC clock moves to reach `rate`.
    void setSampleRate(double rate);
    double sampleRate() const;
    std::vector<double> sampleRates() const; // at the current ADC clock, low to high
    bool autoClock() const;
    double bandwidth() const { return sampleRate() * 0.92; } // filters flat to 4 % of each edge

    // Settings. Channel 1: input1 (hf1/vhf), vhf_preamp, ant1 (off/12v/rla4),
    // rla4_dir1 (0..180 degrees), gain1 (dB). Channel 2: input2 (ch1/hf2),
    // dsp_mode (parallel/serial_lower/serial_upper/diversity/separate =
    // channel 2 alone/dual = two receivers, both channels delivered), div_magnitude (0..8), div_phase (-180..180), ant2,
    // rla4_dir2, gain2. General: adc_clock (MHz), auto_clock, bits
    // (auto/16/24), auto_att (0..5), gps_control, iq_swap. Still accepted:
    // antenna_power (+12 V on the received input), div_input2 (= input2).
    // Booleans as "true"/"false".
    void writeSetting(const std::string &key, const std::string &value);
    std::string readSetting(const std::string &key) const;

    // Sensors: temperature, gps_correction, overload, auto_att_active,
    // lost_packets, dropped_packets, level (power of the delivered I/Q in
    // dBFS, averaged over about 64k samples), packets (received), gps_locked,
    // decimation, channels (1 or 2 sent). Empty while there is no valid value.
    // Setting auto_att_hold: hold time of the auto attenuator in µs.
    std::string readSensor(const std::string &key) const;

    // Stream
    void resetCounters(); // packets, lost_packets, dropped_packets back to 0
    void activate();
    void deactivate();
    // Reads up to `n` interleaved IQ samples into `out` (float or int16 pairs).
    // Returns the count, READ_TIMEOUT, or READ_OVERFLOW once after lost data.
    int read(void *out, size_t n, Format format, long timeoutUs);
    // Both channels at once (dsp_mode=dual): channel 1 into out1, channel 2 into
    // out2 (either may be null). In the other modes out2 gets nothing.
    int read2(void *out1, void *out2, size_t n, Format format, long timeoutUs);
    bool dual() const;
    size_t samplesPerPacket() const;

private:
    enum class Dsp { Parallel, SerialLower, SerialUpper, Diversity, Separate, Dual };
    enum class AntCtrl { Off, Power12V, RLA4 };

    void logf(LogLevel level, const char *fmt, ...);
    void onPacket(const uint8_t *packet);

    uint32_t nextNumber();
    bool send(const Bytes &cmd);
    bool transact(const std::function<Bytes(uint32_t)> &make, uint8_t cmd, Reply &reply, const char *what);

    bool setVar16(uint8_t var, uint16_t value, const char *what);
    void queryVersion();
    void applyAdcClock();
    void applyDataTransfer();
    void applySwitches();
    void applyAttenuator();
    void applyFrequency();
    void applyAutoAtt();
    void applyMix();
    void applyAntennaControl(unsigned unit);

    Layout layoutFor(unsigned decimExp, const std::string &bits) const;
    double rateFor(unsigned decimExp) const { return _adcClock10 * 1e5 / double(2u << decimExp); }
    // Separate: two channels sent, channel 2 delivered. Dual: both delivered.
    bool twoChannelPath() const { return _dsp == Dsp::Separate || _dsp == Dsp::Dual; }
    bool serialMode() const { return _dsp == Dsp::SerialLower || _dsp == Dsp::SerialUpper; }
    // Channel 2 on channel 1's input, added or interleaved: one attenuator setting for both.
    bool attLinked() const { return !_input2Hf2 && (_dsp == Dsp::Parallel || serialMode()); }
    unsigned mainChannel() const { return _dsp == Dsp::Separate ? 1 : 0; }
    // Antenna control unit of the delivered input (unit 2 is on HF2)
    unsigned mainUnit() const { return _dsp == Dsp::Separate && _input2Hf2 ? 1 : 0; }

    LogFunction _log;
    std::unique_ptr<Transport> _transport;
    mutable std::mutex _transportMutex; // swapping _transport against describe()
    // A relay, attenuator or mode change makes the ADCs report an overload for a
    // moment; the overload sensors stay false until this time (steady ms).
    std::atomic<long long> _ovQuietUntilMs{0};
    void quietOverload();
    bool overloadQuiet() const;

    // Settings, guarded by _cfgMutex
    mutable std::mutex _cfgMutex;
    unsigned _adcClock10 = 1250;
    bool _gpsControl = true;
    unsigned _decimExp = 3; // decimation 16, the RSR200's own default
    std::string _bitsSetting = "auto";
    bool _autoClock = false;
    bool _input1Vhf = false;  // channel 1: HF1 or VHF
    bool _input2Hf2 = false;  // channel 2: channel 1's input or HF2
    Dsp _dsp = Dsp::Parallel;
    bool _vhfPreamp = false;
    AntCtrl _ant[2] = {AntCtrl::Off, AntCtrl::Off}; // control unit 1 (HF1/VHF), 2 (HF2)
    unsigned _dirStep[2] = {0, 0};                  // RLA4 direction, 0..232 = 0..180 degrees
    int _att[2] = {7, 7};                           // 0..35, 7 = 0 dB
    double _divMagnitude = 1.0, _divPhase = 0.0;
    unsigned _autoAttThreshold = 0;
    unsigned _autoAttHoldUs = 100000; // how long the auto attenuator stays on, µs
    double _frequency = 10e6;
    double _frequency2 = -1; // < 0: not set yet, follows channel 1
    std::atomic<bool> _iqSwap{false};

    uint32_t _serial = 0, _firmware = 0;

    mutable std::mutex _statusMutex;
    PacketStatus _status;
    bool _haveStatus = false;
    std::atomic<uint64_t> _packets{0}, _lostPackets{0}, _droppedPackets{0};
    std::atomic<double> _levelPower{-1.0}; // mean i^2 + q^2 of the samples read; < 0 = none yet
    std::atomic<double> _levelPower2{-1.0}; // the same for channel 2 in dual mode

    std::mutex _replyMutex;
    std::condition_variable _replyCond;
    std::deque<Reply> _replies;
    bool _haveCommandNumber = false;
    uint8_t _lastCommandNumber = 0;
    std::atomic<uint32_t> _number{0};
    std::mutex _commandMutex;

    struct Slot {
        uint8_t iq[USB_IQ_BYTES];
        Layout layout;
    };
    std::mutex _ringMutex;
    std::condition_variable _ringCond;
    std::vector<Slot> _ring;
    size_t _ringHead = 0, _ringCount = 0;
    bool _overflowPending = false;
    std::atomic<bool> _streaming{false};
    Layout _layout;
    uint64_t _discardPackets = 0;
    bool _haveCounter = false;
    uint32_t _lastCounter = 0;
    size_t _slotOffset = 0;
};

} // namespace rsr200
