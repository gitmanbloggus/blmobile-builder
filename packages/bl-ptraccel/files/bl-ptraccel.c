/* bl-ptraccel — read/set X core pointer acceleration.
 *
 * Why this exists: the trout trackball is a quadrature GPIO encoder that
 * reports exactly +/-1 per detent (gpio_axis.c, input_report_rel). X only
 * accelerates motion *beyond* the threshold, and the server default
 * threshold is 4 -- so single-count trackball deltas never accelerate and
 * the cursor crawls one pixel per detent. Dropping the threshold to 1 and
 * raising the numerator is what makes the ball usable.
 *
 * KDrive pointer events go through GetPointerEvents, so core pointer
 * acceleration applies; ProcChangePointerControl reaches every
 * core-sending pointer, including the kdrive one.
 */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(const char *p)
{
	fprintf(stderr,
		"usage: %s                      show current acceleration\n"
		"       %s <num> <den> [thr]    set, e.g. '%s 5 1 1'\n"
		"       %s default              restore server default (2/1 thr 4)\n",
		p, p, p, p);
}

int main(int argc, char **argv)
{
	Display *dpy;
	int num, den, thr;

	if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
		usage(argv[0]);
		return 0;
	}

	dpy = XOpenDisplay(NULL);
	if (!dpy) {
		fprintf(stderr, "bl-ptraccel: cannot open display %s\n",
			XDisplayName(NULL));
		return 1;
	}

	if (argc == 1) {
		XGetPointerControl(dpy, &num, &den, &thr);
		printf("accel %d/%d threshold %d\n", num, den, thr);
		XCloseDisplay(dpy);
		return 0;
	}

	if (argc == 2 && !strcmp(argv[1], "default")) {
		num = 2; den = 1; thr = 4;
	} else if (argc == 3 || argc == 4) {
		num = atoi(argv[1]);
		den = atoi(argv[2]);
		thr = (argc == 4) ? atoi(argv[3]) : 1;
		if (num <= 0 || den <= 0 || thr < 0) {
			fprintf(stderr, "bl-ptraccel: need num>0 den>0 thr>=0\n");
			XCloseDisplay(dpy);
			return 2;
		}
	} else {
		usage(argv[0]);
		XCloseDisplay(dpy);
		return 2;
	}

	XChangePointerControl(dpy, True, True, num, den, thr);
	XSync(dpy, False);
	XGetPointerControl(dpy, &num, &den, &thr);
	printf("accel %d/%d threshold %d\n", num, den, thr);
	XCloseDisplay(dpy);
	return 0;
}
