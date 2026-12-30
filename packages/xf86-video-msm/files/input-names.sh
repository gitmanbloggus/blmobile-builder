#!/bin/sh
# rc.local.d hook from xf86-video-msm: stable names for the input devices
# (/dev/input/touchscreen, keypad, trackball, keys) that xorg.conf uses.
# blmobile has no udev, and the event numbers are only probe order: the
# 2.6.32 trout kernel lists touchscreen, trackball, keypad; mainline
# keypad, trackball, touchscreen, gpio-keys. Matched by name, for both:
#   2.6.32: synaptics-rmi-touchscreen, trout-nav, trout-keypad[-*]
#   mainline: Synaptics RMI touchscreen, GPIO trackball, keypad, gpio-keys
[ -r /proc/bus/input/devices ] || exit 0
# through cat: ash's read polls first, and this file's poll only fires
# when the device list changes, so reading it directly blocks forever
name=""
cat /proc/bus/input/devices | while IFS= read -r line; do
	case "$line" in
	N:\ Name=*)
		name="${line#N: Name=\"}"
		name="${name%\"}"
		;;
	H:\ Handlers=*)
		ev=""
		for h in ${line#H: Handlers=}; do
			case "$h" in event*) ev="$h" ;; esac
		done
		[ -n "$ev" ] || continue
		link=""
		case "$(echo "$name" | tr 'A-Z' 'a-z')" in
		*touch*|*key08*) link=touchscreen ;;
		*keypad*|*adp5588*) link=keypad ;;
		*trackball* | *-nav*) link=trackball ;;
		gpio-keys) link=keys ;;
		esac
		[ -n "$link" ] && ln -sfn "$ev" "/dev/input/$link"
		;;
	esac
done
ls -l /dev/input/ | grep -- '->' > /tmp/input-names.status 2>&1
