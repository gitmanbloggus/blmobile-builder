#!/bin/sh
# twaero launcher.
#
# GDK_GL=disable is required, not a tuning choice. libepoxy's dlopen
# helper calls exit() when libGL.so.1 is missing, and gtk3 reaches
# epoxy's GLX path from gdk_x11_screen_init_gl() while opening the
# display. This device has no GL at all -- the X server is built
# --disable-glx --disable-dri -- so twaero died at startup with
# "Couldn't open libGL.so.1" until this was set.
# gdk_x11_screen_init_gl() tests GDK_GL_DISABLE before its first glX
# call, so the flag stops epoxy ever looking. GTK then renders through
# cairo/XRender, which is what we want here regardless.
GDK_GL=disable; export GDK_GL
exec /usr/bin/twaero-bin "$@"
