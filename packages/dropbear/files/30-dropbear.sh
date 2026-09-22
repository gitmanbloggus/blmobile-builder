#!/bin/sh
# rc.local.d hook from dropbear: SSH daemon for usb0 access.
# -R generates host keys on first boot (needs /dev/urandom: bl-init
# creates it statically). Root password is "toor" (dev default;
# change it); authorized_keys is also seeded
# at image build time (see mkrootfs.sh SSH_PUBKEY); password is locked.
# Diagnostics go to /var/log/dropbear-boot.log (PERSISTENT on SD) as well
# as /tmp — headless boots are debugged via host SD mount.
LOG=/var/log/dropbear-boot.log
mkdir -p /etc/dropbear /var/log
{
	echo "--- $(date -u 2>/dev/null || echo boot) ---"
	ls -la /root/.ssh/ 2>&1
	head -c 120 /root/.ssh/authorized_keys 2>&1; echo
} >> "$LOG" 2>&1
mkdir -p /etc/dropbear
if dropbear -R -p 22 >> "$LOG" 2>&1; then
	echo "dropbear: listening on :22" > /tmp/dropbear.status
	echo "listening on :22" >> "$LOG"
else
	echo "dropbear: failed to start" > /tmp/dropbear.status
	echo "FAILED to start" >> "$LOG"
fi
