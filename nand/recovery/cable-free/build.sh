#!/bin/sh
# Usage: build.sh <payload.bin> <output.ko>
set -eu
X=${CROSS_COMPILE:-arm-linux-gnueabihf-}; H=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d)
cp "$1" "$T/zImage-dtb.pad"; n=$(stat -c %s "$1"); truncate -s $(( (n + 3) / 4 * 4 )) "$T/zImage-dtb.pad"
F="-marm -march=armv7-a -mfloat-abi=soft"
${X}gcc $F -O2 -Wall -Wextra -Wno-unused-parameter -ffreestanding -fno-builtin -fno-pic -fno-stack-protector -fno-common -fno-unwind-tables -fno-asynchronous-unwind-tables -mlong-calls -mno-unaligned-access -c "$H/r104_write.c" -o "$T/c.o"
${X}gcc $F -I"$T" -Wa,-I"$T" -c "$H/tramp.S" -o "$T/t.o"
${X}ld -r -EL "$T/c.o" "$T/t.o" -o "$2"
${X}strip --strip-debug "$2"
${X}readelf -r -W "$2" | awk '$3 ~ /^R_ARM/ {print $3}' | sort | uniq -c
${X}nm -u "$2"; ls -l "$2"
