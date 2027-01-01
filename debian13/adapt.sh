#!/bin/sh
# adapt.sh <root of Debian 8> <root of Debian 13>: takes the settings of the tablet over, on the tablet itself.
# Plain file work only: programs of Debian 13 cannot run on the 3.0 kernel. Prints no secrets.
set -eu
O=${1%/}; N=${2%/}; umask 022
[ -s "$N/etc/inittab" ] && [ -x "$N/usr/sbin/init" ] || { echo "STOP: no Debian 13 in $N"; exit 1; }
echo r104d13 > "$N/etc/hostname"; printf '127.0.0.1 localhost\n127.0.1.1 r104d13\n' > "$N/etc/hosts"
cp "$O/etc/network/interfaces" "$N/etc/network/interfaces"
cp "$O/etc/resolv.conf" "$N/etc/resolv.conf" 2>/dev/null || true
mkdir -p "$N/etc/wpa_supplicant" "$N/root/.ssh" "$N/etc/ssh/sshd_config.d"; chmod 700 "$N/root/.ssh"
# udev of Debian 13 renames a USB adapter to wlx<MAC>, /etc/network/interfaces waits for wlan0 (seen on the tablet)
mkdir -p "$N/etc/udev/rules.d"; ln -sf /dev/null "$N/etc/udev/rules.d/80-net-setup-link.rules"
echo 'deb http://security.debian.org/debian-security trixie-security main' > "$N/etc/apt/sources.list.d/security.list"
# A copy made with the owner's rights only, from the first byte on
umask 077
[ ! -f "$O/etc/wpa_supplicant/wpa_supplicant.conf" ] || cat "$O/etc/wpa_supplicant/wpa_supplicant.conf" > "$N/etc/wpa_supplicant/wpa_supplicant.conf"
for k in rsa ecdsa ed25519; do
	f=etc/ssh/ssh_host_${k}_key; [ ! -f "$O/$f" ] || { cat "$O/$f" > "$N/$f"; cp "$O/$f.pub" "$N/$f.pub"; chmod 644 "$N/$f.pub"; }
done
[ ! -f "$O/root/.ssh/authorized_keys" ] || cat "$O/root/.ssh/authorized_keys" > "$N/root/.ssh/authorized_keys"
# The password of root stays the same
l=$(grep '^root:' "$O/etc/shadow"); { printf '%s\n' "$l"; grep -v '^root:' "$N/etc/shadow"; } > "$N/etc/shadow.new"
cat "$N/etc/shadow.new" > "$N/etc/shadow"; rm "$N/etc/shadow.new"
umask 022
grep -hi '^PermitRootLogin' "$O/etc/ssh/sshd_config" > "$N/etc/ssh/sshd_config.d/r104.conf" || true
echo "settings taken over, Debian $(cat "$N/etc/debian_version")"
