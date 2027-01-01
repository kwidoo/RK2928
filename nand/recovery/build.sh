#!/bin/sh
# build.sh <zImage-dtb> <out dir> [boot]: rec61.img for the recovery partition, or with "boot" boot61.img for the
# boot partition: then "volume up" or "back" held at power-on starts the recovery partition instead.
# Do not put a stage 6 or later kernel into recovery: after a panic it asks the loader for recovery again.
set -eu
H=$(cd "$(dirname "$0")" && pwd); Z=$1; O=$2; X=${CROSS_COMPILE:-arm-linux-gnueabihf-}; mkdir -p "$O"
W=0; N=rec61.img; [ "${3:-}" != boot ] || { W=1; N=boot61.img; }
${X}gcc -march=armv7-a+fp -mgeneral-regs-only -marm -Os -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -no-pie -fno-tree-loop-distribute-patterns -Wall -DWAY_BACK=$W -nostdlib -Wl,-Ttext=0x60408000 -Wl,--build-id=none -o "$O/prep.elf" "$H/prep.S" "$H/prep.c"
${X}objcopy -O binary "$O/prep.elf" "$O/prep.bin"
[ "$(wc -c < "$O/prep.bin")" -le 4096 ] || { echo "prep.bin is over 4 KiB"; exit 1; }
cp "$O/prep.bin" "$O/kernel"; truncate -s 4096 "$O/kernel"; cat "$Z" >> "$O/kernel"
python3 "$H/mkrecovery.py" "$O/kernel" "$O/$N"; rm "$O/kernel"
