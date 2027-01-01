#!/bin/sh
# Builds a static musl 1.2.5 for armhf. Usage: fetch-musl.sh <install dir>
# The small test programs use it instead of glibc: each one then takes about 150 KiB less in the kernel image.
set -eu
mkdir -p "$1"; O=$(cd "$1" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
git clone -q --depth 1 -b v1.2.5 https://github.com/kraj/musl "$T/musl"; cd "$T/musl"
CC=${CROSS_COMPILE:-arm-linux-gnueabihf-}gcc ./configure --target=arm-linux-gnueabihf --disable-shared --prefix="$O" \
 CFLAGS="-Os -march=armv7-a -mfpu=vfpv3-d16" > "$T/log" 2>&1 && make -j"$(nproc)" install >> "$T/log" 2>&1 || { tail -20 "$T/log"; exit 1; }
