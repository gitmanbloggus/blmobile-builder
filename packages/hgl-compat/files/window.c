/* fbdev window backend for libhgl.so.
 *
 * Layout of the native window, from libhgl's decomp (egliNativeValidWindow,
 * egliGetNativeWindow*, qeglAPI_eglCreateWindowSurface, gliSwapBuffers,
 * oem_swap_buffers_post_interrupt):
 *   +0x00 magic   0x600913          +0x04 version = sizeof = 0xbc
 *   +0x0c width   +0x10 height      +0x14 stride (pixels)
 *   +0x1c offset  (buffer offset in the GPU heap; GPU address = offset+1MiB)
 *   +0x38 u8 memory type, must be 1 (GPU memory)
 *   +0x60 incRef(win)  +0x64 decRef(win)
 *   +0x68 swapBuffers(win) -> flags (bit0: size changed, realloc surface)
 *   +0xac fd (blob fills it on first swap if 0)
 * Format is RGB565 (the blob sizes the surface as stride*2*height).
 *
 * The window buffers live in the first 0x12c000 bytes of the EBI1 pool, which
 * libhgl reserves for exactly this (its own heap starts at EBI1+0x12c000).
 */
#include "window.h"
#include "hw3d_abi.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define NWIN_MAGIC   0x600913u
#define NWIN_SIZE    0xbcu

struct hgl_window {
	uint32_t nwin[NWIN_SIZE / 4];  /* must be first: the blob gets &nwin */
	int fb_fd, pool_fd;
	uint16_t *fb;                 /* mapped fb0 (both virtual pages) */
	uint8_t *pool;                /* our mapping of pmem_gpu1 (EBI1) */
	size_t fb_len;
	uint32_t w, h, fb_stride_px, yres;
	uint32_t buf_off[2];          /* offsets written to +0x1c */
	uint32_t pool_off[2];         /* where those buffers sit in our pool mapping */
	int cur;                      /* buffer the GPU is rendering into */
	unsigned frames;
	struct fb_var_screeninfo var;
};

#define F32(w, o) ((w)->nwin[(o) / 4])

static void nop_ref(void *win) { (void)win; }

static uint32_t win_swap(void *nw)
{
	struct hgl_window *w = nw;
	const uint16_t *src = (const uint16_t *)(w->pool + w->pool_off[w->cur]);
	if (getenv("HGL_WIN_DEBUG") && (w->frames < 2 || getenv("HGL_WIN_DEBUG")[0] == '2')) {
		uint32_t nz = 0, sum = 0;
		for (size_t i = 0; i < (size_t)w->w * w->h; i++) {
			nz += src[i] != 0;
			sum += src[i];
		}
		fprintf(stderr, "hgl: swap %u: buffer %d (heap+0x%x) nonzero=%u sum=0x%x first=%04x mid=%04x\n",
			w->frames, w->cur, w->buf_off[w->cur], nz, sum, src[0],
			src[(w->h / 2) * w->w + w->w / 2]);
	}
	/* draw into the hidden fb page, then pan to it */
	uint32_t page = (w->var.yoffset == 0 && w->var.yres_virtual >= 2 * w->yres) ? w->yres : 0;
	uint16_t *dst = w->fb + (size_t)page * w->fb_stride_px;
	/* GL's origin is bottom-left; fb is top-down: flip rows */
	for (uint32_t y = 0; y < w->h; y++)
		memcpy(dst + (size_t)y * w->fb_stride_px, src + (size_t)(w->h - 1 - y) * w->w, w->w * 2);
	w->var.yoffset = page;
	ioctl(w->fb_fd, FBIOPAN_DISPLAY, &w->var);
	w->cur ^= 1;
	F32(w, 0x1c) = w->buf_off[w->cur];
	w->frames++;
	return 0;
}

struct hgl_window *hgl_window_create(const char *fbdev)
{
	struct hgl_window *w = calloc(1, sizeof *w);
	w->fb_fd = open(fbdev, O_RDWR);
	if (w->fb_fd < 0) {
		perror(fbdev);
		goto fail;
	}
	struct fb_fix_screeninfo fix;
	if (ioctl(w->fb_fd, FBIOGET_VSCREENINFO, &w->var) || ioctl(w->fb_fd, FBIOGET_FSCREENINFO, &fix)) {
		perror("hgl: fb ioctl");
		goto fail;
	}
	if (w->var.bits_per_pixel != 16) {
		fprintf(stderr, "hgl: fb is %u bpp, only RGB565 supported\n", w->var.bits_per_pixel);
		goto fail;
	}
	w->w = w->var.xres;
	w->h = w->yres = w->var.yres;
	w->fb_stride_px = fix.line_length / 2;
	w->fb_len = (size_t)fix.line_length * w->var.yres_virtual;
	w->fb = mmap(0, w->fb_len, PROT_READ | PROT_WRITE, MAP_SHARED, w->fb_fd, 0);
	if (w->fb == MAP_FAILED) {
		perror("hgl: mmap fb");
		goto fail;
	}

	size_t buf = (size_t)w->w * w->h * 2;
	if (2 * buf > 0x12c000) {
		fprintf(stderr, "hgl: %ux%u needs more than the reserved window area\n", w->w, w->h);
		goto fail;
	}
	w->pool_fd = open(HW3D_DEV_GPU1, HW3D_OPEN_FLAGS);
	if (w->pool_fd < 0) {
		perror(HW3D_DEV_GPU1);
		goto fail;
	}
	w->pool = mmap(0, HW3D_EBI_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, w->pool_fd, 0);
	if (w->pool == MAP_FAILED) {
		perror("hgl: mmap pmem_gpu1");
		goto fail;
	}
	/* HGL_WIN_BASE overrides the GPU-heap offset of the EBI1 window area
	 * (default 0: EBI1 is the first pool in the GPU aperture). */
	uint32_t base = getenv("HGL_WIN_BASE") ? strtoul(getenv("HGL_WIN_BASE"), 0, 0) : 0;
	for (int i = 0; i < 2; i++) {
		w->pool_off[i] = i * buf;
		w->buf_off[i] = base + i * buf;
	}

	F32(w, 0x00) = NWIN_MAGIC;
	F32(w, 0x04) = NWIN_SIZE;
	F32(w, 0x0c) = w->w;
	F32(w, 0x10) = w->h;
	F32(w, 0x14) = w->w;          /* stride in pixels; buffers are tightly packed */
	F32(w, 0x1c) = w->buf_off[0];
	((uint8_t *)w->nwin)[0x38] = 1;
	F32(w, 0x60) = (uint32_t)nop_ref;
	F32(w, 0x64) = (uint32_t)nop_ref;
	F32(w, 0x68) = (uint32_t)win_swap;
	F32(w, 0xac) = 0;
	if (getenv("HGL_WIN_DEBUG"))
		fprintf(stderr, "hgl: window %ux%u RGB565, fb stride %u px, buffers at heap+0x%x/0x%x\n",
		w->w, w->h, w->fb_stride_px, w->buf_off[0], w->buf_off[1]);
	return w;
fail:
	hgl_window_destroy(w);
	return 0;
}

void *hgl_window_native(struct hgl_window *w) { return w->nwin; }
int hgl_window_width(struct hgl_window *w) { return (int)w->w; }
int hgl_window_height(struct hgl_window *w) { return (int)w->h; }
unsigned hgl_window_frames(struct hgl_window *w) { return w->frames; }

void hgl_window_destroy(struct hgl_window *w)
{
	if (!w)
		return;
	if (w->pool && w->pool != MAP_FAILED)
		munmap(w->pool, HW3D_EBI_SIZE);
	if (w->fb && w->fb != MAP_FAILED)
		munmap(w->fb, w->fb_len);
	if (w->pool_fd > 0)
		close(w->pool_fd);
	if (w->fb_fd > 0)
		close(w->fb_fd);
	free(w);
}
