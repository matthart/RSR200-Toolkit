#!/bin/sh
# Builds rsr200_server for Linux: the RSR200 as an rtl_tcp server with a control
# port for the panel. Needs a C++14 compiler and CMake; FTDI's libftd3xx.so is
# loaded at run time and not needed for building.
#
#   tools/rsr200_server/build-linux.sh             -> tools/rsr200_server/out/rsr200_server
#   sudo tools/rsr200_server/build-linux.sh --install
#       also copies it to /usr/local/bin and the udev rule to /etc/udev/rules.d
set -e
here=$(cd "$(dirname "$0")" && pwd)
build="$here/work/build-linux"
cmake -S "$here" -B "$build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" -j"$(nproc 2>/dev/null || echo 2)"
mkdir -p "$here/out"
cp "$build/rsr200_server" "$here/out/"
echo "Built $here/out/rsr200_server"

if [ "$1" = "--install" ]; then
    install -m 755 "$build/rsr200_server" /usr/local/bin/rsr200_server
    install -m 644 "$here/60-rsr200.rules" /etc/udev/rules.d/60-rsr200.rules
    udevadm control --reload-rules 2>/dev/null || true
    echo "Installed /usr/local/bin/rsr200_server and /etc/udev/rules.d/60-rsr200.rules; replug the RSR200."
    if ! ldconfig -p 2>/dev/null | grep -q libftd3xx.so; then
        echo "Still needed: libftd3xx.so from FTDI's D3XX for Linux in /usr/local/lib (then: sudo ldconfig)."
    fi
fi
