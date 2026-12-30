/*
 * xrotate: rotate the X screen (RandR) and the touchscreen together.
 *   xrotate normal|left|right|inverted [touch-device-name]
 * Default touch device: "Touchscreen" (blmobile xorg.conf Identifier).
 * Uses xf86-video-msm patch 0010 (rotation done in msm-gl's present).
 */
#include <stdio.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/XInput2.h>

static int set_touch_matrix(Display *dpy, const char *name, const float m[9])
{
	int ndev, ok = 0, op, ev, err;
	if (!XQueryExtension(dpy, "XInputExtension", &op, &ev, &err))
		return 0;
	XIDeviceInfo *info = XIQueryDevice(dpy, XIAllDevices, &ndev);
	Atom prop = XInternAtom(dpy, "Coordinate Transformation Matrix", False);
	Atom ftype = XInternAtom(dpy, "FLOAT", False);
	for (int i = 0; i < ndev; i++) {
		if (strcmp(info[i].name, name))
			continue;
		long data[9];               /* 32-bit format items travel as long */
		for (int k = 0; k < 9; k++)
			memcpy(&data[k], &m[k], sizeof(float)), data[k] &= 0xffffffffL;
		XIChangeProperty(dpy, info[i].deviceid, prop, ftype, 32,
				 PropModeReplace, (unsigned char *)data, 9);
		ok = 1;
	}
	XIFreeDeviceInfo(info);
	return ok;
}

int main(int argc, char **argv)
{
	static const struct { const char *name; Rotation r; float m[9]; } t[] = {
		{ "normal",   RR_Rotate_0,   {  1,  0, 0,   0,  1, 0,  0, 0, 1 } },
		{ "left",     RR_Rotate_90,  {  0, -1, 1,   1,  0, 0,  0, 0, 1 } },
		{ "inverted", RR_Rotate_180, { -1,  0, 1,   0, -1, 1,  0, 0, 1 } },
		{ "right",    RR_Rotate_270, {  0,  1, 0,  -1,  0, 1,  0, 0, 1 } },
	};
	if (argc < 2) {
		fprintf(stderr, "usage: %s normal|left|right|inverted [touch-device]\n", argv[0]);
		return 2;
	}
	int i;
	for (i = 0; i < 4 && strcmp(argv[1], t[i].name); i++)
		;
	if (i == 4) {
		fprintf(stderr, "xrotate: unknown orientation '%s'\n", argv[1]);
		return 2;
	}
	Display *dpy = XOpenDisplay(NULL);
	if (!dpy) {
		fprintf(stderr, "xrotate: cannot open display\n");
		return 1;
	}
	Window root = DefaultRootWindow(dpy);
	XRRScreenConfiguration *sc = XRRGetScreenInfo(dpy, root);
	if (!sc) {
		fprintf(stderr, "xrotate: no RandR\n");
		return 1;
	}
	Rotation cur, avail = XRRConfigRotations(sc, &cur);
	if (!(avail & t[i].r)) {
		fprintf(stderr, "xrotate: rotation not supported by the driver (have 0x%x)\n", avail);
		return 1;
	}
	SizeID size = XRRConfigCurrentConfiguration(sc, &cur);
	Status st = XRRSetScreenConfig(dpy, sc, root, size, t[i].r, CurrentTime);
	XRRFreeScreenConfigInfo(sc);
	if (st != Success) {
		fprintf(stderr, "xrotate: XRRSetScreenConfig failed (%d)\n", st);
		return 1;
	}
	if (!set_touch_matrix(dpy, argc > 2 ? argv[2] : "Touchscreen", t[i].m))
		fprintf(stderr, "xrotate: touch device not found, input not rotated\n");
	XCloseDisplay(dpy);
	return 0;
}
