// SDR++ source module for the Reuter RSR200(B), USB via FTDI D3XX.
// The receiver logic is shared with the SoapySDR driver (Receiver.cpp).
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include <utils/flog.h>
#include <module.h>
#include <gui/gui.h>
#include <signal_path/signal_path.h>
#include <core.h>
#include <gui/style.h>
#include <config.h>
#include <gui/smgui.h>

#include "ConfigFile.hpp"
#include "ControlServer.hpp"
#include "Receiver.hpp"
#include "Version.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <memory>
#include <thread>

#define CONCAT(a, b) ((std::string(a) + b).c_str())

SDRPP_MOD_INFO{
    /* Name:            */ "rsr200_source",
    /* Description:     */ "Reuter RSR200 source module for SDR++",
    /* Author:          */ "SoapyRSR200 project (github.com/r0tw4n9/SoapyRSR200)",
    /* Version:         */ RSR200_VERSION_MAJOR, RSR200_VERSION_MINOR, RSR200_VERSION_PATCH,
    /* Max instances    */ 1
};

ConfigManager config;

namespace {

const char *INPUT1_TXT = "HF1 (0-66 MHz)\0VHF (66-250 MHz)\0";
const char *const INPUT1[] = {"hf1", "vhf"};
const char *INPUT2_TXT = "CH1 (same signal)\0HF2\0";
const char *const INPUT2[] = {"ch1", "hf2"};
const char *DSP_TXT = "Parallel (Par)\0Serial lower (SerL)\0Serial upper (SerU)\0Antenna diversity (Div)\0CH2 alone (Sep)\0";
const char *const DSP[] = {"parallel", "serial_lower", "serial_upper", "diversity", "separate"};
const int DSP_DIV = 3, DSP_SEP = 4;
const char *ANT_TXT = "Off\0+12 V\0RLA4\0";
const char *const ANT[] = {"off", "12v", "rla4"};
const int ANT_RLA4 = 2;
const float DIR_STEP = 15.0f; // the RLA4 itself has 232 steps over 180 degrees
const char *BITS_TXT = "Auto\00016 bit\00024 bit\0";
const char *const BITS[] = {"auto", "16", "24"};
const char *AUTOATT_TXT = "Off\0-6 dB\0-12 dB\0-18 dB\0-24 dB\0-30 dB\0";
const char *CONTROL_TXT = "This program\0External panel\0";

int indexOf(const char *const *list, int n, const std::string &v, int def)
{
    for (int i = 0; i < n; i++)
        if (v == list[i]) return i;
    return def;
}

void sdrppLog(rsr200::LogLevel level, const std::string &msg)
{
    switch (level) {
    case rsr200::LOG_ERROR: flog::error("{0}", msg); break;
    case rsr200::LOG_WARNING: flog::warn("{0}", msg); break;
    case rsr200::LOG_INFO: flog::info("{0}", msg); break;
    default: break;
    }
}

const char *boolText(bool b) { return b ? "true" : "false"; }

} // namespace

class RSR200SourceModule : public ModuleManager::Instance {
public:
    RSR200SourceModule(std::string name) : name(name)
    {
        handler.ctx = this;
        handler.selectHandler = menuSelected;
        handler.deselectHandler = menuDeselected;
        handler.menuHandler = menuHandler;
        handler.startHandler = start;
        handler.stopHandler = stop;
        handler.tuneHandler = tune;
        handler.stream = &stream;

        refresh();
        config.acquire();
        std::string conf = config.conf["device"];
        external = config.conf.value("control", std::string("host")) == "external";
        config.release();
        select(conf);

        sigpath::sourceManager.registerSource("RSR200", &handler);
    }

    ~RSR200SourceModule()
    {
        stop(this);
        sigpath::sourceManager.unregisterSource("RSR200");
    }

    void postInit() {}
    void enable() { enabled = true; }
    void disable() { enabled = false; }
    bool isEnabled() { return enabled; }

private:
    // ---- Devices and settings ------------------------------------------------

    void refresh()
    {
        devices.clear();
        devicesTxt.clear();
        try {
            for (const auto &d : rsr200::listUsb("")) {
                if (d.description.find("Lime") != std::string::npos) continue;
                devices.push_back(d.serial);
                devicesTxt += "RSR200 [" + d.serial + "]" + (d.busy ? " (in use)" : "");
                devicesTxt += '\0';
            }
        } catch (const std::exception &e) {
            flog::error("RSR200: {0}", e.what());
        }
        // The LAN port (TCP 55557): always offered, the address is set below the list
        devices.push_back(LAN_ID);
        devicesTxt += "RSR200 over LAN";
        devicesTxt += '\0';
    }

    void select(const std::string &serial)
    {
        if (devices.empty()) { selected = ""; return; }
        auto it = std::find(devices.begin(), devices.end(), serial);
        if (it == devices.end()) it = devices.begin();
        devId = int(it - devices.begin());
        selected = *it;

        config.acquire();
        auto &c = config.conf["devices"][selected];
        if (!c.contains("adcClock")) c["adcClock"] = 125;
        if (!c.contains("decimExp")) c["decimExp"] = 3;
        if (!c.contains("input")) c["input"] = 0;
        if (!c.contains("gain")) c["gain"] = 0.0f;
        if (!c.contains("antennaPower")) c["antennaPower"] = false;
        // Per channel (0 = HF1/VHF, 1 = HF2). Older configs had one gain and antenna power.
        bool oldPower = c["antennaPower"];
        int oldInput = c["input"];
        if (!c.contains("ant1")) c["ant1"] = (oldPower && oldInput != 2) ? 1 : 0;
        if (!c.contains("ant2")) c["ant2"] = (oldPower && oldInput == 2) ? 1 : 0;
        if (!c.contains("dir1")) c["dir1"] = 0.0f;
        if (!c.contains("dir2")) c["dir2"] = 0.0f;
        if (!c.contains("gain1")) c["gain1"] = oldInput == 2 ? 0.0f : float(c["gain"]);
        if (!c.contains("gain2")) c["gain2"] = oldInput == 2 ? float(c["gain"]) : 0.0f;
        // Older configs: one "input" 0 = HF1, 1 = VHF, 2 = HF2 (channel 2 alone),
        // and in diversity "div2" 0 = HF2, 1 = CH1.
        if (!c.contains("input1")) {
            const int oldDsp = c.value("dsp", 0);
            c["input1"] = oldInput == 1 ? 1 : 0;
            c["input2"] = (oldInput == 2 || (oldDsp == DSP_DIV && int(c.value("div2", 0)) == 0)) ? 1 : 0;
            if (oldInput == 2) c["dsp"] = DSP_SEP;
        }
        if (!c.contains("divMag")) c["divMag"] = 1.0f;
        if (!c.contains("divPhase")) c["divPhase"] = 0.0f;
        if (!c.contains("vhfPreamp")) c["vhfPreamp"] = false;
        if (!c.contains("dsp")) c["dsp"] = 0;
        if (!c.contains("bits")) c["bits"] = 0;
        if (!c.contains("autoAtt")) c["autoAtt"] = 0;
        if (!c.contains("gpsControl")) c["gpsControl"] = true;
        if (!c.contains("iqSwap")) c["iqSwap"] = false;
        const std::string lanAddress = config.conf.value("lanAddress", std::string("192.168.1.10"));
        std::snprintf(lanAddr, sizeof(lanAddr), "%s", lanAddress.c_str());
        adcClock = std::clamp<int>(c["adcClock"], 70, 200);
        decimExp = std::clamp<int>(c["decimExp"], 0, int(rsr200::MAX_DECIM_EXP));
        input1 = std::clamp<int>(c["input1"], 0, 1);
        input2 = std::clamp<int>(c["input2"], 0, 1);
        for (int u = 0; u < 2; u++) {
            const std::string k = std::to_string(u + 1);
            ant[u] = std::clamp<int>(c["ant" + k], 0, 2);
            dir[u] = std::clamp<float>(c["dir" + k], 0.0f, 180.0f);
            gainCh[u] = std::clamp<float>(c["gain" + k], rsr200::GAIN_MIN_DB, rsr200::GAIN_MAX_DB);
        }
        divMag = std::clamp<float>(c["divMag"], 0.0f, 8.0f);
        divPhase = std::clamp<float>(c["divPhase"], -180.0f, 180.0f);
        vhfPreamp = c["vhfPreamp"];
        dsp = std::clamp<int>(c["dsp"], 0, 4);
        bits = std::clamp<int>(c["bits"], 0, 2);
        autoAtt = std::clamp<int>(c["autoAtt"], 0, 5);
        gpsControl = c["gpsControl"];
        iqSwap = c["iqSwap"];
        config.release(true);
        buildRates();
    }

    void save(const char *key, const json &value)
    {
        if (selected.empty()) return;
        config.acquire();
        config.conf["devices"][selected][key] = value;
        config.release(true);
    }

    // Sample rates at the chosen ADC clock: clock / 2^(d+1), d = 5 .. 0 (decimExp order reversed for the combo)
    void buildRates()
    {
        ratesTxt.clear();
        for (int d = int(rsr200::MAX_DECIM_EXP); d >= 0; d--) {
            char b[32];
            std::snprintf(b, sizeof(b), "%.6g MSps", rateFor(d) / 1e6);
            ratesTxt += b;
            ratesTxt += '\0';
        }
        rateId = int(rsr200::MAX_DECIM_EXP) - decimExp;
    }

    double rateFor(int d) const { return adcClock * 1e6 / double(2 << d); }
    double sampleRate() const { return rateFor(decimExp); }

    // ---- Source handlers -------------------------------------------------------

    static void menuSelected(void *ctx)
    {
        auto _this = (RSR200SourceModule *)ctx;
        core::setInputSampleRate(_this->sampleRate());
    }

    static void menuDeselected(void *) {}

    static void start(void *ctx)
    {
        auto _this = (RSR200SourceModule *)ctx;
        if (_this->running) return;
        if (_this->selected.empty()) {
            flog::error("RSR200: no receiver found. Is FTD3XXWU.dll (64 bit) next to sdrpp.exe? For LAN pick \"RSR200 over LAN\".");
            return;
        }
        rsr200::Args args;
        args["adc_clock"] = std::to_string(_this->adcClock);
        args["bits"] = BITS[_this->bits];
        args["gps_control"] = boolText(_this->gpsControl);
        args["iq_swap"] = boolText(_this->iqSwap);
        args["dsp_mode"] = DSP[_this->dsp];
        args["vhf_preamp"] = boolText(_this->vhfPreamp);
        args["auto_att"] = std::to_string(_this->autoAtt);
        args["input1"] = INPUT1[_this->input1];
        args["input2"] = INPUT2[_this->input2];
        args["ant1"] = ANT[_this->ant[0]];
        args["ant2"] = ANT[_this->ant[1]];
        args["rla4_dir1"] = std::to_string(_this->dir[0]);
        args["rla4_dir2"] = std::to_string(_this->dir[1]);
        args["gain1"] = std::to_string(_this->gainCh[0]);
        args["gain2"] = std::to_string(_this->gainCh[1]);
        args["div_magnitude"] = std::to_string(_this->divMag);
        args["div_phase"] = std::to_string(_this->divPhase);
        args["frequency"] = std::to_string(_this->freq);
        try {
            auto transport = _this->selected == LAN_ID ? rsr200::openLan(_this->lanAddr) : rsr200::openUsb(_this->selected, -1, "");
            _this->rx.reset(new rsr200::Receiver(std::move(transport), args,
                                                 [_this](rsr200::LogLevel level, const std::string &msg) {
                                                     sdrppLog(level, msg);
                                                     if (level == rsr200::LOG_DEBUG) return;
                                                     if (rsr200::ControlServer *c = _this->logTarget.load())
                                                         c->log((level == rsr200::LOG_ERROR ? "ERROR: "
                                                                 : level == rsr200::LOG_WARNING ? "WARNING: " : "") + msg);
                                                 }));
            _this->rx->setSampleRate(_this->sampleRate());
        } catch (const std::exception &e) {
            flog::error("RSR200: {0}", e.what());
            _this->rx.reset();
            return;
        }
        core::setInputSampleRate(_this->rx->sampleRate());
        _this->rx->activate();
        _this->running = true;
        _this->worker = std::thread(&RSR200SourceModule::workerLoop, _this);
        _this->startControl();
        flog::info("RSR200: started, serial {0}, firmware {1}", _this->rx->serial(), _this->rx->firmwareText());
    }

    // The panel's USB / LAN choice while running: move the receiver, and keep
    // the choice (device and address) for the next start.
    std::string relink(const std::string &value)
    {
        std::string low = value;
        for (auto &ch : low) ch = char(std::tolower(uint8_t(ch)));
        const bool usb = low.empty() || low == "off" || low == "usb" || low == "false";
        std::string usbSerial;
        for (const auto &d : devices)
            if (d != LAN_ID) { usbSerial = d; break; }
        if (usb && usbSerial.empty()) return "no USB receiver in SDR++'s list (FTD3XXWU.dll next to sdrpp.exe?)";
        rsr200::Args openArgs;
        openArgs["serial"] = selected == LAN_ID ? usbSerial : selected;
        std::string e = rsr200::receiverRelink(*rx, value, openArgs);
        if (!e.empty()) return e;
        const std::string now = usb ? openArgs["serial"] : std::string(LAN_ID);
        config.acquire();
        if (now != selected) config.conf["devices"][now] = config.conf["devices"][selected]; // same settings on the new link
        config.conf["device"] = now;
        if (!usb) config.conf["lanAddress"] = value;
        config.release(true);
        if (!usb) std::snprintf(lanAddr, sizeof(lanAddr), "%s", value.c_str());
        selected = now;
        auto it = std::find(devices.begin(), devices.end(), now);
        if (it != devices.end()) devId = int(it - devices.begin());
        return "";
    }

    static void stop(void *ctx)
    {
        auto _this = (RSR200SourceModule *)ctx;
        if (!_this->running) return;
        if (_this->external) _this->syncFromReceiver(); // keep what the panel set
        _this->logTarget = nullptr;
        _this->control.reset(); // no more calls into the receiver from the panel
        _this->running = false;
        _this->stream.stopWriter();
        if (_this->rx) _this->rx->deactivate();
        if (_this->worker.joinable()) _this->worker.join();
        _this->stream.clearWriteStop();
        _this->rx.reset(); // closes USB; the RSR200 keeps streaming for the next start
        flog::info("RSR200: stopped");
    }

    static void tune(double freq, void *ctx)
    {
        auto _this = (RSR200SourceModule *)ctx;
        _this->freq = freq;
        if (_this->running && _this->rx) _this->rx->setFrequency(freq);
    }

    void workerLoop()
    {
        // Hand blocks of about 5 ms to SDR++.
        const size_t block = std::min<size_t>(STREAM_BUFFER_SIZE, std::max<size_t>(4096, size_t(sampleRate() / 200)));
        size_t got = 0;
        while (running) {
            int n = rx->read(reinterpret_cast<float *>(stream.writeBuf) + 2 * got, block - got, rsr200::Format::CF32, 100000);
            if (n == rsr200::READ_OVERFLOW) { overflows++; continue; }
            if (n <= 0) continue;
            got += size_t(n);
            if (got < block) continue;
            if (!stream.swap(int(got))) break;
            got = 0;
        }
    }

    // ---- Control port for the external panel (docs/control-protocol.md) ---------

    // Opens 127.0.0.1:<controlPort> (default 55590, 0 = off) while the source runs.
    void startControl()
    {
        config.acquire();
        const int port = config.conf.value("controlPort", rsr200::CONTROL_DEFAULT_PORT);
        config.release();
        controlNote.clear();
        if (port <= 0) { controlNote = "Control port is off (controlPort = 0)"; return; }

        rsr200::ControlServer::Host h;
        h.name = "sdrpp";
        try {
            rsr200::ConfigFile cfg = rsr200::loadConfig(rsr200::configPath(""), "sdrpp");
            h.configPath = cfg.path;
            h.section = cfg.section;
        } catch (const std::exception &e) {
            flog::warn("RSR200: {0}", e.what());
        }
        h.profileKeys = rsr200::receiverProfileKeys();
        h.state = [this]() {
            rsr200::Args s = rsr200::receiverControlState(*rx);
            s["control"] = external ? "external" : "host";
            return s;
        };
        // The server only calls this while control=external.
        h.set = [this](const std::string &key, const std::string &value) -> std::string {
            // These change the sample rate, which SDR++ has to know: they stay in SDR++'s menu.
            if (key == "adc_clock" || key == "auto_clock" || key == "bits")
                return "set in SDR++ (source menu, while stopped)";
            if (key == "lan") return relink(value);
            return rsr200::receiverControlSet(*rx, key, value);
        };
        control.reset(new rsr200::ControlServer(std::move(h), sdrppLog));
        std::string err;
        if (!control->start("127.0.0.1", port, err)) {
            flog::warn("RSR200: control port 127.0.0.1:{0}: {1}; no control panel", port, err);
            controlNote = "Port " + std::to_string(port) + " is in use (another RSR200 program?)";
            control.reset();
            return;
        }
        logTarget = control.get();
        controlUrl = "http://127.0.0.1:" + std::to_string(control->port()) + "/";
        flog::info("RSR200: control panel at http://127.0.0.1:{0}/ (control={1})", control->port(),
                   external ? "external" : "host");
    }

    // Takes over what the panel set, so the menu shows it and the next start uses it.
    void syncFromReceiver()
    {
        if (!rx) return;
        try {
            auto upd = [this](const char *key, int &v, int nv) { if (v != nv) { v = nv; save(key, v); } };
            auto updf = [this](const char *key, float &v, float nv) { if (std::fabs(v - nv) > 1e-4f) { v = nv; save(key, v); } };
            auto updb = [this](const char *key, bool &v, bool nv) { if (v != nv) { v = nv; save(key, v); } };
            upd("input1", input1, indexOf(INPUT1, 2, rx->readSetting("input1"), input1));
            upd("input2", input2, indexOf(INPUT2, 2, rx->readSetting("input2"), input2));
            upd("dsp", dsp, indexOf(DSP, 5, rx->readSetting("dsp_mode"), dsp));
            updf("divMag", divMag, std::stof(rx->readSetting("div_magnitude")));
            updf("divPhase", divPhase, std::stof(rx->readSetting("div_phase")));
            updb("vhfPreamp", vhfPreamp, rx->readSetting("vhf_preamp") == "true");
            upd("autoAtt", autoAtt, std::clamp(std::atoi(rx->readSetting("auto_att").c_str()), 0, 5));
            updb("gpsControl", gpsControl, rx->readSetting("gps_control") == "true");
            updb("iqSwap", iqSwap, rx->readSetting("iq_swap") == "true");
            for (int u = 0; u < 2; u++) {
                const std::string k = std::to_string(u + 1);
                upd(("ant" + k).c_str(), ant[u], indexOf(ANT, 3, rx->readSetting("ant" + k), ant[u]));
                updf(("dir" + k).c_str(), dir[u], std::stof(rx->readSetting("rla4_dir" + k)));
                updf(("gain" + k).c_str(), gainCh[u], std::stof(rx->readSetting("gain" + k)));
            }
        } catch (const std::exception &e) {
            flog::warn("RSR200: {0}", e.what());
        }
    }

    // ---- Menu --------------------------------------------------------------------

    void apply(const char *key, const std::string &value)
    {
        if (!running || !rx || external) return;
        try { rx->writeSetting(key, value); }
        catch (const std::exception &e) { flog::error("RSR200: {0}", e.what()); }
    }

    static void menuHandler(void *ctx)
    {
        auto _this = (RSR200SourceModule *)ctx;
        const std::string &n = _this->name;

        if (_this->running) SmGui::BeginDisabled();
        SmGui::FillWidth();
        SmGui::ForceSync();
        if (SmGui::Combo(CONCAT("##_rsr200_dev_", n), &_this->devId, _this->devicesTxt.c_str())) {
            _this->select(_this->devices[_this->devId]);
            core::setInputSampleRate(_this->sampleRate());
            config.acquire();
            config.conf["device"] = _this->selected;
            config.release(true);
        }
        if (_this->selected == LAN_ID) {
            SmGui::LeftLabel("IP address");
            SmGui::FillWidth();
            if (SmGui::InputText(CONCAT("##_rsr200_lan_", n), _this->lanAddr, sizeof(_this->lanAddr))) {
                config.acquire();
                config.conf["lanAddress"] = std::string(_this->lanAddr);
                config.release(true);
            }
        }

        SmGui::LeftLabel("ADC clock (MHz)");
        SmGui::FillWidth();
        if (SmGui::InputInt(CONCAT("##_rsr200_clk_", n), &_this->adcClock, 1, 10)) {
            _this->adcClock = std::clamp<int>(_this->adcClock, 70, 200);
            _this->save("adcClock", _this->adcClock);
            _this->buildRates();
            core::setInputSampleRate(_this->sampleRate());
        }

        SmGui::LeftLabel("Sample rate");
        SmGui::FillWidth();
        if (SmGui::Combo(CONCAT("##_rsr200_sr_", n), &_this->rateId, _this->ratesTxt.c_str())) {
            _this->decimExp = int(rsr200::MAX_DECIM_EXP) - _this->rateId;
            _this->save("decimExp", _this->decimExp);
            core::setInputSampleRate(_this->sampleRate());
        }

        SmGui::LeftLabel("Sample width");
        SmGui::FillWidth();
        if (SmGui::Combo(CONCAT("##_rsr200_bits_", n), &_this->bits, BITS_TXT)) _this->save("bits", _this->bits);

        SmGui::ForceSync();
        if (SmGui::Button(CONCAT("Refresh##_rsr200_refr_", n))) {
            _this->refresh();
            _this->select(_this->selected);
            core::setInputSampleRate(_this->sampleRate());
        }
        if (_this->running) SmGui::EndDisabled();

        SmGui::LeftLabel("Control");
        SmGui::FillWidth();
        int ctl = _this->external ? 1 : 0;
        if (SmGui::Combo(CONCAT("##_rsr200_ctl_", n), &ctl, CONTROL_TXT)) {
            _this->external = ctl == 1;
            config.acquire();
            config.conf["control"] = ctl == 1 ? "external" : "host";
            config.release(true);
            if (_this->control) _this->control->changed();
        }
        if (_this->running && _this->control) {
            SmGui::Text(((_this->external ? "Panel in control: " : "Panel watches: ") + _this->controlUrl).c_str());
        } else if (!_this->controlNote.empty()) {
            SmGui::Text(_this->controlNote.c_str());
        }

        // While the panel is in control, the menu follows it and its own controls are locked.
        const bool locked = _this->external;
        if (locked && _this->running) {
            auto now = std::chrono::steady_clock::now();
            if (now - _this->lastSync > std::chrono::milliseconds(250)) {
                _this->lastSync = now;
                _this->syncFromReceiver();
            }
        }
        if (locked) SmGui::BeginDisabled();

        const bool div = _this->dsp == DSP_DIV;
        for (int u = 0; u < 2; u++) {
            const std::string k = std::to_string(u + 1);
            const std::string id = "_rsr200_" + k + "_" + n;
            SmGui::Text(u == 0 ? "-- CH1 --" : "-- CH2 --");

            SmGui::LeftLabel("Input");
            SmGui::FillWidth();
            if (u == 0) {
                if (SmGui::Combo(("##in" + id).c_str(), &_this->input1, INPUT1_TXT)) {
                    _this->save("input1", _this->input1);
                    _this->apply("input1", INPUT1[_this->input1]);
                }
                if (SmGui::Checkbox(("VHF preamp##pre" + id).c_str(), &_this->vhfPreamp)) {
                    _this->save("vhfPreamp", _this->vhfPreamp);
                    _this->apply("vhf_preamp", boolText(_this->vhfPreamp));
                }
            } else {
                if (SmGui::Combo(("##in" + id).c_str(), &_this->input2, INPUT2_TXT)) {
                    _this->save("input2", _this->input2);
                    _this->apply("input2", INPUT2[_this->input2]);
                }
                SmGui::LeftLabel("ADC combining");
                SmGui::FillWidth();
                if (SmGui::Combo(("##dsp" + id).c_str(), &_this->dsp, DSP_TXT)) {
                    _this->save("dsp", _this->dsp);
                    _this->apply("dsp_mode", DSP[_this->dsp]);
                }
                if (div) {
                    bool magChanged = false, phaseChanged = false;
                    SmGui::LeftLabel("Div magnitude");
                    SmGui::FillWidth();
                    magChanged |= SmGui::SliderFloat(("##mag" + id).c_str(), &_this->divMag, 0.0f, 4.0f,
                                                     SmGui::FMT_STR_FLOAT_THREE_DECIMAL);
                    if (SmGui::Button((" -0.01 ##magmm" + id).c_str())) { _this->divMag -= 0.01f; magChanged = true; }
                    SmGui::SameLine();
                    if (SmGui::Button((" -0.001 ##magm" + id).c_str())) { _this->divMag -= 0.001f; magChanged = true; }
                    SmGui::SameLine();
                    if (SmGui::Button((" +0.001 ##magp" + id).c_str())) { _this->divMag += 0.001f; magChanged = true; }
                    SmGui::SameLine();
                    if (SmGui::Button((" +0.01 ##magpp" + id).c_str())) { _this->divMag += 0.01f; magChanged = true; }
                    SmGui::LeftLabel("Div phase (deg)");
                    SmGui::FillWidth();
                    phaseChanged |= SmGui::SliderFloat(("##ph" + id).c_str(), &_this->divPhase, -180.0f, 180.0f,
                                                       SmGui::FMT_STR_FLOAT_TWO_DECIMAL);
                    if (SmGui::Button((" -1 ##phmm" + id).c_str())) { _this->divPhase -= 1.0f; phaseChanged = true; }
                    SmGui::SameLine();
                    if (SmGui::Button((" -0.1 ##phm" + id).c_str())) { _this->divPhase -= 0.1f; phaseChanged = true; }
                    SmGui::SameLine();
                    if (SmGui::Button((" +0.1 ##php" + id).c_str())) { _this->divPhase += 0.1f; phaseChanged = true; }
                    SmGui::SameLine();
                    if (SmGui::Button((" +1 ##phpp" + id).c_str())) { _this->divPhase += 1.0f; phaseChanged = true; }
                    if (magChanged) {
                        _this->divMag = std::clamp(_this->divMag, 0.0f, 8.0f);
                        _this->save("divMag", _this->divMag);
                        _this->apply("div_magnitude", std::to_string(_this->divMag));
                    }
                    if (phaseChanged) {
                        if (_this->divPhase > 180.0f) _this->divPhase -= 360.0f;
                        if (_this->divPhase < -180.0f) _this->divPhase += 360.0f;
                        _this->save("divPhase", _this->divPhase);
                        _this->apply("div_phase", std::to_string(_this->divPhase));
                    }
                }
            }

            SmGui::LeftLabel("Antenna");
            SmGui::FillWidth();
            if (SmGui::Combo(("##ant" + id).c_str(), &_this->ant[u], ANT_TXT)) {
                _this->save(("ant" + k).c_str(), _this->ant[u]);
                _this->apply(("ant" + k).c_str(), ANT[_this->ant[u]]);
            }

            const bool rla4 = _this->ant[u] == ANT_RLA4;
            if (!rla4) SmGui::BeginDisabled();
            SmGui::LeftLabel("RLA4 direction");
            SmGui::FillWidth();
            if (SmGui::SliderFloatWithSteps(("##dir" + id).c_str(), &_this->dir[u], 0.0f, 180.0f, DIR_STEP,
                                            SmGui::FMT_STR_FLOAT_NO_DECIMAL)) {
                _this->save(("dir" + k).c_str(), _this->dir[u]);
                _this->apply(("rla4_dir" + k).c_str(), std::to_string(_this->dir[u]));
            }
            if (!rla4) SmGui::EndDisabled();

            // Channel 2 follows channel 1 while it shares its input in Par/SerL/SerU.
            const bool own = u == 0 || _this->input2 == 1 || _this->dsp >= DSP_DIV;
            if (!own) SmGui::BeginDisabled();
            SmGui::LeftLabel("ATT");
            SmGui::FillWidth();
            if (SmGui::SliderFloatWithSteps(("##att" + id).c_str(), &_this->gainCh[u], rsr200::GAIN_MIN_DB,
                                            rsr200::GAIN_MAX_DB, 1, SmGui::FMT_STR_FLOAT_DB_NO_DECIMAL)) {
                _this->save(("gain" + k).c_str(), _this->gainCh[u]);
                _this->apply(("gain" + k).c_str(), std::to_string(int(std::lround(_this->gainCh[u]))));
            }
            if (!own) SmGui::EndDisabled();
        }

        SmGui::Text("-- Receiver --");
        SmGui::LeftLabel("Auto ATT");
        SmGui::FillWidth();
        if (SmGui::Combo(CONCAT("##_rsr200_aatt_", n), &_this->autoAtt, AUTOATT_TXT)) {
            _this->save("autoAtt", _this->autoAtt);
            _this->apply("auto_att", std::to_string(_this->autoAtt));
        }

        if (SmGui::Checkbox(CONCAT("GPS clock control##_rsr200_gps_", n), &_this->gpsControl)) {
            _this->save("gpsControl", _this->gpsControl);
            _this->apply("gps_control", boolText(_this->gpsControl));
        }
        if (SmGui::Checkbox(CONCAT("Swap I/Q##_rsr200_swap_", n), &_this->iqSwap)) {
            _this->save("iqSwap", _this->iqSwap);
            _this->apply("iq_swap", boolText(_this->iqSwap));
        }
        if (locked) SmGui::EndDisabled();

        if (_this->running && _this->rx) {
            std::string t = _this->rx->readSensor("temperature");
            std::string g = _this->rx->readSensor("gps_correction");
            char line[160];
            std::snprintf(line, sizeof(line), "%s C | GPS %s Hz | %s | lost %s",
                          t.empty() ? "--" : t.c_str(), g.empty() ? "--" : g.substr(0, g.find('.') + 2).c_str(),
                          _this->rx->readSensor("overload1") == "true"
                              ? (_this->rx->readSensor("overload2") == "true" ? "OV CH1+CH2" : "OV CH1")
                              : _this->rx->readSensor("overload2") == "true" ? "OV CH2" : "level ok",
                          _this->rx->readSensor("lost_packets").c_str());
            SmGui::Text(line);
        }
    }

    std::string name;
    bool enabled = true;
    dsp::stream<dsp::complex_t> stream;
    SourceManager::SourceHandler handler;
    std::atomic<bool> running{false};
    std::unique_ptr<rsr200::Receiver> rx;
    std::thread worker;
    std::atomic<uint64_t> overflows{0};
    double freq = 10e6;

    std::vector<std::string> devices;
    std::string devicesTxt, ratesTxt, selected;
    static constexpr const char *LAN_ID = "lan"; // the LAN entry of the device list
    char lanAddr[64] = "192.168.1.10";
    int devId = 0, rateId = 0;
    int adcClock = 125, decimExp = 3, input1 = 0, input2 = 0, dsp = 0, bits = 0, autoAtt = 0;
    int ant[2] = {0, 0};
    float dir[2] = {0, 0}, gainCh[2] = {0, 0};
    float divMag = 1.0f, divPhase = 0.0f;
    bool vhfPreamp = false, gpsControl = true, iqSwap = false;

    std::atomic<bool> external{false};             // control=external: the panel sets the receiver
    std::unique_ptr<rsr200::ControlServer> control; // while running
    std::atomic<rsr200::ControlServer *> logTarget{nullptr};
    std::string controlNote, controlUrl;
    std::chrono::steady_clock::time_point lastSync;
};

MOD_EXPORT void _INIT_()
{
    json def = json({});
    def["devices"] = json({});
    def["device"] = "";
    config.setPath(core::args["root"].s() + "/rsr200_config.json");
    config.load(def);
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance *_CREATE_INSTANCE_(std::string name) { return new RSR200SourceModule(name); }

MOD_EXPORT void _DELETE_INSTANCE_(ModuleManager::Instance *instance) { delete (RSR200SourceModule *)instance; }

MOD_EXPORT void _END_()
{
    config.disableAutoSave();
    config.save();
}
