#!/bin/sh
# bootstrap/22-packages-desktop.sh — foundation libs, text stack, X libs,
# three window managers. Usage: sh bootstrap/22-packages-desktop.sh [BLROOT]
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"
P="$root/packages"

gen() { # dir, then PKG.yml body lines follow on stdin
d="$1"; mkdir -p "$P/$d"; cat > "$P/$d/PKG.yml"
}
gen libffi <<'EOF'
name: libffi
version: 3.4.4
release: 1
desc: Foreign function interface (static, for glib)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://github.com/libffi/libffi/releases/download/v3.4.4/libffi-3.4.4.tar.gz
sha256: d66c56ad259a82cf2a9dfc408b32bf5da52371500b84745f7fb8b645712df676
depends: []
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-docs CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
size_budget_kb: 1024
EOF
gen pcre <<'EOF'
name: pcre
version: 8.45
release: 1
desc: Perl-compatible regex, no C++ and no JIT on softfloat ARM (static)
license: BSD-3-Clause
arch: [armv4t, armv5te, armv6]
source: https://downloads.sourceforge.net/project/pcre/pcre/8.45/pcre-8.45.tar.gz
sha256: 4e6ce03e0336e8b4a3d6c2b70b1c5e18590a5673a98186da90d4f33c23defc09
depends: []
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-cpp --disable-jit CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
size_budget_kb: 2048
EOF
gen glib <<'EOF'
name: glib
version: 2.56.4
release: 1
desc: GLib core (static, last autotools release; no fam/selinux/mount)
license: LGPL-2.1
arch: [armv4t, armv5te, armv6]
source: https://download.gnome.org/sources/glib/2.56/glib-2.56.4.tar.xz
sha256: 27f703d125efb07f8a743666b580df0b4095c59fc8750e8890132c91d437504c
depends: [libffi, pcre, zlib]
makedepends: []
build: |
  printf '%s\n' 'glib_cv_stack_grows=yes' 'glib_cv_uscore=no' 'ac_cv_func_posix_getpwuid_r=yes' 'ac_cv_func_posix_getgrgid_r=yes' > arm.cache
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-debug --disable-man --disable-gtk-doc --disable-fam --disable-selinux --disable-libmount --with-pcre=system --cache-file="$PWD/arm.cache" CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  mkdir -p pycompat
  printf '%s\n' 'import importlib.util as _u' 'def cache_from_source(path, debug_override=None):' '    return _u.cache_from_source(path) if debug_override is None else _u.cache_from_source(path, debug_override)' > pycompat/imp.py
  PYTHONPATH="$PWD/pycompat" make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/share/man" "$PKGDIR/usr/share/gtk-doc"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lpcre -lffi -lpthread|' $(find "$PKGDIR" -name "glib-2.0.pc" -o -name "gobject-2.0.pc" -o -name "gmodule-2.0.pc" -o -name "gio-2.0.pc" -o -name "gthread-2.0.pc")
size_budget_kb: 8192
EOF
gen libxml2 <<'EOF'
name: libxml2
version: 2.9.14
release: 1
desc: XML parser for openbox (static, no python/lzma)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://download.gnome.org/sources/libxml2/2.9/libxml2-2.9.14.tar.xz
sha256: 60d74a257d1ccec0475e749cba2f21559e48139efba6ff28224357c7c798dfee
depends: [zlib]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --without-python --without-lzma CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/share/man" "$PKGDIR/usr/bin"
size_budget_kb: 4096
EOF
gen expat <<'EOF'
name: expat
version: 2.4.9
release: 1
desc: XML stream parser for fontconfig (static)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://github.com/libexpat/libexpat/releases/download/R_2_4_9/expat-2.4.9.tar.bz2
sha256: 7f44d1469b110773a94b0d5abeeeffaef79f8bd6406b07e52394bcf48126437a
depends: []
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --without-docbook CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/share/man"
size_budget_kb: 1024
EOF
gen gperf <<'EOF'
name: gperf
version: 3.1
release: 1
desc: Perfect hash generator (HOST tool for fontconfig)
license: GPL-3.0
arch: [any]
host: true
source: https://ftp.gnu.org/gnu/gperf/gperf-3.1.tar.gz
sha256: 588546b945bba4b70b6a3a616e80b4ab466e3f33024a352fc2198112cdbb3ae2
depends: []
makedepends: []
build: |
  ./configure --prefix=/usr
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
size_budget_kb: 1024
EOF
gen fontconfig <<'EOF'
name: fontconfig
version: 2.13.1
release: 1
desc: Font configuration and matching (static, no nls)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://freedesktop.org/software/fontconfig/release/fontconfig-2.13.1.tar.bz2
sha256: f655dd2a986d7aa97e052261b36aa67b0a64989496361eca8d604e6414006741
depends: [expat, freetype, gperf, e2fsprogs]
makedepends: [gperf-host]
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --sysconfdir=/etc --localstatedir=/var --disable-shared --enable-static --disable-docs --disable-nls CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1) SUBDIRS="fontconfig fc-case fc-lang src fc-cache fc-cat fc-conflist fc-list fc-match fc-pattern fc-query fc-scan fc-validate conf.d its"
package: |
  make SUBDIRS="fontconfig fc-case fc-lang src fc-cache fc-cat fc-conflist fc-list fc-match fc-pattern fc-query fc-scan fc-validate conf.d its" install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/share/man" "$PKGDIR/etc/fonts/conf.avail" "$PKGDIR/var"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lexpat -lfreetype -lpng16 -lz -luuid|' $(find "$PKGDIR" -name "fontconfig.pc")
size_budget_kb: 4096
EOF
gen fribidi <<'EOF'
name: fribidi
version: 1.0.12
release: 1
desc: Unicode bidi algorithm for pango (static)
license: LGPL-2.1
arch: [armv4t, armv5te, armv6]
source: https://github.com/fribidi/fribidi/releases/download/v1.0.12/fribidi-1.0.12.tar.xz
sha256: 0cd233f97fc8c67bb3ac27ce8440def5d3ffacf516765b91c2cc654498293495
depends: []
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-docs CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/bin"
size_budget_kb: 1024
EOF
gen cairo <<'EOF'
name: cairo
version: 1.16.0
release: 1
desc: 2D vector graphics incl. xlib backend (static, no GL)
license: LGPL-2.1
arch: [armv4t, armv5te, armv6]
source: https://www.cairographics.org/releases/cairo-1.16.0.tar.xz
sha256: 5e7b29b3f113ef870d1e3ecf8adf21f923396401604bda16d44be45e66052331
depends: [pixman, fontconfig, freetype, libpng, libx11, libxext, libxrender]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-gtk-doc --disable-xlib-xcb --enable-xlib --enable-ft --enable-fc --enable-png --disable-xcb --disable-gl --disable-glesv2 --disable-egl --disable-svg --disable-pdf --disable-ps --disable-script --disable-interpreter --disable-trace --x-includes="$OVERLAY/usr/include" --x-libraries="$OVERLAY/usr/lib" CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/bin"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lpixman-1 -lfontconfig -lexpat -lfreetype -lpng16 -lz -luuid -lX11 -lXext -lXrender -lxcb -lXau -lXdmcp -lpthread|' $(find "$PKGDIR" -name "cairo.pc" -o -name "cairo-xlib.pc")
size_budget_kb: 4096
EOF
gen harfbuzz <<'EOF'
name: harfbuzz
version: 2.6.8
release: 1
desc: Text shaping with glib integration (static)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://github.com/harfbuzz/harfbuzz/releases/download/2.6.8/harfbuzz-2.6.8.tar.xz
sha256: 6648a571a27f186e47094121f0095e1b809e918b3037c630c7f38ffad86e3035
depends: [freetype, glib]
makedepends: []
build: |
  CXX="${CC%gcc}g++"
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --with-glib=yes --with-freetype=yes --with-cairo=no --without-graphite2 --without-icu CC="$CC" CXX="$CXX" CXXFLAGS="$CFLAGS" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/bin"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lgobject-2.0 -lglib-2.0 -lffi -lpcre -lpthread -lfreetype -lpng16 -lz|' $(find "$PKGDIR" -name "harfbuzz.pc")
size_budget_kb: 4096
EOF
gen pango <<'EOF'
name: pango
version: 1.42.4
release: 1
desc: Text layout, Xft backend (static, last autotools release)
license: LGPL-2.1
arch: [armv4t, armv5te, armv6]
source: https://download.gnome.org/sources/pango/1.42/pango-1.42.4.tar.xz
sha256: 1d2b74cd63e8bd41961f2f8d952355aa0f9be6002b52c8aa7699d9f5da597c9d
depends: [glib, harfbuzz, cairo, fontconfig, freetype, libx11, libxft, fribidi]
makedepends: []
build: |
  CXX="${CC%gcc}g++"
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-gtk-doc CC="$CC" CXX="$CXX" CXXFLAGS="$CFLAGS" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/bin" "$PKGDIR/usr/share/man"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lgobject-2.0 -lgmodule-2.0 -lglib-2.0 -lffi -lpcre -lpthread -lharfbuzz -lfreetype -lpng16 -lz -lfontconfig -lexpat -luuid -lcairo -lpixman-1 -lX11 -lXext -lXrender -lxcb -lXau -lXdmcp -lXft -lfribidi|' $(find "$PKGDIR" -name "pango*.pc")
size_budget_kb: 8192
EOF
echo "desktop foundation ok"

genx() { # dir name version url sha desc deps
d="$1"; n="$2"; v="$3"; u="$4"; s="$5"; desc="$6"; deps="$7"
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
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static CC="\$CC" CFLAGS="\$CFLAGS" LDFLAGS="\$LDFLAGS"
  make -j\$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="\$PKGDIR"
  find "\$PKGDIR" -name '*.la' -delete
size_budget_kb: 1024
EOF
}
genx libxinerama libxinerama 1.1.4 https://www.x.org/releases/individual/lib/libXinerama-1.1.4.tar.bz2 0008dbd7ecf717e1e507eed1856ab0d9cf946d03201b85d5dcf61489bb02d720 "Xinerama extension library" "xineramaproto, libx11, libxext"
genx libxrandr libxrandr 1.5.2 https://www.x.org/releases/individual/lib/libXrandr-1.5.2.tar.bz2 8aea0ebe403d62330bb741ed595b53741acf45033d3bda1792f1d4cc3daee023 "RandR extension library" "randrproto, libx11, libxext, libxrender"
genx libxfixes libxfixes 5.0.3 https://www.x.org/releases/individual/lib/libXfixes-5.0.3.tar.bz2 de1cd33aff226e08cefd0e6759341c2c8e8c9faf8ce9ac6ec38d43e287b22ad6 "Xfixes extension library (matches fixesproto 5.0)" "fixesproto, libx11"
genx libxcursor libxcursor 1.2.0 https://www.x.org/releases/individual/lib/libXcursor-1.2.0.tar.bz2 3ad3e9f8251094af6fe8cb4afcf63e28df504d46bfa5a5529db74a505d628782 "Cursor management library" "libx11, libxrender, libxfixes"
genx libxft libxft 2.3.3 https://www.x.org/releases/individual/lib/libXft-2.3.3.tar.bz2 225c68e616dd29dbb27809e45e9eadf18e4d74c50be43020ef20015274529216 "X FreeType interface library" "freetype, fontconfig, libx11, libxrender"
genx libmatchbox libmatchbox 1.9 http://archive.debian.org/debian/pool/main/libm/libmatchbox/libmatchbox_1.9.orig.tar.gz f7054f93c57ba6b758d0e4f47d4d2dd96a7fe487e1157eb70a4d642910275aea "Matchbox toolkit library" "libx11, libxext, libxft, libjpeg, libpng"
echo "x libs + libmatchbox ok"

# malloc0 RUN-check preset (XORG_DEFAULT_OPTIONS family) + .pc flattening
for d in libxinerama libxrandr libxfixes libxcursor; do
	sed -i 's|./configure --host=arm-linux-musleabi --prefix=/usr|./configure --host=arm-linux-musleabi --prefix=/usr --disable-malloc0returnsnull|' "$P/$d/PKG.yml"
done
python3 - "$P" <<'EOF'
import sys
P = sys.argv[1]
fixes = {
 'libxinerama': ['-lXext', '-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxrandr':   ['-lXext', '-lXrender', '-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxfixes':   ['-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxcursor':  ['-lXfixes', '-lXrender', '-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
 'libxft':      ['-lfontconfig', '-lfreetype', '-lexpat', '-lpng16', '-lz', '-luuid', '-lXrender', '-lX11', '-lxcb', '-lXau', '-lXdmcp', '-lpthread'],
}
for pkg, libs in fixes.items():
    p = f'{P}/{pkg}/PKG.yml'
    s = open(p).read()
    add = ' '.join(libs)
    old = '  make install DESTDIR="$PKGDIR"'
    new = ('  make install DESTDIR="$PKGDIR"\n'
           '  find "$PKGDIR" -name \'*.la\' -delete\n'
           f'  sed -i -e \'s|^Libs: \\(.*\\)$|Libs: \\1 {add}|\' $(find "$PKGDIR" -name "*.pc")')
    assert old in s, pkg
    open(p, 'w').write(s.replace(old, new, 1))
print('xlib flatten ok')
EOF
sed -i 's|license: MIT|license: GPL-2.0|' "$P/libmatchbox/PKG.yml"

# --- matchbox 1.2 (needs LIBS for raw AC_CHECK_LIB probes) ---
mkdir -p "$P/matchbox"
cat > "$P/matchbox/PKG.yml" <<'EOF'
name: matchbox
version: 1.2
release: 1
desc: Matchbox stacking window manager for small screens (static)
license: GPL-2.0
arch: [armv4t, armv5te, armv6]
source: http://archive.debian.org/debian/pool/main/m/matchbox-window-manager/matchbox-window-manager_1.2.orig.tar.gz
sha256: 9bb7dfab1576eb7d2ed9e49101a29afd109ff3df48358503f8d788ba906e6797
depends: [libmatchbox, libx11, libxext]
makedepends: []
build: |
  export LIBS="-lxcb -lXau -lXdmcp -lpthread"
  ./configure --host=arm-linux-musleabi --prefix=/usr CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  rm -rf "$PKGDIR/usr/share/man"
size_budget_kb: 1024
EOF

# --- openbox 3.6.1 (graceful degradation, AC_PATH_XTRA pinned) ---
mkdir -p "$P/openbox"
cat > "$P/openbox/PKG.yml" <<'EOF'
name: openbox
version: 3.6.1
release: 1
desc: Openbox window manager (static; no sn/imlib2/svg/session)
license: GPL-2.0
arch: [armv4t, armv5te, armv6]
source: http://openbox.org/dist/openbox/openbox-3.6.1.tar.gz
sha256: 8b4ac0760018c77c0044fab06a4f0c510ba87eae934d9983b10878483bde7ef7
depends: [glib, pango, libxml2, libx11, libxext, libxinerama, libxrandr, libxcursor]
makedepends: []
build: |
  export LIBS="-lxcb -lXau -lXdmcp -lpthread -lz -lm"
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --disable-nls --disable-startup-notification --disable-imlib2 --disable-librsvg --x-includes="$OVERLAY/usr/include" --x-libraries="$OVERLAY/usr/lib" CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  rm -rf "$PKGDIR/usr/share/man" "$PKGDIR/usr/share/doc"
size_budget_kb: 4096
EOF

# --- fluxbox 1.3.7 (C++; static libstdc++; AC_FUNC_MALLOC cache) ---
mkdir -p "$P/fluxbox"
cat > "$P/fluxbox/PKG.yml" <<'EOF'
name: fluxbox
version: 1.3.7
release: 1
desc: Fluxbox window manager (static; no imlib2/xpm)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://sourceforge.net/projects/fluxbox/files/fluxbox/1.3.7/fluxbox-1.3.7.tar.gz
sha256: c99e2baa06fff1e96342b20415059d12ff1fa2917ade0173c75b2fa570295b9f
depends: [libx11, libxext, libxft, fontconfig, freetype, libxrender, libxinerama, libxrandr, fribidi]
makedepends: []
build: |
  CXX="${CC%gcc}g++"
  export LIBS="-lxcb -lXau -lXdmcp -lpthread"
  export ac_cv_func_malloc_0_nonnull=yes ac_cv_func_realloc_0_nonnull=yes
  LDFLAGS="$LDFLAGS -static-libstdc++ -static-libgcc"
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-nls --disable-imlib2 --disable-xpm --x-includes="$OVERLAY/usr/include" --x-libraries="$OVERLAY/usr/lib" CC="$CC" CXX="$CXX" CXXFLAGS="$CFLAGS" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  rm -rf "$PKGDIR/usr/share/man"
size_budget_kb: 4096
EOF
echo "WMs ok"

# --- libfakekey 0.1 + matchbox-keyboard 0.1+svn20080916 (touchscreen input) ---
# matchbox-keyboard hard-requires libfakekey (XTest key injection) and Xft;
# its tarball ships no pre-generated configure, so the recipe runs
# autoreconf on the host (autoconf/automake/libtool required).
mkdir -p "$P/libfakekey" "$P/matchbox-keyboard"
cat > "$P/libfakekey/PKG.yml" <<'EOF'
name: libfakekey
version: 0.1
release: 1
desc: XTest-based fake key events for matchbox-keyboard (static)
license: GPL-2.0
arch: [armv4t, armv5te, armv6]
source: https://archive.debian.org/debian/pool/main/libf/libfakekey/libfakekey_0.1.orig.tar.gz
sha256: 33f55905d6680aa4fba7c5c5809ae16a4220d827ddb655d7afb08c623dbdba82
depends: [libxtst, libx11, libxext]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/share/doc"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lXtst -lXext -lX11 -lxcb -lXau -lXdmcp -lpthread|' $(find "$PKGDIR" -name "*.pc")
size_budget_kb: 1024
EOF
cat > "$P/matchbox-keyboard/PKG.yml" <<'EOF'
name: matchbox-keyboard
version: 0.1+svn20080916
release: 1
desc: On-screen touchscreen keyboard for matchbox/X (static)
license: GPL-2.0
arch: [armv4t, armv5te, armv6]
source: https://archive.debian.org/debian/pool/main/m/matchbox-keyboard/matchbox-keyboard_0.1+svn20080916.orig.tar.gz
sha256: 76d92da85303cebce374e94f44732c114dea2a6b39a03cc91c615ef0e8196737
depends: [libfakekey, libxft, expat, libx11]
makedepends: []
build: |
  # No pre-generated configure in the tarball: needs host
  # autoconf/automake/libtool (same host assumed by build.sh already).
  autoreconf -fi
  export LIBS="-lxcb -lXau -lXdmcp -lpthread"
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  rm -rf "$PKGDIR/usr/share/man"
size_budget_kb: 2048
EOF
echo "touchscreen keyboard ok"

# --- compat toolkit: GTK+ 1.2 / GTK+ 2 / SDL 1.2 (old but alive) ---
# Last autotools releases throughout (atk 2.28.1, gdk-pixbuf 2.36.12):
# new software can be patched against these, and old applications build
# and run without extra work. Static world throughout.
mkdir -p "$P/glib12" "$P/gtk1" "$P/atk" "$P/gdk-pixbuf" "$P/gtk2" "$P/sdl"
cat > "$P/glib12/PKG.yml" <<'EOF'
name: glib12
version: 1.2.10
release: 1
desc: GLib 1.2 for GTK+ 1.2 (static; ships glib-config)
license: LGPL-2.1
arch: [armv4t, armv5te, armv6]
source: https://download.gnome.org/sources/glib/1.2/glib-1.2.10.tar.gz
sha256: 6e1ce7eedae713b11db82f11434d455d8a1379f783a79812cd2e05fc024a8d9f
depends: []
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/share/man"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lpthread -lm|' $(find "$PKGDIR" -name "glib.pc")
size_budget_kb: 2048
EOF
cat > "$P/gtk1/PKG.yml" <<'EOF'
name: gtk1
version: 1.2.10
release: 1
desc: GTK+ 1.2 legacy toolkit (static; for old apps and patching new ones)
license: LGPL-2.0
arch: [armv4t, armv5te, armv6]
source: https://download.gnome.org/sources/gtk+/1.2/gtk+-1.2.10.tar.gz
sha256: 3fb843ea671c89b909fd145fa09fd2276af3312e58cbab29ed1c93b462108c34
depends: [glib12, libx11, libxext]
makedepends: []
build: |
  # gtk 1.2 probes glib via the glib-config script, not pkg-config:
  # overlay bin dir must be on PATH (glib12 stages it there).
  export PATH="$OVERLAY/usr/bin:$PATH"
  export LIBS="-lxcb -lXau -lXdmcp -lpthread"
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-nls --with-x --x-includes="$OVERLAY/usr/include" --x-libraries="$OVERLAY/usr/lib" CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/share/man" "$PKGDIR/usr/bin"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lglib -lX11 -lXext -lxcb -lXau -lXdmcp -lpthread -lm|' $(find "$PKGDIR" -name "gtk+.pc")
size_budget_kb: 8192
EOF
cat > "$P/atk/PKG.yml" <<'EOF'
name: atk
version: 2.28.1
release: 1
desc: Accessibility toolkit for GTK+ 2 (static; last autotools release)
license: LGPL-2.1
arch: [armv4t, armv5te, armv6]
source: https://download.gnome.org/sources/atk/2.28/atk-2.28.1.tar.xz
sha256: cd3a1ea6ecc268a2497f0cd018e970860de24a6d42086919d6bf6c8e8d53f4fc
depends: [glib]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-gtk-doc CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/share/man" "$PKGDIR/usr/share/gtk-doc"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lgobject-2.0 -lgmodule-2.0 -lglib-2.0 -lffi -lpcre -lpthread|' $(find "$PKGDIR" -name "atk.pc")
size_budget_kb: 2048
EOF
cat > "$P/gdk-pixbuf/PKG.yml" <<'EOF'
name: gdk-pixbuf
version: 2.36.12
release: 1
desc: Image loaders for GTK+ 2 (static, png+jpeg built in, no modules)
license: LGPL-2.1
arch: [armv4t, armv5te, armv6]
source: https://download.gnome.org/sources/gdk-pixbuf/2.36/gdk-pixbuf-2.36.12.tar.xz
sha256: fff85cf48223ab60e3c3c8318e2087131b590fd6f1737e42cb3759a3b427a334
depends: [glib, libpng, libjpeg]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-gtk-doc --disable-man --disable-introspection --disable-modules --without-libtiff --with-included-loaders=png,jpeg --with-x11 CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/bin" "$PKGDIR/usr/share/man" "$PKGDIR/usr/share/gtk-doc"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lgobject-2.0 -lgmodule-2.0 -lglib-2.0 -lffi -lpcre -lpthread -lpng16 -lz -ljpeg|' $(find "$PKGDIR" -name "gdk-pixbuf-2.0.pc")
size_budget_kb: 4096
EOF
cat > "$P/gtk2/PKG.yml" <<'EOF'
name: gtk2
version: 2.24.33
release: 1
desc: GTK+ 2 legacy toolkit (static; for old apps and patching new ones)
license: LGPL-2.1
arch: [armv4t, armv5te, armv6]
source: https://download.gnome.org/sources/gtk+/2.24/gtk+-2.24.33.tar.xz
sha256: ac2ac757f5942d318a311a54b0c80b5ef295f299c2a73c632f6bfb1ff49cc6da
depends: [glib, atk, pango, cairo, gdk-pixbuf, libx11, libxext, libxrender, libxinerama, libxrandr, libxcursor]
makedepends: []
build: |
  # Cross-install-safe by design: icon cache ships prebuilt and its
  # rebuild rule is commented out unless maintainer mode; the immodules
  # cache hook is skipped when CROSS_COMPILING. XInput off (no libxi
  # recipe yet) — touchscreens arrive as core pointer events anyway.
  CXX="${CC%gcc}g++"
  export LIBS="-lxcb -lXau -lXdmcp -lpthread"
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-gtk-doc --disable-man --disable-cups --disable-papi --with-xinput=no --with-x --x-includes="$OVERLAY/usr/include" --x-libraries="$OVERLAY/usr/lib" CC="$CC" CXX="$CXX" CXXFLAGS="$CFLAGS" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/bin" "$PKGDIR/usr/share/man" "$PKGDIR/usr/share/gtk-doc" "$PKGDIR/usr/share/themes/Default"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -latk-1.0 -lgdk_pixbuf-2.0 -lpng16 -ljpeg -lz -lpangoxft-1.0 -lpangoft2-1.0 -lpango-1.0 -lgobject-2.0 -lgmodule-2.0 -lglib-2.0 -lffi -lpcre -lpthread -lcairo -lpixman-1 -lfontconfig -lexpat -lfreetype -luuid -lX11 -lXext -lXrender -lXinerama -lXrandr -lXcursor -lXfixes -lxcb -lXau -lXdmcp|' $(find "$PKGDIR" -name "gtk+-2.0.pc")
size_budget_kb: 16384
EOF
cat > "$P/sdl/PKG.yml" <<'EOF'
name: sdl
version: 1.2.15
release: 1
desc: SDL 1.2 multimedia layer (static, X11 video, dummy audio)
license: LGPL-2.1
arch: [armv4t, armv5te, armv6]
source: https://www.libsdl.org/release/SDL-1.2.15.tar.gz
sha256: d6d316a793e5e348155f0dd93b979798933fb98aa1edebcc108829d6474aad00
depends: [libx11, libxext]
makedepends: []
build: |
  # Audio backends off (no ALSA/OSS/ESD/Pulse on device yet — dummy
  # audio); X11 video on, DGA off. Everything else autodetects against
  # the hermetic overlay, so the result is deterministic.
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static --disable-oss --disable-alsa --disable-esd --disable-pulseaudio --disable-arts --disable-nas --disable-x11-shared --disable-dga --x-includes="$OVERLAY/usr/include" --x-libraries="$OVERLAY/usr/lib" CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  rm -rf "$PKGDIR/usr/share/man"
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lX11 -lXext -lxcb -lXau -lXdmcp -lpthread -lm -ldl|' $(find "$PKGDIR" -name "sdl.pc")
size_budget_kb: 8192
EOF
echo "compat toolkit ok"

# --- libmatchbox png15 patch (whitespace-exact: generated, then verified) ---
mkdir -p "$P/libmatchbox/patches"
python3 - "$P/libmatchbox/patches/0001-png15-jmpbuf.patch" <<'EOF'
import sys
dst = sys.argv[1]
h1body = ([
  '     return NULL;',
  '   }',
  '',
  '-  if ( setjmp( png_ptr->jmpbuf ) ) {',
  '+  if ( setjmp( png_jmpbuf(png_ptr) ) ) {',
  '     png_destroy_read_struct( &png_ptr, &info_ptr, NULL);',
  '     fclose(fd);',
  '     return NULL;'])
# NOTE: blank context lines below are SINGLE SPACES (unified format);
# a truly empty line breaks patch parsing.
h2body = ([
  '  ',
  '-  if ( info_ptr->color_type == PNG_COLOR_TYPE_RGB_ALPHA ',
  '-       || info_ptr->color_type == PNG_COLOR_TYPE_GRAY_ALPHA',
  '+  if ( color_type == PNG_COLOR_TYPE_RGB_ALPHA',
  '+       || color_type == PNG_COLOR_TYPE_GRAY_ALPHA',
  '        )',
  '     *has_alpha = 1;',
  '   else'])
def ck(b):
    # NOTE: truly-empty lines count as context on both sides (like patch);
    # single-space lines are context content, never bare ''.
    o = sum(1 for l in b if l[:1] in (' ', '-') or l == '')
    n = sum(1 for l in b if l[:1] in (' ', '+') or l == '')
    return o, n
o1, n1 = ck([l for l in h1body if not l.startswith('@@')])
o2, n2 = ck([l for l in h2body if not l.startswith('@@')])
assert (o1, n1) == (7, 7), (o1, n1)
assert (o2, n2) == (6, 6), (o2, n2)
out = (['libpng >= 1.5 hides png_struct: use the png_jmpbuf() accessor.',
 'libpng >= 1.5 also hides png_info_struct: use the local color_type',
 'already read via png_get_IHDR.',
 '--- a/libmb/mbpixbuf.c',
 '+++ b/libmb/mbpixbuf.c',
 '@@ -247,%d +247,%d @@' % (o1, n1)] + h1body +
 ['@@ -271,%d +271,%d @@' % (o2, n2)] + h2body)
open(dst, 'w').write('\n'.join(out) + '\n')
print('libmatchbox patch ok')
EOF
echo "desktop packages done"
