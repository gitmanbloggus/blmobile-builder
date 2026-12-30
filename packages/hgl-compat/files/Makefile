# hgl compat layer for blmobile (HTC Dream, ARMv6, soft-float, musl)
#
#   hgl-probe            static test tool (loader + shim linked in)
#   libEGL.so.1          public EGL: loader, shim, fbdev window, egl* stubs
#   libGLESv1_CM.so.1    public GLES 1.x: gl* stubs (needs libEGL.so.1)
#   hgl-demo             ordinary dynamic GLES1 app linked against the two above
#
# The libhgl.so blob is NOT built or shipped; it is loaded at run time from
# $HGL_LIB, /usr/lib/hgl/libhgl.so or /system/lib/libhgl.so.
CROSS ?= ../../blmobile/toolchain/prefix/gcc-4.9-musl-armv5te/bin/arm-linux-musleabi-
CC ?= $(CROSS)gcc
ifeq ($(origin CC),default)
CC = $(CROSS)gcc
endif
PYTHON ?= python3
ARCHFLAGS = -march=armv6 -mfloat-abi=soft -marm
CFLAGS ?= -Os -g
# Required flags live apart from CFLAGS so a caller-supplied CFLAGS adds to them.
XCFLAGS = -std=gnu99 $(ARCHFLAGS) -Wall -Wextra -Wno-unused-parameter $(CFLAGS)
LIBS = -lpthread -lm -lgcc -lgcc_eh

LIB ?= ../binaries-fromrom/system/lib/libhgl.so
HDRS = loader.h shim.h hw3d_abi.h window.h Makefile

all: hgl-probe libEGL.so.1 libGLESv1_CM.so.1 hgl-demo

# ---- static probe ----
PROBE_OBJS = hgl-probe.o loader.o shim.o window.o
hgl-probe: $(PROBE_OBJS)
	$(CC) -static -o $@ $(PROBE_OBJS) $(LIBS)
%.o: %.c $(HDRS)
	$(CC) $(XCFLAGS) -c -o $@ $<

# ---- shared libraries ----
pic/%.o: %.c $(HDRS)
	@mkdir -p pic
	$(CC) $(XCFLAGS) -fPIC -fvisibility=hidden -c -o $@ $<
pic/%.o: pic/%.S
	$(CC) $(ARCHFLAGS) -c -o $@ $<
pic/%.o: pic/%.c
	$(CC) $(XCFLAGS) -fPIC -fvisibility=hidden -c -o $@ $<

pic/egl_stubs.S pic/egl_stubs.c: egl.list gen_stubs.py
	@mkdir -p pic
	$(PYTHON) gen_stubs.py egl.list egl pic/egl_stubs.S pic/egl_stubs.c eglCreateWindowSurface
pic/gles_stubs.S pic/gles_stubs.c: gles.list gen_stubs.py
	@mkdir -p pic
	$(PYTHON) gen_stubs.py gles.list gles pic/gles_stubs.S pic/gles_stubs.c

EGL_OBJS = pic/compat.o pic/loader.o pic/shim.o pic/window.o pic/egl_stubs.o pic/egl_stubs_c.o
GLES_OBJS = pic/gles.o pic/gles_stubs.o pic/gles_stubs_c.o

pic/egl_stubs_c.o: pic/egl_stubs.c
	$(CC) $(XCFLAGS) -fPIC -fvisibility=hidden -c -o $@ $<
pic/gles_stubs_c.o: pic/gles_stubs.c
	$(CC) $(XCFLAGS) -fPIC -fvisibility=hidden -c -o $@ $<

libEGL.so.1: $(EGL_OBJS)
	$(CC) -shared -Wl,-soname,libEGL.so.1 -Wl,-z,defs -o $@ $(EGL_OBJS) $(LIBS)
	ln -sf $@ libEGL.so
libGLESv1_CM.so.1: $(GLES_OBJS) libEGL.so.1
	$(CC) -shared -Wl,-soname,libGLESv1_CM.so.1 -Wl,-z,defs -o $@ $(GLES_OBJS) -L. -lEGL
	ln -sf $@ libGLESv1_CM.so

hgl-demo: hgl-demo.c libEGL.so.1 libGLESv1_CM.so.1
	$(CC) $(XCFLAGS) -o $@ hgl-demo.c -L. -lEGL -lGLESv1_CM -lm

# Host test under qemu-user: loads and relocates the real blob, no GPU access.
test: hgl-probe
	qemu-arm ./hgl-probe -l $(LIB) syms

# Staged install (blmobile package()): DESTDIR=... make install
install: libEGL.so.1 libGLESv1_CM.so.1 hgl-probe hgl-demo
	install -Dm755 libEGL.so.1 $(DESTDIR)/usr/lib/libEGL.so.1
	install -Dm755 libGLESv1_CM.so.1 $(DESTDIR)/usr/lib/libGLESv1_CM.so.1
	ln -sf libEGL.so.1 $(DESTDIR)/usr/lib/libEGL.so
	ln -sf libGLESv1_CM.so.1 $(DESTDIR)/usr/lib/libGLESv1_CM.so
	install -Dm755 hgl-probe $(DESTDIR)/usr/bin/hgl-probe
	install -Dm755 hgl-demo $(DESTDIR)/usr/bin/hgl-demo
	install -d $(DESTDIR)/usr/lib/hgl

clean:
	rm -rf hgl-probe hgl-demo $(PROBE_OBJS) pic libEGL.so* libGLESv1_CM.so*

.PHONY: all test install clean
