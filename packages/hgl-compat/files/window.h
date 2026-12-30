#ifndef HGL_WINDOW_H
#define HGL_WINDOW_H

/* fbdev-backed native window for libhgl (Cupcake/Donut egl_native_window_t).
 * The GPU renders into buffers inside the EBI1 pmem pool; each eglSwapBuffers
 * copies the finished buffer to /dev/fb0 and flips to the other buffer. */
struct hgl_window;

struct hgl_window *hgl_window_create(const char *fbdev);
void *hgl_window_native(struct hgl_window *w);   /* pass to eglCreateWindowSurface */
int hgl_window_width(struct hgl_window *w);
int hgl_window_height(struct hgl_window *w);
unsigned hgl_window_frames(struct hgl_window *w);
void hgl_window_destroy(struct hgl_window *w);

#endif
