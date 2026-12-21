// SPDX-License-Identifier: GPL-3.0-or-later
#include "FTD3XXLoader.hpp"
#include "Transport.hpp"
#include <iostream>
int main(int argc, char **argv)
{
    if (argc > 2) {
        std::cerr << "Usage: rsr200_d3xx_probe [/absolute/path/to/D3XX]\n";
        return 2;
    }
    const std::string path = argc == 2 ? argv[1] : "";
    std::string error;
    auto lib = ftd3xx::Library::get(path, error);
    if (!lib) { std::cerr << error << '\n'; return 1; }
    std::cout << "D3XX loaded (required symbols present): " << lib->path() << '\n';
    try {
        auto devices = rsr200::listUsb(path);
        std::cout << "FT60x devices: " << devices.size() << '\n';
        for (auto &d : devices)
            std::cout << d.index << " " << d.serial << " " << d.description
                      << (d.busy ? " (busy)" : "") << '\n';
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
