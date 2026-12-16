// Byte transport between the module and an RSR200.
// UsbTransport talks to the real device through FTDI D3XX (Windows);
// the tests use a simulated RSR200 behind the same interface.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "RSR200Protocol.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rsr200 {

struct UsbDeviceInfo {
    std::string serial;      // FT601 serial number string
    std::string description; // FT601 description string
    unsigned index = 0;
    bool busy = false;       // already opened by another program
};

class Transport {
public:
    // Called from the transport's reader thread with one whole 4096-byte packet.
    typedef std::function<void(const uint8_t *packet)> PacketHandler;
    // Called from the reader thread when reading fails, with a description.
    typedef std::function<void(const std::string &what)> ErrorHandler;

    virtual ~Transport() = default;
    virtual void start(PacketHandler onPacket, ErrorHandler onError) = 0;
    virtual void stop() = 0;
    virtual bool write(const Bytes &command, std::string &error) = 0;
    virtual std::string describe() const = 0;
};

// FTDI D3XX USB transport. Throws std::runtime_error when the device cannot be opened.
// ftdiDll: empty = FTD3XXWU.dll, then FTD3XX.dll.
std::unique_ptr<Transport> openUsb(const std::string &serial, int index, const std::string &ftdiDll);

// Lists FT60x devices. Throws std::runtime_error when no FTDI D3XX library loads.
std::vector<UsbDeviceInfo> listUsb(const std::string &ftdiDll);

} // namespace rsr200
