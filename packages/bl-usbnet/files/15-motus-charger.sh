#!/bin/sh
# Tell the Backflip modem charger about the cable. The driver requires a
# valid gauge reading and a modem RPC service; retry until both are ready.
# A powered UDC alone cannot identify a wall supply.
grep -aq 'motorola,motus' /proc/device-tree/compatible 2>/dev/null || exit 0
cable=/sys/devices/platform/charger/cable
log=/var/log/motus-charger.log
allow_wall=no
read -r cmdline < /proc/cmdline
case " $cmdline " in
	*" motus.wall_charger=1 "*) allow_wall=yes ;;
esac
# Mainline init can leave the SD root read-only; its module log dir is tmpfs.
if ! ( : > "$log" ) 2>/dev/null; then
	log=/lib/modules/initramfs/motus-charger.log
	if ! ( : > "$log" ) 2>/dev/null; then
		log=/dev/null
	fi
fi
(
	echo "monitoring USB cable (wall test: $allow_wall)"
	wall=0
	last_status=
	while :; do
		read -r up rest < /proc/uptime
		set -- /sys/class/udc/*/state
		state=unavailable
		if [ "$#" -eq 1 ] && [ -r "$1" ]; then
			read -r state < "$1" || state=unavailable
		fi
		request=none
		note=
		case "$state" in
		powered)
			if [ "$allow_wall" = yes ]; then
				[ "$wall" -lt 2 ] && wall=$((wall + 1))
				[ "$wall" -ge 2 ] && request=wall
			fi
			;;
		configured)
			wall=0
			if [ "$(cat /sys/module/g_cdc/parameters/max_power 2>/dev/null)" = 500 ]; then
				request=usb
			else
				note=" (g_cdc has no 500 mA configuration)"
			fi
			;;
		*)
			wall=0
			;;
		esac
		if [ ! -w "$cable" ]; then
			result="charger cable attribute unavailable"
		elif (printf '%s\n' "$request" > "$cable") 2>/dev/null; then
			result="request accepted"
		else
			result="request failed; retrying"
		fi
		status="UDC=$state cable=$request: $result$note"
		if [ "$status" != "$last_status" ]; then
			echo "$up: $status"
			last_status=$status
		fi
		sleep 5
	done
) >"$log" 2>&1 </dev/null &
