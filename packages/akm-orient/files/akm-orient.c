/*
 * akm-orient: screen-orientation daemon for the HTC Dream (AK8976A).
 *
 * Reads the raw accelerometer through /dev/akm8976_daemon (no closed akmd
 * needed) and, when the orientation settles on a new value, runs
 *     <hook> normal|left|right|inverted
 * (default hook /etc/akm-orient.hook). With -p it only prints. With -w SOCK it
 * stays idle until SOCK (e.g. /tmp/.X11-unix/X0) exists.
 *
 * Raw layout from ECS_IOCTL_GETDATA (decoded on the phone, 2026-11-12):
 *   b[1]=TMPS  b[2..4]=magnetometer  b[5]=AX  b[6]=AZ  b[7]=AY
 * About 19 counts per g. Rest values (phone flat): AX~179, AY~121, AZ~140.
 * X: + when the phone is turned to landscape with the keyboard side down.
 * Y: + when held upright in portrait.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>

#define AKMIO 0xA1
#define ECS_IOCTL_SET_MODE _IOW(AKMIO, 0x07, short)
#define ECS_IOCTL_GETDATA  _IOR(AKMIO, 0x08, char[32])
#define MODE_MEASURE_SNG 0x10
#define MODE_POWERDOWN   0x03

static int x0 = 179, y0 = 121;      /* zero-g offsets, overridable */
static int thresh = 10;             /* counts (~0.5 g) of in-plane tilt */
static int settle = 3;              /* identical readings before switching */
static volatile sig_atomic_t stop;

static void on_sig(int s) { (void)s; stop = 1; }

static const char *names[] = { "normal", "left", "right", "inverted" };

/* -1 = no decision (flat, or between two orientations) */
static int classify(int ax, int ay)
{
	int dx = ax - x0, dy = ay - y0;
	int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;

	if (adx < thresh && ady < thresh)
		return -1;
	/* hysteresis band: the dominant axis must win clearly */
	if (ady > adx + adx / 2)
		return dy > 0 ? 0 : 3;
	if (adx > ady + ady / 2)
		/* X+ (keyboard side down) needs RandR "left"; confirmed on device */
		return dx > 0 ? 1 : 2;
	return -1;
}

static void run_hook(const char *hook, const char *arg)
{
	pid_t p = fork();
	if (p == 0) {
		execl(hook, hook, arg, (char *)NULL);
		_exit(127);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

int main(int argc, char **argv)
{
	const char *hook = "/etc/akm-orient.hook";
	int print_only = 0, verbose = 0, interval_ms = 250, c;
	const char *wait_sock = NULL;

	while ((c = getopt(argc, argv, "ph:vi:x:y:t:w:")) != -1) {
		switch (c) {
		case 'p': print_only = 1; break;
		case 'h': hook = optarg; break;
		case 'v': verbose = 1; break;
		case 'i': interval_ms = atoi(optarg); break;
		case 'x': x0 = atoi(optarg); break;
		case 'y': y0 = atoi(optarg); break;
		case 't': thresh = atoi(optarg); break;
		case 'w': wait_sock = optarg; break;
		default:
			fprintf(stderr, "usage: %s [-p] [-v] [-h hook] [-i ms] [-x x0] [-y y0] [-t thresh] [-w x-socket]\n", argv[0]);
			return 2;
		}
	}

	int fd = open("/dev/akm8976_daemon", O_RDWR);
	if (fd < 0) { perror("/dev/akm8976_daemon"); return 1; }

	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);

	int cur = -2, cand = -2, count = 0, errs = 0;
	while (!stop) {
		/* -w: idle (chip powered down) while there is no X server; when
		 * X comes back, forget the last state so it gets applied again. */
		if (wait_sock && access(wait_sock, F_OK) != 0) {
			if (cur != -2) {
				short pd = MODE_POWERDOWN;
				ioctl(fd, ECS_IOCTL_SET_MODE, &pd);
			}
			cur = cand = -2;
			count = 0;
			sleep(2);
			continue;
		}
		short mode = MODE_MEASURE_SNG;
		unsigned char b[32] = {0};
		if (ioctl(fd, ECS_IOCTL_SET_MODE, &mode) < 0 ||
		    ioctl(fd, ECS_IOCTL_GETDATA, b) < 0) {
			if (++errs > 20) { perror("akm read"); break; }
			usleep(interval_ms * 1000);
			continue;
		}
		errs = 0;

		int o = classify(b[5], b[7]);
		if (verbose)
			fprintf(stderr, "ax=%d ay=%d az=%d -> %s\n", b[5], b[7], b[6],
				o < 0 ? "-" : names[o]);

		if (o >= 0 && o != cur) {
			if (o == cand) count++; else { cand = o; count = 1; }
			if (count >= settle) {
				cur = o;
				if (print_only) {
					printf("%s\n", names[o]);
					fflush(stdout);
				} else {
					run_hook(hook, names[o]);
				}
			}
		} else {
			cand = -2; count = 0;
		}
		usleep(interval_ms * 1000);
	}

	short pd = MODE_POWERDOWN;
	ioctl(fd, ECS_IOCTL_SET_MODE, &pd);
	close(fd);
	return 0;
}
