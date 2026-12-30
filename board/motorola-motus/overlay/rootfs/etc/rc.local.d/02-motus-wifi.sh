#!/bin/sh
# Bring up the BCM4325 SDIO WiFi side once the rootfs (and its firmware)
# is available. The module's crystal is 38.4 MHz (nvram.txt); ssb needs
# to know before b43 probes the chip. Wait for the driver to register
# wlan0; forcing an SDIO rebind here can stall the MMC host.
LOG=/var/log/motus-wifi.log
mkdir -p /var/log
: > "$LOG"

(
	log() { echo "$*" >> "$LOG"; }
	echo "--- $(date -u 2>/dev/null || echo boot) ---" >> "$LOG"
	# BusyBox modprobe inserts the target before its deps on first pass.
	for m in ssb cfg80211 mac80211 b43; do
		if [ "$m" = ssb ]; then
			modprobe ssb xtalfreq=38400 2>>"$LOG" || \
				modprobe ssb xtalfreq=38400 2>>"$LOG"
		else
			modprobe "$m" 2>>"$LOG" || modprobe "$m" 2>>"$LOG"
		fi
	done
	i=0
	while [ "$i" -lt 10 ] && [ ! -e /sys/class/net/wlan0 ]; do
		i=$((i + 1))
		sleep 1
	done
	if [ ! -e /sys/class/net/wlan0 ]; then
		log "wlan0 did not appear"
	elif ip link set wlan0 up 2>>"$LOG"; then
		if [ -e /sys/class/net/wlan0/address ]; then
			log "wlan0 address $(cat /sys/class/net/wlan0/address)"
		fi
		# Optional user configuration; no credentials are shipped.
		if [ -x /usr/sbin/wpa_supplicant ] &&
		   [ -f /etc/wpa_supplicant.conf ]; then
			/usr/sbin/wpa_supplicant -B -Dnl80211 -iwlan0 \
				-c /etc/wpa_supplicant.conf \
				-f /var/log/wpa_supplicant.log 2>>"$LOG"
			if command -v udhcpc >/dev/null 2>&1; then
				udhcpc -b -i wlan0 -p /run/udhcpc.wlan0.pid \
					>>"$LOG" 2>&1 || true
			fi
		fi
	else
		log "wlan0 did not come up"
	fi
	echo "--- modules ---" >> "$LOG"
	lsmod 2>/dev/null | grep -E '^(b43|ssb|bcma|mac80211|cfg80211) ' >> "$LOG" || true
	echo "--- interfaces ---" >> "$LOG"
	ls /sys/class/ieee80211 /sys/class/net >> "$LOG" 2>&1 || true
	echo "--- dmesg tail ---" >> "$LOG"
	dmesg 2>/dev/null | tail -n 60 >> "$LOG"
) </dev/null >/dev/null 2>&1 &
