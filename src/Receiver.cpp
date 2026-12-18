// SPDX-License-Identifier: GPL-3.0-or-later
#include "Receiver.hpp"
#include "Version.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <stdexcept>
#include <thread>

namespace rsr200 {

namespace {

constexpr size_t RING_PACKETS = 4096;            // 16 MiB of IQ, ~0.1 s at 85 MSps
constexpr double USB_BUDGET_BYTES_PER_S = 200e6; // above this, "auto" picks 16-bit samples
constexpr double LAN_BUDGET_BYTES_PER_S = 80e6;  // the same over LAN (1 Gbit/s, about 110 MB/s of IQ at best)
constexpr double LAN_MAX_BYTES_PER_S = 112e6;
constexpr int ATT_MIN = 0, ATT_MAX = 35, ATT_ZERO_DB = 7;
constexpr auto REPLY_TIMEOUT = std::chrono::milliseconds(700);
constexpr uint64_t PACKETS_TO_SKIP_AFTER_CHANGE = 8;
constexpr unsigned RLA4_STEPS = 232; // direction 0..180 degrees (ExtIO V2.25 slider "DIR")

bool toBool(const std::string &v) { return v == "true" || v == "1" || v == "on" || v == "yes"; }
std::string fromBool(bool b) { return b ? "true" : "false"; }

std::string fmt(const char *f, double v)
{
    char b[32];
    std::snprintf(b, sizeof(b), f, v);
    return b;
}

std::string versionText(uint32_t v)
{
    char b[16];
    std::snprintf(b, sizeof(b), "%X.%02X", unsigned((v >> 8) & 0xFF), unsigned(v & 0xFF));
    return b;
}

} // namespace

void Receiver::logf(LogLevel level, const char *fmt, ...)
{
    if (!_log) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    _log(level, buf);
}

std::string Receiver::firmwareText() const { return versionText(_firmware); }

Receiver::Receiver(std::unique_ptr<Transport> transport, const Args &args, LogFunction log)
    : _log(std::move(log)), _transport(std::move(transport)), _ring(RING_PACKETS)
{
    auto arg = [&](const char *k) { auto it = args.find(k); return it == args.end() ? std::string() : it->second; };

    if (!arg("adc_clock").empty()) {
        _adcClock10 = unsigned(std::lround(std::stod(arg("adc_clock")) * 10.0));
        _adcClock10 = std::min(MAX_CLOCK10, std::max(MIN_CLOCK10, _adcClock10));
    }
    if (!arg("bits").empty()) _bitsSetting = arg("bits");
    if (!arg("auto_clock").empty()) _autoClock = toBool(arg("auto_clock"));
    if (!arg("gps_control").empty()) _gpsControl = toBool(arg("gps_control"));
    if (!arg("iq_swap").empty()) _iqSwap = toBool(arg("iq_swap"));
    if (!arg("frequency").empty()) _frequency = std::stod(arg("frequency"));
    if (!arg("frequency2").empty()) _frequency2 = std::stod(arg("frequency2"));

    _layout = layoutFor(_decimExp, _bitsSetting);

    _transport->start([this](const uint8_t *p) { onPacket(p); },
                      [this](const std::string &w) { logf(LOG_WARNING, "RSR200: %s", w.c_str()); });

    // The RSR200 streams on USB from power-on (4.1).
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    bool sentStart = false;
    while (_packets.load() == 0) {
        if (std::chrono::steady_clock::now() > deadline) {
            if (sentStart) {
                _transport->stop();
                throw std::runtime_error("RSR200: no data on USB. Is it switched on and the PWR LED cyan? "
                                         "Wait 3 s after power-on, then try again.");
            }
            // USB streaming may have been stopped by another program: restart it.
            logf(LOG_WARNING, "RSR200: no USB data yet, sending Stream Start");
            send(cmdStreamStartUsb(nextNumber()));
            sentStart = true;
            deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    queryVersion();

    // Known state; the RSR200 only stores its IP address (4).
    {
        std::lock_guard<std::mutex> lock(_cfgMutex);
        applyAdcClock();
        applySwitches();
        applyDataTransfer();
        applyAttenuator();
        applyAutoAtt();
        applyFrequency();
    }

    // The input first: antenna_power and gain refer to it.
    if (!arg("antenna").empty()) setAntenna(arg("antenna"));
    static const char *const late[] = {"input1", "input2", "dsp_mode", "div_input2", "div_magnitude", "div_phase", "vhf_preamp",
                                       "ant1", "ant2", "rla4_dir1", "rla4_dir2", "antenna_power",
                                       "gain1", "gain2", "auto_att_hold", "auto_att"};
    for (const char *k : late)
        if (!arg(k).empty()) writeSetting(k, arg(k));
    if (!arg("gain").empty()) setGain(std::stod(arg("gain")));
}

void Receiver::replaceTransport(std::unique_ptr<Transport> transport)
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    std::unique_ptr<Transport> old;
    _transport->stop();
    {
        std::lock_guard<std::mutex> tl(_transportMutex);
        old = std::move(_transport);
        _transport = std::move(transport);
    }
    old.reset(); // closes the old link (LAN: Stream Stop, then the socket)
    _haveCommandNumber = false;
    {
        std::lock_guard<std::mutex> rl(_ringMutex);
        _ringHead = _ringCount = 0;
        _slotOffset = 0;
        _discardPackets = PACKETS_TO_SKIP_AFTER_CHANGE;
    }
    const uint64_t before = _packets.load();
    _transport->start([this](const uint8_t *p) { onPacket(p); },
                      [this](const std::string &w) { logf(LOG_WARNING, "RSR200: %s", w.c_str()); });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    bool sentStart = false;
    while (_packets.load() == before) {
        if (std::chrono::steady_clock::now() > deadline) {
            if (sentStart || _transport->interfaceId() != IF_USB)
                throw std::runtime_error("RSR200: no data on " + _transport->describe());
            // Back from LAN, USB may be stopped: start it (4.1)
            send(cmdStreamStartUsb(nextNumber()));
            sentStart = true;
            deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    logf(LOG_INFO, "RSR200: now on %s", _transport->describe().c_str());
    queryVersion();
    applyAdcClock();
    applySwitches();
    applyDataTransfer();
    applyAttenuator();
    applyAutoAtt();
    applyAntennaControl(0);
    applyAntennaControl(1);
    if (_dsp == Dsp::Diversity || _dsp == Dsp::Separate) applyMix();
    applyFrequency();
}

Receiver::~Receiver()
{
    // USB streaming is left running: Stream Stop would close the RSR200's
    // transmit endpoint until the next Stream Start (3.3).
    _streaming = false;
    _ringCond.notify_all();
    _transport->stop();
}

void Receiver::onPacket(const uint8_t *packet)
{
    PacketStatus st = parseStatus(packet);
    _packets++;

    {
        std::lock_guard<std::mutex> lock(_statusMutex);
        _status = st;
        _haveStatus = true;
    }

    // Embedded command: a new command number means a new command (3.1). The
    // first packet only tells us the current number; its data is old.
    if (!_haveCommandNumber) {
        _haveCommandNumber = true;
        _lastCommandNumber = st.commandNumber;
    } else if (st.commandNumber != _lastCommandNumber) {
        _lastCommandNumber = st.commandNumber;
        Reply r = parseReply(st.command);
        if (r.command == CMD_ADC_CLOCK && r.pcNumber == 0) {
            // Generated by the RSR200 itself: above 87 °C it lowers the clock 1 MHz at a time.
            unsigned c = unsigned(r.data[0]) | (unsigned(r.data[1] & 0x7F) << 8);
            logf(LOG_WARNING, "RSR200: too hot (%d C), it lowered the ADC clock to %.1f MHz. "
                           "The sample rate is now off; cool the device and set the rate again.", st.temperatureC, c / 10.0);
        }
        std::lock_guard<std::mutex> lock(_replyMutex);
        _replies.push_back(r);
        if (_replies.size() > 64) _replies.pop_front();
        _replyCond.notify_all();
    }

    // Packet counter: gaps mean lost USB data.
    bool gap = false;
    if (_haveCounter && st.counter != _lastCounter + 1) {
        _lostPackets += uint64_t(st.counter - _lastCounter - 1);
        gap = true;
    }
    _haveCounter = true;
    _lastCounter = st.counter;

    if (!_streaming.load(std::memory_order_relaxed)) return;

    std::lock_guard<std::mutex> lock(_ringMutex);
    if (_discardPackets > 0) { _discardPackets--; return; }
    if (gap) _overflowPending = true;
    if (_ringCount == _ring.size()) { // reader too slow: drop the newest
        _droppedPackets++;
        _overflowPending = true;
        return;
    }
    Slot &s = _ring[(_ringHead + _ringCount) % _ring.size()];
    std::memcpy(s.iq, packet + USB_IQ_OFFSET, USB_IQ_BYTES);
    s.layout = _layout;
    _ringCount++;
    _ringCond.notify_one();
}

uint32_t Receiver::nextNumber()
{
    // Never 0: the RSR200 uses 0 for commands it generates itself (3.1).
    uint32_t n = ++_number;
    if (n == 0) n = ++_number;
    return n;
}

bool Receiver::send(const Bytes &cmd)
{
    std::string error;
    if (_transport->write(cmd, error)) return true;
    logf(LOG_ERROR, "RSR200: sending command 0x%02X failed: %s", cmd.size() > 4 ? cmd[4] : 0, error.c_str());
    return false;
}

bool Receiver::transact(const std::function<Bytes(uint32_t)> &make, uint8_t cmd, Reply &reply, const char *what)
{
    std::lock_guard<std::mutex> one(_commandMutex);
    for (int attempt = 0; attempt < 2; attempt++) {
        // Firmware 2.2x does not check the repeat counter (3.5), so a retry is a new command.
        uint32_t n = nextNumber();
        {
            std::lock_guard<std::mutex> lock(_replyMutex);
            _replies.clear();
        }
        if (!send(make(n))) return false;
        std::unique_lock<std::mutex> lock(_replyMutex);
        bool got = _replyCond.wait_for(lock, REPLY_TIMEOUT, [&] {
            for (auto &r : _replies) {
                if (cmd == CMD_VERSION ? r.command == CMD_VERSION
                                       : (r.pcNumber == n && (r.command == CMD_ACK || r.command == cmd))) {
                    reply = r;
                    return true;
                }
            }
            return false;
        });
        if (got) return true;
    }
    logf(LOG_WARNING, "RSR200: no reply to \"%s\"", what);
    return false;
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

bool Receiver::setVar16(uint8_t var, uint16_t value, const char *what)
{
    Reply r;
    if (!transact([&](uint32_t n) { return cmdVar16(n, var, value); }, CMD_VAR16, r, what)) return false;
    // The reply holds the value the RSR200 actually uses (3.3).
    if (r.command == CMD_VAR16) {
        const uint16_t used = uint16_t(r.data[1] | (r.data[2] << 8));
        const uint16_t mask = var == VAR_ATT_ADC1 ? 0x7F : 0xFFFF; // bit 7 of ATT1 is a command flag
        if (r.data[0] == var && (used & mask) != (value & mask)) {
            logf(LOG_WARNING, "RSR200: %s: sent 0x%04X, the receiver uses 0x%04X", what, unsigned(value), unsigned(used));
            return false;
        }
    }
    return true;
}

void Receiver::queryVersion()
{
    Reply r;
    if (transact([](uint32_t n) { return cmdVersion(n); }, CMD_VERSION, r, "read version")) {
        _serial = r.serial;
        _firmware = r.firmware;
        logf(LOG_INFO, "RSR200: serial %04u, firmware %s, driver %s", unsigned(_serial), versionText(_firmware).c_str(),
             RSR200_VERSION);
        if (_firmware < 0x0221)
            logf(LOG_WARNING, "RSR200: firmware %s is older than 2.21, the first with the published "
                           "protocol. This module was written for 2.25.", versionText(_firmware).c_str());
    } else {
        logf(LOG_WARNING, "RSR200: no version report; continuing");
    }
}

namespace {
long long steadyMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
constexpr long long OVERLOAD_QUIET_MS = 600;
} // namespace

void Receiver::quietOverload() { _ovQuietUntilMs = steadyMs() + OVERLOAD_QUIET_MS; }
bool Receiver::overloadQuiet() const { return steadyMs() < _ovQuietUntilMs.load(); }

void Receiver::applyAdcClock()
{
    struct Quiet { Receiver *r; ~Quiet() { r->quietOverload(); } } quiet{this}; // also after the reply
    quietOverload();
    Reply r;
    const unsigned want = _adcClock10;
    const bool off = !_gpsControl;
    if (!transact([&](uint32_t n) { return cmdAdcClock(n, want, off); }, CMD_ADC_CLOCK, r, "set ADC clock")) return;
    unsigned got = unsigned(r.data[0]) | (unsigned(r.data[1] & 0x7F) << 8);
    if (got >= MIN_CLOCK10 && got <= MAX_CLOCK10 && got != want) {
        logf(LOG_WARNING, "RSR200: asked for %.1f MHz ADC clock, got %.1f MHz", want / 10.0, got / 10.0);
        _adcClock10 = got;
    }
    logf(LOG_INFO, "RSR200: ADC clock %.1f MHz, GPS control %s", _adcClock10 / 10.0, _gpsControl ? "on" : "off");
}

Layout Receiver::layoutFor(unsigned decimExp, const std::string &bits) const
{
    Layout l;
    l.twoChannels = twoChannelPath();
    if (bits == "16") l.bits16 = true;
    else if (bits == "24") l.bits16 = false;
    else {
        Layout wide = l;
        wide.bits16 = false;
        const bool lan = _transport && _transport->interfaceId() == IF_LAN;
        l.bits16 = rateFor(decimExp) * wide.bytesPerFrame() > (lan ? LAN_BUDGET_BYTES_PER_S : USB_BUDGET_BYTES_PER_S);
    }
    return l;
}

void Receiver::applyDataTransfer()
{
    struct Quiet { Receiver *r; ~Quiet() { r->quietOverload(); } } quiet{this}; // also after the reply
    quietOverload();
    const Layout l = layoutFor(_decimExp, _bitsSetting);
    uint8_t dsp = DSP_PARALLEL;
    if (twoChannelPath()) dsp = DSP_SEPARATE; // ADCs independent, two channels sent (HF2 alone, or two receivers)
    else if (_dsp == Dsp::Diversity) dsp = DSP_DIVERSITY; // channel 1 + channel 2 x magnitude, phase: one stream
    else if (_dsp == Dsp::SerialLower) dsp = DSP_SERIAL;
    else if (_dsp == Dsp::SerialUpper) dsp = DSP_SERIAL | DSP_UPPER_SIDEBAND;
    const uint8_t pm = portMode(_decimExp, false, l.twoChannels, l.bits16);

    {
        std::lock_guard<std::mutex> lock(_ringMutex);
        _layout = l;
        _ringHead = _ringCount = 0;
        _slotOffset = 0;
        _discardPackets = PACKETS_TO_SKIP_AFTER_CHANGE; // packets already on the way use the old layout
    }

    Reply r;
    if (!transact([&](uint32_t n) { return cmdDataTransfer(n, _transport->interfaceId(), pm, dsp); }, CMD_DATA_TRANSFER, r, "set data transfer"))
        return;
    if (_transport->interfaceId() == IF_LAN && rateFor(_decimExp) * l.bytesPerFrame() > LAN_MAX_BYTES_PER_S)
        logf(LOG_WARNING, "RSR200: %.6g MSps needs %.0f MB/s, more than LAN carries (about 110 MB/s): samples will be lost. "
                          "Pick a lower sample rate or 16 bit, or use USB.", rateFor(_decimExp) / 1e6, rateFor(_decimExp) * l.bytesPerFrame() / 1e6);
    if (r.data[0] != 0)
        logf(LOG_WARNING, "RSR200: mode change answered %u: the interface wants a reconnect. "
                       "If the samples look wrong, restart the stream.", unsigned(r.data[0]));
    logf(LOG_INFO, "RSR200: %s %.6g MSps (ADC %.1f MHz / %u), %s, %s", _transport->interfaceId() == IF_LAN ? "LAN" : "USB", rateFor(_decimExp) / 1e6,
                   _adcClock10 / 10.0, 2u << _decimExp, l.bits16 ? "16 bit" : "24 bit",
                   _dsp == Dsp::Dual ? "2 channels, two receivers" : twoChannelPath() ? "2 channels, channel 2 delivered"
                   : _dsp == Dsp::Diversity ? "diversity" : "1 channel");
    // The LO and mix of channel 2 only count once channel 2 is on (3.3); a mode
    // change also resynchronises both channels, so set both LOs again together.
    if (twoChannelPath() || _dsp == Dsp::Diversity) {
        applyFrequency();
        applyMix();
    }
}

void Receiver::applyMix()
{
    struct Quiet { Receiver *r; ~Quiet() { r->quietOverload(); } } quiet{this}; // also after the reply
    quietOverload();
    double m = (_dsp == Dsp::Diversity) ? _divMagnitude : 1.0;
    double ph = (_dsp == Dsp::Diversity) ? _divPhase : 0.0;
    const uint16_t mag = uint16_t(std::min(65535.0, std::max(0.0, std::round(m * 8192.0))));
    const int16_t phase = int16_t(std::min(32767.0, std::max(-32768.0, std::round(ph * 32767.0 / 180.0))));
    Reply r;
    if (transact([&](uint32_t n) { return cmdMixCh2(n, mag, phase); }, CMD_SET_LO_IP, r, "set channel 2 magnitude and phase") &&
        r.data[1] != 0)
        logf(LOG_WARNING, "RSR200: channel 2 magnitude/phase not taken (%u)", unsigned(r.data[1]));
}

void Receiver::applyAntennaControl(unsigned unit)
{
    struct Quiet { Receiver *r; ~Quiet() { r->quietOverload(); } } quiet{this}; // also after the reply
    quietOverload();
    if (_ant[unit] != AntCtrl::RLA4) return;
    // RLA4 direction: the step number itself is the UART word (ExtIO V2.25).
    const uint16_t v = uint16_t(_dirStep[unit]);
    setVar16(unit ? VAR_ANT_CTRL2 : VAR_ANT_CTRL1, v, "set RLA4 direction");
    logf(LOG_INFO, "RSR200: RLA4 on %s to %.1f degrees", unit ? "HF2" : "HF1/VHF", _dirStep[unit] * 180.0 / RLA4_STEPS);
}

void Receiver::applySwitches()
{
    struct Quiet { Receiver *r; ~Quiet() { r->quietOverload(); } } quiet{this}; // also after the reply
    quietOverload();
    uint8_t sw = 0;
    if (_input1Vhf) sw |= SW_ADC1_VHF;
    if (_input2Hf2) sw |= SW_ADC2_HF2;
    if (serialMode()) sw |= SW_ADC2_CLK_INVERTED;
    if (_vhfPreamp) sw |= SW_VHF_PREAMP;
    // Control units: off, plain +12 V, or +12 V with control data (RLA4) (4.4).
    if (_ant[0] != AntCtrl::Off) sw |= SW_PWR1_ON;
    if (_ant[0] == AntCtrl::RLA4) sw |= SW_PWR1_CONTROL;
    if (_ant[1] != AntCtrl::Off) sw |= SW_PWR2_ON;
    if (_ant[1] == AntCtrl::RLA4) sw |= SW_PWR2_CONTROL;
    static const char *const antNames[] = {"off", "+12 V", "RLA4"};
    Reply r;
    if (setVar16(VAR_SWITCHES, sw, "set input switches"))
        logf(LOG_INFO, "RSR200: switches 0x%02X: channel 1 %s, channel 2 %s, antenna HF1/VHF %s, HF2 %s, VHF preamp %s",
                       unsigned(sw), _input1Vhf ? "VHF" : "HF1", _input2Hf2 ? "HF2" : "= channel 1",
                       antNames[int(_ant[0])], antNames[int(_ant[1])], _vhfPreamp ? "on" : "off");
}

void Receiver::applyAttenuator()
{
    struct Quiet { Receiver *r; ~Quiet() { r->quietOverload(); } } quiet{this}; // also after the reply
    quietOverload();
    if (attLinked()) {
        // Both ADCs see the same input: bit 7 sets ADC2 to the same value.
        const uint16_t v = uint16_t(_att[0]);
        setVar16(VAR_ATT_ADC1, uint16_t(v | 0x80), "set attenuator");
    } else {
        const uint16_t v1 = uint16_t(_att[0]), v2 = uint16_t(_att[1]);
        setVar16(VAR_ATT_ADC1, v1, "set attenuator ADC1");
        setVar16(VAR_ATT_ADC2, v2, "set attenuator ADC2");
    }
}

void Receiver::applyAutoAtt()
{
    struct Quiet { Receiver *r; ~Quiet() { r->quietOverload(); } } quiet{this}; // also after the reply
    quietOverload();
    Reply r;
    // Hold time in ADC clocks, at most 2^24 - 1 (about 0.13 s at 125 MHz);
    // compensation gain = nominal 16 dB of the attenuator (4.7).
    const uint32_t hold = uint32_t(std::min(double(0xFFFFFF), std::max(1.0, _adcClock10 * 1e5 * _autoAttHoldUs * 1e-6)));
    const uint8_t thr = uint8_t(_autoAttThreshold);
    transact([&](uint32_t n) { return cmdAutoAtt(n, thr, hold, 6461, 6461); }, CMD_AUTO_ATT, r, "set auto attenuator");
    if (r.data[0] != 0) logf(LOG_WARNING, "RSR200: auto attenuator settings refused (%u)", unsigned(r.data[0]));
}

void Receiver::applyFrequency()
{
    // The mixer runs on the sampled signal, so the RF frequency itself is sent;
    // frequencies above half the ADC clock (higher Nyquist zones) wrap in the
    // generator by themselves (3.3, "Überläufe ... ohne Korrektur").
    const int32_t hz = int32_t(std::llround(_frequency));
    Reply r;
    if (_dsp == Dsp::Dual) {
        // Two receivers: each channel's mixer on its own frequency (channel 0 / 1, 3.3)
        const int32_t hz2 = int32_t(std::llround(_frequency2 < 0 ? _frequency : _frequency2));
        if (transact([&](uint32_t n) { return cmdSetLo(n, 0, hz); }, CMD_SET_LO_IP, r, "set frequency channel 1") && r.data[1] != 0)
            logf(LOG_WARNING, "RSR200: frequency %d Hz not taken (%u)", int(hz), unsigned(r.data[1]));
        if (transact([&](uint32_t n) { return cmdSetLo(n, 1, hz2); }, CMD_SET_LO_IP, r, "set frequency channel 2") && r.data[1] != 0)
            logf(LOG_WARNING, "RSR200: frequency %d Hz (channel 2) not taken (%u)", int(hz2), unsigned(r.data[1]));
        return;
    }
    if (transact([&](uint32_t n) { return cmdSetLo(n, 2, hz); }, CMD_SET_LO_IP, r, "set frequency") && r.data[1] != 0)
        logf(LOG_WARNING, "RSR200: frequency %d Hz not taken (%u)", int(hz), unsigned(r.data[1]));
}

// ---------------------------------------------------------------------------
// Stream
// ---------------------------------------------------------------------------

size_t Receiver::samplesPerPacket() const
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    return layoutFor(_decimExp, _bitsSetting).samplesPerPacket();
}

void Receiver::resetCounters()
{
    _packets = 0;
    _lostPackets = 0;
    _droppedPackets = 0;
}

void Receiver::activate()
{
    {
        std::lock_guard<std::mutex> lock(_ringMutex);
        _ringHead = _ringCount = 0;
        _slotOffset = 0;
        _overflowPending = false;
    }
    _levelPower = -1.0;
    _levelPower2 = -1.0;
    _streaming = true;
}

void Receiver::deactivate()
{
    _streaming = false;
    _ringCond.notify_all();
}

int Receiver::read(void *outBuf, size_t numElems, Format format, long timeoutUs)
{
    return read2(outBuf, nullptr, numElems, format, timeoutUs);
}

bool Receiver::dual() const
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    return _dsp == Dsp::Dual;
}

int Receiver::read2(void *outBuf, void *outBuf2, size_t numElems, Format format, long timeoutUs)
{
    std::unique_lock<std::mutex> lock(_ringMutex);
    if (_overflowPending) {
        _overflowPending = false;
        return READ_OVERFLOW;
    }
    if (!_ringCond.wait_for(lock, std::chrono::microseconds(timeoutUs), [&] { return _ringCount > 0 || !_streaming; }) ||
        _ringCount == 0)
        return READ_TIMEOUT;

    const bool cf32 = (format == Format::CF32);
    const bool swapIQ = _iqSwap.load();
    const bool dualMode = _dsp == Dsp::Dual; // read without _cfgMutex: a mode change also clears the ring
    size_t done = 0;
    double power = 0, power2 = 0; // sum of i^2 + q^2, full scale 1.0, for the level sensors
    while (done < numElems && _ringCount > 0) {
        Slot &s = _ring[_ringHead];
        const size_t per = s.layout.samplesPerPacket();
        const size_t n = std::min(numElems - done, per - _slotOffset);
        // Two channels are sent for HF2 alone (the second channel, ADC2) and for
        // two receivers (both, channel 1 to out1 and channel 2 to out2).
        const bool both = s.layout.twoChannels && dualMode;
        const unsigned c = s.layout.twoChannels && !dualMode ? 1 : 0;
        const float scale = s.layout.bits16 ? 1.0f / 32768.0f : 1.0f / 8388608.0f;
        auto put = [&](void *buf, size_t at, int32_t i, int32_t q) {
            if (!buf) return;
            if (cf32) {
                float *out = static_cast<float *>(buf) + 2 * at;
                out[0] = float(i) * scale;
                out[1] = float(q) * scale;
            } else {
                int16_t *out = static_cast<int16_t *>(buf) + 2 * at;
                if (!s.layout.bits16) { i >>= 8; q >>= 8; }
                out[0] = int16_t(i);
                out[1] = int16_t(q);
            }
        };
        for (size_t k = 0; k < n; k++) {
            int32_t i, q;
            readIQ(s.iq, s.layout, _slotOffset + k, c, i, q);
            if (swapIQ) std::swap(i, q);
            power += (double(i) * i + double(q) * q) * double(scale) * double(scale);
            put(outBuf, done + k, i, q);
            if (both) {
                readIQ(s.iq, s.layout, _slotOffset + k, 1, i, q);
                if (swapIQ) std::swap(i, q);
                power2 += (double(i) * i + double(q) * q) * double(scale) * double(scale);
                put(outBuf2, done + k, i, q);
            }
        }
        done += n;
        _slotOffset += n;
        if (_slotOffset == per) {
            _slotOffset = 0;
            _ringHead = (_ringHead + 1) % _ring.size();
            _ringCount--;
        }
    }
    if (done > 0) {
        // Average over about 64k samples (30 ms at 2 MSps), whatever the block size
        const double mean = power / double(done), w = std::min(1.0, double(done) / 65536.0);
        const double old = _levelPower.load();
        _levelPower = old < 0 ? mean : old + (mean - old) * w;
        if (dualMode) {
            const double mean2 = power2 / double(done), old2 = _levelPower2.load();
            _levelPower2 = old2 < 0 ? mean2 : old2 + (mean2 - old2) * w;
        } else {
            _levelPower2 = -1.0;
        }
    }
    return int(done);
}

// ---------------------------------------------------------------------------
// Antenna, gain, frequency, sample rate
// ---------------------------------------------------------------------------

void Receiver::setAntenna(const std::string &name)
{
    if (name != "HF1" && name != "VHF" && name != "HF2")
        throw std::runtime_error("RSR200: antenna " + name + " unknown (HF1, VHF, HF2)");
    std::lock_guard<std::mutex> lock(_cfgMutex);
    const Dsp oldDsp = _dsp;
    const bool oldVhf = _input1Vhf, oldHf2 = _input2Hf2;
    if (name == "HF2") {
        _input2Hf2 = true;
        _dsp = Dsp::Separate;
    } else {
        _input1Vhf = name == "VHF";
        if (_dsp == Dsp::Separate) { // back from HF2 alone to channel 1, both ADCs on it
            _dsp = Dsp::Parallel;
            _input2Hf2 = false;
        }
    }
    if (oldDsp == _dsp && oldVhf == _input1Vhf && oldHf2 == _input2Hf2) return;
    applySwitches();
    if (oldDsp != _dsp) applyDataTransfer();
    applyAttenuator();
}

std::string Receiver::antenna() const
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    if (_dsp == Dsp::Separate && _input2Hf2) return "HF2";
    return _input1Vhf ? "VHF" : "HF1";
}

void Receiver::setGain(double dB)
{
    // gain dB = 7 - attenuator value (0 = +7 dB, 35 = -28 dB)
    int v = ATT_ZERO_DB - int(std::lround(dB));
    v = std::min(ATT_MAX, std::max(ATT_MIN, v));
    std::lock_guard<std::mutex> lock(_cfgMutex);
    const unsigned c = mainChannel();
    if (v == _att[c]) return;
    _att[c] = v;
    applyAttenuator();
}

double Receiver::gain() const
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    return double(ATT_ZERO_DB - _att[mainChannel()]);
}

void Receiver::setFrequency(double hz)
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    _frequency = hz;
    applyFrequency();
}

double Receiver::frequency() const
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    return _frequency;
}

void Receiver::setFrequency2(double hz)
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    _frequency2 = hz;
    if (_dsp == Dsp::Dual) applyFrequency();
}

double Receiver::frequency2() const
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    return _dsp == Dsp::Dual && _frequency2 >= 0 ? _frequency2 : _frequency;
}

void Receiver::setSampleRate(double rate)
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    if (rate <= 0) throw std::runtime_error("RSR200: sample rate must be positive");

    unsigned bestExp = 0;
    unsigned bestClock = _adcClock10;
    bool fixedClock = !_autoClock;
    if (_autoClock) {
        // The decimation whose needed ADC clock is closest to the current one.
        double bestDist = 1e300;
        for (unsigned d = 0; d <= MAX_DECIM_EXP; d++) {
            double clock10 = rate * double(2u << d) / 1e5;
            if (clock10 < MIN_CLOCK10 - 0.5 || clock10 > MAX_CLOCK10 + 0.5) continue;
            double dist = std::fabs(clock10 - _adcClock10);
            if (dist < bestDist) { bestDist = dist; bestExp = d; bestClock = unsigned(std::lround(clock10)); }
        }
        if (bestDist == 1e300) fixedClock = true; // out of reach: nearest rate at the current clock
    }
    if (fixedClock) {
        double bestErr = 1e300;
        for (unsigned d = 0; d <= MAX_DECIM_EXP; d++) {
            double err = std::fabs(rateFor(d) - rate);
            if (err < bestErr) { bestErr = err; bestExp = d; }
        }
        bestClock = _adcClock10;
    }
    const bool clockChanges = bestClock != _adcClock10;
    const bool rateChanges = bestExp != _decimExp;
    _adcClock10 = bestClock;
    _decimExp = bestExp;
    if (clockChanges) { applyAdcClock(); applyAutoAtt(); }
    if (clockChanges || rateChanges) applyDataTransfer();
    if (std::fabs(rateFor(_decimExp) - rate) > 1.0)
        logf(LOG_INFO, "RSR200: asked for %.6g MSps, running at %.6g MSps", rate / 1e6, rateFor(_decimExp) / 1e6);
}

double Receiver::sampleRate() const
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    return rateFor(_decimExp);
}

std::vector<double> Receiver::sampleRates() const
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    std::vector<double> r;
    for (int d = int(MAX_DECIM_EXP); d >= 0; d--) r.push_back(rateFor(unsigned(d)));
    return r;
}

bool Receiver::autoClock() const
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    return _autoClock;
}

// ---------------------------------------------------------------------------
// Sensors and settings
// ---------------------------------------------------------------------------

std::string Receiver::readSensor(const std::string &key) const
{
    if (key == "lost_packets") return std::to_string(_lostPackets.load());
    if (key == "dropped_packets") return std::to_string(_droppedPackets.load());
    if (key == "packets") return std::to_string(_packets.load());
    if (key == "decimation" || key == "channels") {
        std::lock_guard<std::mutex> lock(_cfgMutex);
        if (key == "decimation") return std::to_string(2u << _decimExp);
        return twoChannelPath() ? "2" : "1";
    }
    if (key == "level" || key == "level2") {
        const double p = key == "level2" ? _levelPower2.load() : _levelPower.load();
        if (p < 0 || !_streaming) return "";
        return fmt("%.1f", p > 1e-15 ? 10.0 * std::log10(p) : -150.0);
    }
    bool gpsControl;
    {
        std::lock_guard<std::mutex> lock(_cfgMutex);
        gpsControl = _gpsControl;
    }
    std::lock_guard<std::mutex> lock(_statusMutex);
    if (!_haveStatus) return "";
    if (key == "temperature") return _status.autoAttActive ? "" : std::to_string(_status.temperatureC);
    if (key == "gps_correction") return _status.gpsValid ? std::to_string(_status.gpsRaw * (gpsControl ? 0.5 : 0.1)) : "";
    const bool quiet = overloadQuiet();
    if (key == "overload") return fromBool(!quiet && (_status.overload1 || _status.overload2));
    if (key == "overload1") return fromBool(!quiet && _status.overload1);
    if (key == "overload2") return fromBool(!quiet && _status.overload2);
    if (key == "auto_att_active") return fromBool(_status.autoAttActive);
    if (key == "gps_locked") return fromBool(_status.gpsValid);
    throw std::runtime_error("RSR200: sensor " + key + " unknown");
}

void Receiver::writeSetting(const std::string &key, const std::string &value)
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    if (key == "adc_clock") {
        unsigned c = unsigned(std::lround(std::stod(value) * 10.0));
        c = std::min(MAX_CLOCK10, std::max(MIN_CLOCK10, c));
        if (c == _adcClock10) return;
        _adcClock10 = c;
        applyAdcClock();
        applyDataTransfer();
        applyAutoAtt(); // its hold time is counted in ADC clocks
    } else if (key == "auto_clock") {
        _autoClock = toBool(value);
    } else if (key == "bits") {
        if (value != "auto" && value != "16" && value != "24") throw std::runtime_error("RSR200: bits must be auto, 16 or 24");
        _bitsSetting = value;
        applyDataTransfer();
    } else if (key == "dsp_mode") {
        Dsp d;
        if (value == "parallel") d = Dsp::Parallel;
        else if (value == "serial_lower") d = Dsp::SerialLower;
        else if (value == "serial_upper") d = Dsp::SerialUpper;
        else if (value == "diversity") d = Dsp::Diversity;
        else if (value == "separate") d = Dsp::Separate;
        else if (value == "dual") d = Dsp::Dual;
        else throw std::runtime_error("RSR200: dsp_mode must be parallel, serial_lower, serial_upper, diversity, separate or dual");
        if (d == _dsp) return;
        _dsp = d;
        applySwitches();
        applyDataTransfer();
        applyAttenuator();
    } else if (key == "frequency2") {
        _frequency2 = std::stod(value);
        if (_dsp == Dsp::Dual) applyFrequency();
    } else if (key == "input1") {
        bool vhf;
        if (value == "hf1" || value == "HF1") vhf = false;
        else if (value == "vhf" || value == "VHF") vhf = true;
        else throw std::runtime_error("RSR200: input1 must be hf1 or vhf");
        if (vhf == _input1Vhf) return;
        _input1Vhf = vhf;
        applySwitches();
    } else if (key == "input2" || key == "div_input2") {
        bool hf2;
        if (value == "hf2" || value == "HF2") hf2 = true;
        else if (value == "ch1" || value == "CH1") hf2 = false;
        else throw std::runtime_error("RSR200: " + key + " must be ch1 or hf2");
        if (hf2 == _input2Hf2) return;
        _input2Hf2 = hf2;
        applySwitches();
        applyAttenuator();
    } else if (key == "div_magnitude" || key == "div_phase") {
        double v = std::stod(value);
        if (key == "div_magnitude") _divMagnitude = std::min(8.0, std::max(0.0, v));
        else _divPhase = std::min(180.0, std::max(-180.0, v));
        if (_dsp == Dsp::Diversity) applyMix();
    } else if (key == "ant1" || key == "ant2") {
        AntCtrl a;
        if (value == "off" || value == "false") a = AntCtrl::Off;
        else if (value == "12v" || value == "+12v" || value == "true") a = AntCtrl::Power12V;
        else if (value == "rla4") a = AntCtrl::RLA4;
        else throw std::runtime_error("RSR200: " + key + " must be off, 12v or rla4");
        const unsigned u = key == "ant2" ? 1 : 0;
        if (a == _ant[u]) return;
        _ant[u] = a;
        applySwitches();
        applyAntennaControl(u);
    } else if (key == "rla4_dir1" || key == "rla4_dir2") {
        const unsigned u = key == "rla4_dir2" ? 1 : 0;
        double deg = std::min(180.0, std::max(0.0, std::stod(value)));
        unsigned step = unsigned(std::lround(deg * RLA4_STEPS / 180.0));
        if (step == _dirStep[u]) return;
        _dirStep[u] = step;
        applyAntennaControl(u);
    } else if (key == "gain1" || key == "gain2") {
        int v = ATT_ZERO_DB - int(std::lround(std::stod(value)));
        v = std::min(ATT_MAX, std::max(ATT_MIN, v));
        const unsigned c = key == "gain2" ? 1 : 0;
        if (v == _att[c]) return;
        _att[c] = v;
        applyAttenuator();
    } else if (key == "vhf_preamp") {
        _vhfPreamp = toBool(value);
        applySwitches();
    } else if (key == "antenna_power") {
        // Older setting: plain +12 V on the control unit of the selected input.
        const unsigned u = mainUnit();
        const bool on = toBool(value);
        if (on == (_ant[u] != AntCtrl::Off)) return;
        _ant[u] = on ? AntCtrl::Power12V : AntCtrl::Off;
        applySwitches();
    } else if (key == "auto_att") {
        _autoAttThreshold = unsigned(std::min(5, std::max(0, std::stoi(value))));
        applyAutoAtt();
    } else if (key == "auto_att_hold") {
        _autoAttHoldUs = unsigned(std::min(10000000L, std::max(1L, std::lround(std::stod(value)))));
        applyAutoAtt();
    } else if (key == "gps_control") {
        _gpsControl = toBool(value);
        applyAdcClock();
    } else if (key == "iq_swap") {
        _iqSwap = toBool(value);
    } else {
        throw std::runtime_error("RSR200: setting " + key + " unknown");
    }
}

std::string Receiver::readSetting(const std::string &key) const
{
    std::lock_guard<std::mutex> lock(_cfgMutex);
    if (key == "adc_clock") { char b[16]; std::snprintf(b, sizeof(b), "%.1f", _adcClock10 / 10.0); return b; }
    if (key == "auto_clock") return fromBool(_autoClock);
    if (key == "bits") return _bitsSetting;
    if (key == "dsp_mode")
        return _dsp == Dsp::Parallel ? "parallel" : _dsp == Dsp::SerialLower ? "serial_lower"
             : _dsp == Dsp::SerialUpper ? "serial_upper" : _dsp == Dsp::Diversity ? "diversity"
             : _dsp == Dsp::Dual ? "dual" : "separate";
    if (key == "input1") return _input1Vhf ? "vhf" : "hf1";
    if (key == "frequency2") return fmt("%.0f", _dsp == Dsp::Dual && _frequency2 >= 0 ? _frequency2 : _frequency);
    if (key == "input2" || key == "div_input2") return _input2Hf2 ? "hf2" : "ch1";
    if (key == "div_magnitude") return fmt("%.3f", _divMagnitude);
    if (key == "div_phase") return fmt("%.2f", _divPhase);
    if (key == "ant1" || key == "ant2") {
        AntCtrl a = _ant[key == "ant2" ? 1 : 0];
        return a == AntCtrl::Off ? "off" : a == AntCtrl::Power12V ? "12v" : "rla4";
    }
    if (key == "rla4_dir1" || key == "rla4_dir2") return fmt("%.1f", _dirStep[key == "rla4_dir2" ? 1 : 0] * 180.0 / RLA4_STEPS);
    if (key == "gain1" || key == "gain2") return std::to_string(ATT_ZERO_DB - _att[key == "gain2" ? 1 : 0]);
    if (key == "vhf_preamp") return fromBool(_vhfPreamp);
    if (key == "antenna_power") return fromBool(_ant[mainUnit()] != AntCtrl::Off);
    if (key == "auto_att") return std::to_string(_autoAttThreshold);
    if (key == "auto_att_hold") {
        // What the receiver can do: the hold counter has 24 bits of ADC clocks
        const double maxUs = double(0xFFFFFF) / (_adcClock10 * 1e5) * 1e6;
        return std::to_string(unsigned(std::min(double(_autoAttHoldUs), std::floor(maxUs))));
    }
    if (key == "gps_control") return fromBool(_gpsControl);
    if (key == "iq_swap") return fromBool(_iqSwap);
    throw std::runtime_error("RSR200: setting " + key + " unknown");
}

} // namespace rsr200
