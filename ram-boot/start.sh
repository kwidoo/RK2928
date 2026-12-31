#!/bin/sh
# Starts Linux 6.1 once from the RAM of a tablet that runs the factory 3.0 kernel. Nothing is written to the NAND or the SD card.
# Usage: TABLET=root@<address> sh start.sh <r104_boot.ko> check | load | go | cancel
#   check   read only: tablet, kernel, free memory
#   load    copy the module to /tmp (must be a tmpfs) and insmod; the tablet keeps working
#   cancel  rmmod: reboot works as before
#   go      ordinary "reboot"; the module then starts Linux 6.1 once
# SSH_OPTS adds options for ssh, for example "-i key".
set -eu
[ $# = 2 ] && [ -f "$1" ] || { sed -n 2,8p "$0"; exit 1; }
K=$1; : "${TABLET:?set TABLET=root@<address>}"
r() { ssh ${SSH_OPTS:-} "$TABLET" "$@"; }		# SSH_OPTS is split on purpose
if command -v sha256sum >/dev/null; then SUM=$(sha256sum "$K"); else SUM=$(shasum -a 256 "$K"); fi; SUM=${SUM%% *}
check() {
	v=$(r 'uname -r -v; cat /proc/uptime; free -m | sed -n 2p; lsmod'); echo "$v"
	# The module knows this one kernel build only: struct module and vermagic are hard coded.
	case $v in "3.0.36+ #185 PREEMPT"*) ;; *) echo "STOP: other kernel, see docs/ram-boot.md"; exit 1 ;; esac
	r 'grep -q " /tmp tmpfs " /proc/mounts' || { echo "STOP: /tmp is not in RAM"; exit 1; }
}
case $2 in
check) check; echo OK ;;
load)
	check
	r "cat > /tmp/r104_boot.ko" < "$K"
	r "echo '$SUM  /tmp/r104_boot.ko' | sha256sum -c && sync && insmod /tmp/r104_boot.ko; dmesg | grep r104_boot | tail -8" ;;
cancel) r 'rmmod r104_boot; dmesg | grep r104_boot | tail -1; rm -f /tmp/r104_boot.ko' ;;
go)
	r 'grep -q ^r104_boot /proc/modules' || { echo "STOP: module is not loaded"; exit 1; }
	r 'sync; reboot' || true ;;
*) sed -n 2,8p "$0"; exit 1 ;;
esac
