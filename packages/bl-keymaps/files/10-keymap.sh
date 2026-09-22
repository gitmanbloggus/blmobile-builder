#!/bin/sh
# rc.local.d hook from bl-keymaps: load the board console keymap.
# Prefers busybox loadkmap (binary map); falls back to kbd loadkeys.
# Add boards here as maps land in /etc/console/maps/.
# Result (loaded:<map> / missing:<tool>) goes to /tmp/keymap.status
# so a blind boot can report what happened via SSH later.
board=""
if grep -qi "hardware.*:.*trout" /proc/cpuinfo 2>/dev/null; then
	board="trout"
fi
if [ -z "$board" ]; then
	echo "skipped:no-board" > /tmp/keymap.status
	exit 0
fi
if [ -f "/etc/console/maps/$board.bmap" ] && command -v loadkmap >/dev/null 2>&1; then
	if loadkmap < "/etc/console/maps/$board.bmap" 2>/dev/null; then
		echo "loaded:$board(loadkmap)" > /tmp/keymap.status
	else
		echo "failed:$board(loadkmap)" > /tmp/keymap.status
	fi
elif [ -f "/etc/console/maps/$board.kmap" ] && command -v loadkeys >/dev/null 2>&1; then
	if loadkeys "/etc/console/maps/$board.kmap" 2>/dev/null; then
		echo "loaded:$board(loadkeys)" > /tmp/keymap.status
	else
		echo "failed:$board(loadkeys)" > /tmp/keymap.status
	fi
else
	echo "missing:loader" > /tmp/keymap.status
fi
