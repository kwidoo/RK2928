#!/bin/sh
# Builds a Debian 13 armhf root with sysvinit in Docker. Writes only into out/ next to this file.
# The result has no passwords, keys or Wi-Fi settings.
# Usage: sh rootfs.sh [base|full]     full adds ffmpeg and v4l-utils
set -eu
D=$(cd "$(dirname "$0")" && pwd); mkdir -p "$D/out"; V=${1:-base}
docker run --rm --privileged -e V="$V" -v "$D/out":/out debian:trixie sh -euc '
apt-get update -qq; apt-get install -y -qq --no-install-recommends mmdebstrap ca-certificates arch-test >/dev/null
arch-test armhf || { echo "STOP: no armhf emulation"; exit 1; }
P=sysvinit-core,sysv-rc,initscripts,insserv,startpar,udev,kmod,procps,util-linux,mount,e2fsprogs,login,passwd,ifupdown,iproute2,iputils-ping,isc-dhcp-client,wpasupplicant,iw,openssh-server,ca-certificates,curl,ntpsec-ntpdate,htop,strace,i2c-tools,less,nano
[ "$V" = base ] || P=$P,ffmpeg,v4l-utils
printf "Package: systemd-sysv systemd\nPin: release *\nPin-Priority: -1\n" > /no-systemd
mmdebstrap --variant=minbase --architectures=armhf --include="$P" \
  --aptopt="Apt::Install-Recommends \"false\"" \
  --setup-hook="mkdir -p \"\$1/etc/apt/preferences.d\"; cp /no-systemd \"\$1/etc/apt/preferences.d/no-systemd\"" \
  --customize-hook="rm -f \"\$1\"/etc/ssh/ssh_host_*; : > \"\$1/etc/machine-id\"" \
  trixie /out/trixie-$V.tar http://deb.debian.org/debian > /out/build-$V.log 2>&1 || { tail -40 /out/build-$V.log; exit 1; }
gzip -kf /out/trixie-$V.tar; ls -l /out; tail -5 /out/build-$V.log; echo ROOTFS-OK'
