#!/bin/sh
# build.sh <zImage-dtb> <out dir>: rec61.img for the recovery partition
set -eu
H=$(cd "$(dirname "$0")" && pwd); Z=$1; O=$2; X=${CROSS_COMPILE:-arm-linux-gnueabihf-}; mkdir -p "$O"
${X}gcc -march=armv7-a+fp -mgeneral-regs-only -marm -Os -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -no-pie -fno-tree-loop-distribute-patterns -Wall -nostdlib -Wl,-Ttext=0x60408000 -Wl,--build-id=none -o "$O/prep.elf" "$H/prep.S" "$H/prep.c"
${X}objcopy -O binary "$O/prep.elf" "$O/prep.bin"
[ "$(wc -c < "$O/prep.bin")" -le 4096 ] || { echo "prep.bin is over 4 KiB"; exit 1; }
cp "$O/prep.bin" "$O/kernel"; truncate -s 4096 "$O/kernel"; cat "$Z" >> "$O/kernel"
python3 "$H/mkrecovery.py" "$O/kernel" "$O/rec61.img"; rm "$O/kernel"
