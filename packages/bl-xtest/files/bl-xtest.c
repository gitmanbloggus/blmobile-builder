/* bl-xtest: minimal X client to validate Xfbdev + libX11.
 * Opens the display, draws a box + text with the core fixed font,
 * exits on any key. Usage: xinit /usr/bin/bl-xtest [-- :0] */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <X11/Xlib.h>

static int t_argc;
static char **t_argv;

static int want(const char *n)
{
	int i;
	if (t_argc < 3) return 1;
	for (i = 2; i < t_argc; i++)
		if (!strcmp(t_argv[i], n)) return 1;
	return 0;
}

int main(int argc, char **argv)
{
	t_argc = argc; t_argv = argv;
	Display *d;
	int s;
	Window w;
	GC gc;
	XFontStruct *fs;
	XEvent e;
	(void)argc; (void)argv;
	d = XOpenDisplay(0);
	if (!d) { fprintf(stderr, "bl-xtest: no display\n"); return 1; }
	s = DefaultScreen(d);
	w = XCreateSimpleWindow(d, RootWindow(d, s), 10, 10, 300, 160, 1,
				BlackPixel(d, s), WhitePixel(d, s));
	XSelectInput(d, w, ExposureMask | KeyPressMask);
	XMapWindow(d, w);
	gc = XCreateGC(d, w, 0, 0);
	XSetForeground(d, gc, BlackPixel(d, s));
	fs = XLoadQueryFont(d, "fixed");
	if (fs) XSetFont(d, gc, fs->fid);
	/* Torture mode (fluxbox segfault triage): --torture runs each fill
	 * primitive with an XSync checkpoint so the server-killing call is
	 * named in the output. Exercises PolyFillRectangle (core 70, the
	 * fluxbox BadMatch), CopyArea, and point/line siblings. */
	if (argc > 1 && !strcmp(argv[1], "--torture")) {
		XSetForeground(d, gc, BlackPixel(d, s));
		/* Wait for MapNotify first: drawing to an unmapped window
		 * kills KDrive (NULL drawable), which is what we are triaging. */
		XSelectInput(d, w, ExposureMask | StructureNotifyMask);
		{
			XEvent e2;
			XWindowAttributes wa;
			int i;
			/* MapNotify fires at MapWindow time, possibly before we
			 * subscribed: if already viewable, do not wait. */
			XGetWindowAttributes(d, w, &wa);
			if (wa.map_state != IsViewable) {
				for (i = 0; i < 100; i++) {
					XNextEvent(d, &e2);
					if (e2.type == MapNotify) break;
				}
			}
			fprintf(stderr, "xtort: mapped\n");
		}
#define STEP(name, call) do { fprintf(stderr, "xtort: " name "\n"); call; XSync(d, 0); fprintf(stderr, "xtort: " name " ok\n"); } while (0)
		STEP("fill-rect", XFillRectangle(d, w, gc, 30, 30, 100, 60));
		STEP("fill-arc", XFillArc(d, w, gc, 150, 30, 80, 60, 0, 360 * 64));
		STEP("copy-area", XCopyArea(d, w, w, gc, 30, 30, 100, 60, 140, 90));
		STEP("lines", XDrawLines(d, w, gc, CoordModeOrigin, (XPoint[]){{10,140},{150,140},{150,100}}, 3));
		STEP("fill-poly", XFillPolygon(d, w, gc, Complex, CoordModeOrigin, (XPoint[]){{200,100},{260,100},{230,140}}, 3));
		STEP("point-single", XDrawPoint(d, w, gc, 50, 50));
		STEP("points-triple-origin", XDrawPoints(d, w, gc, CoordModeOrigin, (XPoint[]){{10,10},{20,20},{30,10}}, 3));
		STEP("points-triple-prev", XDrawPoints(d, w, gc, CoordModePrevious, (XPoint[]){{10,10},{10,10},{10,0}}, 3));
#undef STEP
		XCloseDisplay(d);
		return 0;
	}
	/* Headless-proof harness: draw on first Expose, snapshot the pixels
	 * back with XGetImage and write checksums to /tmp/bl-xtest.pixels,
	 * exit on key or after ~8s. Proves the draw path with no eyeballs
	 * (fb reads hang on trout, so ask the server instead). */
	{
		int i, drew = 0;
		unsigned long before = 0, after = 0;
		XImage *im;
		FILE *f;
		for (i = 0; i < 80; i++) {
			if (XPending(d)) {
				XNextEvent(d, &e);
				if (e.type == Expose && !drew) {
					XDrawRectangle(d, w, gc, 20, 20, 260, 120);
					XDrawString(d, w, gc, 40, 80, "balloon linux mobile", 20);
					XFlush(d);
					drew = 1;
				} else if (e.type == KeyPress) {
					break;
				}
			} else {
				if (drew) break;
				usleep(100000);
			}
		}
		im = XGetImage(d, w, 0, 0, 300, 160, AllPlanes, ZPixmap);
		if (im) {
			int x, y;
			for (y = 0; y < im->height; y += 7)
				for (x = 0; x < im->width; x += 7)
					after += XGetPixel(im, x, y);
			XDestroyImage(im);
		}
		f = fopen("/tmp/bl-xtest.pixels", "w");
		if (f) {
			fprintf(f, "drew=%d before=%lu after=%lu\n", drew, before, after);
			fclose(f);
		}
		printf("bl-xtest: drew=%d after=%lu\n", drew, after);
	}
	XCloseDisplay(d);
	return 0;
}
