#!/bin/sh
# to-nand check | to-nand copy YES | to-nand finish YES : Debian 13 from the card into the NAND volume "debian" (blocks 640-3827).
# Runs on the tablet under Linux 6.1. copy ERASES everything in the volume. The card is only read.
# The file .r104-complete in the root of the copy is written last, after the comparison: no file, no start from the NAND.
set -eu
T=/run/r104-nand; L=$T/log; SRC=$T/src; DST=$T/dst; H=/r104
die() { echo "TO-NAND: STOP: $*"; cd /; umount "$DST" 2>/dev/null || :; umount "$SRC" 2>/dev/null || :; exit 1; }
say() { echo "TO-NAND: $*"; }
mkdir -p "$SRC" "$DST"
case "$(uname -r)" in 6.1.*) ;; *) die "this needs Linux 6.1" ;; esac
grep -q '"debian"' /proc/mtd || die "this kernel has no area for Debian"
grep -q ' / ubifs ' /proc/mounts && die "the running system is the one in the NAND"
grep -q '^ubi0:debian ' /proc/mounts && die "the volume is mounted"
# Without the files that the start lays over Debian: a bind mount of the root shows what is below them
if [ -x /trixie/usr/sbin/init ]; then mount --bind /trixie "$SRC"; else mount --bind / "$SRC"; fi
case "$(cat "$SRC/etc/debian_version")" in 13*|trixie*) ;; *) die "no Debian 13 on the card" ;; esac
grep ' / ' /proc/mounts | grep -q '^overlay' && [ ! -d /trixie/etc ] && die "the changes of this start are in RAM, start without ram"
used=$(du -smx "$SRC" | cut -f1); say "Debian $(cat "$SRC/etc/debian_version"), $used MiB"
[ "$used" -lt 2400 ] || die "too much for the volume"
case "${1:-}" in copy|finish) ;; *) false ;; esac && [ "${2:-}" = YES ] || { "$H/ubi" info; umount "$SRC"; say "nothing written. to-nand copy YES erases the area and copies"; exit 0; }
# Left out: the mark of the card, what is in /tmp and /run, downloaded packages
list() { (cd "$1"; find . -xdev \( -path ./.r104-next -o -path ./.r104-complete -o -path ./lost+found -o -path './tmp/*' -o -path './run/*' -o -path './var/cache/apt/archives/*.deb' \) -prune -o "$2" "$3" -print0 | sort -z); }
if [ "$1" = copy ]; then
"$H/nand-guard" save $T/guard
"$H/ubi" detach > /dev/null 2>&1 || :
"$H/ubi" format YES; "$H/ubi" attach; "$H/ubi" mkvol
mount -t ubifs -o noatime ubi0:debian "$DST"
list "$SRC" -name '*' > $T/names
a=$(cut -d. -f1 /proc/uptime)
tar -C "$SRC" --null --no-recursion -T $T/names --numeric-owner --xattrs -cf - 2> $T/tar1 | tar -C "$DST" --numeric-owner --xattrs -xpf - 2> $T/tar2 || die "tar: $(cat $T/tar1 $T/tar2 | head -5)"
[ ! -s $T/tar1 ] || { say "tar says:"; head -5 $T/tar1; }
sync; say "copied in $(($(cut -d. -f1 /proc/uptime) - a)) s"
umount "$DST"; mount -t ubifs -o noatime ubi0:debian "$DST"
else # finish: compares a copy that is there already, erases nothing; names and guard of the copy run are in $T
[ -s $T/guard ] && [ -s $T/names ] || die "no copy run in this start"
[ -e /sys/class/ubi/ubi0 ] || "$H/ubi" attach
mount -t ubifs -o noatime ubi0:debian "$DST"; fi
# Files that the running system writes meanwhile may differ, they are named
meta() { (cd "$1"; xargs -0 stat -c '%n|%F|%a|%u:%g|%N|%Y' < $T/names | sed 's/^\(.*|directory|.*\)|[0-9]*$/\1/; s/|symbolic link|[0-7]*|/|symbolic link||/'); }
sums() { (cd "$1"; list "$1" -type f | xargs -0 sha256sum); }
meta "$SRC" > $T/m1; meta "$DST" > $T/m2; sums "$SRC" > $T/s1; sums "$DST" > $T/s2
n=$(wc -l < $T/s1); b=$(diff $T/s1 $T/s2 | grep '^[<>]' | sed 's/^[<>] [0-9a-f]*  //' | sort -u); m=$(diff $T/m1 $T/m2 | grep '^[<>]' | sed 's/^[<>] //; s/|.*//' | sort -u)
bad=$(printf '%s\n%s\n' "$b" "$m" | sort -u | grep -v '^$' | grep -Ev '^\./(var/log|var/lib/(urandom|ntpsec|systemd|misc|dhcp)|var/spool|var/mail|root/\.bash_history|etc/(adjtime|resolv\.conf|mtab))' || :)
[ -z "$b$m" ] || { say "differ:"; printf '%s\n%s\n' "$b" "$m" | sort -u | head -20; }
[ -z "$bad" ] || die "the copy differs in files that nobody should change now"
say "$n files compared, equal"
"$H/nand-guard" compare $T/guard || die "blocks outside the area changed"
date -u +%Y-%m-%dT%H:%MZ > "$DST/.r104-complete"; sync
df -h "$DST" | tail -1; umount "$DST"; umount "$SRC"; "$H/ubi" detach
say "DONE, the copy is complete"
