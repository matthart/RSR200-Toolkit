#!/bin/sh
# Native Linux x86_64/aarch64 and macOS arm64 build, no privileged install.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
os=$(uname -s)
arch=$(uname -m)
case "$os:$arch" in
    Linux:x86_64|Linux:aarch64|Darwin:arm64) ;;
    *) echo "Unsupported native host: $os/$arch" >&2; exit 1 ;;
esac
build=${RSR200_BUILD_DIR:-"$root/build-$os-$arch"}
case "$os" in
    Darwin)
        prefix=$(brew --prefix)
        set -- "-DCMAKE_OSX_ARCHITECTURES=arm64" "-DCMAKE_PREFIX_PATH=$prefix" "-DCMAKE_INSTALL_PREFIX=$prefix" "$@" ;;
esac
cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Release \
    -DRSR200_BUILD_TESTS=ON -DRSR200_BUILD_SERVER=ON "$@"
cmake --build "$build" --parallel "${RSR200_JOBS:-2}"
ctest --test-dir "$build" --output-on-failure
echo "Build directory: $build"
echo "Install separately: cmake --install \"$build\""
