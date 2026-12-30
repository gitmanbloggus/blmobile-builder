#!/bin/sh
# rc.local.d hook from thymewm: start the ThymeWM direct-fbdev shell.
# Uses stable /dev/input links made by 05-input-names.sh when present,
# else the Backflip mainline order (event0 keypad/adp5588, event1 key08
# touchscreen). Log goes to /var/log/thymewm.log (persistent on SD).
[ -x /usr/bin/thymewm ] || exit 0
LOG=/var/log/thymewm.log
mkdir -p /var/log
i=0
while [ ! -e /dev/fb0 ] && [ "$i" -lt 10 ]; do
	sleep 1
	i=$((i + 1))
done
[ -e /dev/fb0 ] || {
	echo "thymewm: no /dev/fb0" > /tmp/thymewm.status
	exit 0
}
touch=/dev/input/touchscreen
keys=/dev/input/keypad
i=0
while { [ ! -e "$touch" ] || [ ! -e "$keys" ]; } && [ "$i" -lt 10 ]; do
	sleep 1
	i=$((i + 1))
done
[ -e "$touch" ] || touch=/dev/input/event1
[ -e "$keys" ] || keys=/dev/input/event0
# modprobe i2c-dev so --fb-rotate auto can read the LIS331DLH
modprobe i2c-dev 2>/dev/null || true
# Detach from rc.local's controlling shell; ThymeWM claims the VT/fbcon.
setsid /usr/bin/thymewm --fbdev /dev/fb0 \
	--fb-touch "$touch" --fb-keys "$keys" --fb-rotate auto \
	</dev/null >>"$LOG" 2>&1 &
echo "thymewm: launched fb0 touch=$touch keys=$keys" > /tmp/thymewm.status
