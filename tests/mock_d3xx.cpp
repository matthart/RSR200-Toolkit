// SPDX-License-Identifier: GPL-3.0-or-later
// Independent C ABI shim: emulates split reads, including partial timeout.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>
struct Node {
    uint32_t flags, type, id, loc;
    char serial[16], description[32];
    void *handle;
};
static_assert(sizeof(Node) == 72, "test requires a 64-bit target");
static std::atomic<unsigned> reads{0};
static int handle;
extern "C" {
uint32_t FT_Create(void *arg, uint32_t flags, void **out) {
    if ((flags == 1 && std::strcmp(static_cast<const char*>(arg), "SIM1") == 0) ||
        (flags == 16 && !arg)) { reads = 0; *out = &handle; return 0; }
    return 2;
}
uint32_t FT_Close(void *h) { return h == &handle ? 0 : 1; }
uint32_t FT_AbortPipe(void *, uint8_t) { return 0; }
uint32_t FT_CreateDeviceInfoList(uint32_t *n) { *n = 2; return 0; }
uint32_t FT_GetDeviceInfoList(Node *nodes, uint32_t *n) {
    if (*n != 2) return 6;
    nodes[0] = {0, 0, 0, 0, "SIM1", "RSR200 mock", nullptr};
    nodes[1] = {1, 0, 0, 0, "SIM2", "Second mock", nullptr};
    return 0;
}
uint32_t FT_ReadPipeEx(void *h, uint8_t fifo, uint8_t *buf, uint32_t len, uint32_t *done, uint32_t timeout) {
    *done = 0;
    if (h != &handle || fifo != 0 || timeout != 1000 || len < 4096) return 6;
    switch (reads++) {
    case 0: *done = 1000; std::memset(buf, 0x11, *done); return 19;
    case 1: *done = 3096; std::memset(buf, 0x22, *done); return 0;
    case 2: *done = 4096; std::memset(buf, 0x33, *done); return 0;
    default: std::this_thread::sleep_for(std::chrono::milliseconds(15)); return 19;
    }
}
uint32_t FT_WritePipeEx(void *h, uint8_t fifo, uint8_t *buf, uint32_t len, uint32_t *done, uint32_t timeout) {
    if (h != &handle || fifo != 0 || timeout != 1000 || !len) return 6;
    *done = buf[0] == 0xFF ? len-1 : len; return 0;
}
}
