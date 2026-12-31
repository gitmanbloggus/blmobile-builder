#!/bin/sh
# HTC Dream mainline WiFi bring-up (TI wl1251 on SDC1).
# The mainline kernel ships wl1251 as modules and the wifi node in the DT.
# Firmware wl1251-fw.bin is shipped by linux-firmware; the per-device NVS
# calibration (752 bytes) is NOT shipped: put the phone's own copy at
# /lib/firmware/ti-connectivity/wl1251-nvs.bin (or /root/wl1251-nvs.bin).
LOG=/var/log/wifi-boot.log
FW=/lib/firmware/ti-connectivity/wl1251-fw.bin
NVS=/lib/firmware/ti-connectivity/wl1251-nvs.bin
mkdir -p /var/log
if [ ! -d "/lib/modules/$(uname -r)/kernel/drivers/net/wireless/ti/wl1251" ]; then
	exit 0
fi
(
	log() { echo "$*" >> "$LOG"; }
	echo "--- $(date -u 2>/dev/null || echo boot) ---" >> "$LOG"
	if [ ! -f "$NVS" ] && [ -f /root/wl1251-nvs.bin ]; then
		cp /root/wl1251-nvs.bin "$NVS"
	fi
	if [ ! -f "$FW" ]; then
		log "missing firmware $FW"
		exit 0
	fi
	if [ ! -f "$NVS" ]; then
		log "missing NVS $NVS (copy 752-byte wl1251-nvs.bin from the phone)"
		exit 0
	fi
	# BusyBox modprobe inserts targets before deps: load in dependency order,
	# retry once in case registration is asynchronous.
	for m in cfg80211 mac80211 wl1251 wl1251_sdio; do
		modprobe "$m" 2>>"$LOG" || modprobe "$m" 2>>"$LOG"
	done
	i=0
	while [ "$i" -lt 15 ] && [ ! -e /sys/class/net/wlan0 ]; do
		i=$((i + 1))
		sleep 1
	done
	if [ ! -e /sys/class/net/wlan0 ]; then
		log "wlan0 did not appear"
	elif ip link set wlan0 up 2>>"$LOG"; then
		log "wlan0 up $(cat /sys/class/net/wlan0/address 2>/dev/null)"
		if [ -x /usr/sbin/wpa_supplicant ] &&
		   [ -f /etc/wpa_supplicant.conf ]; then
			/usr/sbin/wpa_supplicant -B -Dnl80211 -iwlan0 \
				-c /etc/wpa_supplicant.conf \
				-f /var/log/wpa_supplicant.log 2>>"$LOG"
			if command -v udhcpc >/dev/null 2>&1; then
				udhcpc -b -i wlan0 -p /run/udhcpc.wlan0.pid \
					-s /etc/udhcpc.script \
					>>"$LOG" 2>&1 || true
			fi
		fi
	else
		log "wlan0 did not come up"
	fi
	echo "--- modules ---" >> "$LOG"
	lsmod 2>/dev/null | grep -E '^(wl1251|wl1251_sdio|mac80211|cfg80211) ' >> "$LOG" || true
	echo "--- dmesg tail ---" >> "$LOG"
	dmesg 2>/dev/null | tail -n 60 >> "$LOG"
) </dev/null >/dev/null 2>&1 &
