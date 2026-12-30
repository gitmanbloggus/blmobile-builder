#!/bin/sh
# The BCM4325 is attached by the kernel serdev driver. Power it in the
# background so a slow controller or missing firmware cannot delay boot.
(
	echo "--- $(date -u 2>/dev/null || echo boot) ---"
	if [ ! -e /sys/class/bluetooth/hci0 ]; then
		for module in bluetooth btbcm hci_uart; do
			modprobe "$module" || modprobe "$module"
		done
	fi

	waited=0
	while [ ! -e /sys/class/bluetooth/hci0 ] && [ "$waited" -lt 10 ]; do
		sleep 1
		waited=$((waited + 1))
	done
	if [ ! -e /sys/class/bluetooth/hci0 ]; then
		echo "hci0 did not appear"
	else
		/usr/bin/motus-bt up || echo "could not power hci0 up"
	fi
) </dev/null >/var/log/motus-bluetooth.log 2>&1 &
