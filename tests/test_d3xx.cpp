// SPDX-License-Identifier: GPL-3.0-or-later
#include "FTD3XXLoader.hpp"
#include "Transport.hpp"
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <algorithm>
#define CHECK(c) do { if (!(c)) throw std::runtime_error(#c); } while (0)
int main(int argc, char **argv) {
    try {
        if (argc != 3) return 2;
        std::string err;
        CHECK(!ftd3xx::Library::get(argv[2], err));
        CHECK(err.find("FT_ReadPipeEx") != std::string::npos);
        auto devices = rsr200::listUsb(argv[1]);
        CHECK(devices.size() == 2 && devices[0].serial == "SIM1" &&
              devices[1].serial == "SIM2" && devices[1].busy);
        auto dev = rsr200::openUsb("SIM1", 0, argv[1]);
        CHECK(dev->write({1,2,3,4}, err));
        CHECK(!dev->write({255,2,3,4}, err));
        std::mutex m;
        std::condition_variable cv;
        std::vector<rsr200::Bytes> packets;
        dev->start([&](const uint8_t *p) {
            std::lock_guard<std::mutex> lock(m);
            packets.emplace_back(p, p + rsr200::USB_PACKET_BYTES);
            cv.notify_all();
        }, [](const std::string &){});
        bool ready;
        {
            std::unique_lock<std::mutex> lock(m);
            ready = cv.wait_for(lock, std::chrono::seconds(2), [&]{return packets.size() >= 2;});
        }
        dev->stop();
        CHECK(ready && packets.size() == 2);
        CHECK(std::all_of(packets[0].begin(), packets[0].begin()+1000, [](uint8_t v){return v==0x11;}));
        CHECK(std::all_of(packets[0].begin()+1000, packets[0].end(), [](uint8_t v){return v==0x22;}));
        CHECK(std::all_of(packets[1].begin(), packets[1].end(), [](uint8_t v){return v==0x33;}));
        dev.reset();
        CHECK(rsr200::openUsb("", 0, argv[1]) != nullptr);
        std::cout << "D3XX mock: passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n'; return 1;
    }
}
