// Finds RSR200 receivers and registers the "rsr200" SoapySDR driver.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConfigFile.hpp"
#include "SoapyRSR200.hpp"

#include <SoapySDR/Logger.hpp>
#include <SoapySDR/Registry.hpp>

#include <stdexcept>

namespace {

// The FT601 is also used by other radios; skip the ones that say what they are.
bool looksLikeOtherRadio(const std::string &description)
{
    return description.find("Lime") != std::string::npos;
}

std::string argOf(const SoapySDR::Kwargs &args, const char *key)
{
    auto it = args.find(key);
    return it == args.end() ? std::string() : it->second;
}

// The device arguments with the settings file added: a key given in the device
// string wins over the file. Logs what the file added, once per call.
SoapySDR::Kwargs withConfigFile(const SoapySDR::Kwargs &args, bool log, rsr200::ConfigFile *cfgOut = nullptr)
{
    rsr200::ConfigFile local;
    rsr200::ConfigFile &cfg = cfgOut ? *cfgOut : local;
    cfg = rsr200::loadConfig(rsr200::configPath(argOf(args, "config")), argOf(args, "section"));
    if (!cfg.found) {
        if (log && !cfg.path.empty()) SoapySDR::logf(SOAPY_SDR_DEBUG, "RSR200: no settings file %s", cfg.path.c_str());
        return args;
    }
    std::string added;
    SoapySDR::Kwargs merged = rsr200::mergeConfig(args, cfg, added);
    if (log) {
        for (const auto &w : cfg.warnings) SoapySDR::logf(SOAPY_SDR_WARNING, "RSR200: %s, %s", cfg.path.c_str(), w.c_str());
        SoapySDR::logf(SOAPY_SDR_INFO, "RSR200: settings file %s: %s", cfg.path.c_str(), added.empty() ? "nothing to add" : added.c_str());
    }
    return merged;
}

SoapySDR::KwargsList findRSR200(const SoapySDR::Kwargs &givenArgs)
{
    // Only ftdi_dll matters here; the file is read again (and logged) on open.
    const SoapySDR::Kwargs args = withConfigFile(givenArgs, false);
    SoapySDR::KwargsList results;
    // LAN (lan=<ip>[:port] in the device args or rsr200.conf): listed without a
    // probe, because the RSR200 takes only one LAN client and a probe would
    // throw out a program that streams.
    const std::string lan = argOf(args, "lan");
    if (!lan.empty() && lan != "off" && lan != "false") {
        SoapySDR::Kwargs r;
        r["driver"] = "rsr200";
        r["lan"] = lan;
        r["label"] = "Reuter RSR200 [LAN " + (lan == "on" || lan == "true" ? std::string("192.168.1.10") : lan) + "]";
        results.push_back(r);
        return results;
    }
    std::vector<rsr200::UsbDeviceInfo> devices;
    try {
        devices = rsr200::listUsb(argOf(args, "ftdi_dll"));
    } catch (const std::exception &e) {
        // Logged at debug level: most computers that run SoapySDR have no RSR200.
        SoapySDR::logf(SOAPY_SDR_DEBUG, "%s", e.what());
        return results;
    }
    const std::string wantSerial = argOf(args, "serial");
    for (const auto &d : devices) {
        if (looksLikeOtherRadio(d.description)) continue;
        if (!wantSerial.empty() && wantSerial != d.serial) continue;
        SoapySDR::Kwargs r;
        r["driver"] = "rsr200";
        r["serial"] = d.serial;
        r["usb_index"] = std::to_string(d.index);
        r["label"] = "Reuter RSR200 [" + (d.serial.empty() ? std::to_string(d.index) : d.serial) + "]" + (d.busy ? " (in use)" : "");
        if (!argOf(args, "ftdi_dll").empty()) r["ftdi_dll"] = argOf(args, "ftdi_dll");
        results.push_back(r);
    }
    return results;
}

SoapySDR::Device *makeRSR200(const SoapySDR::Kwargs &givenArgs)
{
    rsr200::ConfigFile cfg;
    const SoapySDR::Kwargs args = withConfigFile(givenArgs, true, &cfg);
    const std::string serial = argOf(args, "serial");
    const std::string index = argOf(args, "usb_index");
    std::map<std::string, std::string> a(args.begin(), args.end());
    auto transport = rsr200::openTransport(a);
    return new SoapyRSR200(std::move(transport), args, &cfg);
}

SoapySDR::Registry registerRSR200("rsr200", &findRSR200, &makeRSR200, SOAPY_SDR_ABI_VERSION);

} // namespace
