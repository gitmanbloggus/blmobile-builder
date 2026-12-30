/* hgl-demo: ordinary dynamically linked GLES1 app using the public
 * libEGL.so.1 / libGLESv1_CM.so.1 - no knowledge of libhgl or the loader.
 * Passes NULL as the native window, which the compat libEGL maps to /dev/fb0.
 * usage: hgl-demo [frames]   (default 300) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef void *EGLDisplay, *EGLConfig, *EGLSurface, *EGLContext;
typedef int EGLint;
EGLDisplay eglGetDisplay(void *);
int eglInitialize(EGLDisplay, EGLint *, EGLint *);
int eglChooseConfig(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
EGLSurface eglCreateWindowSurface(EGLDisplay, EGLConfig, void *, const EGLint *);
EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const EGLint *);
int eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
int eglQuerySurface(EGLDisplay, EGLSurface, EGLint, EGLint *);
int eglSwapBuffers(EGLDisplay, EGLSurface);
EGLint eglGetError(void);
int eglTerminate(EGLDisplay);
void glViewport(int, int, int, int);
void glClearColor(float, float, float, float);
void glClear(unsigned);
void glShadeModel(unsigned);
void glEnableClientState(unsigned);
void glVertexPointer(int, unsigned, int, const void *);
void glColorPointer(int, unsigned, int, const void *);
void glDrawArrays(unsigned, int, int);
const char *glGetString(unsigned);

int main(int argc, char **argv)
{
	int frames = argc > 1 ? atoi(argv[1]) : 300;
	EGLDisplay d = eglGetDisplay(0);
	if (!d || !eglInitialize(d, 0, 0)) {
		fprintf(stderr, "eglInitialize failed 0x%x\n", eglGetError());
		return 1;
	}
	const EGLint ca[] = { 0x3033, 0x4, 0x3024, 5, 0x3023, 6, 0x3022, 5, 0x3038 };
	EGLConfig c;
	EGLint n;
	EGLSurface s;
	EGLContext x;
	if (!eglChooseConfig(d, ca, &c, 1, &n) || !n ||
	    !(s = eglCreateWindowSurface(d, c, 0, 0)) ||
	    !(x = eglCreateContext(d, c, 0, 0)) || !eglMakeCurrent(d, s, s, x)) {
		fprintf(stderr, "EGL setup failed 0x%x\n", eglGetError());
		return 1;
	}
	EGLint W = 0, H = 0;
	eglQuerySurface(d, s, 0x3057, &W);
	eglQuerySurface(d, s, 0x3056, &H);
	printf("hgl-demo: %dx%d, GL_RENDERER=%s\n", W, H, glGetString(0x1F01));

	static const float col[] = { 1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1 };
	float v[6];
	glViewport(0, 0, W, H);
	glShadeModel(0x1D01);
	glEnableClientState(0x8074);
	glEnableClientState(0x8076);
	glVertexPointer(2, 0x1406, 0, v);
	glColorPointer(4, 0x1406, 0, col);
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int f = 0; f < frames; f++) {
		for (int i = 0; i < 3; i++) {
			float a = f * 0.04f + i * 2.0943951f;
			v[i * 2] = 0.8f * cosf(a);
			v[i * 2 + 1] = 0.8f * sinf(a) * W / H;
		}
		glClearColor(0.12f, 0.05f, 0.05f, 1);
		glClear(0x4000);
		glDrawArrays(4, 0, 3);
		eglSwapBuffers(d, s);
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double sec = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
	printf("hgl-demo: %d frames in %.2f s = %.1f fps\n", frames, sec, frames / sec);
	eglTerminate(d);
	return 0;
}
