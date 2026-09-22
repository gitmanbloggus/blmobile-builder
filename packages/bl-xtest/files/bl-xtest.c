/* bl-xtest: minimal X client to validate Xfbdev + libX11.
 * Opens the display, draws a box + text with the core fixed font,
 * exits on any key. Usage: xinit /usr/bin/bl-xtest [-- :0] */
#include <stdio.h>
#include <string.h>
#include <X11/Xlib.h>

int main(int argc, char **argv)
{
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
	for (;;) {
		XNextEvent(d, &e);
		if (e.type == Expose) {
			XDrawRectangle(d, w, gc, 20, 20, 260, 120);
			XDrawString(d, w, gc, 40, 80, "balloon linux mobile", 20);
			XFlush(d);
		} else if (e.type == KeyPress) {
			break;
		}
	}
	XCloseDisplay(d);
	return 0;
}
