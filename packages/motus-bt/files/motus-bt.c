/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

/* Linux HCI socket ABI, without a dependency on libbluetooth. */
#define BTPROTO_HCI 1
#define HCIDEVUP _IOW('H', 201, int)
#define HCIDEVDOWN _IOW('H', 202, int)
#define HCIGETDEVINFO _IOR('H', 211, int)
#define HCI_UP (1U << 0)
#define HCI_RUNNING (1U << 2)
#define ADAPTER_ID 0

struct hci_dev_info {
	uint16_t dev_id;
	char name[8];
	uint8_t bdaddr[6];
	uint32_t flags;
	uint8_t type;
	uint8_t features[8];
	uint32_t pkt_type;
	uint32_t link_policy;
	uint32_t link_mode;
	uint16_t acl_mtu;
	uint16_t acl_pkts;
	uint16_t sco_mtu;
	uint16_t sco_pkts;
	uint32_t stats[10];
};

int main(int argc, char **argv)
{
	struct hci_dev_info info = { .dev_id = ADAPTER_ID };
	unsigned long request = 0;
	int fd;

	if (argc == 2 && !strcmp(argv[1], "up"))
		request = HCIDEVUP;
	else if (argc == 2 && !strcmp(argv[1], "down"))
		request = HCIDEVDOWN;
	else if (argc != 2 || strcmp(argv[1], "status")) {
		fprintf(stderr, "Usage: %s up|down|status\n", argv[0]);
		return 2;
	}

	fd = socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI);
	if (fd < 0) {
		perror("motus-bt: HCI socket");
		return 1;
	}

	if (request && ioctl(fd, request, (unsigned long)ADAPTER_ID) < 0 &&
	    errno != EALREADY) {
		perror("motus-bt: change hci0 power");
		close(fd);
		return 1;
	}

	if (ioctl(fd, HCIGETDEVINFO, &info) < 0) {
		perror("motus-bt: read hci0 status");
		close(fd);
		return 1;
	}
	close(fd);

	printf("%.8s: %s%s; BD_ADDR %02X:%02X:%02X:%02X:%02X:%02X\n",
	       info.name, info.flags & HCI_UP ? "UP" : "DOWN",
	       info.flags & HCI_RUNNING ? " RUNNING" : "",
	       info.bdaddr[5], info.bdaddr[4], info.bdaddr[3],
	       info.bdaddr[2], info.bdaddr[1], info.bdaddr[0]);
	if (request == HCIDEVUP &&
	    (info.flags & (HCI_UP | HCI_RUNNING)) != (HCI_UP | HCI_RUNNING)) {
		fprintf(stderr, "motus-bt: hci0 did not reach UP RUNNING\n");
		return 1;
	}
	if (request == HCIDEVDOWN && info.flags & HCI_UP) {
		fprintf(stderr, "motus-bt: hci0 is still up\n");
		return 1;
	}
	return 0;
}
