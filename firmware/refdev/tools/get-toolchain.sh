#!/bin/sh
# Download the pinned xPack riscv-none-elf-gcc (Linux x64) into $DEST (default
# ~/.cache/xpack-riscv), check its SHA-256 and print the bin directory.
# Used by CI (.github/workflows/ci.yml, job refdev) and on the bench machine:
#   export PATH="$(firmware/refdev/tools/get-toolchain.sh):$PATH"
#   make -C firmware/refdev
set -eu
V=14.2.0-3
SHA256=f574415b63f12b09bdd3475223ab492a465d23810646c90c13a4c3b676c83503
DEST=${DEST:-$HOME/.cache/xpack-riscv}
DIR=$DEST/xpack-riscv-none-elf-gcc-$V
F=xpack-riscv-none-elf-gcc-$V-linux-x64.tar.gz
if [ ! -x "$DIR/bin/riscv-none-elf-gcc" ]; then
    mkdir -p "$DEST"
    curl -fsSL -o "$DEST/$F" "https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases/download/v$V/$F"
    echo "$SHA256  $DEST/$F" | sha256sum -c - >&2
    tar -xzf "$DEST/$F" -C "$DEST"
    rm -f "$DEST/$F"
fi
echo "$DIR/bin"
