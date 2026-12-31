#!/bin/sh
# Downloads the static armhf busybox that goes into the initramfs. Usage: fetch-busybox.sh <output file>
# It is the unchanged Ubuntu package; its source is https://launchpad.net/ubuntu/+source/busybox/1:1.36.1-6ubuntu3
set -eu
U=http://ports.ubuntu.com/ubuntu-ports/pool/main/b/busybox/busybox-static_1.36.1-6ubuntu3_armhf.deb
S=fdcc7a041fa4c652aa8914bf79559703ea226f8516e63279e85b8a0dfc4aac76
O=$(realpath -m "$1"); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; cd "$T"
curl -fsSL "$U" -o b.deb
echo "$S  b.deb" | sha256sum -c - >&2
ar x b.deb; tar xf data.tar.*
cp "$(find . -name busybox -type f)" "$O"; chmod 755 "$O"
