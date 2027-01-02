#!/bin/sh
# Builds everything in Docker (debian:bookworm): zImage-dtb, the RAM boot module and, for stage 6 and later,
# the image for the NAND boot partition.
# Sources and objects live in the Docker volume rk2928-linux61, because the kernel tree needs a
# case-sensitive file system (macOS has none by default). Usage: [STAGE=6] [NAND_AREA=yes] docker-build.sh [out dir]
set -eu
D=$(cd "$(dirname "$0")/.." && pwd); O=${1:-$D/out}; mkdir -p "$O"; O=$(cd "$O" && pwd)
docker run --rm -e STAGE="${STAGE:-6}" -e NAND_AREA="${NAND_AREA:-}" -v rk2928-linux61:/w -v "$D":/kit:ro -v "$O":/res debian:bookworm sh -euc '
apt-get update -qq
apt-get install -y -qq --no-install-recommends build-essential gcc-arm-linux-gnueabihf libc6-dev-armhf-cross flex bison libssl-dev bc cpio kmod python3 perl curl ca-certificates patch git make xz-utils zstd rsync >/dev/null
cd /w
[ -f linux.tar.gz ] || { curl -fsSL https://github.com/gregkh/linux/archive/711867e49b17461b56324210dc09b65cd7417bb8.tar.gz -o t.gz && mv t.gz linux.tar.gz; }
rm -rf src out; mkdir src; tar xzf linux.tar.gz -C src --strip-components=1
for p in /kit/patches/*.patch; do patch -s -d src -p1 < "$p"; done
sh /kit/kernel/fetch-busybox.sh /w/busybox
sh /kit/kernel/fetch-musl.sh musl
MUSL=musl sh /kit/kernel/build.sh src busybox out
sh /kit/ram-boot/build.sh out/zImage-dtb out/r104_boot.ko
case $STAGE in 6|7|13) sh /kit/nand/recovery/build.sh out/zImage-dtb out boot ;; esac
for f in zImage zImage-dtb config-final System.map r104_boot.ko boot61.img; do [ ! -e out/$f ] || cp out/$f /res/; done
cp out/*.dtb /res/; cd /res; sha256sum * | tee SHA256SUMS'
