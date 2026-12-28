#!/bin/sh
# rc.local.d hook from bl-usbnet: USB gadget networking for SSH access.
# Loads g_ether (a module both in the old 2.6.29 trout fragment policy
# and in the vendored 2.6.32 GALOULA modules) and raises usb0
# (192.168.0.202, full-lenny convention so existing host scripts keep
# working). Result to /tmp/usbnet.status.
# g_ether may be a module (=m kernels) or built-in (=y kernels):
# try the load, but decide on the netdev, not on modprobe's exit code.
modprobe g_ether 2>/dev/null || true
i=0
while [ "$i" -lt 10 ]; do
	ip link show usb0 >/dev/null 2>&1 && break
	sleep 1
	i=$((i + 1))
done
if ! ip link show usb0 >/dev/null 2>&1; then
	echo "usbnet: no g_ether (neither module nor built-in)" > /tmp/usbnet.status
	exit 0
fi
ifup usb0 2>/dev/null || {
	ip addr add 192.168.0.202/24 dev usb0 2>/dev/null
	ip link set usb0 up 2>/dev/null
}
# Internet via host (see buildctl enable-internet): default route out usb0
# to the host (.200) + public DNS. Harmless when the host shares nothing.
ip route replace default via 192.168.0.200 dev usb0 2>/dev/null || \
	ip route add default via 192.168.0.200 dev usb0 2>/dev/null || true
if [ ! -s /etc/resolv.conf ]; then
	echo "nameserver 9.9.9.9" > /etc/resolv.conf
fi
echo "usbnet: $(ip -o addr show usb0 2>/dev/null | head -n1)" > /tmp/usbnet.status
