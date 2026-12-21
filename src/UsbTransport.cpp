// FTDI FT601 (D3XX) transport for the RSR200, after "Datenprotokolle RSR200"
// sections 2.1 and 4.1: one bulk IN pipe 0x82 that streams 4096-byte packets
// all the time, and one bulk OUT pipe 0x02 for commands.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Transport.hpp"
#include "FTD3XXLoader.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace ftd3xx;

namespace rsr200 {

#ifdef _WIN32

namespace {

// Each read request covers this many packets; several requests stay queued
// so the FT601's two 4 KiB buffers never overflow while one is processed.
constexpr ULONG PACKETS_PER_READ = 32;               // 128 KiB per request
constexpr ULONG READ_BYTES = PACKETS_PER_READ * USB_PACKET_BYTES;
constexpr int READS_IN_FLIGHT = 8;
constexpr ULONG PIPE_TIMEOUT_MS = 1000;

class UsbTransport : public Transport {
public:
    UsbTransport(Library *lib, FT_HANDLE h, std::string what) : _lib(lib), _h(h), _what(std::move(what)) {}

    ~UsbTransport() override
    {
        stop();
        _lib->Close(_h);
    }

    std::string describe() const override { return _what; }

    void start(PacketHandler onPacket, ErrorHandler onError) override
    {
        stop();
        _onPacket = std::move(onPacket);
        _onError = std::move(onError);
        _run = true;
        _thread = std::thread(&UsbTransport::readLoop, this);
    }

    void stop() override
    {
        if (!_thread.joinable()) return;
        _run = false;
        _lib->AbortPipe(_h, EP_IN); // completes the queued reads
        _thread.join();
    }

    bool write(const Bytes &command, std::string &error) override
    {
        std::lock_guard<std::mutex> lock(_writeMutex);
        // Commands are written whole, in 32-bit words (lengths are multiples of 4).
        Bytes buf(command);
        ULONG done = 0;
        OVERLAPPED ov;
        std::memset(&ov, 0, sizeof(ov));
        FT_STATUS s = _lib->InitializeOverlapped(_h, &ov);
        if (s != FT_OK) { error = std::string("FT_InitializeOverlapped: ") + statusName(s); return false; }
        s = _lib->WritePipe(_h, EP_OUT, buf.data(), ULONG(buf.size()), &done, &ov);
        if (s == FT_IO_PENDING) s = _lib->GetOverlappedResult(_h, &ov, &done, TRUE);
        _lib->ReleaseOverlapped(_h, &ov);
        if (s != FT_OK) { error = std::string("FT_WritePipe: ") + statusName(s); return false; }
        if (done != buf.size()) { error = "FT_WritePipe wrote " + std::to_string(done) + " of " + std::to_string(buf.size()) + " bytes"; return false; }
        return true;
    }

private:
    struct Carry {
        uint8_t bytes[USB_PACKET_BYTES];
        size_t used = 0;
    };

    void readLoop()
    {
        std::vector<std::vector<uint8_t>> bufs(READS_IN_FLIGHT, std::vector<uint8_t>(READ_BYTES));
        std::vector<OVERLAPPED> ovs(READS_IN_FLIGHT);
        Carry carry;

        _lib->SetStreamPipe(_h, FALSE, FALSE, EP_IN, READ_BYTES);
        _lib->SetPipeTimeout(_h, EP_IN, PIPE_TIMEOUT_MS);

        for (auto &ov : ovs) {
            std::memset(&ov, 0, sizeof(ov));
            _lib->InitializeOverlapped(_h, &ov);
        }
        auto queue = [&](int i) {
            ULONG got = 0;
            FT_STATUS s = _lib->ReadPipe(_h, EP_IN, bufs[i].data(), READ_BYTES, &got, &ovs[i]);
            return s == FT_IO_PENDING || s == FT_OK;
        };
        for (int i = 0; i < READS_IN_FLIGHT; i++) queue(i);

        int consecutiveErrors = 0;
        for (int i = 0; _run; i = (i + 1) % READS_IN_FLIGHT) {
            ULONG got = 0;
            FT_STATUS s = _lib->GetOverlappedResult(_h, &ovs[i], &got, TRUE);
            if (!_run) break;
            if (s == FT_OK) {
                consecutiveErrors = 0;
                deliver(bufs[i].data(), got, carry);
            } else if (s == FT_TIMEOUT) {
                // No data for a second: RSR200 off, or USB streaming stopped.
                if (_onError) _onError("no data from the RSR200 for 1 s (FT_TIMEOUT)");
            } else {
                consecutiveErrors++;
                if (_onError) _onError(std::string("USB read failed: ") + statusName(s));
                if (s == FT_DEVICE_NOT_CONNECTED || consecutiveErrors > 50) {
                    _onError("USB connection lost; reopen the device");
                    break;
                }
                // Reset the pipe so the queue starts again from a clean state.
                _lib->AbortPipe(_h, EP_IN);
                carry.used = 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                for (int k = 0; k < READS_IN_FLIGHT; k++) {
                    _lib->ReleaseOverlapped(_h, &ovs[k]);
                    std::memset(&ovs[k], 0, sizeof(OVERLAPPED));
                    _lib->InitializeOverlapped(_h, &ovs[k]);
                    queue(k);
                }
                i = READS_IN_FLIGHT - 1; // next loop waits on request 0
                continue;
            }
            if (_run) queue(i);
        }

        _lib->AbortPipe(_h, EP_IN);
        for (auto &ov : ovs) {
            ULONG got = 0;
            _lib->GetOverlappedResult(_h, &ov, &got, FALSE);
            _lib->ReleaseOverlapped(_h, &ov);
        }
        _lib->ClearStreamPipe(_h, FALSE, FALSE, EP_IN);
    }

    // Hands whole packets to the handler; a packet split across two reads is
    // put together in `carry` (normally reads end on packet boundaries).
    void deliver(const uint8_t *data, size_t len, Carry &carry)
    {
        if (carry.used > 0) {
            size_t take = std::min(len, USB_PACKET_BYTES - carry.used);
            std::memcpy(carry.bytes + carry.used, data, take);
            carry.used += take;
            data += take;
            len -= take;
            if (carry.used == USB_PACKET_BYTES) {
                _onPacket(carry.bytes);
                carry.used = 0;
            }
        }
        while (len >= USB_PACKET_BYTES) {
            _onPacket(data);
            data += USB_PACKET_BYTES;
            len -= USB_PACKET_BYTES;
        }
        if (len > 0) {
            std::memcpy(carry.bytes, data, len);
            carry.used = len;
        }
    }

    Library *_lib;
    FT_HANDLE _h;
    std::string _what;
    std::thread _thread;
    std::atomic<bool> _run{false};
    std::mutex _writeMutex;
    PacketHandler _onPacket;
    ErrorHandler _onError;
};

Library *loadLib(const std::string &ftdiDll)
{
    std::string error;
    Library *lib = Library::get(ftdiDll, error);
    if (lib == nullptr)
        throw std::runtime_error("RSR200: no FTDI D3XX library could be loaded (" + error +
                                 "). Copy the 64-bit FTD3XXWU.dll from FTDI's D3XX driver package next to OnAir.exe.");
    return lib;
}

} // namespace

std::vector<UsbDeviceInfo> listUsb(const std::string &ftdiDll)
{
    Library *lib = loadLib(ftdiDll);
    std::vector<UsbDeviceInfo> out;
    DWORD n = 0;
    if (lib->CreateDeviceInfoList(&n) != FT_OK || n == 0) return out;
    std::vector<DeviceInfoNode> nodes(n);
    if (lib->GetDeviceInfoList(nodes.data(), &n) != FT_OK || n > nodes.size()) return out;
    for (DWORD i = 0; i < n; i++) {
        UsbDeviceInfo d;
        d.serial.assign(nodes[i].SerialNumber, strnlen(nodes[i].SerialNumber, sizeof(nodes[i].SerialNumber)));
        d.description.assign(nodes[i].Description, strnlen(nodes[i].Description, sizeof(nodes[i].Description)));
        d.index = i;
        d.busy = (nodes[i].Flags & 0x1) != 0; // FT_FLAGS_OPENED
        out.push_back(d);
    }
    return out;
}

std::unique_ptr<Transport> openUsb(const std::string &serial, int index, const std::string &ftdiDll)
{
    Library *lib = loadLib(ftdiDll);
    FT_HANDLE h = nullptr;
    FT_STATUS s;
    std::string what;
    if (!serial.empty()) {
        s = lib->Create(const_cast<char *>(serial.c_str()), FT_OPEN_BY_SERIAL_NUMBER, &h);
        what = "USB serial " + serial;
    } else {
        s = lib->Create(reinterpret_cast<PVOID>(uintptr_t(index < 0 ? 0 : index)), FT_OPEN_BY_INDEX, &h);
        what = "USB index " + std::to_string(index < 0 ? 0 : index);
    }
    if (s != FT_OK || h == nullptr)
        throw std::runtime_error("RSR200: cannot open " + what + " (" + statusName(s) +
                                 "). Close HDSDR or any other program using the RSR200, and check the driver in Device Manager.");
    return std::unique_ptr<Transport>(new UsbTransport(lib, h, what + " via " + lib->path()));
}

#else // Linux and macOS: D3XX FIFO API with timeouts

// D3XX for Linux keeps several USB requests queued in its own threads, so a
// plain read with a timeout keeps up with the stream (FTDI, D3XX for Linux README).
namespace {

constexpr ULONG READ_BYTES = 32 * USB_PACKET_BYTES; // 128 KiB per read
constexpr DWORD READ_TIMEOUT_MS = 1000;
constexpr UCHAR FIFO_0 = 0; // FIFO channel 1 = pipes 0x02 and 0x82

class UsbTransport : public Transport {
public:
    UsbTransport(Library *lib, FT_HANDLE h, std::string what) : _lib(lib), _h(h), _what(std::move(what)) {}

    ~UsbTransport() override
    {
        stop();
        _lib->Close(_h);
    }

    std::string describe() const override { return _what; }

    void start(PacketHandler onPacket, ErrorHandler onError) override
    {
        stop();
        _onPacket = std::move(onPacket);
        _onError = std::move(onError);
        _run = true;
        _thread = std::thread(&UsbTransport::readLoop, this);
    }

    void stop() override
    {
        if (!_thread.joinable()) return;
        _run = false;
        _thread.join(); // the read returns within READ_TIMEOUT_MS
    }

    bool write(const Bytes &command, std::string &error) override
    {
        std::lock_guard<std::mutex> lock(_writeMutex);
        Bytes buf(command);
        ULONG done = 0;
        FT_STATUS s = _lib->WritePipeEx(_h, FIFO_0, buf.data(), ULONG(buf.size()), &done, 1000);
        if (s != FT_OK) { error = std::string("FT_WritePipeEx: ") + statusName(s); return false; }
        if (done != buf.size()) { error = "FT_WritePipeEx wrote " + std::to_string(done) + " of " + std::to_string(buf.size()) + " bytes"; return false; }
        return true;
    }

private:
    void readLoop()
    {
        std::vector<uint8_t> buf(READ_BYTES);
        uint8_t carry[USB_PACKET_BYTES];
        size_t carried = 0;
        int consecutiveErrors = 0;
        while (_run) {
            ULONG got = 0;
            FT_STATUS s = _lib->ReadPipeEx(_h, FIFO_0, buf.data(), READ_BYTES, &got, READ_TIMEOUT_MS);
            if (!_run) break;
            if (got > buf.size()) {
                if (_onError) _onError("D3XX returned an invalid read length; reopen the device");
                break;
            }
            if (s == FT_OK || (s == FT_TIMEOUT && got > 0)) {
                consecutiveErrors = 0;
                const uint8_t *data = buf.data();
                size_t len = got;
                if (carried > 0) {
                    size_t take = std::min(len, USB_PACKET_BYTES - carried);
                    std::memcpy(carry + carried, data, take);
                    carried += take;
                    data += take;
                    len -= take;
                    if (carried == USB_PACKET_BYTES) {
                        _onPacket(carry);
                        carried = 0;
                    }
                }
                while (len >= USB_PACKET_BYTES) {
                    _onPacket(data);
                    data += USB_PACKET_BYTES;
                    len -= USB_PACKET_BYTES;
                }
                if (len > 0) {
                    std::memcpy(carry, data, len);
                    carried = len;
                }
            } else if (s == FT_TIMEOUT) {
                if (_onError) _onError("no data from the RSR200 for 1 s (FT_TIMEOUT)");
            } else {
                consecutiveErrors++;
                if (_onError) _onError(std::string("USB read failed: ") + statusName(s));
                if (s == FT_DEVICE_NOT_CONNECTED || consecutiveErrors > 50) {
                    if (_onError) _onError("USB connection lost; reopen the device");
                    break;
                }
                carried = 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
    }

    Library *_lib;
    FT_HANDLE _h;
    std::string _what;
    std::thread _thread;
    std::atomic<bool> _run{false};
    std::mutex _writeMutex;
    PacketHandler _onPacket;
    ErrorHandler _onError;
};

Library *loadLib(const std::string &ftdiDll)
{
    std::string error;
    Library *lib = Library::get(ftdiDll, error);
    if (lib == nullptr)
        throw std::runtime_error("RSR200: FTDI D3XX could not be loaded (" + error +
#ifdef __APPLE__
                                 "). Install the native ARM64/universal libftd3xx.dylib from FTDI, "
#else
                                 "). Install the matching libftd3xx.so from FTDI (run ldconfig if applicable), "
#endif
                                 "or give its absolute path with ftdi_dll=.");
    return lib;
}

} // namespace

std::vector<UsbDeviceInfo> listUsb(const std::string &ftdiDll)
{
    Library *lib = loadLib(ftdiDll);
    std::vector<UsbDeviceInfo> out;
    DWORD n = 0;
    FT_STATUS status = lib->CreateDeviceInfoList(&n);
    if (status != FT_OK)
        throw std::runtime_error(std::string("FT_CreateDeviceInfoList: ") + statusName(status));
    if (n == 0) return out;
    std::vector<DeviceInfoNode> nodes(n);
    status = lib->GetDeviceInfoList(nodes.data(), &n);
    if (status != FT_OK)
        throw std::runtime_error(std::string("FT_GetDeviceInfoList: ") + statusName(status));
    if (n > nodes.size()) throw std::runtime_error("D3XX returned an invalid device count");
    for (DWORD i = 0; i < n; i++) {
        UsbDeviceInfo d;
        d.serial.assign(nodes[i].SerialNumber, strnlen(nodes[i].SerialNumber, sizeof(nodes[i].SerialNumber)));
        d.description.assign(nodes[i].Description, strnlen(nodes[i].Description, sizeof(nodes[i].Description)));
        d.index = i;
        d.busy = (nodes[i].Flags & 0x1) != 0;
        out.push_back(d);
    }
    return out;
}

std::unique_ptr<Transport> openUsb(const std::string &serial, int index, const std::string &ftdiDll)
{
    Library *lib = loadLib(ftdiDll);
    FT_HANDLE h = nullptr;
    FT_STATUS s;
    std::string what;
    if (!serial.empty()) {
        s = lib->Create(const_cast<char *>(serial.c_str()), FT_OPEN_BY_SERIAL_NUMBER, &h);
        what = "USB serial " + serial;
    } else {
        s = lib->Create(reinterpret_cast<PVOID>(uintptr_t(index < 0 ? 0 : index)), FT_OPEN_BY_INDEX, &h);
        what = "USB index " + std::to_string(index < 0 ? 0 : index);
    }
    if (s != FT_OK || h == nullptr)
        throw std::runtime_error("RSR200: cannot open " + what + " (" + statusName(s) +
                                 "). Close other programs using the RSR200 and "
#ifdef __APPLE__
                                 "check USB access, cable and the installed FTDI macOS package.");
#else
                                 "check the FT60x udev rules and replug the device.");
#endif
    return std::unique_ptr<Transport>(new UsbTransport(lib, h, what + " via " + lib->path()));
}

#endif

} // namespace rsr200
