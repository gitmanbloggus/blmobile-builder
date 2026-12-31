#!/bin/sh
# Bring up the Dream's TI BRF6300 Bluetooth serdev (hci0) without delaying boot.
LOG=/var/log/bluetooth-boot.log
mkdir -p /var/log
(
	echo "--- $(date -u 2>/dev/null || echo boot) ---" >> "$LOG"
	if [ ! -e /sys/class/bluetooth/hci0 ]; then
		for module in bluetooth hci_uart; do
			modprobe "$module" 2>>"$LOG" || modprobe "$module" 2>>"$LOG"
		done
	fi
	i=0
	while [ ! -e /sys/class/bluetooth/hci0 ] && [ "$i" -lt 10 ]; do
		i=$((i + 1)); sleep 1
	done
	if [ -e /sys/class/bluetooth/hci0 ]; then
		echo "hci0 present" >> "$LOG"
	else
		echo "hci0 did not appear" >> "$LOG"
	fi
	dmesg 2>/dev/null | grep -iE 'Bluetooth|hci|btbcm|ti-connectivity' | tail -n 20 >> "$LOG" || true
) </dev/null >/dev/null 2>&1 &
