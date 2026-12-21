// SPDX-License-Identifier: GPL-3.0-or-later
// Compile against the target platform's actual FTDI header, without linking it.
#include "FTD3XXLoader.hpp"
#include <type_traits>
constexpr auto expectedOk = ftd3xx::FT_OK;
constexpr auto expectedTimeout = ftd3xx::FT_TIMEOUT;
constexpr auto expectedDisconnected = ftd3xx::FT_DEVICE_NOT_CONNECTED;
constexpr auto expectedSerial = ftd3xx::FT_OPEN_BY_SERIAL_NUMBER;
constexpr auto expectedIndex = ftd3xx::FT_OPEN_BY_INDEX;
#include RSR200_D3XX_HEADER
static_assert(FT_OK == expectedOk && FT_TIMEOUT == expectedTimeout &&
              FT_DEVICE_NOT_CONNECTED == expectedDisconnected, "status codes");
static_assert(FT_OPEN_BY_SERIAL_NUMBER == expectedSerial && FT_OPEN_BY_INDEX == expectedIndex, "open flags");
using Node = ftd3xx::DeviceInfoNode;
static_assert(sizeof(::ULONG) == 4 && sizeof(::DWORD) == 4, "vendor word sizes differ");
static_assert(sizeof(::FT_STATUS) == sizeof(ftd3xx::FT_STATUS), "status");
static_assert(sizeof(FT_DEVICE_LIST_INFO_NODE) == sizeof(Node), "node size");
#define FIELD(f) static_assert(offsetof(FT_DEVICE_LIST_INFO_NODE,f) == offsetof(Node,f), #f)
FIELD(Flags); FIELD(Type); FIELD(ID); FIELD(LocId); FIELD(SerialNumber); FIELD(Description); FIELD(ftHandle);
#undef FIELD
static_assert(sizeof(((FT_DEVICE_LIST_INFO_NODE*)nullptr)->SerialNumber) == 16 &&
              sizeof(((FT_DEVICE_LIST_INFO_NODE*)nullptr)->Description) == 32, "string fields");
static_assert(std::is_same<decltype(&FT_ReadPipeEx), ftd3xx::Library::PipeTimeout_t>::value, "read ABI");
static_assert(std::is_same<decltype(&FT_WritePipeEx), ftd3xx::Library::PipeTimeout_t>::value, "write ABI");
static_assert(std::is_same<decltype(&FT_Create), ftd3xx::Library::Create_t>::value, "create ABI");
static_assert(std::is_same<decltype(&FT_Close), ftd3xx::Library::Close_t>::value, "close ABI");
static_assert(std::is_same<decltype(&FT_AbortPipe), ftd3xx::Library::AbortPipe_t>::value, "abort ABI");
static_assert(std::is_same<decltype(&FT_CreateDeviceInfoList), ftd3xx::Library::CreateDeviceInfoList_t>::value, "count ABI");
using List = ::FT_STATUS (*)(FT_DEVICE_LIST_INFO_NODE *, ::LPDWORD);
static_assert(std::is_same<decltype(&FT_GetDeviceInfoList), List>::value, "enumeration ABI");
int main() { return 0; }
