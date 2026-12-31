#!/bin/sh
# Builds the test programs, the kernel and zImage-dtb for the GoClever R104. Writes only inside <out dir>.
# Usage: [STAGE=6] build.sh <linux-6.1.197 tree with the patches applied> <static armhf busybox> <out dir>
# Stages 0-6 and "power" add one part at a time, see docs/building.md.
set -eu
STAGE=${STAGE:-6}
SRC=$(realpath "$1"); BB=$(realpath "$2"); mkdir -p "$3"; OUT=$(realpath "$3")
HERE=$(cd "$(dirname "$0")" && pwd)
export ARCH=arm CROSS_COMPILE=${CROSS_COMPILE:-arm-linux-gnueabihf-}
export LOCALVERSION=
# test programs of the initramfs: camera without libc (it also runs on the factory 3.0 kernel), the others static
${CROSS_COMPILE}gcc -O2 -marm -march=armv7-a -mfpu=neon -Wall -ffreestanding -fno-stack-protector -fno-tree-loop-distribute-patterns \
 -U_TIME_BITS -U_FILE_OFFSET_BITS -nostdlib -static -fno-pic -no-pie -s "$HERE/r104-cam.c" -lgcc -o "$OUT/r104-cam-armhf"
for t in touch nand; do ${CROSS_COMPILE}gcc -Os -static -Wall -s -D_LARGEFILE64_SOURCE -D_GNU_SOURCE -o "$OUT/r104-$t-armhf" "$HERE/r104-$t.c"; done
INIT=init; [ "$STAGE" = 0 ] || INIT=init-stage$STAGE
export KBUILD_BUILD_USER=r104 KBUILD_BUILD_HOST=stage$STAGE KBUILD_BUILD_VERSION=1
export KBUILD_BUILD_TIMESTAMP="2026-12-30 00:00:00 UTC" SOURCE_DATE_EPOCH=1798588800
sed -e "s|@BUSYBOX@|$BB|" -e "s|@INIT@|$HERE/initramfs/$INIT|" "$HERE/initramfs/initramfs.list" > "$OUT/initramfs.list"
X="$HERE/initramfs/initramfs-stage$STAGE.list"
[ ! -e "$X" ] || sed -e "s|@HERE@|$HERE/initramfs|" -e "s|@OUT@|$OUT|" "$X" >> "$OUT/initramfs.list"
CFG="$SRC/arch/arm/configs/rk2928_r104_stage$STAGE.config"
sed "s|^CONFIG_INITRAMFS_SOURCE=.*|CONFIG_INITRAMFS_SOURCE=\"$OUT/initramfs.list\"|; s|^CONFIG_EXTRA_FIRMWARE_DIR=.*|CONFIG_EXTRA_FIRMWARE_DIR=\"$HERE/firmware\"|" "$CFG" > "$OUT/allconfig"
[ -z "${EXTRA_CONFIG:-}" ] || cat "$EXTRA_CONFIG" >> "$OUT/allconfig"
make -s -C "$SRC" O="$OUT/obj" KCONFIG_ALLCONFIG="$OUT/allconfig" allnoconfig
# Every line of the fragment must survive Kconfig.
bad=0
while read -r l; do
  case $l in
    CONFIG_*) grep -qxF -- "$l" "$OUT/obj/.config" || { echo "LOST: $l"; bad=1; } ;;
    "# CONFIG_"*" is not set") s=${l#\# }; s=${s%% *}; ! grep -q "^$s=" "$OUT/obj/.config" || { echo "STILL ON: $s"; bad=1; } ;;
  esac
done < "$OUT/allconfig"
[ $bad = 0 ] || exit 1
make -C "$SRC" O="$OUT/obj" -j"$(nproc)" W=1 rk2928-goclever-r104.dtb > "$OUT/dtb.log" 2>&1 || { cat "$OUT/dtb.log"; exit 1; }
cat "$OUT/dtb.log"
make -C "$SRC" O="$OUT/obj" -j"$(nproc)" zImage > "$OUT/build.log" 2>&1 || { tail -40 "$OUT/build.log"; exit 1; }
grep -iE 'warning|error' "$OUT/build.log" || echo "no compiler warnings"
cp "$OUT/obj/arch/arm/boot/zImage" "$OUT/obj/arch/arm/boot/dts/rk2928-goclever-r104.dtb" "$OUT/"
cp "$OUT/obj/.config" "$OUT/config-final"
cat "$OUT/zImage" "$OUT/rk2928-goclever-r104.dtb" > "$OUT/zImage-dtb"
cp "$OUT/obj/System.map" "$OUT/"
