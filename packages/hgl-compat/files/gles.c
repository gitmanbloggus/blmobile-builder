/* Core of libGLESv1_CM.so.1: fills the gl* forwarding stubs from the blob that
 * libEGL.so.1 loaded (hgl_compat_sym). */
int gles_fill(void *(*sym)(const char *));
void *hgl_compat_sym(const char *name);

__attribute__((constructor)) static void ctor(void)
{
	gles_fill(hgl_compat_sym);
}
