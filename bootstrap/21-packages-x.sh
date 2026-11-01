#!/bin/sh
# bootstrap/21-packages-x.sh — protos, X libs, host font tools, fonts,
# xserver, xinit, bl-xtest. Usage: sh bootstrap/21-packages-x.sh [BLROOT]
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"
P="$root/packages"

# --- 16 protos + 2 xf86 protos (identical shape, pinned hashes) ---
genproto() { # name version sha ext
n="$1"; v="$2"; s="$3"; e="$4"; mkdir -p "$P/$n"
cat > "$P/$n/PKG.yml" <<EOF
name: $n
version: $v
release: 1
desc: X11 protocol headers ($n)
license: MIT
arch: [any]
source: https://www.x.org/releases/individual/proto/$n-$v.tar.$e
sha256: $s
depends: []
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr CC="\$CC"
  make
package: |
  make install DESTDIR="\$PKGDIR"
size_budget_kb: 512
EOF
}
genproto xproto 7.0.31 c6f9747da0bd3a95f86b17fb8dd5e717c8f3ab7f0ece3ba1b247899ec1ef7747 bz2
genproto xextproto 7.3.0 f3f4b23ac8db9c3a9e0d8edb591713f3d70ef9c3b175970dd8823dfc92aa5bb0 bz2
genproto kbproto 1.0.7 f882210b76376e3fa006b11dbd890e56ec0942bc56e65d1249ff4af86f90b857 bz2
genproto inputproto 2.3.2 893a6af55733262058a27b38eeb1edc733669f01d404e8581b167f03c03ef31d bz2
genproto renderproto 0.11.1 06735a5b92b20759204e4751ecd6064a2ad8a6246bb65b3078b862a00def2537 bz2
genproto randrproto 1.5.0 4c675533e79cd730997d232c8894b6692174dce58d3e207021b8f860be498468 bz2
genproto fixesproto 5.0 ba2f3f31246bdd3f2a0acf8bd3b09ba99cab965c7fb2c2c92b7dc72870e424ce bz2
genproto damageproto 1.2.1 5c7c112e9b9ea8a9d5b019e5f17d481ae20f766cb7a4648360e7c1b46fc9fc5b bz2
genproto compositeproto 0.4.2 049359f0be0b2b984a8149c966dd04e8c58e6eade2a4a309cf1126635ccd0cfc bz2
genproto xineramaproto 1.2.1 977574bb3dc192ecd9c55f59f991ec1dff340be3e31392c95deff423da52485b bz2
genproto recordproto 1.14.2 a777548d2e92aa259f1528de3c4a36d15e07a4650d0976573a8e2ff5437e7370 bz2
genproto scrnsaverproto 1.2.2 8bb70a8da164930cceaeb4c74180291660533ad3cc45377b30a795d1b85bcd65 bz2
genproto videoproto 2.3.1 3ec76d24931d1e08c6c8d0b89a25e32dc44bc8f87d1dcb3fe201e3c99f89635a bz2
genproto resourceproto 1.2.0 3c66003a6bdeb0f70932a9ed3cf57cc554234154378d301e0c5cfa189d8f6818 bz2
genproto xcmiscproto 1.2.2 b13236869372256c36db79ae39d54214172677fb79e9cdc555dceec80bd9d2df bz2
genproto bigreqsproto 1.1.2 462116ab44e41d8121bfde947321950370b285a5316612b8fce8334d50751b1e bz2
genproto fontsproto 2.1.3 259046b0dd9130825c4a4c479ba3591d6d0f17a33f54e294b56478729a6e5ab8 bz2
genproto xf86bigfontproto 1.2.0 ba9220e2c4475f5ed2ddaa7287426b30089e4d29bd58d35fad57ba5ea43e1648 bz2
genproto xf86vidmodeproto 2.3.1 45d9499aa7b73203fd6b3505b0259624afed5c16b941bd04fcf123e5de698770 bz2
echo "protos ok (fixesproto-5.0 is max on x.org; xf86 bigfont/vidmode added along the way)"

# --- X libs (lowercase names; .pc Libs flattened for static world) ---
genlib() { # dir name version url sha desc extra-depends extra-configure
d="$1"; n="$2"; v="$3"; u="$4"; s="$5"; desc="$6"; deps="$7"; cfg="$8"
mkdir -p "$P/$d"
cat > "$P/$d/PKG.yml" <<EOF
name: $n
version: $v
release: 1
desc: $desc (static)
license: MIT
arch: [armv4t, armv5te, armv6]
source: $u
sha256: $s
depends: [$deps]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static $cfg CC="\$CC" CFLAGS="\$CFLAGS" LDFLAGS="\$LDFLAGS"
  make -j\$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="\$PKGDIR"
  find "\$PKGDIR" -name '*.la' -delete
size_budget_kb: 1024
EOF
}
genlib xtrans xtrans 1.4.0 https://www.x.org/releases/individual/lib/xtrans-1.4.0.tar.bz2 377c4491593c417946efcd2c7600d1e62639f7a8bbca391887e2c4679807d773 "X transport headers" "" ""
genlib libxau libxau 1.0.9 https://www.x.org/releases/individual/lib/libXau-1.0.9.tar.bz2 ccf8cbf0dbf676faa2ea0a6d64bcc3b6746064722b606c8c52917ed00dcb73ec "X authorization routines" "xproto" ""
genlib libxdmcp libxdmcp 1.1.3 https://www.x.org/releases/individual/lib/libXdmcp-1.1.3.tar.bz2 20523b44aaa513e17c009e873ad7bbc301507a3224c232610ce2e099011c6529 "X display manager control protocol" "xproto" ""
genlib xcb-proto xcb-proto 1.15.2 https://xcb.freedesktop.org/dist/xcb-proto-1.15.2.tar.gz 6b1ed9cd7cf35e37913eeecca37e5b85b14903002942b3e332f321335c27a8eb "XCB protocol descriptions + codegen modules (needs host python3)" "" ""
genlib libxcb libxcb 1.15 https://www.x.org/releases/individual/lib/libxcb-1.15.tar.gz 1cb65df8543a69ec0555ac696123ee386321dfac1964a3da39976c9a05ad724d "X C binding" "xcb-proto, libxau, libxdmcp" "--disable-devel-docs"
genlib libx11 libx11 1.8.9 https://www.x.org/releases/individual/lib/libX11-1.8.9.tar.gz 57ca5f07d263788ad661a86f4139412e8b699662e6b60c20f1f028c25a935e48 "X11 client library" "util-macros, xproto, kbproto, xextproto, inputproto, xtrans, libxcb, xf86bigfontproto" "--without-xmlto --without-fop --disable-malloc0returnsnull"
genlib libxext libxext 1.3.4 https://www.x.org/releases/individual/lib/libXext-1.3.4.tar.bz2 59ad6fcce98deaecc14d39a672cf218ca37aba617c9a0f691cac3bcd28edf82b "X extensions library" "util-macros, xproto, xextproto, libx11" "--disable-malloc0returnsnull"
genlib libxrender libxrender 0.9.10 https://www.x.org/releases/individual/lib/libXrender-0.9.10.tar.bz2 c06d5979f86e64cabbde57c223938db0b939dff49fdb5a793a1d3d0396650949 "X render extension library" "util-macros, renderproto, libx11" "--disable-malloc0returnsnull"
genlib pixman pixman 0.40.0 https://www.cairographics.org/releases/pixman-0.40.0.tar.gz 6d200dec3740d9ec4ec8d1180e25779c00bc749f94278c8b9021f5534db223fc "Pixel manipulation library, last autotools release" "" "--disable-arm-neon --disable-arm-simd --disable-gtk"
genlib freetype freetype 2.13.2 https://download.savannah.gnu.org/releases/freetype/freetype-2.13.2.tar.gz 1ac27e16c134a7f2ccea177faba19801131116fd682efc1f5737037c5db224b5 "Font rasterizer (no harfbuzz/brotli/bzip2)" "zlib, libpng" "--without-harfbuzz --without-brotli --without-bzip2"
genlib libfontenc libfontenc 1.1.8 https://www.x.org/releases/individual/lib/libfontenc-1.1.8.tar.gz b55039f70959a1b2f02f4ec8db071e5170528d2c9180b30575dccf7510d7fb9f "Font encoding library" "xproto, zlib" ""
genlib libxfont libxfont 1.5.4 https://www.x.org/releases/individual/lib/libXfont-1.5.4.tar.bz2 1a7f7490774c87f2052d146d1e0e64518d32e6848184a18654e8d0bb57883242 "X font handling library for the server (1.x series for xserver < 1.20)" "fontsproto, libfontenc, freetype, xtrans" ""
genlib libxkbfile libxkbfile 1.1.0 https://www.x.org/releases/individual/lib/libxkbfile-1.1.0.tar.bz2 758dbdaa20add2db4902df0b1b7c936564b7376c02a0acd1f2a331bd334b38c7 "XKB file handling for xkbcomp/server" "kbproto, libx11" ""
genlib libxfixes libxfixes 5.0.3 https://www.x.org/releases/individual/lib/libXfixes-5.0.3.tar.bz2 de1cd33aff226e08cefd0e6759341c2c8e8c9faf8ce9ac6ec38d43e287b22ad6 "Xfixes extension library (matches fixesproto 5.0)" "fixesproto, libx11" ""
genlib libpciaccess libpciaccess 0.16 https://www.x.org/releases/individual/lib/libpciaccess-0.16.tar.bz2 214c9d0d884fdd7375ec8da8dcb91a8d3169f263294c9a90c575bf1938b9f489 "PCI access routines for the Xorg server" "" "--without-zlib"
genlib libxtst libxtst 1.2.3 https://www.x.org/releases/individual/lib/libXtst-1.2.3.tar.bz2 4655498a1b8e844e3d6f21f3b2c4e2b571effb5fd83199d428a6ba7ea4bf5204 "XTest extension library (for libfakekey)" "libx11, libxext, xextproto, inputproto, recordproto" "--disable-malloc0returnsnull"
genlib libxshmfence libxshmfence 1.3 https://www.x.org/releases/individual/lib/libxshmfence-1.3.tar.bz2 b884300d26a14961a076fbebc762a39831cb75f92bed5ccf9836345b459220c7 "Shared-memory fences for X sync" "xproto" ""
genlib libmd libmd 1.1.0 https://libbsd.freedesktop.org/releases/libmd-1.1.0.tar.xz 1bd6aa42275313af3141c7cf2e5b964e8b1fd488025caf2f971f43b00776b332 "BSD message digest functions incl. SHA1 (xserver backend)" "" ""
genlib libxinerama libxinerama 1.1.4 https://www.x.org/releases/individual/lib/libXinerama-1.1.4.tar.bz2 0008dbd7ecf717e1e507eed1856ab0d9cf946d03201b85d5dcf61489bb02d720 "Xinerama extension library" "xineramaproto, libx11, libxext" ""
genlib libxrandr libxrandr 1.5.2 https://www.x.org/releases/individual/lib/libXrandr-1.5.2.tar.bz2 8aea0ebe403d62330bb741ed595b53741acf45033d3bda1792f1d4cc3daee023 "RandR extension library" "randrproto, libx11, libxext, libxrender" "--disable-malloc0returnsnull"
genlib libxcursor libxcursor 1.2.0 https://www.x.org/releases/individual/lib/libXcursor-1.2.0.tar.bz2 3ad3e9f8251094af6fe8cb4afcf63e28df504d46bfa5a5529db74a505d628782 "Cursor management library" "libx11, libxrender, libxfixes" "--disable-malloc0returnsnull"
genlib libxft libxft 2.3.3 https://www.x.org/releases/individual/lib/libXft-2.3.3.tar.bz2 225c68e616dd29dbb27809e45e9eadf18e4d74c50be43020ef20015274529216 "X FreeType interface library" "freetype, fontconfig, libx11, libxrender" ""
echo "libs ok (libXfixes 5.0.3 to match fixesproto 5.0; xcb URLs are case/extension-sensitive)"
# -fPIC pixman: the Xorg DDX's shared dixmods cannot link a non-PIC
# static archive (R_ARM_TLS_LE32). Static consumers are unaffected.
python3 - "$P/pixman/PKG.yml" <<'PYEOF2'
import sys
p = sys.argv[1]
s = open(p).read()
old = 'CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"'
assert old in s
s = s.replace(old, 'CFLAGS="$CFLAGS -fPIC" LDFLAGS="$LDFLAGS"', 1)
assert '\nrelease: 1' in s
s = s.replace('\nrelease: 1', '\nrelease: 2', 1)
open(p, 'w').write(s)
print('pixman -fPIC ok')
PYEOF2

# --- util-macros (configure-time .pc check in many X packages) ---
mkdir -p "$P/util-macros"
cat > "$P/util-macros/PKG.yml" <<'EOF'
name: util-macros
version: 1.19.3
release: 1
desc: Xorg autoconf macros + version check (build-time)
license: MIT
arch: [any]
source: https://www.x.org/releases/individual/util/util-macros-1.19.3.tar.bz2
sha256: 0f812e6e9d2786ba8f54b960ee563c0663ddbe2434bf24ff193f5feab1f31971
depends: []
makedepends: []
build: |
  ./configure --prefix=/usr CC="$CC"
  make
package: |
  make install DESTDIR="$PKGDIR"
size_budget_kb: 256
EOF

# --- .pc Libs flattening (static world: consumers query without
# --- --static, so Requires.private stays invisible) ---
python3 - "$P" <<'EOF'
import sys
P = sys.argv[1]
fixes = {
 'libxcb':    ['-lXau', '-lXdmcp'],
 'libx11':    ['-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxext':   ['-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxrender':['-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxkbfile':['-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
  'libxfixes': ['-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
  'libxtst':  ['-lXext', '-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxinerama':['-lXext', '-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxrandr': ['-lXext', '-lXrender', '-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxcursor':['-lXfixes', '-lXrender', '-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxft':    ['-lfontconfig', '-lfreetype', '-lexpat', '-lpng16', '-lz', '-luuid', '-lXrender', '-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libpng':    ['-lz'],
 'freetype':  ['-lpng16', '-lz'],
 'libxfont': ['-lfontenc', '-lfreetype', '-lpng16', '-lz'],
 'pixman':    ['-lpthread'],
}
for pkg, libs in fixes.items():
    p = f'{P}/{pkg}/PKG.yml'
    s = open(p).read()
    if 'flatten transitive deps into Libs' in s:
        print('already flattened', pkg)
        continue
    add = ' '.join(libs)
    old = '  make install DESTDIR="$PKGDIR"'
    new = ('  make install DESTDIR="$PKGDIR"\n'
           '  find "$PKGDIR" -name \'*.la\' -delete\n'
           '  # static-only world: flatten transitive deps into Libs\n'
           f'  sed -i -e \'s|^Libs: \\(.*\\)$|Libs: \\1 {add}|\' $(find "$PKGDIR" -name "*.pc")')
    assert old in s, pkg
    open(p, 'w').write(s.replace(old, new, 1))
    print('flattened', pkg)
EOF
echo ".pc flatten ok"

# --- host font tools (native cc, toolchain/host, skipped from repo) ---
mkdir -p "$P/bdftopcf" "$P/mkfontscale" "$P/font-util"
cat > "$P/bdftopcf/PKG.yml" <<'EOF'
name: bdftopcf
version: 1.1
release: 1
desc: BDF to PCF font compiler (HOST tool for font packages)
license: MIT
arch: [any]
host: true
source: https://www.x.org/releases/individual/app/bdftopcf-1.1.tar.bz2
sha256: 4b4df05fc53f1e98993638d6f7e178d95b31745c4568cee407e167491fd311a2
depends: []
makedepends: []
build: |
  ./configure --prefix=/usr
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
size_budget_kb: 256
EOF
cat > "$P/mkfontscale/PKG.yml" <<'EOF'
name: mkfontscale
version: 1.2.3
release: 1
desc: Font scale/dir generator incl. mkfontdir (HOST tool; bitmaps need no freetype)
license: MIT
arch: [any]
host: true
source: https://www.x.org/releases/individual/app/mkfontscale-1.2.3.tar.xz
sha256: 2921cdc344f1acee04bcd6ea1e29565c1308263006e134a9ee38cf9c9d6fe75e
depends: []
makedepends: []
build: |
  ./configure --prefix=/usr
  export CFLAGS="-O2 $(freetype-config --cflags)"
  export LDFLAGS="$(freetype-config --libs)"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
size_budget_kb: 256
EOF
cat > "$P/font-util/PKG.yml" <<'EOF'
name: font-util
version: 1.3.2
release: 1
desc: ucs2any + maps for bitmap font builds (HOST tool)
license: MIT
arch: [any]
host: true
source: https://www.x.org/releases/individual/font/font-util-1.3.2.tar.bz2
sha256: 3ad880444123ac06a7238546fa38a2a6ad7f7e0cc3614de7e103863616522282
depends: []
makedepends: []
build: |
  ./configure --prefix=/usr
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
size_budget_kb: 512
EOF
echo "host tools ok"

# --- xserver 1.19.6 (KDrive Xfbdev only) ---
mkdir -p "$P/xserver"
cat > "$P/xserver/PKG.yml" <<'EOF'
name: xserver
version: 1.12.4
release: 3
desc: Xorg server + KDrive Xfbdev, 1.12 era (matches xf86-video-msm; no GL/DRI; SDK for DDX)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://www.x.org/releases/individual/xserver/xorg-server-1.12.4.tar.bz2
sha256: 8ac07c35306ba3fb3c0972722dd4e919303039eca1d40ac7862560e0b2c94cf7
depends: [util-macros, xproto, randrproto, renderproto, xextproto, inputproto, kbproto, fontsproto, fixesproto, damageproto, xcmiscproto, bigreqsproto, compositeproto, recordproto, scrnsaverproto, videoproto, resourceproto, xineramaproto, xf86vidmodeproto, xtrans, pixman, libxfont, libxau, libxshmfence, libmd, libxkbfile, libpciaccess]
makedepends: []
build: |
  # Xorg server enabled (was Xfbdev-only) so DDX drivers (xf86-video-msm)
  # have a server to load into; the SDK (xorg-server.pc + sdk headers)
  # it installs is what DDX recipes build against. Xfbdev stays the
  # default `X` (see below); Xorg runs explicitly with an xorg.conf.
  # (Needs -fPIC pixman for the shared dixmods: R_ARM_TLS_LE32.)
  # have a server to load into; the SDK (xorg-server.pc + sdk headers)
  # it installs is what DDX recipes build against. Xfbdev stays the
  # default `X` (see below); Xorg runs explicitly with an xorg.conf.
  ./configure --host=arm-linux-musleabi --prefix=/usr --sysconfdir=/etc --localstatedir=/var --enable-xorg --disable-xvfb --disable-xnest --disable-xephyr --disable-dmx --disable-glx --disable-dri --disable-dri2 --disable-xv --disable-xvmc --enable-kdrive --enable-xfbdev --enable-kdrive-evdev --disable-config-udev --disable-config-hal --disable-config-wscons --disable-docs --disable-devel-docs --disable-selective-werror --with-default-font-path=/usr/share/fonts/misc:unscaled,/usr/share/fonts/cursor:unscaled --with-xkb-path=/usr/share/X11/xkb --with-xkb-bin-directory=/usr/bin CC="$CC" CFLAGS="$CFLAGS -D_GNU_SOURCE" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  rm -rf "$PKGDIR/usr/share/doc" "$PKGDIR/usr/share/man"
  # xinit execs a server named "X": point it at KDrive Xfbdev.
  ln -sf Xfbdev "$PKGDIR/usr/bin/X"
size_budget_kb: 12288
EOF
# musl has no __uid_t/__gid_t (glibc internals): standard uid_t/gid_t.
mkdir -p "$P/xserver/patches"
cat > "$P/xserver/patches/0001-musl-uid-gid-types.patch" <<'EOF'
musl has no __uid_t/__gid_t (glibc internals): standard uid_t/gid_t.
--- a/hw/kdrive/linux/linux.c
+++ b/hw/kdrive/linux/linux.c
@@ -26,6 +26,7 @@
 #include "kdrive.h"
 #include <errno.h>
 #include <signal.h>
+#include <sys/types.h>
 #include <linux/vt.h>
 #include <linux/kd.h>
 #include <sys/stat.h>
@@ -67,5 +67,5 @@
     struct stat st;
-    __uid_t u;
-    __gid_t g;
+    uid_t u;
+    gid_t g;
 
     if (stat(file, &st) < 0)

EOF
cat > "$P/xserver/patches/0002-musl-no-termio-h.patch" <<'EOF'
musl has no legacy <termio.h> (only termios.h); nothing on this path
uses struct termio anyway (all users take struct termios), so take the
termios.h branch on non-glibc Linux.
--- a/hw/xfree86/os-support/xf86_OSlib.h
+++ b/hw/xfree86/os-support/xf86_OSlib.h
@@ -178,7 +178,7 @@
 #include <sys/types.h>
 #include <assert.h>
 
-#ifdef __linux__
+#if defined(__linux__) && defined(__GLIBC__)
 #include <termio.h>
 #else                           /* __GLIBC__ */
 #include <termios.h>
EOF
cat > "$P/xserver/patches/0003-kdrive-option-equals.patch" <<'EOF'
kdrive KdGetOptions copies the '=' into the key (strndup len tam_key+1),
so no key=value pointer/keyboard option ever matches ("device=" !=
"device"). All -mouse/-keybd device= (and XkbLayout= etc.) options are
dead without this. One-character fix.
--- a/hw/kdrive/src/kinput.c
+++ b/hw/kdrive/src/kinput.c
@@ -1055,7 +1055,7 @@
 
     if (strchr(string, '=')) {
         tam_key = (strchr(string, '=') - string);
-        key = strndup(string, tam_key + 1);
+        key = strndup(string, tam_key);
         if (!key)
             goto out;
 
EOF

# --- input stack for Xorg: eudev (libudev only) + libevdev + mtdev,
# --- then xf86-input-evdev. All static libs; only the evdev driver .so
# --- ships to the device.
mkdir -p "$P/eudev" "$P/libevdev" "$P/mtdev" "$P/xf86-input-evdev"
cat > "$P/eudev/PKG.yml" <<'EOF'
name: eudev
version: 3.2.14
release: 1
desc: libudev only, no daemon (for xf86-input-evdev)
license: GPL-2.0
arch: [armv4t, armv5te, armv6]
source: https://github.com/eudev-project/eudev/releases/download/v3.2.14/eudev-3.2.14.tar.gz
sha256: 8da4319102f24abbf7fff5ce9c416af848df163b29590e666d334cc1927f006f
depends: []
makedepends: []
build: |
  # Standalone libudev without systemd: daemon, helpers, blkid, selinux
  # and kmod support all off; only src/libudev gets built.
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-programs --disable-blkid --disable-selinux --disable-manpages --disable-kmod --disable-mtd_probe CC="$CC" CFLAGS="$CFLAGS -std=gnu99 -fPIC" LDFLAGS="$LDFLAGS"
  # libudev.la links the shared helper lib: build it first (the
  # default subdir-only make skips it and fails).
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1) -C src/shared libudev_shared.la
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1) -C src/libudev
package: |
  make -C src/libudev install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
size_budget_kb: 1024
EOF
cat > "$P/libevdev/PKG.yml" <<'EOF'
name: libevdev
version: 1.13.1
release: 1
desc: evdev event library (static, for xf86-input-evdev)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://www.freedesktop.org/software/libevdev/libevdev-1.13.1.tar.xz
sha256: 06a77bf2ac5c993305882bc1641017f5bec1592d6d1b64787bad492ab34f2f36
depends: []
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/bin" "$PKGDIR/usr/share/man"
size_budget_kb: 1024
EOF
cat > "$P/mtdev/PKG.yml" <<'EOF'
name: mtdev
version: 1.1.6
release: 1
desc: Multitouch protocol library (static, for xf86-input-evdev)
license: MIT
arch: [armv4t, armv5te, armv6]
source: http://bitmath.org/code/mtdev/mtdev-1.1.6.tar.bz2
sha256: 15d7b28da8ac71d8bc8c9287c2045fd174267bc740bec10cfda332dc1204e0e0
depends: []
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/share/man"
size_budget_kb: 1024
EOF
cat > "$P/xf86-input-evdev/PKG.yml" <<'EOF'
name: xf86-input-evdev
version: 2.7.3
release: 1
desc: evdev X input driver (touchscreen/keyboard/trackball via InputClass)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://www.x.org/releases/individual/driver/xf86-input-evdev-2.7.3.tar.bz2
sha256: eb389413602c3d28c44bbfab0477c98582f0e2f5be5f41986e58e93a033fa504
depends: [xserver, eudev, libx11, inputproto]
makedepends: []
build: |
  # Xorg driver module: shared .so (the server dlopens it) — no
  # --disable-shared here. 10-evdev.conf installs itself to
  # /etc/X11/xorg.conf.d via --sysconfdir.
  ./configure --host=arm-linux-musleabi --prefix=/usr --sysconfdir=/etc CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  rm -rf "$PKGDIR/usr/share/man"
size_budget_kb: 1024
EOF
echo "input stack ok"

# --- xf86-video-msm 1.1.0+git20100122 (MSM framebuffer DDX, ARM11 build) ---
# CodeAurora xwin driver: the MSMFB/KGSL ioctl logic Xfbdev lacks.
# Needs, all handled here: Xorg SDK (xserver dep), vendored MSM kernel
# headers (files/: no trout source tree exists), no-neon (ARM11 has no
# NEON — OE no_neon precedent), DRI/DRI2 off (no libdrm on device),
# autoreconf (no pre-generated configure upstream).
mkdir -p "$P/xf86-video-msm/files/linux" "$P/xf86-video-msm/files/drm" "$P/xf86-video-msm/patches"
# MSM kernel headers: original source (/tmp/opencode/msm, gone with the
# wipe) is now committed under packages/xf86-video-msm/files/. Copy only
# when the source exists; otherwise the repo files stand as-is.
if [ -f /tmp/opencode/msm/debian/debian/include/linux/msm_mdp.h ]; then
  cp /tmp/opencode/msm/debian/debian/include/linux/msm_mdp.h "$P/xf86-video-msm/files/linux/msm_mdp.h"
  cp /tmp/opencode/msm/debian/debian/include/drm/kgsl_drm.h "$P/xf86-video-msm/files/drm/kgsl_drm.h"
elif [ ! -f "$P/xf86-video-msm/files/linux/msm_mdp.h" ]; then
  echo "21-packages-x: msm headers missing (no /tmp source, no repo files)" >&2; exit 1
fi
mkdir -p "$P/xinit" "$P/xkbcomp"
cat > "$P/xinit/PKG.yml" <<'EOF'
name: xinit
version: 1.4.3
release: 1
desc: X session starter (xinit/startx)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://www.x.org/releases/individual/app/xinit-1.4.3.tar.xz
sha256: 86409f21a6a31148d2c1c17bf5f2d904eb5ef455f9dc67c49fbd0c10ab18fd5a
depends: [libx11]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
size_budget_kb: 256
EOF
cat > "$P/xkbcomp/PKG.yml" <<'EOF'
name: xkbcomp
version: 1.4.7
release: 1
desc: XKB keymap compiler (runs on target at X startup)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://www.x.org/releases/individual/app/xkbcomp-1.4.7.tar.xz
sha256: 0a288114e5f44e31987042c79aecff1ffad53a8154b8ec971c24a69a80f81f77
depends: [libxkbfile, libx11]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
size_budget_kb: 1024
EOF

# --- xkeyboard-config (manual install; upstream needs intltool/meson) ---
mkdir -p "$P/xkeyboard-config"
cat > "$P/xkeyboard-config/PKG.yml" <<'EOF'
name: xkeyboard-config
version: 2.41
release: 2
desc: XKB keyboard data (manual install; upstream needs intltool/meson)
license: MIT
arch: [any]
source: https://www.x.org/releases/individual/data/xkeyboard-config/xkeyboard-config-2.41.tar.xz
sha256: f02cd6b957295e0d50236a3db15825256c92f67ef1f73bf1c77a4b179edf728f
depends: []
makedepends: []
build: |
  for d in rules symbols types compat geometry keycodes; do
    [ -d "$d" ] || { echo "xkeyboard-config: missing $d" >&2; exit 1; }
  done
  # The server reads merged rules files, not *.part sources: run upstream
  # merge.py (stdout only; its --dest is broken upstream). Static parts in
  # meson order + static compat parts (generated per-level parts are for
  # exotic multi-layout only; skipped).
  PARTS="0000-hdr.part 0001-lists.part 0004-R.m_k.part 0005-l1_k.part 0006-l_k.part 0007-o_k.part 0008-ml_g.part 0009-m_g.part 0011-mlv_s.part 0013-ml_s.part 0015-ml1_s.part 0018-ml2_s.part 0020-ml3_s.part 0022-ml4_s.part 0033-ml_c.part 0034-ml1_c.part 0035-m_t.part 0036-lo_s.part 0037-l1o_s.part 0038-l2o_s.part 0039-l3o_s.part 0040-l4o_s.part 0042-o_s.part 0043-o_c.part 0044-o_t.part compat/0028-lv_c.part compat/0029-l1v1_c.part compat/0030-l2v2_c.part compat/0031-l3v3_c.part compat/0032-l4v4_c.part compat/0041-o_s.part"
  for r in base evdev; do
    files=""
    files="$files rules/0000-hdr.part rules/0001-lists.part"
    files="$files rules/0002-$r.lists.part rules/0004-$r.m_k.part"
    for p in $PARTS; do
      case "$p" in 0000*|0001*|0002*|0004*) continue ;; esac
      [ -f "rules/$p" ] || { echo "xkeyboard-config: missing part rules/$p" >&2; exit 1; }
      files="$files rules/$p"
    done
    files="$files rules/0026-$r.m_s.part rules/0027-$r.ml_s1.part"
    # shellcheck disable=SC2086
    python3 rules/merge.py $files > "$r" || exit 1
    grep -q "pc105\|=.*evdev" "$r" || echo "xkeyboard-config: WARNING $r looks thin" >&2
  done
  ls -la base evdev
package: |
  mkdir -p "$PKGDIR/usr/share/X11/xkb/rules"
  for d in symbols types compat geometry keycodes; do
    cp -r "$d" "$PKGDIR/usr/share/X11/xkb/"
  done
  cp base evdev README "$PKGDIR/usr/share/X11/xkb/rules/"
size_budget_kb: 4096
EOF

# --- xev (X event debugger for input bring-up) ---
mkdir -p "$P/xev"
cat > "$P/xev/PKG.yml" <<'EOF'
name: xev
version: 1.2.5
release: 1
desc: X event debugger (Motion/Button/Key ground truth for input bring-up)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://www.x.org/releases/individual/app/xev-1.2.5.tar.xz
sha256: c9461a4389714e0f33974f9e75934bdc38d836a0f059b8dc089c7cbf2ce36ec1
depends: [libx11]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  rm -rf "$PKGDIR/usr/share/man"
size_budget_kb: 256
EOF
echo "xev recipe ok"

# --- bitmap fonts (host tools via PATH + BLROOT fontutil) ---
mkdir -p "$P/font-misc-misc" "$P/font-cursor-misc" "$P/font-alias"
cat > "$P/font-misc-misc/PKG.yml" <<'EOF'
name: font-misc-misc
version: 1.1.2
release: 1
desc: Core bitmap fonts incl. fixed 6x13 (needs host bdftopcf/mkfontscale)
license: MIT
arch: [any]
source: https://www.x.org/releases/individual/font/font-misc-misc-1.1.2.tar.bz2
sha256: b8e77940e4e1769dc47ef1805918d8c9be37c708735832a07204258bacc11794
depends: [util-macros, bdftopcf, mkfontscale, font-util]
makedepends: [bdftopcf-host, mkfontscale-host]
build: |
  export BDFTOPCF=bdftopcf MKFONTSCALE=mkfontscale MKFONTDIR=mkfontdir
  export PKG_CONFIG_PATH="$BLROOT/toolchain/host/usr/lib/pkgconfig:$BLROOT/toolchain/host/usr/share/pkgconfig:$PKG_CONFIG_PATH"
  command -v bdftopcf mkfontscale mkfontdir ucs2any >/dev/null || { echo "font-misc-misc: host font tools missing" >&2; exit 1; }
  ./configure --host=arm-linux-musleabi --prefix=/usr --with-fontdir=/usr/share/fonts/misc CC="$CC"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1) UTIL_DIR="$BLROOT/toolchain/host/usr/share/fonts/X11/util"
package: |
  make install DESTDIR="$PKGDIR"
size_budget_kb: 4096
EOF
cat > "$P/font-cursor-misc/PKG.yml" <<'EOF'
name: font-cursor-misc
version: 1.0.3
release: 1
desc: Cursor bitmap fonts (needs host bdftopcf/mkfontscale)
license: MIT
arch: [any]
source: https://www.x.org/releases/individual/font/font-cursor-misc-1.0.3.tar.bz2
sha256: 17363eb35eece2e08144da5f060c70103b59d0972b4f4d77fd84c9a7a2dba635
depends: [util-macros, bdftopcf, mkfontscale]
makedepends: [bdftopcf-host, mkfontscale-host]
build: |
  export BDFTOPCF=bdftopcf MKFONTSCALE=mkfontscale MKFONTDIR=mkfontdir
  command -v bdftopcf mkfontscale mkfontdir >/dev/null || { echo "font-cursor-misc: host font tools missing" >&2; exit 1; }
  ./configure --host=arm-linux-musleabi --prefix=/usr --with-fontdir=/usr/share/fonts/cursor CC="$CC"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
size_budget_kb: 256
EOF
cat > "$P/font-alias/PKG.yml" <<'EOF'
name: font-alias
version: 1.0.4
release: 1
desc: Standard font aliases (fixed, etc.)
license: MIT
arch: [any]
source: https://www.x.org/releases/individual/font/font-alias-1.0.4.tar.bz2
sha256: f3111ae8bf2e980f5f56af400e8eefe5fc9f4207f4a412ea79637fd66c945276
depends: [util-macros, mkfontscale]
makedepends: [mkfontscale-host]
build: |
  command -v mkfontdir >/dev/null || { echo "font-alias: host mkfontdir missing" >&2; exit 1; }
  ./configure --host=arm-linux-musleabi --prefix=/usr CC="$CC"
  make
package: |
  make install DESTDIR="$PKGDIR" MKFONTDIR=mkfontdir
size_budget_kb: 256
EOF

# --- bl-ptraccel (X core pointer acceleration: trackball sensitivity) ---
mkdir -p "$P/bl-ptraccel/files"
cat > "$P/bl-ptraccel/PKG.yml" <<'EOF'
name: bl-ptraccel
version: 0.1.0
release: 1
desc: Read/set X core pointer acceleration (trout trackball sensitivity)
license: MIT
arch: [armv4t, armv5te, armv6]
source: local
sha256: skip
depends: [libx11]
makedepends: []
build: |
  # Same static-X link set as bl-xtest (libX11 pulls xcb/Xau/Xdmcp).
  "$CC" $CFLAGS $LDFLAGS -Os -o bl-ptraccel bl-ptraccel.c -lX11 -lxcb -lXau -lXdmcp -lpthread
  ls -l bl-ptraccel
package: |
  install -Dm755 bl-ptraccel "$PKGDIR/usr/bin/bl-ptraccel"
size_budget_kb: 128
EOF
cat > "$P/bl-ptraccel/files/bl-ptraccel.c" <<'EOF'
/* bl-ptraccel — read/set X core pointer acceleration.
 *
 * Why this exists: the trout trackball is a quadrature GPIO encoder that
 * reports exactly +/-1 per detent (gpio_axis.c, input_report_rel). X only
 * accelerates motion *beyond* the threshold, and the server default
 * threshold is 4 -- so single-count trackball deltas never accelerate and
 * the cursor crawls one pixel per detent. Dropping the threshold to 1 and
 * raising the numerator is what makes the ball usable.
 *
 * KDrive pointer events go through GetPointerEvents, so core pointer
 * acceleration applies; ProcChangePointerControl reaches every
 * core-sending pointer, including the kdrive one.
 */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(const char *p)
{
	fprintf(stderr,
		"usage: %s                      show current acceleration\n"
		"       %s <num> <den> [thr]    set, e.g. '%s 5 1 1'\n"
		"       %s default              restore server default (2/1 thr 4)\n",
		p, p, p, p);
}

int main(int argc, char **argv)
{
	Display *dpy;
	int num, den, thr;

	if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
		usage(argv[0]);
		return 0;
	}

	dpy = XOpenDisplay(NULL);
	if (!dpy) {
		fprintf(stderr, "bl-ptraccel: cannot open display %s\n",
			XDisplayName(NULL));
		return 1;
	}

	if (argc == 1) {
		XGetPointerControl(dpy, &num, &den, &thr);
		printf("accel %d/%d threshold %d\n", num, den, thr);
		XCloseDisplay(dpy);
		return 0;
	}

	if (argc == 2 && !strcmp(argv[1], "default")) {
		num = 2; den = 1; thr = 4;
	} else if (argc == 3 || argc == 4) {
		num = atoi(argv[1]);
		den = atoi(argv[2]);
		thr = (argc == 4) ? atoi(argv[3]) : 1;
		if (num <= 0 || den <= 0 || thr < 0) {
			fprintf(stderr, "bl-ptraccel: need num>0 den>0 thr>=0\n");
			XCloseDisplay(dpy);
			return 2;
		}
	} else {
		usage(argv[0]);
		XCloseDisplay(dpy);
		return 2;
	}

	XChangePointerControl(dpy, True, True, num, den, thr);
	XSync(dpy, False);
	XGetPointerControl(dpy, &num, &den, &thr);
	printf("accel %d/%d threshold %d\n", num, den, thr);
	XCloseDisplay(dpy);
	return 0;
}
EOF

# --- bl-xtest (local X smoke test) ---
mkdir -p "$P/bl-xtest/files"
cat > "$P/bl-xtest/PKG.yml" <<'EOF'
name: bl-xtest
version: 0.1.0
release: 8
desc: Minimal X client to validate Xfbdev (box + text, exits on key)
license: MIT
arch: [armv4t, armv5te, armv6]
source: local
sha256: skip
depends: [libx11]
makedepends: []
build: |
  "$CC" $CFLAGS $LDFLAGS -Os -o bl-xtest bl-xtest.c -lX11 -lxcb -lXau -lXdmcp -lpthread
  ls -l bl-xtest
package: |
  install -Dm755 bl-xtest "$PKGDIR/usr/bin/bl-xtest"
size_budget_kb: 128
EOF
cat > "$P/bl-xtest/files/bl-xtest.c" <<'EOF'
/* bl-xtest: minimal X client to validate Xfbdev + libX11.
 * Opens the display, draws a box + text with the core fixed font,
 * exits on any key. Usage: xinit /usr/bin/bl-xtest [-- :0] */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <X11/Xlib.h>

static int t_argc;
static char **t_argv;

static int want(const char *n)
{
	int i;
	if (t_argc < 3) return 1;
	for (i = 2; i < t_argc; i++)
		if (!strcmp(t_argv[i], n)) return 1;
	return 0;
}

int main(int argc, char **argv)
{
	t_argc = argc; t_argv = argv;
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
	/* Torture mode (fluxbox segfault triage): --torture runs each fill
	 * primitive with an XSync checkpoint so the server-killing call is
	 * named in the output. Exercises PolyFillRectangle (core 70, the
	 * fluxbox BadMatch), CopyArea, and point/line siblings. */
	if (argc > 1 && !strcmp(argv[1], "--torture")) {
		XSetForeground(d, gc, BlackPixel(d, s));
		/* Wait for MapNotify first: drawing to an unmapped window
		 * kills KDrive (NULL drawable), which is what we are triaging. */
		XSelectInput(d, w, ExposureMask | StructureNotifyMask);
		{
			XEvent e2;
			XWindowAttributes wa;
			int i;
			/* MapNotify fires at MapWindow time, possibly before we
			 * subscribed: if already viewable, do not wait. */
			XGetWindowAttributes(d, w, &wa);
			if (wa.map_state != IsViewable) {
				for (i = 0; i < 100; i++) {
					XNextEvent(d, &e2);
					if (e2.type == MapNotify) break;
				}
			}
			fprintf(stderr, "xtort: mapped\n");
		}
#define STEP(name, call) do { fprintf(stderr, "xtort: " name "\n"); call; XSync(d, 0); fprintf(stderr, "xtort: " name " ok\n"); } while (0)
		STEP("fill-rect", XFillRectangle(d, w, gc, 30, 30, 100, 60));
		STEP("fill-arc", XFillArc(d, w, gc, 150, 30, 80, 60, 0, 360 * 64));
		STEP("copy-area", XCopyArea(d, w, w, gc, 30, 30, 100, 60, 140, 90));
		STEP("lines", XDrawLines(d, w, gc, (XPoint[]){{10,140},{150,140},{150,100}}, 3, CoordModeOrigin));
		STEP("fill-poly", XFillPolygon(d, w, gc, (XPoint[]){{200,100},{260,100},{230,140}}, 3, Complex, CoordModeOrigin));
		STEP("point-single", XDrawPoint(d, w, gc, 50, 50));
		STEP("points-triple-origin", XDrawPoints(d, w, gc, (XPoint[]){{10,10},{20,20},{30,10}}, 3, CoordModeOrigin));
		STEP("points-triple-prev", XDrawPoints(d, w, gc, (XPoint[]){{10,10},{10,10},{10,0}}, 3, CoordModePrevious));
#undef STEP
		XCloseDisplay(d);
		return 0;
	}
	/* Headless-proof harness: draw on first Expose, snapshot the pixels
	 * back with XGetImage and write checksums to /tmp/bl-xtest.pixels,
	 * exit on key or after ~8s. Proves the draw path with no eyeballs
	 * (fb reads hang on trout, so ask the server instead). */
	{
		int i, drew = 0;
		unsigned long before = 0, after = 0;
		XImage *im;
		FILE *f;
		for (i = 0; i < 80; i++) {
			if (XPending(d)) {
				XNextEvent(d, &e);
				if (e.type == Expose && !drew) {
					XDrawRectangle(d, w, gc, 20, 20, 260, 120);
					XDrawString(d, w, gc, 40, 80, "balloon linux mobile", 20);
					XFlush(d);
					drew = 1;
				} else if (e.type == KeyPress) {
					break;
				}
			} else {
				if (drew) break;
				usleep(100000);
			}
		}
		im = XGetImage(d, w, 0, 0, 300, 160, AllPlanes, ZPixmap);
		if (im) {
			int x, y;
			for (y = 0; y < im->height; y += 7)
				for (x = 0; x < im->width; x += 7)
					after += XGetPixel(im, x, y);
			XDestroyImage(im);
		}
		f = fopen("/tmp/bl-xtest.pixels", "w");
		if (f) {
			fprintf(f, "drew=%d before=%lu after=%lu\n", drew, before, after);
			fclose(f);
		}
		printf("bl-xtest: drew=%d after=%lu\n", drew, after);
	}
	XCloseDisplay(d);
	return 0;
}
EOF
echo "xserver+fonts+xtest ok"
