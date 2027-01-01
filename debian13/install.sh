#!/bin/sh
# Puts Debian 13 into /trixie on the SD card, next to the Debian 8 that runs on the 3.0 kernel. Nothing else is changed.
# Usage: TABLET=root@<address> sh install.sh install | mark once|always [ram] | unmark | remove
#   install  copy out/trixie-base.tar.gz to the card and take over the settings of Debian 8 (adapt.sh)
#   mark     what a stage 13 kernel starts next; "ram" keeps the changes in RAM. Without a mark it starts Debian 8
# SSH_OPTS adds options for ssh, for example "-i key".
set -eu
D=$(cd "$(dirname "$0")" && pwd); T=$D/out/trixie-base.tar.gz; : "${TABLET:?set TABLET=root@<address>}"
r() { ssh ${SSH_OPTS:-} "$TABLET" "$@"; }		# SSH_OPTS is split on purpose
case ${1:-} in
install)
	case $(r 'uname -r') in 3.0.36+) ;; *) echo "STOP: start 3.0 first"; exit 1 ;; esac
	r '[ ! -e /trixie ] && [ $(df -Pm / | tail -1 | tr -s " " | cut -d" " -f4) -gt 2000 ]' || { echo "STOP: /trixie exists or the card is full"; exit 1; }
	if command -v sha256sum >/dev/null; then S=$(sha256sum "$T"); else S=$(shasum -a 256 "$T"); fi; S=${S%% *}
	# Into a working name first: a broken transfer never looks like a ready system
	r 'mkdir /trixie.new && cat > /trixie.new.tgz' < "$T"
	r "echo '$S  /trixie.new.tgz' | sha256sum -c && tar xpzf /trixie.new.tgz --numeric-owner -C /trixie.new && rm /trixie.new.tgz"
	r 'cat > /tmp/adapt.sh && sh /tmp/adapt.sh / /trixie.new && sync && mv /trixie.new /trixie && sync && rm /tmp/adapt.sh; ls -l /trixie | head -30; df -h / | tail -1' < "$D/adapt.sh" ;;
mark) case "${2:-} ${3:-}" in "once "|"always "|"once ram"|"always ram") ;; *) sed -n 3p "$0"; exit 1 ;; esac
	r "[ -x /trixie/usr/sbin/init ] && echo '$2 ${3:-}' > /trixie/.r104-next && sync && cat /trixie/.r104-next" ;;
unmark) r 'rm -f /trixie/.r104-next; sync' ;;
remove) r 'rm -rf /trixie /trixie.new /trixie.new.tgz; sync; df -h / | tail -1' ;;
*) sed -n 3,6p "$0"; exit 1 ;;
esac
