#!/bin/sh
# Builds the test programs, the kernel and zImage-dtb for the GoClever R104. Writes only inside <out dir>.
# Usage: [STAGE=6] build.sh <linux-6.1.197 tree with the patches applied> <static armhf busybox> <out dir>
# The stages add one part at a time, see docs/building.md. Stages 7 and 13 write to the SD card.
# MUSL=<dir made by fetch-musl.sh> makes the image smaller. Without it glibc is used.
set -eu
STAGE=${STAGE:-6}
SRC=$(realpath "$1"); BB=$(realpath "$2"); mkdir -p "$3"; OUT=$(realpath "$3")
HERE=$(cd "$(dirname "$0")" && pwd)
export ARCH=arm CROSS_COMPILE=${CROSS_COMPILE:-arm-linux-gnueabihf-}
export LOCALVERSION=
G=${CROSS_COMPILE}gcc
# test programs of the initramfs: camera and sound without libc (they also run on the factory 3.0 kernel), the others static
for t in cam sound; do $G -O2 -marm -march=armv7-a -mfpu=neon -Wall -ffreestanding -fno-stack-protector -fno-tree-loop-distribute-patterns \
 -U_TIME_BITS -U_FILE_OFFSET_BITS -nostdlib -static -fno-pic -no-pie -s "$HERE/r104-$t.c" -lgcc -o "$OUT/r104-$t-armhf"; done
for t in touch nand kbd ubi nand-guard; do
  if [ -n "${MUSL:-}" ]; then
    M=$(cd "$MUSL" && pwd); K="$OUT/uapi"; mkdir -p "$K"
    for d in linux asm asm-generic mtd; do ln -sfn "${UAPI:-/usr/arm-linux-gnueabihf/include}/$d" "$K/$d"; done
    # __USE_TIME_BITS64: struct input_event of the kernel keeps 32-bit times
    $G -Os -static -nostdinc -nostdlib -isystem "$M/include" -isystem "$($G -print-file-name=include)" -isystem "$K" \
     -D__USE_TIME_BITS64 -D_GNU_SOURCE -D_LARGEFILE64_SOURCE -Wall -march=armv7-a -mfpu=vfpv3-d16 -fno-stack-protector -ffunction-sections -fdata-sections \
     -Wl,--gc-sections -s -o "$OUT/r104-$t-armhf" "$M/lib/crt1.o" "$M/lib/crti.o" "$HERE/r104-$t.c" \
     -Wl,--start-group "$M/lib/libc.a" "$($G -print-libgcc-file-name)" -Wl,--end-group "$M/lib/crtn.o"
  else $G -Os -static -Wall -s -D_LARGEFILE64_SOURCE -D_GNU_SOURCE -o "$OUT/r104-$t-armhf" "$HERE/r104-$t.c"; fi
done
INIT=init; [ "$STAGE" = 0 ] || INIT=init-stage$STAGE
export KBUILD_BUILD_USER=r104 KBUILD_BUILD_HOST=stage$STAGE KBUILD_BUILD_VERSION=1
export KBUILD_BUILD_TIMESTAMP="2026-12-30 00:00:00 UTC" SOURCE_DATE_EPOCH=1798588800
sed -e "s|@BUSYBOX@|$BB|" -e "s|@INIT@|$HERE/initramfs/$INIT|" "$HERE/initramfs/initramfs.list" > "$OUT/initramfs.list"
X="$HERE/initramfs/initramfs-stage$STAGE.list"
[ ! -e "$X" ] || sed -e "s|@HERE@|$HERE/initramfs|" -e "s|@OUT@|$OUT|" "$X" >> "$OUT/initramfs.list"
CFG="$SRC/arch/arm/configs/rk2928_r104_stage$STAGE.config"
# NAND_AREA=yes, stage 13: UBI and UBIFS, and the driver can WRITE the area of the NAND named in the board file. See docs/nand.md.
if [ "${NAND_AREA:-}" = yes ]; then
  [ "$STAGE" = 13 ] || { echo "NAND_AREA needs STAGE=13"; exit 1; }
  EXTRA_CONFIG="$SRC/arch/arm/configs/rk2928_r104_ubi.config"
fi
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
