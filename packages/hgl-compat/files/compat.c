/* Core of libEGL.so.1: loads libhgl.so once and serves EGL.
 *
 * Every egl* export of the blob is forwarded by a generated stub (egl_stubs.S),
 * except eglCreateWindowSurface, which is wrapped here so that apps without an
 * Android native window get the fbdev screen: any native window that isn't a
 * Donut egl_native_window_t (including NULL) maps to /dev/fb0 ($HGL_FB).
 *
 * Blob search order: $HGL_LIB, /usr/lib/hgl/libhgl.so, /system/lib/libhgl.so.
 */
#include "loader.h"
#include "shim.h"
#include "window.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int egl_fill(void *(*sym)(const char *));

static struct hgl_lib *lib;
static pthread_once_t once = PTHREAD_ONCE_INIT;

static void *sym(const char *name)
{
	return lib ? hgl_sym(lib, name) : 0;
}

static void load(void)
{
	const char *cand[] = { getenv("HGL_LIB"), "/usr/lib/hgl/libhgl.so", "/system/lib/libhgl.so" };
	hgl_shim_init();
	for (unsigned i = 0; i < sizeof cand / sizeof *cand && !lib; i++)
		if (cand[i] && access(cand[i], R_OK) == 0)
			lib = hgl_load(cand[i], hgl_shim_resolve, 0);
	if (!lib)
		fprintf(stderr, "hgl: libhgl.so not found (set HGL_LIB or install it to /usr/lib/hgl/)\n");
	egl_fill(sym);
}

/* Shared with libGLESv1_CM.so.1: resolve a blob export (loads on first use). */
__attribute__((visibility("default"))) void *hgl_compat_sym(const char *name)
{
	pthread_once(&once, load);
	return sym(name);
}

__attribute__((constructor)) static void ctor(void)
{
	pthread_once(&once, load);
}

/* ---- eglCreateWindowSurface: fbdev mapping ---- */
typedef void *(*create_ws_fn)(void *dpy, void *cfg, void *win, const int *attr);
static struct hgl_window *fbwin;
static pthread_mutex_t fbwin_lock = PTHREAD_MUTEX_INITIALIZER;

__attribute__((visibility("default")))
void *eglCreateWindowSurface(void *dpy, void *cfg, void *win, const int *attr)
{
	create_ws_fn real = (create_ws_fn)hgl_compat_sym("eglCreateWindowSurface");
	if (!real)
		return 0;
	if (!win || *(const uint32_t *)win != 0x600913u) {
		pthread_mutex_lock(&fbwin_lock);
		if (!fbwin)
			fbwin = hgl_window_create(getenv("HGL_FB") ? getenv("HGL_FB") : "/dev/fb0");
		pthread_mutex_unlock(&fbwin_lock);
		if (!fbwin)
			return 0;
		win = hgl_window_native(fbwin);
	}
	return real(dpy, cfg, win, attr);
}
