#!/bin/sh
# QEMU user-mode networking: smc91x appears as eth0. Use the slirp static
# defaults so SSH hostfwd on the host works without a DHCP client hook.
ip link set eth0 up 2>/dev/null || exit 0
ip addr flush dev eth0 2>/dev/null || true
ip addr add 10.0.2.15/24 broadcast 10.0.2.255 dev eth0 2>/dev/null || true
ip route replace default via 10.0.2.2 dev eth0 2>/dev/null || true
printf 'nameserver 10.0.2.3\n' > /etc/resolv.conf
