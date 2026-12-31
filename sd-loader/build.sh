#!/bin/sh
# build.sh <out dir>: loader.bin
set -eu
H=$(cd "$(dirname "$0")" && pwd); O=$1; mkdir -p "$O"; X=${CROSS_COMPILE:-arm-linux-gnueabihf-}
${X}gcc -march=armv7-a+fp -mgeneral-regs-only -marm -Os -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -no-pie -fno-tree-loop-distribute-patterns -Wall -nostdlib -Wl,-T,"$H/loader.ld" -Wl,--build-id=none -o "$O/loader.elf" "$H/start.S" "$H/loader.c"
${X}objcopy -O binary "$O/loader.elf" "$O/loader.bin"; ls -l "$O/loader.bin"
