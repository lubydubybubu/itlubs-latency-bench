#!/bin/sh
# Build the xlat-itlubs-auto firmware: XLAT v1.4.0 + firmware/patches/xlat-itlubs-auto.patch
# + firmware/xlat-auto/src/*.
#   firmware/xlat-auto/build.sh [work-dir]      (default: ./xlat-auto-build)
# Needs git, cmake, make, gcc-arm-none-eabi + newlib. Output: <work-dir>/out/xlat-itlubs-auto.{bin,hex,elf}
set -eu
here=$(cd "$(dirname "$0")" && pwd)
work=${1:-xlat-auto-build}
mkdir -p "$work"
work=$(cd "$work" && pwd)
if [ ! -d "$work/upstream" ]; then
    git clone --branch v1.4.0 --depth 1 https://github.com/teamfinalmouse/xlat.git "$work/upstream"
fi
cd "$work/upstream"
git checkout -q -- . && git clean -qfd src
git apply "$here/../patches/xlat-itlubs-auto.patch"
cp "$here"/src/xa_core.c "$here"/src/xa_core.h "$here"/src/xa_hw.c "$here"/src/xa_hw.h src/
rm -rf build && mkdir build && cd build
cmake .. -DCMAKE_TOOLCHAIN_FILE=arm-none-eabi.cmake -DCMAKE_BUILD_TYPE=Release
make -j"$(nproc 2>/dev/null || echo 2)"
arm-none-eabi-size xlat.elf
mkdir -p "$work/out"
for ext in bin hex elf; do cp "xlat.$ext" "$work/out/xlat-itlubs-auto.$ext"; done
(cd "$work/out" && sha256sum xlat-itlubs-auto.bin xlat-itlubs-auto.hex > SHA256SUMS)
echo "built: $work/out"
