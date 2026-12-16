#!/usr/bin/env bash
# Builds the RSR200 SoapySDR module in MSYS2's UCRT64 shell.
#
# OnAir's Windows release brings its own SoapySDR 0.8 (ABI "0.8"). A module
# must be built for the same ABI, so this script first builds SoapySDR 0.8.1
# (same ABI and device interface as 0.8.0) into ./deps, then the module against it.
#
#   1. Install MSYS2 from https://www.msys2.org and open "MSYS2 UCRT64".
#   2. cd to this folder (e.g. cd /c/Users/you/Desktop/SoapyRSR200)
#   3. ./build-msys2.sh
#
# For a program with SoapySDR 0.9 instead: SOAPY_VERSION=0.9.0 ./build-msys2.sh
set -euo pipefail

SOAPY_VERSION="${SOAPY_VERSION:-0.8.1}"
MODULE_NAME="${MODULE_NAME:-rsr200_onair}"

if [ "${MSYSTEM:-}" != "UCRT64" ]; then
    echo "Please run this in the \"MSYS2 UCRT64\" shell (MSYSTEM is '${MSYSTEM:-unset}')." >&2
    exit 1
fi

pacman -S --needed --noconfirm git \
    mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja

here="$(pwd)"
soapy="$here/deps/soapysdr-$SOAPY_VERSION"
if [ ! -f "$soapy/share/cmake/SoapySDR/SoapySDRConfig.cmake" ]; then
    rm -rf deps/src-soapysdr deps/build-soapysdr
    git clone --depth 1 --branch "soapy-sdr-$SOAPY_VERSION" https://github.com/pothosware/SoapySDR deps/src-soapysdr
    cmake -S deps/src-soapysdr -B deps/build-soapysdr -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_INSTALL_PREFIX="$soapy" -DENABLE_PYTHON=OFF -DENABLE_PYTHON3=OFF \
        -DENABLE_TESTS=OFF -DENABLE_DOCS=OFF -DENABLE_APPS=ON
    cmake --build deps/build-soapysdr
    cmake --install deps/build-soapysdr
fi
export PATH="$soapy/bin:$PATH"

rm -rf build
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DRSR200_BUILD_TESTS=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DSoapySDR_DIR="$soapy/share/cmake/SoapySDR" -DRSR200_MODULE_NAME="$MODULE_NAME"
cmake --build build
(cd build && ctest --output-on-failure)

mkdir -p out
rm -f out/librsr200Support.dll "out/$MODULE_NAME.dll"
cp "build/$MODULE_NAME.dll" out/
echo
echo "Built out/$MODULE_NAME.dll for SoapySDR $SOAPY_VERSION."
echo "Test it with the matching SoapySDRUtil:"
echo "  export PATH=\"$soapy/bin:\$PATH\" SOAPY_SDR_PLUGIN_PATH=\"$here/out\""
echo "  SoapySDRUtil --probe=\"driver=rsr200\""
