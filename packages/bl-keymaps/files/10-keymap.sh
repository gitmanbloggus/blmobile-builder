#!/bin/sh
# rc.local.d hook from bl-keymaps: load the board console keymap.
# Prefers busybox loadkmap (binary map); falls back to kbd loadkeys.
# Add boards here as maps land in /etc/console/maps/.
# Result (loaded:<map> / missing:<tool>) goes to /tmp/keymap.status
# so a blind boot can report what happened via SSH later.
# Also appended to /var/log/keymap-boot.log (PERSISTENT on SD) so a
# headless boot with dead keys is debuggable via host SD mount.
KLOG=/var/log/keymap-boot.log
mkdir -p /var/log
kl() { echo "$*" >> "$KLOG"; echo "$*" > /tmp/keymap.status; }
board=""
if grep -qi "hardware.*:.*trout" /proc/cpuinfo 2>/dev/null; then
	board="trout"
fi
if [ -z "$board" ]; then
	kl "skipped:no-board"
	exit 0
fi
if [ -f "/etc/console/maps/$board.bmap" ] && command -v loadkmap >/dev/null 2>&1; then
	if loadkmap < "/etc/console/maps/$board.bmap" >>"$KLOG" 2>&1; then
		kl "loaded:$board(loadkmap)"
	else
		kl "failed:$board(loadkmap)"
	fi
elif [ -f "/etc/console/maps/$board.kmap" ] && command -v loadkeys >/dev/null 2>&1; then
	if loadkeys "/etc/console/maps/$board.kmap" 2>/dev/null; then
		kl "loaded:$board(loadkeys)"
	else
		kl "failed:$board(loadkeys)"
	fi
else
	kl "missing:loader"
fi
