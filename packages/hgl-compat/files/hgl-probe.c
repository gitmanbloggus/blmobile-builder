/* hgl-probe: load libhgl.so through the compat loader and exercise EGL/GLES1.
 *
 *   hgl-probe [-l path/to/libhgl.so] [-m] syms   load + resolve exports, no GPU access
 *   hgl-probe [-l ...] egl                         EGL pbuffer + glClear + glReadPixels
 *   hgl-probe [-l ...] tri                         pbuffer triangle, checked pixel by pixel
 *   hgl-probe [-l ...] win                         spinning triangle on /dev/fb0
 *                                                  (HGL_FRAMES=n, HGL_FB=/dev/fb0)
 *
 * -m: allow unresolved imports.  Env: HGL_TRACE=1 (ioctl/open/mmap trace),
 * HGL_LOG=1 (all __android_log_print), HGL_PROP_debug_egl_perf=... (properties). */
#include "loader.h"
#include "shim.h"
#include "window.h"

#include <math.h>
#include <stdint.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef void *EGLDisplay, *EGLConfig, *EGLSurface, *EGLContext;
typedef int EGLint;

#define EGL_NONE          0x3038
#define EGL_RED_SIZE      0x3024
#define EGL_GREEN_SIZE    0x3023
#define EGL_BLUE_SIZE     0x3022
#define EGL_SURFACE_TYPE  0x3033
#define EGL_PBUFFER_BIT   0x0001
#define EGL_WINDOW_BIT    0x0004
#define EGL_WIDTH         0x3057
#define EGL_HEIGHT        0x3056
#define EGL_VENDOR        0x3053
#define EGL_VERSION       0x3054
#define EGL_EXTENSIONS    0x3055
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_RGBA           0x1908
#define GL_UNSIGNED_BYTE  0x1401
#define GL_VENDOR         0x1F00
#define GL_RENDERER       0x1F01

static struct hgl_lib *lib;

/* Debug hook on libhgl's gpu_release_callback (data word at blob+0x6c510,
 * normally -> release_mapped_graphics_regions at blob+0x1104c). Prints blob
 * text addresses found on the stack = rough call chain of who released the GPU. */
#define REL_CB_SLOT 0x6c510u
#define REL_CB_FN   0x1104cu
static int (*orig_release)(void *, void *);

static int release_hook(void *ctx, void *info)
{
	uintptr_t base = hgl_blob_base;
	volatile uint32_t probe = 0;
	const uint32_t *sp = (const uint32_t *)&probe;
	/* Clamp the scan to the mapping that holds sp. */
	uintptr_t top = (uintptr_t)sp + 64;
	FILE *m = fopen("/proc/self/maps", "r");
	char line[256];
	while (m && fgets(line, sizeof line, m)) {
		unsigned long lo, hi;
		if (sscanf(line, "%lx-%lx", &lo, &hi) == 2 && lo <= (uintptr_t)sp && (uintptr_t)sp < hi) {
			top = hi;
			break;
		}
	}
	if (m)
		fclose(m);
	int words = (int)((top - (uintptr_t)sp) / 4);
	if (words > 2048)
		words = 2048;
	fprintf(stderr, "hgl-probe: GPU release callback fired (tid stack %d words); blob addrs on stack:\n",
		words);
	for (int i = 0; i < words; i++) {
		uint32_t w = sp[i];
		if (getenv("HGL_HOOK_RAW") ? (w >> 20) == (base >> 20) : (w > base + 0x1000 && w < base + 0x6afe0))
			fprintf(stderr, "  sp+%03x: blob+0x%05x\n", i * 4, (unsigned)(w - base));
	}
	return orig_release(ctx, info);
}

static void hook_release(void)
{
	uint32_t *slot = (uint32_t *)(hgl_blob_base + REL_CB_SLOT);
	if (*slot != hgl_blob_base + REL_CB_FN) {
		fprintf(stderr, "hgl-probe: release slot holds 0x%x, not hooking\n", *slot);
		return;
	}
	orig_release = (void *)*slot;
	*slot = (uint32_t)release_hook;
}

static void *need(const char *n)
{
	void *p = hgl_sym(lib, n);
	if (!p) {
		fprintf(stderr, "hgl-probe: missing export %s\n", n);
		exit(3);
	}
	return p;
}
#define FN(ret, name, args) ret (*name) args = need(#name)

static const char *const core[] = {
	"eglGetDisplay", "eglInitialize", "eglChooseConfig", "eglCreateContext",
	"eglCreatePbufferSurface", "eglCreateWindowSurface", "eglMakeCurrent",
	"eglSwapBuffers", "eglGetError", "eglQueryString", "eglTerminate",
	"eglGetProcAddress", "glClear", "glClearColor", "glDrawArrays",
	"glReadPixels", "glFinish", "glGetString", 0
};

static int do_syms(void)
{
	int bad = 0;
	for (int i = 0; core[i]; i++) {
		void *p = hgl_sym(lib, core[i]);
		printf("  %-26s %p%s\n", core[i], p, p ? "" : "  MISSING");
		bad += !p;
	}
	printf("syms: %s\n", bad ? "FAIL" : "PASS");
	return bad ? 1 : 0;
}

#define GL_FLOAT          0x1406
#define GL_TRIANGLES      0x0004
#define GL_VERTEX_ARRAY   0x8074
#define GL_COLOR_ARRAY    0x8076
#define GL_SMOOTH         0x1D01

/* Fixed-function GLES1 triangle with per-vertex colours over a black clear:
 * red bottom-left, green bottom-right, blue top. Exercises vertex fetch,
 * transform, rasterisation and Gouraud interpolation. Returns 0 on PASS. */
static int do_triangle(void)
{
	FN(void, glClearColor, (float, float, float, float));
	FN(void, glClear, (unsigned));
	FN(void, glFinish, (void));
	FN(void, glShadeModel, (unsigned));
	FN(void, glEnableClientState, (unsigned));
	FN(void, glVertexPointer, (int, unsigned, int, const void *));
	FN(void, glColorPointer, (int, unsigned, int, const void *));
	FN(void, glDrawArrays, (unsigned, int, int));
	FN(void, glReadPixels, (int, int, int, int, unsigned, unsigned, void *));

	static const float v[] = { -0.8f, -0.8f,  0.8f, -0.8f,  0.0f, 0.8f };
	static const float col[] = { 1, 0, 0, 1,  0, 1, 0, 1,  0, 0, 1, 1 };
	static uint8_t fb[64 * 64 * 4];

	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glShadeModel(GL_SMOOTH);
	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);
	glVertexPointer(2, GL_FLOAT, 0, v);
	glColorPointer(4, GL_FLOAT, 0, col);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glFinish();
	glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, fb);

	/* ASCII view, top row first: R/G/B = dominant channel, + = mixed, . = black */
	printf("tri: 64x64 framebuffer (every 2nd pixel):\n");
	for (int y = 63; y >= 0; y -= 2) {
		char row[33];
		for (int x = 0; x < 64; x += 2) {
			const uint8_t *p = &fb[(y * 64 + x) * 4];
			int m = p[0] > p[1] ? (p[0] > p[2] ? 0 : 2) : (p[1] > p[2] ? 1 : 2);
			int mx = p[m], sum = p[0] + p[1] + p[2];
			row[x / 2] = sum < 0x30 ? '.' : (mx * 3 < sum * 2) ? '+' : "RGB"[m];
		}
		row[32] = 0;
		printf("  %s\n", row);
	}

#define PX(x, y) (&fb[((y) * 64 + (x)) * 4])
	const uint8_t *corner = PX(1, 62), *bl = PX(10, 9), *br = PX(53, 9),
		      *top = PX(32, 52), *mid = PX(32, 26);
	printf("tri: corner %02x%02x%02x  red-vtx %02x%02x%02x  green-vtx %02x%02x%02x  "
	       "blue-vtx %02x%02x%02x  centre %02x%02x%02x\n",
	       corner[0], corner[1], corner[2], bl[0], bl[1], bl[2], br[0], br[1], br[2],
	       top[0], top[1], top[2], mid[0], mid[1], mid[2]);
	int ok = corner[0] + corner[1] + corner[2] < 0x20 &&
		 bl[0] > 0xa0 && bl[0] > bl[1] + 0x40 && bl[0] > bl[2] + 0x40 &&
		 br[1] > 0xa0 && br[1] > br[0] + 0x40 && br[1] > br[2] + 0x40 &&
		 top[2] > 0xa0 && top[2] > top[0] + 0x40 && top[2] > top[1] + 0x40 &&
		 mid[0] > 0x30 && mid[1] > 0x30 && mid[2] > 0x30;
	printf("tri: %s\n", ok ? "PASS" : "FAIL");
	return !ok;
}

static int do_egl(int tri)
{
	FN(EGLDisplay, eglGetDisplay, (void *));
	FN(int, eglInitialize, (EGLDisplay, EGLint *, EGLint *));
	FN(const char *, eglQueryString, (EGLDisplay, EGLint));
	FN(int, eglChooseConfig, (EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *));
	FN(EGLSurface, eglCreatePbufferSurface, (EGLDisplay, EGLConfig, const EGLint *));
	FN(EGLContext, eglCreateContext, (EGLDisplay, EGLConfig, EGLContext, const EGLint *));
	FN(int, eglMakeCurrent, (EGLDisplay, EGLSurface, EGLSurface, EGLContext));
	FN(EGLint, eglGetError, (void));
	FN(int, eglTerminate, (EGLDisplay));
	FN(void, glClearColor, (float, float, float, float));
	FN(void, glClear, (unsigned));
	FN(void, glFinish, (void));
	FN(const char *, glGetString, (unsigned));
	FN(void, glReadPixels, (int, int, int, int, unsigned, unsigned, void *));

#define STEP(ok, what) do { if (!(ok)) { \
	printf("egl: %s FAILED (eglGetError=0x%x)\n", what, eglGetError()); return 1; } \
	printf("egl: %s ok\n", what); } while (0)

	EGLDisplay dpy = eglGetDisplay(0);
	STEP(dpy, "eglGetDisplay");
	EGLint maj = 0, min = 0;
	STEP(eglInitialize(dpy, &maj, &min), "eglInitialize");
	printf("egl: version %d.%d vendor=\"%s\" version=\"%s\"\n", maj, min,
	       eglQueryString(dpy, EGL_VENDOR), eglQueryString(dpy, EGL_VERSION));
	printf("egl: extensions=\"%s\"\n", eglQueryString(dpy, EGL_EXTENSIONS));

	static const EGLint cattr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RED_SIZE, 5, EGL_GREEN_SIZE, 6, EGL_BLUE_SIZE, 5, EGL_NONE };
	EGLConfig cfg = 0;
	EGLint n = 0;
	STEP(eglChooseConfig(dpy, cattr, &cfg, 1, &n) && n > 0, "eglChooseConfig");

	static const EGLint sattr[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
	EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, sattr);
	STEP(surf, "eglCreatePbufferSurface");
	EGLContext ctx = eglCreateContext(dpy, cfg, 0, 0);
	STEP(ctx, "eglCreateContext");
	STEP(eglMakeCurrent(dpy, surf, surf, ctx), "eglMakeCurrent");
	printf("gl: vendor=\"%s\" renderer=\"%s\"\n", glGetString(GL_VENDOR),
	       glGetString(GL_RENDERER));

	/* HGL_CLEAR=r|g|b picks the clear colour, so a stale pmem buffer from an
	 * earlier run can't pass as a fresh result. Default red. */
	const char *c = getenv("HGL_CLEAR") ? getenv("HGL_CLEAR") : "r";
	int want = *c == 'g' ? 1 : *c == 'b' ? 2 : 0;
	glClearColor(want == 0, want == 1, want == 2, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	glFinish();
	printf("gl: glClear(%s) + glFinish returned\n", want == 0 ? "red" : want == 1 ? "green" : "blue");

	uint8_t px[4] = { 0 };
	glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
	int ok = 1;
	for (int i = 0; i < 3; i++)
		ok &= (i == want) ? px[i] > 0xf0 : px[i] < 0x10;
	printf("gl: pixel(32,32) = %02x %02x %02x %02x -> %s\n", px[0], px[1], px[2], px[3],
	       ok ? "PASS" : "FAIL");
	if (tri && do_triangle())
		ok = 0;
	if (getenv("HGL_PAUSE")) {   /* hold the live context so registers can be inspected */
		printf("hgl-probe: pausing %s s before eglTerminate\n", getenv("HGL_PAUSE"));
		sleep(atoi(getenv("HGL_PAUSE")));
	}
	eglTerminate(dpy);
	return ok ? 0 : 1;
}

extern unsigned hgl_irq_timeouts, hgl_irq_ok;

#define STEP2(ok, what) do { if (!(ok)) { \
	printf("win: %s FAILED (eglGetError=0x%x)\n", what, eglGetError()); return 1; } \
	printf("win: %s ok\n", what); } while (0)

/* On-screen test: window surface on /dev/fb0, spinning Gouraud triangle,
 * real eglSwapBuffers every frame. */
static int do_win(void)
{
	FN(EGLDisplay, eglGetDisplay, (void *));
	FN(int, eglInitialize, (EGLDisplay, EGLint *, EGLint *));
	FN(int, eglChooseConfig, (EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *));
	FN(EGLSurface, eglCreateWindowSurface, (EGLDisplay, EGLConfig, void *, const EGLint *));
	FN(EGLContext, eglCreateContext, (EGLDisplay, EGLConfig, EGLContext, const EGLint *));
	FN(int, eglMakeCurrent, (EGLDisplay, EGLSurface, EGLSurface, EGLContext));
	FN(int, eglSwapBuffers, (EGLDisplay, EGLSurface));
	FN(EGLint, eglGetError, (void));
	FN(int, eglTerminate, (EGLDisplay));
	FN(void, glViewport, (int, int, int, int));
	FN(void, glClearColor, (float, float, float, float));
	FN(void, glClear, (unsigned));
	FN(void, glShadeModel, (unsigned));
	FN(void, glEnableClientState, (unsigned));
	FN(void, glVertexPointer, (int, unsigned, int, const void *));
	FN(void, glColorPointer, (int, unsigned, int, const void *));
	FN(void, glDrawArrays, (unsigned, int, int));

	const char *fbdev = getenv("HGL_FB") ? getenv("HGL_FB") : "/dev/fb0";
	int frames = getenv("HGL_FRAMES") ? atoi(getenv("HGL_FRAMES")) : 300;
	struct hgl_window *win = hgl_window_create(fbdev);
	if (!win)
		return 1;

	EGLDisplay dpy = eglGetDisplay(0);
	STEP2(dpy && eglInitialize(dpy, 0, 0), "eglInitialize");
	static const EGLint cattr[] = { EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
		EGL_RED_SIZE, 5, EGL_GREEN_SIZE, 6, EGL_BLUE_SIZE, 5, EGL_NONE };
	EGLConfig cfg = 0;
	EGLint n = 0;
	STEP2(eglChooseConfig(dpy, cattr, &cfg, 1, &n) && n > 0, "eglChooseConfig(window)");
	EGLSurface surf = eglCreateWindowSurface(dpy, cfg, hgl_window_native(win), 0);
	STEP2(surf, "eglCreateWindowSurface");
	EGLContext ctx = eglCreateContext(dpy, cfg, 0, 0);
	STEP2(ctx && eglMakeCurrent(dpy, surf, surf, ctx), "eglCreateContext+MakeCurrent");

	int W = hgl_window_width(win), H = hgl_window_height(win);
	glViewport(0, 0, W, H);
	glShadeModel(0x1D01 /* GL_SMOOTH */);
	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);
	static const float col[] = { 1, 0, 0, 1,  0, 1, 0, 1,  0, 0, 1, 1 };
	float v[6];
	glVertexPointer(2, GL_FLOAT, 0, v);
	glColorPointer(4, GL_FLOAT, 0, col);
	const float aspect = (float)W / H;

	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int f = 0; f < frames; f++) {
		float a = f * 0.04f;
		for (int i = 0; i < 3; i++) {
			float ang = a + i * 2.0943951f;
			v[i * 2] = 0.8f * cosf(ang);
			v[i * 2 + 1] = 0.8f * sinf(ang) * aspect;
		}
		glClearColor(0.05f, 0.05f, 0.12f, 1);
		glClear(GL_COLOR_BUFFER_BIT);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		if (!eglSwapBuffers(dpy, surf)) {
			printf("win: eglSwapBuffers failed at frame %d (0x%x)\n", f, eglGetError());
			break;
		}
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double s = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
	unsigned shown = hgl_window_frames(win);
	printf("win: %u frames shown in %.2f s = %.1f fps; GPU IRQ waits ok=%u timed-out=%u\n",
	       shown, s, shown / s, hgl_irq_ok, hgl_irq_timeouts);
	eglTerminate(dpy);
	hgl_window_destroy(win);
	return shown == (unsigned)frames ? 0 : 1;
}

int main(int argc, char **argv)
{
	const char *path = getenv("HGL_LIB") ? getenv("HGL_LIB") : "/system/lib/libhgl.so";
	int allow_missing = 0, i = 1;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-l") && i + 1 < argc) path = argv[++i];
		else if (!strcmp(argv[i], "-m")) allow_missing = 1;
		else { fprintf(stderr, "usage: hgl-probe [-l lib] [-m] syms|egl|tri|win\n"); return 2; }
	}
	const char *mode = i < argc ? argv[i] : "syms";

	/* Keep stdout ordered with the stderr trace when piped. */
	setvbuf(stdout, 0, _IONBF, 0);
	hgl_shim_init();
	lib = hgl_load(path, hgl_shim_resolve, allow_missing);
	if (!lib)
		return 2;
	printf("hgl-probe: loaded %s at %p\n", path, hgl_base(lib));
	if (getenv("HGL_HOOK_RELEASE"))
		hook_release();

	if (!strcmp(mode, "syms")) return do_syms();
	if (!strcmp(mode, "egl")) return do_egl(0);
	if (!strcmp(mode, "tri")) return do_egl(1);
	if (!strcmp(mode, "win")) return do_win();
	fprintf(stderr, "unknown mode %s\n", mode);
	return 2;
}
