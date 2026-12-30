#!/bin/sh
# Start the framebuffer loading screen. The ticker is only a rough boot
# progress indicator; hooks can call `bl-splash progress N` for real stages.
/usr/bin/bl-splash start
/usr/bin/bl-splash progress 5
(
	p=5
	while [ "$p" -lt 90 ]; do
		sleep 2
		[ -p /run/bl-splash.fifo ] || exit 0
		p=$((p + 5))
		/usr/bin/bl-splash progress "$p"
	done
) >/dev/null 2>&1 &
