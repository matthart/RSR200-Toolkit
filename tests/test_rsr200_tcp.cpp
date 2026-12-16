// Tests rsr200_tcp against a simulated RSR200: header, commands and the
// 8-bit stream, as an rtl_tcp client (welle.io) sees them. Runs on any OS.
//
// SPDX-License-Identifier: GPL-3.0-or-later
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#define main rsr200_tcp_main
#include "../tools/rsr200_tcp/main.cpp"
#undef main

#include "FakeRSR200.hpp"

static FakeRSR200 *gFake = nullptr;

// Stand-ins for UsbTransport.cpp: the server opens the simulated receiver.
namespace rsr200 {
std::unique_ptr<Transport> openUsb(const std::string &, int, const std::string &)
{
    gFake = new FakeRSR200();
    return std::unique_ptr<Transport>(gFake);
}
std::vector<UsbDeviceInfo> listUsb(const std::string &) { return {}; }
} // namespace rsr200

static void sendCmd(socket_t s, uint8_t cmd, uint32_t param)
{
    uint8_t c[5] = {cmd};
    putBe32(c + 1, param);
    sendAll(s, c, sizeof(c));
}

static void testResampler()
{
    // A tone at 100 kHz at 2.048437 MSps in, 2.048 MSps out: the output must be
    // the same tone at the new rate, without a jump between blocks.
    const double fin = 2.048437e6, fout = 2.048e6, f = 100e3, pi = 3.14159265358979;
    Resampler r;
    r.setRates(fin, fout);
    std::vector<float> in(2 * 1000), out;
    size_t k = 0;
    for (int blk = 0; blk < 20; blk++) {
        for (size_t i = 0; i < 1000; i++, k++) {
            in[2 * i] = float(std::cos(2 * pi * f * k / fin));
            in[2 * i + 1] = float(std::sin(2 * pi * f * k / fin));
        }
        size_t m = 0;
        const float *o = r.process(in.data(), 1000, m);
        out.insert(out.end(), o, o + 2 * m);
    }
    const size_t n = out.size() / 2;
    CHECK(std::fabs(double(n) - 20000 * fout / fin) < 3);
    double maxErr = 0;
    for (size_t j = 10; j < n; j++) {
        // output sample j is at input position j * fin/fout, shifted by the start position 1 - 3 (history)
        double tIn = double(j) * fin / fout - 2.0;
        double e = std::hypot(out[2 * j] - std::cos(2 * pi * f * tIn / fin), out[2 * j + 1] - std::sin(2 * pi * f * tIn / fin));
        maxErr = std::max(maxErr, e);
    }
    CHECK(maxErr < 1e-3);
    if (maxErr >= 1e-3) std::printf("resampler error %g\n", maxErr);
}

int main()
{
    testResampler();
    const int port = 41234;
    std::thread server([&]() {
        std::string p = std::to_string(port);
        char a0[] = "rsr200_tcp", a1[] = "-p", a3[] = "config=none";
        std::vector<char> a2(p.begin(), p.end());
        a2.push_back(0);
        char *argv[] = {a0, a1, a2.data(), a3, nullptr};
        rsr200_tcp_main(4, argv);
    });
    server.detach();

    socket_t s = BAD_SOCKET;
    for (int i = 0; i < 100 && s == BAD_SOCKET; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        socket_t t = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(uint16_t(port));
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (::connect(t, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0) s = t;
        else CLOSESOCK(t);
    }
    CHECK(s != BAD_SOCKET);
    if (s == BAD_SOCKET) return 1;

    uint8_t header[12];
    CHECK(recvAll(s, header, sizeof(header)));
    CHECK(std::memcmp(header, "RTL0", 4) == 0 && be32(header + 4) == 5 && be32(header + 8) == 29);
    // The fake's packets start after the header has been sent; 2.048 MSps -> ADC 131.1 MHz, /64
    CHECK(gFake && gFake->clock10 == 1311 && (gFake->portMode & 0x07) == 5 && (gFake->portMode & 0x20));

    // What welle.io sends: manual gain, a gain, the rate, a DAB frequency (5C)
    sendCmd(s, 0x08, 0);
    sendCmd(s, 0x04, 254);  // 25.4 dB -> ATT -3 dB = attenuator value 10
    sendCmd(s, 0x02, 2048000);
    sendCmd(s, 0x01, 178352000);
    sendCmd(s, 0x0e, 1);    // bias tee -> +12 V on channel 1's input

    std::vector<uint8_t> data(65536);
    CHECK(recvAll(s, data.data(), data.size()));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(recvAll(s, data.data(), data.size()));
    {
        std::lock_guard<std::mutex> lock(gFake->m);
        CHECK(gFake->lo == 178352000);
        CHECK((gFake->switches & SW_ADC1_VHF) != 0);
        CHECK((gFake->switches & SW_PWR1_ON) != 0);
        CHECK((gFake->att1 & 0x7F) == 10);
    }
    // The simulated I/Q ramps: the 8-bit stream must not be a constant
    uint8_t lo = 255, hi = 0;
    for (uint8_t v : data) { lo = std::min(lo, v); hi = std::max(hi, v); }
    CHECK(hi > lo);

    // Back to HF: input HF1
    sendCmd(s, 0x01, 6070000);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    recvAll(s, data.data(), data.size());
    {
        std::lock_guard<std::mutex> lock(gFake->m);
        CHECK(gFake->lo == 6070000 && (gFake->switches & SW_ADC1_VHF) == 0);
    }
    CLOSESOCK(s);

    std::printf(failures ? "%d FAILURE(S)\n" : "all tests passed\n", failures);
    std::fflush(stdout);
    std::_Exit(failures ? 1 : 0); // the server thread runs forever
}
