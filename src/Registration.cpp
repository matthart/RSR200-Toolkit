// Finds RSR200 receivers and registers the "rsr200" SoapySDR driver.
//
// SPDX-License-Identifier: GPL-3.0-or-later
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

SoapySDR::KwargsList findRSR200(const SoapySDR::Kwargs &args)
{
    SoapySDR::KwargsList results;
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

SoapySDR::Device *makeRSR200(const SoapySDR::Kwargs &args)
{
    const std::string serial = argOf(args, "serial");
    const std::string index = argOf(args, "usb_index");
    auto transport = rsr200::openUsb(serial, index.empty() ? 0 : std::stoi(index), argOf(args, "ftdi_dll"));
    return new SoapyRSR200(std::move(transport), args);
}

SoapySDR::Registry registerRSR200("rsr200", &findRSR200, &makeRSR200, SOAPY_SDR_ABI_VERSION);

} // namespace
