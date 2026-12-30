#!/bin/sh
# Start the screen-orientation daemon. It stays idle (sensor powered down)
# until display :0 exists, then rotates X whenever the phone turns.
[ -c /dev/akm8976_daemon ] || exit 0
[ -e /etc/akm-orient.disable ] && exit 0
setsid /usr/bin/akm-orient -w /tmp/.X11-unix/X0 </dev/null >/dev/null 2>&1 &
