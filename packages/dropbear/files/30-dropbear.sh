#!/bin/sh
# rc.local.d hook from dropbear: SSH daemon for usb0 access.
# -R generates host keys on first boot (needs /dev/urandom: bl-init
# creates it statically). Pubkey-only: root's authorized_keys is seeded
# at image build time (see mkrootfs.sh SSH_PUBKEY); password is locked.
mkdir -p /etc/dropbear
if dropbear -R -p 22 2>/dev/null; then
	echo "dropbear: listening on :22" > /tmp/dropbear.status
else
	echo "dropbear: failed to start" > /tmp/dropbear.status
fi
