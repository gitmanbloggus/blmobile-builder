#!/bin/sh
# bootstrap/30-builder-board.sh — builder scripts, Kconfig, defconfigs,
# board ports, bin manifests, top Makefile, SPECs.
# Usage: sh bootstrap/30-builder-board.sh [BLROOT]
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"
B="$root/builder"
mkdir -p "$B/configs" "$B/scripts" "$B/initramfs" "$root/board/qemu-arm" \
	"$root/board/htc-dream" "$root/board/htc-hd2" "$root/bin/qcom/msm7201a" \
	"$root/bin/qcom/qsd8250"

cat > "$B/Makefile" <<'EOF'
# Balloon Linux Mobile — builder frontend.
# Reuses the downstream kernel's Kconfig tools (conf/mconf).
# device.yml stays authoritative for hardware; Kconfig selects the build.
#
# Usage (from repo root or builder/):
#   make -C builder defconfig BOARD=qemu-arm
#   make -C builder menuconfig [KERNEL_SRC=/path/to/kernel]
#   make -C builder rootfs image
#
# Env:
#   BOARD        board codename (== board/<codename>/device.yml)
#   KERNEL_SRC   downstream kernel checkout (has scripts/kconfig/)
#   KERNEL_REF   id from toolchain/kernel-refs.yml (checkout at toolchain/src/<id>)
#   KCONFIG_CONFIG  output config (default: builder/.config)

TOP        := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
BUILDER    := $(TOP)/builder
KCONFIG_CONFIG ?= $(BUILDER)/.config
export KCONFIG_CONFIG

KCONFIG_TOP := $(BUILDER)/Kconfig
DEFCONFIG_DIR := $(BUILDER)/configs

CONF  := $(BUILDER)/scripts/kconfig-find.sh conf
MCONF := $(BUILDER)/scripts/kconfig-find.sh mconf

# Generated source lists (board + package Kconfig fragments).
KCONFIG_BOARD := $(BUILDER)/Kconfig.board
KCONFIG_PKGS  := $(BUILDER)/Kconfig.pkgs

BOARD ?=
VARIANT ?=
# Variant defconfigs: configs/<board>-<variant>_defconfig (e.g. htc-dream-fluxbox).
# Falls back to configs/<board>_defconfig. device.yml/board logic always uses BOARD.
DEFCFG := $(DEFCONFIG_DIR)/$(BOARD)-$(VARIANT)_defconfig
ifeq ($(wildcard $(DEFCFG)),)
DEFCFG := $(DEFCONFIG_DIR)/$(BOARD)_defconfig
endif
KERNEL_REF ?= $(shell grep -E '^CONFIG_BL_KERNEL_REF=' $(KCONFIG_CONFIG) 2>/dev/null | cut -d'"' -f2)
export KERNEL_REF KERNEL_SRC VARIANT

.PHONY: help defconfig menuconfig oldconfig rootfs image check-board gen-kconfig-sources sdcard

help:
	@echo "Targets:"
	@echo "  defconfig BOARD=<codename> [VARIANT=<variant>]  copy configs/<board>[-<variant>]_defconfig"
	@echo "  menuconfig                  Kconfig UI (kernel mconf) on $(KCONFIG_TOP)"
	@echo "  oldconfig                   resolve deps via kernel conf"
	@echo "  rootfs image                build (reads .config + board/<b>/device.yml)"
	@echo "  sdcard DEV=/dev/sdX YES=1   partition + install to REAL card (needs root)"
	@echo "Env: KERNEL_SRC= KERNEL_REF= KCONFIG_CONFIG= VARIANT="

check-board:
	@if [ -z "$(BOARD)" ] && ! grep -q '^CONFIG_BL_BOARD=' $(KCONFIG_CONFIG) 2>/dev/null; then \
		echo "BOARD= is required (no .config yet). Try: make defconfig BOARD=qemu-arm" >&2; exit 1; fi
	@if [ -n "$(BOARD)" ] && [ ! -f "$(TOP)/board/$(BOARD)/device.yml" ]; then \
		echo "board/$(BOARD)/device.yml not found" >&2; exit 1; fi

# Collect: board/<*>/Kconfig -> Kconfig.board, packages/*/Kconfig -> Kconfig.pkgs
gen-kconfig-sources:
	@{ echo '# GENERATED — do not edit. Run: make gen-kconfig-sources'; \
	   if [ -n "$(BOARD)" ] && [ -f "$(TOP)/board/$(BOARD)/Kconfig" ]; then \
	     echo 'source "board/$(BOARD)/Kconfig"'; \
	   else \
	     for k in $(TOP)/board/*/Kconfig; do \
	       [ -f "$$k" ] || continue; \
	       b=$$(basename $$(dirname "$$k")); \
	       echo "source \"board/$$b/Kconfig\""; \
	     done; \
	   fi; } > $(KCONFIG_BOARD)
	@{ echo '# GENERATED — do not edit.'; \
	   for k in $(TOP)/packages/*/Kconfig; do \
	     [ -f "$$k" ] || continue; \
	     p=$$(basename $$(dirname "$$k")); \
	     echo "source \"packages/$$p/Kconfig\""; \
	   done; } > $(KCONFIG_PKGS)

defconfig: gen-kconfig-sources
	@if [ -z "$(BOARD)" ]; then echo "usage: make defconfig BOARD=<codename> [VARIANT=<variant>]" >&2; exit 1; fi
	@if [ ! -f "$(DEFCFG)" ]; then echo "no $(DEFCFG)" >&2; exit 1; fi
	@if [ ! -f "$(TOP)/board/$(BOARD)/device.yml" ]; then echo "no board/$(BOARD)/device.yml" >&2; exit 1; fi
	cp "$(DEFCFG)" "$(KCONFIG_CONFIG)"
	@if $(CONF) --olddefconfig "$(KCONFIG_TOP)" 2>/dev/null || $(CONF) -o "$(KCONFIG_TOP)" 2>/dev/null; then \
		echo "validated $(KCONFIG_CONFIG) via kernel conf"; \
	else \
		echo "note: kernel conf not found (set KERNEL_SRC=); using defconfig copy as-is" >&2; \
	fi
	@echo "wrote $(KCONFIG_CONFIG) for BOARD=$(BOARD) VARIANT=$(VARIANT)"

menuconfig: gen-kconfig-sources
	@$(MCONF) "$(KCONFIG_TOP)"

oldconfig: gen-kconfig-sources
	@$(CONF) --oldconfig "$(KCONFIG_TOP)" || $(CONF) -o "$(KCONFIG_TOP)"

rootfs: check-board
	@$(BUILDER)/mkrootfs.sh

image: check-board
	@$(BUILDER)/mkimage.sh

sdcard: check-board
	@if [ -z "$(DEV)" ]; then echo "usage: make sdcard DEV=/dev/sdX YES=1" >&2; exit 1; fi
	@if [ "$(YES)" = "1" ]; then $(BUILDER)/mk-sd.sh --dev "$(DEV)" --yes; \
	else $(BUILDER)/mk-sd.sh --dev "$(DEV)"; fi
EOF

cat > "$root/Makefile" <<'EOF'
# Repo-root convenience wrapper. Real logic lives in builder/Makefile.
# Preserves: make defconfig BOARD=<codename>
%:
	$(MAKE) -C builder $*
EOF
echo "Makefiles ok"

cat > "$B/Kconfig" <<'EOF'
mainmenu "Balloon Linux Mobile Builder"

comment "Hardware truth lives in board/<codename>/device.yml. Kconfig only selects what to build."

config BL_BOARD
	string "Target board codename"
	default "qemu-arm"
	help
	  Must match a directory in board/<codename>/ with a
	  device.yml. Example: qemu-arm, htc-dream.
	  Set via: make defconfig BOARD=<codename>

config BL_KERNEL_REF
	string "Downstream kernel ref id"
	default "versatile-2.6.32"
	help
	  Must match an id in toolchain/kernel-refs.yml.
	  The kernel tree is also the source of the Kconfig
	  frontend (scripts/kconfig/conf, mconf). See
	  builder/scripts/kconfig-find.sh and KERNEL_SRC=.

source "builder/Kconfig.profiles"
source "builder/Kconfig.packages"

comment "Board-specific options (sourced if the board provides them)"
# Each board may ship board/<codename>/Kconfig. It is sourced
# by the generated Kconfig.board file (see builder/Makefile).
# Do not edit the generated file.
try_source "builder/Kconfig.board"

config BL_ROOTFS_MB
	int "Rootfs size cap (MB)"
	range 16 128
	default 32
	help
	  Enforced by mkrootfs.sh. 32 MB NAND budget keeps
	  images bootable on 32 MB RAM targets.

config BL_INITRAMFS_MB
	int "Initramfs size cap (MB)"
	range 2 16
	default 8

config BL_ROOTFS_OVERLAY
	string "Extra rootfs overlay directories (space-separated)"
	default ""
	help
	  Directories copied into the rootfs staging tree after packages,
	  kernel modules and cleanup, in listed order (later directories
	  override earlier ones). Relative paths are resolved from the
	  repository root; absolute paths are allowed.
	  board/<codename>/overlay/rootfs/ is always applied first if it
	  exists, before these extra directories.

config BL_INITRAMFS_OVERLAY
	string "Extra initramfs overlay directories (space-separated)"
	default ""
	help
	  Directories copied into the initramfs staging tree after /init,
	  busybox, kernel modules and initramfs-extra, in listed order
	  (later directories override earlier ones). Relative paths are
	  resolved from the repository root; absolute paths are allowed.
	  board/<codename>/overlay/initramfs/ is always applied first if it
	  exists, before these extra directories.

config BL_BOOT_IMG
	bool "Build boot.img (mkbootimg)"
	default y

config BL_SD_IMG
	bool "Build raw sd-img"
	default n

config BL_REPRODUCIBLE
	bool "Reproducible build (SOURCE_DATE_EPOCH + SHA256SUMS)"
	default y
EOF

cat > "$B/Kconfig.profiles" <<'EOF'
menu "Base profile"

choice BL_PROFILE
	prompt "Base profile"
	default BL_PROFILE_MINIMAL
	help
	  Minimal boots to shell in <= 12 MB RSS. Phone adds
	  dialer/SMS on top. device.yml blobs + drv modules are
	  always pulled per-board on top of the profile.

config BL_PROFILE_MINIMAL
	bool "minimal (busybox + musl + bl-init)"
	select BL_PKG_BPM
	select BL_PKG_BUSYBOX
	select BL_PKG_MUSL
	select BL_PKG_BL_INIT
	select BL_PKG_BL_KEYMAPS
	select BL_PKG_CA_CERTIFICATES
	select BL_PKG_VITAL

config BL_PROFILE_PHONE
	bool "phone (minimal + dialer + sms)"
	select BL_PKG_BPM
	select BL_PKG_BUSYBOX
	select BL_PKG_MUSL
	select BL_PKG_BL_INIT
	select BL_PKG_BL_KEYMAPS
	select BL_PKG_CA_CERTIFICATES
	select BL_PKG_VITAL
	select BL_PKG_BL_DIALER
	select BL_PKG_BL_SMS

config BL_PROFILE_DESKTOP
	bool "desktop (phone + Xfbdev + window manager)"
	select BL_PKG_BPM
	select BL_PKG_BUSYBOX
	select BL_PKG_MUSL
	select BL_PKG_BL_INIT
	select BL_PKG_BL_KEYMAPS
	select BL_PKG_CA_CERTIFICATES
	select BL_PKG_VITAL
	select BL_PKG_FONTCONFIG
	select BL_PKG_XSERVER
	select BL_PKG_XINIT
	select BL_PKG_XKBCOMP
	select BL_PKG_XKEYBOARD_CONFIG
	select BL_PKG_FONT_MISC_MISC
	select BL_PKG_FONT_CURSOR_MISC
	select BL_PKG_FONT_ALIAS
	select BL_PKG_LIBXINERAMA
	select BL_PKG_LIBXRANDR
	select BL_PKG_LIBXCURSOR
	select BL_PKG_LIBXFT
	select BL_PKG_LIBGCC

endchoice

choice BL_WM
	prompt "Window manager (desktop profile)"
	depends on BL_PROFILE_DESKTOP
	default BL_WM_MATCHBOX
	help
	  Per-board convention (set in configs/<board>[-<variant>]_defconfig):
	  openbox/fluxbox on >=64MB boards, matchbox below. Overridable here.

config BL_WM_OPENBOX
	bool "openbox (needs ~64MB+)"
	select BL_PKG_OPENBOX
	select BL_PKG_GLIB
	select BL_PKG_PANGO
	select BL_PKG_LIBXML2

config BL_WM_MATCHBOX
	bool "matchbox (fits 32MB)"
	select BL_PKG_MATCHBOX
	select BL_PKG_LIBMATCHBOX

config BL_WM_FLUXBOX
	bool "fluxbox (>=64MB, openbox alternative)"
	select BL_PKG_FLUXBOX

config BL_WM_THYMEWM
	bool "thymewm (LVGL shell + direct fbdev/X11 WM)"
	select BL_PKG_THYMEWM
	help
	  Mobile-first window manager and LVGL home-screen shell. Runs
	  natively on /dev/fb0 with evdev touch/keypad input (no Xorg
	  needed for the shell); X11 apps use the offscreen X server
	  handoff. Statically linked, ~5MB including the Crazy Home Lite
	  theme, widgets and apps catalogue.

endchoice

endmenu
EOF

cat > "$B/scripts/kconfig-find.sh" <<'EOF'
#!/bin/sh
# Locate (and if needed, build) the kernel Kconfig frontend.
# Reuses the downstream kernel tree — never vendors kconfig.
# Usage: kconfig-find.sh conf|mconf
# Env: KERNEL_SRC (preferred) or KERNEL_REF + toolchain/kernel-refs.yml lookup.
set -eu

prog="${1:?usage: kconfig-find.sh conf|mconf}"

# 1. Explicit kernel tree wins.
if [ -n "${KERNEL_SRC:-}" ] && [ -x "$KERNEL_SRC/scripts/kconfig/$prog" ]; then
	exec "$KERNEL_SRC/scripts/kconfig/$prog"
fi

# 2. Try to resolve KERNEL_REF via toolchain/kernel-refs.yml (id -> checkout dir).
# Expected checkout: toolchain/src/<id>/ (see toolchain/SPEC.md).
here="$(dirname "$0")"
root="$here/../.."
ref="${KERNEL_REF:-}"
if [ -n "$ref" ] && [ -x "$root/toolchain/src/$ref/scripts/kconfig/$prog" ]; then
	exec "$root/toolchain/src/$ref/scripts/kconfig/$prog"
fi

# 3. Build it from the kernel tree if sources are present but binary is not.
for ks in "${KERNEL_SRC:-}" "$root/toolchain/src/${ref:-__none__}"; do
	if [ -n "$ks" ] && [ -f "$ks/scripts/kconfig/Makefile" ]; then
		if make -C "$ks" "scripts/kconfig/$prog" >/dev/null 2>&1; then
			exec "$ks/scripts/kconfig/$prog"
		fi
	fi
done

# 4. Fallback: system kconfig tools (e.g. from kconfig package) or kconfiglib.
if command -v "$prog" >/dev/null 2>&1; then
	exec "$prog"
fi
if [ "$prog" = "menuconfig" ] && command -v menuconfig.py >/dev/null 2>&1; then
	exec menuconfig.py
fi

cat >&2 <<EOF2
kconfig-find.sh: cannot find '$prog'.
Set KERNEL_SRC=/path/to/downstream-kernel (with scripts/kconfig/),
or install a system '$prog' binary.
EOF2
exit 1
EOF
chmod +x "$B/scripts/kconfig-find.sh"
echo "Kconfig core ok"

cat > "$B/Kconfig.packages" <<'EOF'
menu "Packages (from packages/*/PKG.yml)"

comment "Core utils — names must match packages/<pkgname>/PKG.yml"

config BL_PKG_BPM
	bool "bpm (on-device package manager)"
	default y
	help
	  The package manager itself. Without it an image can only be
	  reflashed wholesale, which makes this a buildroot-style image
	  builder rather than a distribution. Its default repo is
	  http://192.168.0.200:8000, which is what `buildctl serve` hosts
	  over usb0.

config BL_PKG_BUSYBOX
	bool "busybox"
	default y

config BL_PKG_MUSL
	bool "musl (libc)"
	default y

config BL_PKG_BL_INIT
	bool "bl-init (init + hooks)"
	default y

config BL_PKG_BL_KEYMAPS
	bool "bl-keymaps (console maps + loader)"
	default y

config BL_PKG_CA_CERTIFICATES
	bool "ca-certificates (HTTPS bundle)"
	default y

config BL_PKG_VITAL
	bool "vital (bpm entry for the base set)"
	default y

config BL_PKG_BL_DIALER
	bool "bl-dialer (GSM dialer)"
	default n
	depends on BL_PROFILE_PHONE

config BL_PKG_BL_SMS
	bool "bl-sms"
	default n
	depends on BL_PROFILE_PHONE

config BL_PKG_BL_USBNET
	bool "bl-usbnet (g_ether + usb0 for SSH)"
	default n

config BL_PKG_DROPBEAR
	bool "dropbear (SSH server/client)"
	default n

comment "Per-package dirs may ship packages/<pkg>/Kconfig with extra tunables; sourced below when present"

# Generated by builder/Makefile from packages/*/Kconfig (see Kconfig.pkgs).
# Do not edit by hand.
try_source "builder/Kconfig.pkgs"

endmenu

menu "Connectivity + disk tools"

config BL_PKG_WPA_SUPPLICANT
	bool "wpa-supplicant (WPA/WPA2, WEXT)"
	default n

config BL_PKG_WIRELESS_TOOLS
	bool "wireless-tools (iwconfig)"
	default n

config BL_PKG_IW
	bool "iw (nl80211 Wi-Fi config)"
	default n

config BL_PKG_B43_FIRMWARE
	bool "b43-firmware (BCM4325 WiFi LP-PHY)"
	default n

config BL_PKG_BCM4325_BT_FIRMWARE
	bool "bcm4325-bt-firmware (BCM4325 Bluetooth HCD)"
	default n

config BL_PKG_E2FSPROGS
	bool "e2fsprogs (fsck/mke2fs for SD root)"
	default n

config BL_PKG_BL_FBV
	bool "bl-fbv (framebuffer image viewer)"
	default n

config BL_PKG_BL_SPLASH
	bool "bl-splash (tiny framebuffer loading screen)"
	default n

config BL_PKG_LINUX_FIRMWARE
	bool "linux-firmware (curated wifi subset: wl1251/bcm4329/libertas)"
	default n

endmenu

menu "Libraries (static, for dependents)"

config BL_PKG_ZLIB
	bool "zlib"
	default n

config BL_PKG_LIBPNG
	bool "libpng"
	default n

config BL_PKG_LIBJPEG
	bool "libjpeg-turbo"
	default n

config BL_PKG_LIBFFI
	bool "libffi (for glib)"
	default n

config BL_PKG_PCRE
	bool "pcre (for glib, no JIT)"
	default n

config BL_PKG_GLIB
	bool "glib"
	default n

config BL_PKG_LIBXML2
	bool "libxml2 (for openbox)"
	default n

config BL_PKG_EXPAT
	bool "expat (for fontconfig)"
	default n

config BL_PKG_FONTCONFIG
	bool "fontconfig"
	default n

config BL_PKG_FRIBIDI
	bool "fribidi (for pango)"
	default n

config BL_PKG_CAIRO
	bool "cairo (xlib backend)"
	default n

config BL_PKG_HARFBUZZ
	bool "harfbuzz (no glib/graphite)"
	default n

config BL_PKG_PANGO
	bool "pango"
	default n

config BL_PKG_LIBGCC
	bool "libgcc runtime (for C++ unwinding)"
	default n

config BL_PKG_LIBPCIACCESS
	bool "libpciaccess (for the Xorg server)"
	default n

config BL_PKG_EUDEV
	bool "eudev libudev only (for xf86-input-evdev)"
	default n

config BL_PKG_LIBEVDEV
	bool "libevdev (for xf86-input-evdev)"
	default n

config BL_PKG_MTDEV
	bool "mtdev (multitouch, for xf86-input-evdev)"
	default n

comment "Compat toolkit (old but alive: patch new code against these, run old apps as-is)"

config BL_PKG_GLIB12
	bool "glib12 (GLib 1.2 for GTK+ 1.2)"
	default n

config BL_PKG_GTK1
	bool "gtk1 (GTK+ 1.2 legacy toolkit)"
	default n

config BL_PKG_ATK
	bool "atk (for GTK+ 2)"
	default n

config BL_PKG_GDK_PIXBUF
	bool "gdk-pixbuf (image loaders for GTK+ 2)"
	default n

config BL_PKG_LIBXI
	bool "libxi (XInput2; gtk3 x11 backend, libxtst)"
	default n

config BL_PKG_LIBEPOXY
	bool "libepoxy (GL entry points; hard dep of gtk3)"
	default n

config BL_PKG_GTK3
	bool "gtk3 (GTK+ 3.22, x11 backend, no a11y bridge)"
	default n

config BL_PKG_THYMEWM
	bool "thymewm (mobile X11 WM + LVGL shell)"
	default n

config BL_PKG_GTK2
	bool "gtk2 (GTK+ 2 legacy toolkit)"
	default n

config BL_PKG_SDL
	bool "sdl (SDL 1.2, X11 video)"
	default n

config BL_PKG_LIBXTST
	bool "libxtst (XTest, for libfakekey)"
	default n

config BL_PKG_LIBFAKEKEY
	bool "libfakekey (fake keys for matchbox-keyboard)"
	default n

endmenu

menu "X core (KDrive Xfbdev stack, Phase 3)"

comment "Protocol headers (build-time)"

config BL_PKG_UTIL_MACROS
	bool "util-macros (autoconf macros)"
	default n

config BL_PKG_XPROTO
	bool "xproto"
	default n

config BL_PKG_XEXTPROTO
	bool "xextproto"
	default n

config BL_PKG_KBPROTO
	bool "kbproto"
	default n

config BL_PKG_INPUTPROTO
	bool "inputproto"
	default n

config BL_PKG_RENDERPROTO
	bool "renderproto"
	default n

config BL_PKG_RANDRPROTO
	bool "randrproto"
	default n

config BL_PKG_FIXESPROTO
	bool "fixesproto"
	default n

config BL_PKG_DAMAGEPROTO
	bool "damageproto"
	default n

config BL_PKG_COMPOSITEPROTO
	bool "compositeproto"
	default n

config BL_PKG_XINERAMAPROTO
	bool "xineramaproto"
	default n

config BL_PKG_RECORDPROTO
	bool "recordproto"
	default n

config BL_PKG_SCRNSAVERPROTO
	bool "scrnsaverproto"
	default n

config BL_PKG_RESOURCEPROTO
	bool "resourceproto"
	default n

config BL_PKG_XCMISCPROTO
	bool "xcmiscproto"
	default n

config BL_PKG_BIGREQSPROTO
	bool "bigreqsproto"
	default n

config BL_PKG_FONTSPROTO
	bool "fontsproto"
	default n

config BL_PKG_XF86BIGFONTPROTO
	bool "xf86bigfontproto"
	default n

config BL_PKG_XF86VIDMODEPROTO
	bool "xf86vidmodeproto"
	default n

comment "Libraries"

config BL_PKG_XTRANS
	bool "xtrans"
	default n

config BL_PKG_LIBXAU
	bool "libxau"
	default n

config BL_PKG_LIBXDMCP
	bool "libxdmcp"
	default n

config BL_PKG_XCB_PROTO
	bool "xcb-proto"
	default n

config BL_PKG_LIBXCB
	bool "libxcb"
	default n

config BL_PKG_LIBX11
	bool "libx11"
	default n

config BL_PKG_LIBXEXT
	bool "libxext"
	default n

config BL_PKG_LIBXRENDER
	bool "libxrender"
	default n

config BL_PKG_PIXMAN
	bool "pixman"
	default n

config BL_PKG_FREETYPE
	bool "freetype"
	default n

config BL_PKG_LIBFONTENC
	bool "libfontenc"
	default n

config BL_PKG_LIBXFONT
	bool "libxfont"
	default n

config BL_PKG_LIBXKBFILE
	bool "libxkbfile"
	default n

config BL_PKG_LIBXINERAMA
	bool "libxinerama"
	default n

config BL_PKG_LIBXRANDR
	bool "libxrandr"
	default n

config BL_PKG_LIBXCURSOR
	bool "libxcursor"
	default n

config BL_PKG_LIBXFIXES
	bool "libxfixes"
	default n

config BL_PKG_LIBXFT
	bool "libxft"
	default n

config BL_PKG_LIBMD
	bool "libmd (SHA1 backend)"
	default n

config BL_PKG_LIBXSHMFENCE
	bool "libxshmfence"
	default n

comment "Server, input, fonts"

config BL_PKG_XSERVER
	bool "xserver (Xorg + Xfbdev)"
	default n

config BL_PKG_XF86_VIDEO_MSM
	bool "xf86-video-msm (MSM framebuffer DDX for Xorg)"
	default n

config BL_PKG_XF86_INPUT_EVDEV
	bool "xf86-input-evdev (touchscreen/keyboard/trackball)"
	default n

config BL_PKG_XKBCOMP
	bool "xkbcomp"
	default n

config BL_PKG_XKEYBOARD_CONFIG
	bool "xkeyboard-config (key data)"
	default n

config BL_PKG_XINIT
	bool "xinit"
	default n

config BL_PKG_FONT_UTIL
	bool "font-util (ucs2any host tool)"
	default n

config BL_PKG_FONT_MISC_MISC
	bool "font-misc-misc (core bitmaps)"
	default n

config BL_PKG_FONT_CURSOR_MISC
	bool "font-cursor-misc"
	default n

config BL_PKG_FONT_ALIAS
	bool "font-alias"
	default n

config BL_PKG_BL_XTEST
	bool "bl-xtest (X smoke test)"
	default n

config BL_PKG_XEV
	bool "xev (X event debugger)"
	default n

config BL_PKG_BL_PTRACCEL
	bool "bl-ptraccel (pointer acceleration tool)"
	default n

endmenu

menu "Desktop window managers (Phase 4)"

config BL_PKG_OPENBOX
	bool "openbox (>=64MB)"
	default n

config BL_PKG_FLUXBOX
	bool "fluxbox (>=64MB)"
	default n

config BL_PKG_MATCHBOX
	bool "matchbox (fits 32MB)"
	default n

config BL_PKG_LIBMATCHBOX
	bool "libmatchbox toolkit"
	default n

config BL_PKG_MATCHBOX_KEYBOARD
	bool "matchbox-keyboard (on-screen touchscreen keyboard)"
	default n

endmenu
EOF
echo "Kconfig.packages ok"

cat > "$B/configs/qemu-arm_defconfig" <<'EOF'
CONFIG_BL_BOARD="qemu-arm"
CONFIG_BL_KERNEL_REF="versatile-2.6.32"
CONFIG_BL_PROFILE_MINIMAL=y
# CONFIG_BL_PROFILE_PHONE is not set
CONFIG_BL_PKG_BPM=y
CONFIG_BL_PKG_BUSYBOX=y
CONFIG_BL_PKG_MUSL=y
CONFIG_BL_PKG_BL_INIT=y
CONFIG_BL_PKG_BL_KEYMAPS=y
CONFIG_BL_PKG_CA_CERTIFICATES=y
CONFIG_BL_PKG_VITAL=y
CONFIG_BL_PKG_DROPBEAR=y
# CONFIG_BL_PKG_BL_DIALER is not set
# CONFIG_BL_PKG_BL_SMS is not set
CONFIG_BL_ROOTFS_MB=32
CONFIG_BL_INITRAMFS_MB=8
# CONFIG_BL_BOOT_IMG is not set (method qemu: direct -kernel, no boot.img)
CONFIG_BL_SD_IMG=y
CONFIG_BL_REPRODUCIBLE=y
CONFIG_BL_BOARD_QEMU_MEM="128"
CONFIG_BL_BOARD_QEMU_EXTRA_ARGS=""
EOF
cat > "$B/configs/qemu-arm-fluxbox_defconfig" <<'EOF'
CONFIG_BL_BOARD="qemu-arm"
CONFIG_BL_KERNEL_REF="versatile-2.6.32"
# CONFIG_BL_PROFILE_MINIMAL is not set
# CONFIG_BL_PROFILE_PHONE is not set
CONFIG_BL_PROFILE_DESKTOP=y
CONFIG_BL_PKG_BPM=y
CONFIG_BL_PKG_BUSYBOX=y
CONFIG_BL_PKG_MUSL=y
CONFIG_BL_PKG_BL_INIT=y
CONFIG_BL_PKG_BL_KEYMAPS=y
CONFIG_BL_PKG_CA_CERTIFICATES=y
CONFIG_BL_PKG_VITAL=y
CONFIG_BL_PKG_DROPBEAR=y
CONFIG_BL_PKG_FONTCONFIG=y
CONFIG_BL_PKG_XSERVER=y
CONFIG_BL_PKG_XINIT=y
CONFIG_BL_PKG_XKBCOMP=y
CONFIG_BL_PKG_XKEYBOARD_CONFIG=y
CONFIG_BL_PKG_FONT_MISC_MISC=y
CONFIG_BL_PKG_FONT_CURSOR_MISC=y
CONFIG_BL_PKG_FONT_ALIAS=y
CONFIG_BL_PKG_LIBXINERAMA=y
CONFIG_BL_PKG_LIBXRANDR=y
CONFIG_BL_PKG_LIBXCURSOR=y
CONFIG_BL_PKG_LIBXFT=y
CONFIG_BL_PKG_LIBGCC=y
# CONFIG_BL_PKG_BL_DIALER is not set
# CONFIG_BL_PKG_BL_SMS is not set
# CONFIG_BL_WM_OPENBOX is not set
# CONFIG_BL_WM_MATCHBOX is not set
CONFIG_BL_WM_FLUXBOX=y
CONFIG_BL_PKG_FLUXBOX=y
CONFIG_BL_PKG_BL_XTEST=y
CONFIG_BL_PKG_XEV=y
CONFIG_BL_ROOTFS_MB=64
CONFIG_BL_INITRAMFS_MB=8
# CONFIG_BL_BOOT_IMG is not set (method qemu: direct -kernel, no boot.img)
CONFIG_BL_SD_IMG=y
CONFIG_BL_REPRODUCIBLE=y
CONFIG_BL_BOARD_QEMU_MEM="128"
CONFIG_BL_BOARD_QEMU_EXTRA_ARGS=""
EOF
cat > "$B/configs/htc-dream_defconfig" <<'EOF'
CONFIG_BL_BOARD="htc-dream"
CONFIG_BL_KERNEL_REF="trout-2.6.32-galoula"
CONFIG_BL_PROFILE_MINIMAL=y
# CONFIG_BL_PROFILE_PHONE is not set
CONFIG_BL_PKG_BPM=y
CONFIG_BL_PKG_BUSYBOX=y
# CONFIG_BL_PKG_MUSL is not set
CONFIG_BL_PKG_BL_INIT=y
CONFIG_BL_PKG_BL_KEYMAPS=y
CONFIG_BL_PKG_CA_CERTIFICATES=y
CONFIG_BL_PKG_VITAL=y
CONFIG_BL_PKG_BL_USBNET=y
CONFIG_BL_PKG_DROPBEAR=y
# CONFIG_BL_PKG_BL_DIALER is not set
# CONFIG_BL_PKG_BL_SMS is not set
CONFIG_BL_BLOB_MSM7201A_FW=y
CONFIG_BL_DRV_SYNAPTICS_RMI_I2C=y
CONFIG_BL_DRV_TROUT_PANEL=y
CONFIG_BL_DRV_FB_LEGACY=y
CONFIG_BL_ROOTFS_MB=64
CONFIG_BL_INITRAMFS_MB=8
CONFIG_BL_BOOT_IMG=y
CONFIG_BL_SD_IMG=y
CONFIG_BL_REPRODUCIBLE=y
CONFIG_BL_BOARD_DREAM_ROOT="/dev/mmcblk0p3"
CONFIG_BL_BOARD_DREAM_USB_NET=y
EOF
cat > "$B/configs/htc-dream-fluxbox_defconfig" <<'EOF'
CONFIG_BL_BOARD="htc-dream"
CONFIG_BL_KERNEL_REF="trout-2.6.32-galoula"
# CONFIG_BL_PROFILE_MINIMAL is not set
# CONFIG_BL_PROFILE_PHONE is not set
CONFIG_BL_PROFILE_DESKTOP=y
CONFIG_BL_PKG_BPM=y
CONFIG_BL_PKG_BUSYBOX=y
CONFIG_BL_PKG_MUSL=y
CONFIG_BL_PKG_BL_INIT=y
CONFIG_BL_PKG_BL_KEYMAPS=y
CONFIG_BL_PKG_CA_CERTIFICATES=y
CONFIG_BL_PKG_VITAL=y
CONFIG_BL_PKG_BL_USBNET=y
CONFIG_BL_PKG_DROPBEAR=y
CONFIG_BL_PKG_FONTCONFIG=y
CONFIG_BL_PKG_XSERVER=y
CONFIG_BL_PKG_XINIT=y
CONFIG_BL_PKG_XKBCOMP=y
CONFIG_BL_PKG_XKEYBOARD_CONFIG=y
CONFIG_BL_PKG_FONT_MISC_MISC=y
CONFIG_BL_PKG_FONT_CURSOR_MISC=y
CONFIG_BL_PKG_FONT_ALIAS=y
CONFIG_BL_PKG_LIBXINERAMA=y
CONFIG_BL_PKG_LIBXRANDR=y
CONFIG_BL_PKG_LIBXCURSOR=y
CONFIG_BL_PKG_LIBXFT=y
CONFIG_BL_PKG_LIBGCC=y
# CONFIG_BL_PKG_BL_DIALER is not set
# CONFIG_BL_PKG_BL_SMS is not set
# CONFIG_BL_WM_OPENBOX is not set
# CONFIG_BL_WM_MATCHBOX is not set
CONFIG_BL_WM_FLUXBOX=y
CONFIG_BL_PKG_FLUXBOX=y
CONFIG_BL_PKG_BL_XTEST=y
CONFIG_BL_PKG_XEV=y
CONFIG_BL_PKG_BL_PTRACCEL=y
CONFIG_BL_PKG_XF86_VIDEO_MSM=y
CONFIG_BL_PKG_XF86_INPUT_EVDEV=y
CONFIG_BL_PKG_LIBXTST=y
CONFIG_BL_PKG_LIBFAKEKEY=y
CONFIG_BL_PKG_MATCHBOX_KEYBOARD=y
CONFIG_BL_BLOB_MSM7201A_FW=y
CONFIG_BL_DRV_SYNAPTICS_RMI_I2C=y
CONFIG_BL_DRV_TROUT_PANEL=y
CONFIG_BL_DRV_FB_LEGACY=y
CONFIG_BL_ROOTFS_MB=64
CONFIG_BL_INITRAMFS_MB=8
CONFIG_BL_BOOT_IMG=y
CONFIG_BL_SD_IMG=y
CONFIG_BL_REPRODUCIBLE=y
CONFIG_BL_BOARD_DREAM_ROOT="/dev/mmcblk0p3"
CONFIG_BL_BOARD_DREAM_USB_NET=y
EOF
cat > "$B/configs/htc-dream-galoula_defconfig" <<'EOF'
# VARIANT htc-dream/galoula: prebuilt GALOULA 2.6.32 (see
# toolchain/kernel-refs.yml id trout-2.6.32-galoula for SHAs/origin).
# Place binaries per the ref, then: buildctl build htc-dream/galoula kernel
CONFIG_BL_BOARD="htc-dream"
CONFIG_BL_KERNEL_REF="trout-2.6.32-galoula"
# CONFIG_BL_PROFILE_MINIMAL is not set
# CONFIG_BL_PROFILE_PHONE is not set
CONFIG_BL_PROFILE_DESKTOP=y
CONFIG_BL_PKG_BPM=y
CONFIG_BL_PKG_BUSYBOX=y
CONFIG_BL_PKG_MUSL=y
CONFIG_BL_PKG_BL_INIT=y
CONFIG_BL_PKG_BL_KEYMAPS=y
CONFIG_BL_PKG_CA_CERTIFICATES=y
CONFIG_BL_PKG_VITAL=y
CONFIG_BL_PKG_BL_USBNET=y
CONFIG_BL_PKG_DROPBEAR=y
CONFIG_BL_PKG_FONTCONFIG=y
CONFIG_BL_PKG_XSERVER=y
CONFIG_BL_PKG_XINIT=y
CONFIG_BL_PKG_XKBCOMP=y
CONFIG_BL_PKG_XKEYBOARD_CONFIG=y
CONFIG_BL_PKG_FONT_MISC_MISC=y
CONFIG_BL_PKG_FONT_CURSOR_MISC=y
CONFIG_BL_PKG_FONT_ALIAS=y
CONFIG_BL_PKG_LIBXINERAMA=y
CONFIG_BL_PKG_LIBXRANDR=y
CONFIG_BL_PKG_LIBXCURSOR=y
CONFIG_BL_PKG_LIBXFT=y
CONFIG_BL_PKG_LIBGCC=y
# CONFIG_BL_PKG_BL_DIALER is not set
# CONFIG_BL_PKG_BL_SMS is not set
# CONFIG_BL_WM_OPENBOX is not set
# CONFIG_BL_WM_MATCHBOX is not set
CONFIG_BL_WM_FLUXBOX=y
CONFIG_BL_PKG_FLUXBOX=y
CONFIG_BL_PKG_BL_XTEST=y
CONFIG_BL_PKG_XEV=y
CONFIG_BL_PKG_XF86_VIDEO_MSM=y
CONFIG_BL_PKG_XF86_INPUT_EVDEV=y
CONFIG_BL_PKG_LIBXTST=y
CONFIG_BL_PKG_LIBFAKEKEY=y
CONFIG_BL_PKG_MATCHBOX_KEYBOARD=y
CONFIG_BL_BLOB_MSM7201A_FW=y
CONFIG_BL_DRV_SYNAPTICS_RMI_I2C=y
CONFIG_BL_DRV_TROUT_PANEL=y
CONFIG_BL_DRV_FB_LEGACY=y
CONFIG_BL_ROOTFS_MB=64
CONFIG_BL_INITRAMFS_MB=8
CONFIG_BL_BOOT_IMG=y
CONFIG_BL_SD_IMG=y
CONFIG_BL_REPRODUCIBLE=y
CONFIG_BL_BOARD_DREAM_ROOT="/dev/mmcblk0p3"
CONFIG_BL_BOARD_DREAM_USB_NET=y
EOF
cat > "$B/configs/htc-hd2_defconfig" <<'EOF'
CONFIG_BL_BOARD="htc-hd2"
CONFIG_BL_KERNEL_REF="leo-2.6.32-froyo"
CONFIG_BL_PROFILE_MINIMAL=y
# CONFIG_BL_PROFILE_PHONE is not set
CONFIG_BL_PKG_BPM=y
CONFIG_BL_PKG_BUSYBOX=y
# CONFIG_BL_PKG_MUSL is not set
CONFIG_BL_PKG_BL_INIT=y
CONFIG_BL_PKG_BL_KEYMAPS=y
CONFIG_BL_PKG_CA_CERTIFICATES=y
CONFIG_BL_PKG_VITAL=y
CONFIG_BL_PKG_BL_USBNET=y
CONFIG_BL_PKG_DROPBEAR=y
# CONFIG_BL_PKG_BL_DIALER is not set
# CONFIG_BL_PKG_BL_SMS is not set
CONFIG_BL_BLOB_QSD8250_FW=y
CONFIG_BL_DRV_FB_LEGACY=y
CONFIG_BL_ROOTFS_MB=96
CONFIG_BL_INITRAMFS_MB=8
# CONFIG_BL_BOOT_IMG is not set (sd-boot/HaRET uses raw bootfiles/, no boot.img)
CONFIG_BL_SD_IMG=y
CONFIG_BL_REPRODUCIBLE=y
CONFIG_BL_BOARD_HD2_ROOT="/dev/mmcblk0p3"
CONFIG_BL_BOARD_HD2_USB_NET=y
EOF
cat > "$B/configs/htc-hd2-fluxbox_defconfig" <<'EOF'
CONFIG_BL_BOARD="htc-hd2"
CONFIG_BL_KERNEL_REF="leo-2.6.32-froyo"
# CONFIG_BL_PROFILE_MINIMAL is not set
# CONFIG_BL_PROFILE_PHONE is not set
CONFIG_BL_PROFILE_DESKTOP=y
CONFIG_BL_PKG_BPM=y
CONFIG_BL_PKG_BUSYBOX=y
CONFIG_BL_PKG_MUSL=y
CONFIG_BL_PKG_BL_INIT=y
CONFIG_BL_PKG_BL_KEYMAPS=y
CONFIG_BL_PKG_CA_CERTIFICATES=y
CONFIG_BL_PKG_VITAL=y
CONFIG_BL_PKG_BL_USBNET=y
CONFIG_BL_PKG_DROPBEAR=y
CONFIG_BL_PKG_FONTCONFIG=y
CONFIG_BL_PKG_XSERVER=y
CONFIG_BL_PKG_XINIT=y
CONFIG_BL_PKG_XKBCOMP=y
CONFIG_BL_PKG_XKEYBOARD_CONFIG=y
CONFIG_BL_PKG_FONT_MISC_MISC=y
CONFIG_BL_PKG_FONT_CURSOR_MISC=y
CONFIG_BL_PKG_FONT_ALIAS=y
CONFIG_BL_PKG_LIBXINERAMA=y
CONFIG_BL_PKG_LIBXRANDR=y
CONFIG_BL_PKG_LIBXCURSOR=y
CONFIG_BL_PKG_LIBXFT=y
CONFIG_BL_PKG_LIBGCC=y
# CONFIG_BL_PKG_BL_DIALER is not set
# CONFIG_BL_PKG_BL_SMS is not set
# CONFIG_BL_WM_OPENBOX is not set
# CONFIG_BL_WM_MATCHBOX is not set
CONFIG_BL_WM_FLUXBOX=y
CONFIG_BL_PKG_FLUXBOX=y
CONFIG_BL_PKG_BL_XTEST=y
CONFIG_BL_PKG_XEV=y
CONFIG_BL_PKG_LIBXTST=y
CONFIG_BL_PKG_LIBFAKEKEY=y
CONFIG_BL_PKG_MATCHBOX_KEYBOARD=y
CONFIG_BL_BLOB_QSD8250_FW=y
CONFIG_BL_DRV_FB_LEGACY=y
CONFIG_BL_ROOTFS_MB=128
CONFIG_BL_INITRAMFS_MB=8
# CONFIG_BL_BOOT_IMG is not set (sd-boot/HaRET uses raw bootfiles/, no boot.img)
CONFIG_BL_SD_IMG=y
CONFIG_BL_REPRODUCIBLE=y
CONFIG_BL_BOARD_HD2_ROOT="/dev/mmcblk0p3"
CONFIG_BL_BOARD_HD2_USB_NET=y
EOF
echo "defconfigs ok"

cat > "$B/mkrootfs.sh" <<'EOF'
#!/bin/sh
# Assemble the per-board rootfs from .config + board/<codename>/device.yml.
# No compilation here (packages/ + bpm do that). POSIX sh only.
set -eu

here="$(dirname "$0")"
root="$here/.."
config="${KCONFIG_CONFIG:-$here/.config}"

[ -f "$config" ] || { echo "mkrootfs.sh: no $config (run: make -C builder defconfig BOARD=<b>)" >&2; exit 1; }

board="$(sed -n 's/^CONFIG_BL_BOARD="\(.*\)"/\1/p' "$config" | head -n1)"
[ -n "$board" ] || { echo "mkrootfs.sh: CONFIG_BL_BOARD unset" >&2; exit 1; }

device="$root/board/$board/device.yml"
[ -f "$device" ] || { echo "mkrootfs.sh: $device not found (device.yml is authoritative)" >&2; exit 1; }

rootfs_mb="$(sed -n 's/^CONFIG_BL_ROOTFS_MB=\(.*\)/\1/p' "$config" | head -n1)"
echo "== blmobile mkrootfs: board=$board cap=${rootfs_mb:-32}MB =="
echo "-- device : $device"
echo "-- config : $config"

# Package set derived from Kconfig: CONFIG_BL_PKG_<NAME>=y maps to the
# packages/<name>/ recipe (lowercase, _ -> -). Covers present and future
# packages without per-package lines (blobs/drivers use other prefixes).
pkgs="$(sed -n 's/^CONFIG_BL_PKG_\([A-Z0-9_]*\)=y/\1/p' "$config" | tr 'A-Z_' 'a-z-' | tr '\n' ' ')"
echo "-- pkgs   :$pkgs"

# Local bpm repo (packages/build.sh output). bpm maps armv4t/armv5te->arm32l, armv6->arm32.
# Fallback: armv5te userland runs on armv6 CPUs (backward compatible),
# so armv6 boards reuse arm32l until their own toolchain/repo lands.
barch="$(sed -n 's/^arch: //p' "$device" | head -n1)"
case "$barch" in
	armv4t|armv5te) candidates="bpm-arm32l" ;;
	armv6) candidates="bpm-arm32 bpm-arm32l" ;;
	*) candidates="" ;;
esac
repodir=""
for sub in $candidates; do
	if [ -d "$root/packages/repo/$sub" ]; then repodir="$root/packages/repo/$sub"; break; fi
done
if [ -n "$repodir" ]; then
	echo "-- repo   : ${repodir#$root/}/"
else
	echo "-- repo   : none yet (run packages/build.sh --arch $barch vital)" >&2
fi

out="$root/out/$board${VARIANT:+-$VARIANT}"
mkdir -p "$out"

if [ -z "$repodir" ]; then
	echo "mkrootfs.sh: no local repo, cannot assemble rootfs" >&2; exit 1
fi
printf '%s\n' $pkgs > "$out/pkglist.txt"

# Assemble: extract each package data.tar into out/rootfs.
# Missing packages warn + skip (e.g. musl on armv6 boards using the
# arm32l fallback repo — static-only rootfs, no libc needed).
rfs="$out/rootfs"
rm -rf "$rfs"; mkdir -p "$rfs"
for p in $pkgs; do
	dt="$repodir/$p/data.tar"
	if [ ! -f "$dt" ]; then
		echo "-- SKIP $p: not in ${repodir#$root/}/" >&2
		continue
	fi
	tar -xf "$dt" -C "$rfs"
	echo "-- staged $p"
	# bpm entries: record metadata so on-device bpm sees these as
	# installed (removable/upgradable). Mirrors bpm's cache layout:
	# /usr/share/bpm/packages/<name>/{files,version,info,dependencies,installed}
	bpmd="$rfs/usr/share/bpm/packages/$p"
	mkdir -p "$bpmd"
	for mf in files version info dependencies; do
		[ -f "$repodir/$p/$mf" ] && cp "$repodir/$p/$mf" "$bpmd/$mf"
	done
	: > "$bpmd/installed"
done
for d in proc sys dev dev/pts tmp root mnt var/tmp var/lib/xkb etc/rc.local.d root/.ssh var/log; do mkdir -p "$rfs/$d"; done
chmod 1777 "$rfs/tmp" "$rfs/var/tmp"
chmod 700 "$rfs/root/.ssh"

# SSH access: seed root's authorized_keys from the builder's key.
# SSH_PUBKEY=/path/to/id_rsa.pub (default ~/.ssh/id_rsa.pub). Pubkey-only
# auth; root password stays locked. Skipped loudly when no key exists.
pubkey="${SSH_PUBKEY:-$HOME/.ssh/id_rsa.pub}"
if echo " $pkgs " | grep -q " dropbear "; then
	if [ -f "$pubkey" ]; then
		cp "$pubkey" "$rfs/root/.ssh/authorized_keys"
		chmod 600 "$rfs/root/.ssh/authorized_keys"
		echo "-- ssh: root authorized_keys from $pubkey"
	else
		echo "-- ssh: WARNING: no key at $pubkey (SSH_PUBKEY=...); dropbear without authorized_keys" >&2
	fi
fi

# Kernel modules: stage from the kernel build output (out/<board>/modinst,
# produced by toolchain/build-kernel.sh + modules_install) and generate
# modules.dep so modprobe works. Without it, loadable drivers (g_ether)
# can never load at boot.
if [ -d "$out/modinst/lib/modules" ]; then
	mkdir -p "$rfs/lib/modules"
	cp -r "$out/modinst/lib/modules/." "$rfs/lib/modules/"
	for kv in "$rfs"/lib/modules/*/; do
		[ -d "$kv" ] || continue
		rel="$(basename "$kv")"
		# Prefer a real depmod map (keeps inter-module deps: ext4->jbd2).
		# Host depmod is arch-independent (reads ELF, needs no target tools).
		if [ -s "$kv/modules.dep" ]; then
			echo "-- keeping vendored modules.dep for $rel"
		elif command -v depmod >/dev/null 2>&1 \
			&& depmod -b "$rfs" "$rel" 2>/dev/null; then
			echo "-- depmod map for $rel"
		else
			(cd "$kv" && find kernel -name '*.ko' 2>/dev/null | sed 's|$|:|' > modules.dep)
			echo "-- crude modules.dep fallback for $rel"
		fi
		[ -f "$kv/modules.alias" ] || : > "$kv/modules.alias"
		[ -f "$kv/modules.symbols" ] || : > "$kv/modules.symbols"
	done
	echo "-- staged kernel modules + modules.dep"
fi

# Runtime-only rootfs: drop build artifacts the repo keeps for dependents.
# (All target binaries are static or need only libc.so; .so removal is safe
# because no shipped .so exists — verify with: find out/<b>/rootfs -name '*.so*')
rm -rf "$rfs/usr/include" "$rfs/usr/lib/pkgconfig" "$rfs/usr/lib"/*.a \
	"$rfs/usr/share/man" "$rfs/usr/share/doc" "$rfs/usr/share/gtk-doc" \
	"$rfs/usr/share/aclocal"
# Scrub build-tree RPATHs (libtool bakes overlay paths in); missing dirs
# are harmless to the loader, but absolute build paths don't ship.
if command -v patchelf >/dev/null 2>&1; then
	find "$rfs" -type f -perm -u+x | while read -r b; do
		if readelf -d "$b" 2>/dev/null | grep -qE "\(RPATH\)|\(RUNPATH\)"; then
			patchelf --remove-rpath "$b" 2>/dev/null || true
		fi
	done
fi

# Reconcile bpm files lists with the stripped rootfs (dev files above
# are gone from disk; removal must not reference them).
for p in $pkgs; do
	lf="$rfs/usr/share/bpm/packages/$p/files"
	[ -f "$lf" ] || continue
	tmp="$lf.new"
	: > "$tmp"
	while IFS= read -r f; do
		case "$f" in
			./*) [ -f "$rfs/${f#.}" ] && echo "$f" >> "$tmp" ;;
			/*) [ -f "$rfs$f" ] && echo "$f" >> "$tmp" ;;
			*) [ -f "$rfs/$f" ] && echo "$f" >> "$tmp" ;;
		esac
	done < "$lf"
	mv "$tmp" "$lf"
done

# Blobs + drv modules are gated by device.yml devices:/boards: lists (see bin/SPEC.md, drv/SPEC.md).
echo "-- blobs/drivers resolved per device.yml + .config (modules need built kernel)"

# Buildroot-style overlays: board/<board>/overlay/rootfs/ first, then
# extra CONFIG_BL_ROOTFS_OVERLAY directories (space-separated). Relative
# paths come from the repo root; later overlays override earlier ones.
board_ov="$root/board/$board/overlay/rootfs"
if [ -d "$board_ov" ]; then
	echo "-- overlay $board_ov"
	cp -a "$board_ov/." "$rfs/"
fi
extra_ov="$(sed -n 's/^CONFIG_BL_ROOTFS_OVERLAY="\(.*\)"/\1/p' "$config" | head -n1)"
for ov in $extra_ov; do
	case "$ov" in /*) ;; *) ov="$root/$ov" ;; esac
	[ -d "$ov" ] || { echo "mkrootfs.sh: overlay not a directory: $ov" >&2; exit 1; }
	echo "-- overlay $ov"
	cp -a "$ov/." "$rfs/"
done

# Pack + size check against the board cap.
tar -czf "$out/rootfs.tar.gz" -C "$out" rootfs
size_kb="$(du -sk "$out/rootfs" | awk '{print $1}')"
cap_kb="$(( ${rootfs_mb:-32} * 1024 ))"
echo "-- rootfs : $size_kb KiB / ${rootfs_mb:-32} MiB cap"
[ "$size_kb" -le "$cap_kb" ] || echo "-- WARNING: rootfs exceeds cap" >&2
(cd "$out" && sha256sum rootfs.tar.gz pkglist.txt > SHA256SUMS)
echo "-- wrote $out/rootfs.tar.gz"
echo OK
EOF
chmod +x "$B/mkrootfs.sh"
echo "mkrootfs.sh ok"

cat > "$B/mkimage.sh" <<'EOF'
#!/bin/sh
# Pack boot/rootfs images from .config + board/<codename>/device.yml. POSIX sh only.
set -eu

here="$(dirname "$0")"
root="$here/.."
config="${KCONFIG_CONFIG:-$here/.config}"

[ -f "$config" ] || { echo "mkimage.sh: no $config (run: make -C builder defconfig BOARD=<b>)" >&2; exit 1; }

board="$(sed -n 's/^CONFIG_BL_BOARD="\(.*\)"/\1/p' "$config" | head -n1)"
[ -n "$board" ] || { echo "mkimage.sh: CONFIG_BL_BOARD unset" >&2; exit 1; }

out="$root/out/$board${VARIANT:+-$VARIANT}"
mkdir -p "$out"

device="$root/board/$board/device.yml"
kernel_ref="$(sed -n 's/^  ref: //p' "$device" 2>/dev/null | head -n1)"
method="$(sed -n 's/^  method: //p' "$device" 2>/dev/null | head -n1)"

# Trout (htc-dream) boot.img: clone the header from a PROVEN-BOOTING trout
# image, swap in the board kernel (built or prebuilt zImage) + cmdline +
# our initramfs. Raw `fastboot boot
# zImage` hangs on the G1 logo — trout wants kernel+ramdisk together and
# the SPL is picky about header fields, so hand-written headers are out.
# Ramdisk defaults to OUR initramfs (builder/initramfs/); only legacy or
# stock ramdisks via explicit RAMDISK=/REF= (extract-only, never committed).
# Header bytes always come from HDR_REF. Search order (first hit wins):
#   1. $HDR_REF env override,
#   2. $root/tools/<basename> (transplant target for the full-lenny-on-trout
#      required files — drop the known-good image at
#      tools/boot-lenny.good-20260916.img and the absolute path below
#      stops mattering),
#   3. the legacy full-lenny-on-trout checkout path.
# Header bytes only — no lenny code involved).
trout_bootimg() {
	zimg="$out/zImage"
	[ -f "$zimg" ] || { echo "mkimage.sh: no $zimg (run toolchain/build-kernel.sh)" >&2; return 1; }
	command -v abootimg >/dev/null || { echo "mkimage.sh: abootimg missing" >&2; return 1; }
	hdr=""
	if [ -n "${HDR_REF:-}" ]; then
		hdr="$HDR_REF"
	elif [ -f "$root/tools/boot-lenny.good-20260916.img" ]; then
		hdr="$root/tools/boot-lenny.good-20260916.img"
	else
		hdr="/home/brewmasters/Projects/full-lenny-on-dream/out/boot-lenny.good-20260916.img"
	fi
	refdir="$out/bootimg-ref"
	mkdir -p "$refdir"
	[ -f "$hdr" ] || { echo "mkimage.sh: no header donor $hdr (pass HDR_REF=)" >&2; exit 1; }
	(cd "$refdir" && abootimg -x "$hdr" >/dev/null) || return 1
	[ -f "$refdir/bootimg.cfg" ] || { echo "mkimage.sh: no header in $hdr" >&2; return 1; }
	if [ -n "${RAMDISK:-}" ]; then
		rd="$RAMDISK"
	elif [ -n "${REF:-}" ]; then
		(cd "$refdir" && abootimg -x "$REF" >/dev/null) || return 1
		rd="$refdir/initrd.img"
	else
		"$here/mkinitramfs.sh" || return 1
		rd="$out/initramfs.cpio.gz"
	fi
	[ -f "$rd" ] || { echo "mkimage.sh: no ramdisk $rd" >&2; return 1; }
	cmdline="$(sed -n 's/^  cmdline: //p' "$device" | head -n1 | tr -d '"')"
	[ -f "$out/boot.img" ] && cp "$out/boot.img" "$out/boot.img.prev"
	# KERNEL_ADDR override for base experiments (default: proven header).
	# Writes to boot-<addr>.img so variants coexist; main boot.img untouched.
	cfg="$out/bootimg.cfg"
	if [ -n "${KERNEL_ADDR:-}" ]; then
		kimg="$out/boot-$(echo "$KERNEL_ADDR" | sed 's/^0x//').img"
		grep -v '^bootsize' "$refdir/bootimg.cfg" | sed "s/^kerneladdr.*/kerneladdr = $KERNEL_ADDR/" > "$cfg"
	else
		kimg="$out/boot.img"
		grep -v '^bootsize' "$refdir/bootimg.cfg" > "$cfg"
	fi
	abootimg --create "$kimg" -f "$cfg" -k "$zimg" -r "$rd" || return 1
	abootimg -u "$kimg" -c "cmdline=$cmdline" || return 1
	info="$(abootimg -i "$kimg")"
	echo "$info"
	# trout header contract: pagesize/ramdisk/tags always verified;
	# kernel addr verified only for the default base (experiments vary it).
	for want in "page size  = 2048 bytes" "ramdisk: *0x11000000" "tags: *0x10000100"; do
		echo "$info" | grep -qE "$want" || { echo "mkimage.sh: VERIFY FAIL [$want]" >&2; return 1; }
	done
	if [ -z "${KERNEL_ADDR:-}" ]; then
		echo "$info" | grep -qE "kernel: *0x10008000" || { echo "mkimage.sh: VERIFY FAIL [kernel addr]" >&2; return 1; }
	else
		khex="$(echo "$KERNEL_ADDR" | tr 'A-Z' 'a-z')"
		echo "$info" | grep -qF "kernel:       $khex" || echo "mkimage.sh: note: custom kernel addr (experimental)" >&2
	fi
	total="$(stat -c%s "$kimg")"
	# Size cap is for RAM-boot headroom below the ramdisk address, not a
	# partition size: 8 MB leaves ample margin (kernel 0x10008000 vs
	# ramdisk 0x11000000). Raised from the lenny 0x280000 boot-partition
	# size when trout moved to the 1.9 MB GALOULA zImage.
	[ "$total" -le 8388608 ] || { echo "mkimage.sh: VERIFY FAIL image $total bytes" >&2; return 1; }
	echo "VERIFY OK: $total bytes"
	echo "-- boot.img -> $kimg (trout, header from $(basename "$hdr"), ramdisk $(basename "$rd"))"
}

# Leo (htc-hd2) sd-boot: no boot.img — HaRET boots raw zImage +
# initramfs off the p1 FAT32 partition (see board/SPEC.md sd-boot
# contract). Stage out/<board>/bootfiles/: exactly what mk-sd.sh (or
# buildctl install --fat) copies to p1.
leo_bootfiles() {
	zimg="$out/zImage"
	[ -f "$zimg" ] || { echo "mkimage.sh: no $zimg (run toolchain/build-kernel.sh)" >&2; return 1; }
	"$here/mkinitramfs.sh" || return 1
	"$here/mk-haret-startup.sh" || return 1
	bf="$out/bootfiles"
	rm -rf "$bf"; mkdir -p "$bf"
	cp "$zimg" "$bf/zImage"
	cp "$out/initramfs.cpio.gz" "$bf/initramfs.cpio.gz"
	cp "$out/startup.txt" "$bf/startup.txt"
	echo "-- bootfiles -> $bf/ (zImage + initramfs.cpio.gz + startup.txt for HaRET)"
}

# QEMU (qemu-arm): no boot.img, no bootfiles — qemu loads -kernel
# -initrd directly (see board/SPEC.md qemu contract). Just refresh the
# initramfs and print the run command.
qemu_image() {
	zimg="$out/zImage"
	[ -f "$zimg" ] || { echo "mkimage.sh: no $zimg (run toolchain/build-kernel.sh)" >&2; return 1; }
	"$here/mkinitramfs.sh" || return 1
	cmdline="$(sed -n 's/^  cmdline: *"\([^"]*\)".*/\1/p' "$device" | head -n1)"
	echo "-- qemu ready: $out/zImage + $out/initramfs.cpio.gz"
	echo "-- run: qemu-system-arm -M versatilepb -m 128 -kernel $out/zImage -initrd $out/initramfs.cpio.gz -sd $out/full.img -append \"$cmdline\" -nographic"
}

if [ "$method" = "sd-boot" ]; then
	leo_bootfiles
elif [ "$method" = "qemu" ]; then
	qemu_image
elif grep -q '^CONFIG_BL_BOOT_IMG=y' "$config"; then
	if [ "$kernel_ref" = "trout-2.6.32-galoula" ]; then
		trout_bootimg
	else
		echo "-- boot.img -> $out/boot.img (stub: mkbootimg zImage+initramfs)"
		: > "$out/boot.img"
	fi
fi
if grep -q '^CONFIG_BL_SD_IMG=y' "$config"; then
	# Full SD image (p1 FAT32 / p2 ext3 / p3 ext3 rootfs). Needs root
	# for loop/mount; override size with SD_SIZE_MB=.
	"$here/mk-sd.sh" --img "$out/full.img"
fi
if grep -q '^CONFIG_BL_REPRODUCIBLE=y' "$config"; then
	(cd "$out" && sha256sum boot.img full.img pkglist.txt 2>/dev/null \
		|| sha256sum bootfiles/zImage bootfiles/initramfs.cpio.gz bootfiles/startup.txt full.img pkglist.txt 2>/dev/null \
		|| sha256sum zImage initramfs.cpio.gz full.img pkglist.txt 2>/dev/null \
		|| sha256sum boot.img pkglist.txt) > "$out/SHA256SUMS" 2>/dev/null || true
	echo "-- wrote $out/SHA256SUMS"
fi
echo OK
EOF
chmod +x "$B/mkimage.sh"
echo "mkimage.sh ok"

cat > "$B/mkinitramfs.sh" <<'EOF'
#!/bin/sh
# mkinitramfs.sh — build our own initramfs (no lenny, no android ramdisk).
# Staging: static busybox from the bpm repo + /init above.
# Output: out/<board>/initramfs.cpio.gz. POSIX sh, no root needed.
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"
config="${KCONFIG_CONFIG:-$here/.config}"

[ -f "$config" ] || { echo "mkinitramfs.sh: no $config" >&2; exit 1; }
board="$(sed -n 's/^CONFIG_BL_BOARD="\(.*\)"/\1/p' "$config" | head -n1)"
[ -n "$board" ] || { echo "mkinitramfs.sh: CONFIG_BL_BOARD unset" >&2; exit 1; }
command -v cpio >/dev/null || { echo "mkinitramfs.sh: host cpio missing" >&2; exit 1; }

device="$root/board/$board/device.yml"
out="$root/out/$board${VARIANT:+-$VARIANT}"
mkdir -p "$out"

# board default root if cmdline parsing ever fails (from device.yml)
defroot="$(sed -n 's/^  cmdline:.*root=\([^ "]*\).*/\1/p' "$device" | head -n1)"
[ -n "$defroot" ] || defroot=/dev/mmcblk0p3

# busybox binary from the repo (static ARM)
bb=""
for sub in bpm-arm32l bpm-arm32; do
	if [ -f "$root/packages/repo/$sub/busybox/data.tar" ]; then
		bb="$root/packages/repo/$sub/busybox/data.tar"
		break
	fi
done
[ -n "$bb" ] || { echo "mkinitramfs.sh: no busybox in repo (build it first)" >&2; exit 1; }

stg="$out/initramfs-staging"
rm -rf "$stg"; mkdir -p "$stg/bin" "$stg/sbin" "$stg/proc" "$stg/sys" "$stg/dev" "$stg/newroot"
tar -xf "$bb" -C "$stg" ./bin/busybox
sed "s|@ROOT@|$defroot|" "$here/initramfs/init" > "$stg/init"
chmod 755 "$stg/init"
for a in sh mount umount mdev switch_root sleep echo cat mknod dmesg ls grep tail; do
	ln -sf busybox "$stg/bin/$a"
done

# Buildroot-style overlays: board/<board>/overlay/initramfs/ first, then
# extra CONFIG_BL_INITRAMFS_OVERLAY directories (space-separated). Applied
# last so an overlay can replace /init or add files anywhere in the image.
board_ov="$root/board/$board/overlay/initramfs"
if [ -d "$board_ov" ]; then
	echo "mkinitramfs.sh: + overlay $board_ov"
	cp -a "$board_ov/." "$stg/"
fi
extra_ov="$(sed -n 's/^CONFIG_BL_INITRAMFS_OVERLAY="\(.*\)"/\1/p' "$config" | head -n1)"
for ov in $extra_ov; do
	case "$ov" in /*) ;; *) ov="$root/$ov" ;; esac
	[ -d "$ov" ] || { echo "mkinitramfs.sh: overlay not a directory: $ov" >&2; exit 1; }
	echo "mkinitramfs.sh: + overlay $ov"
	cp -a "$ov/." "$stg/"
done

(cd "$stg" && find . | cpio -o -H newc 2>/dev/null | gzip -9 > "$out/initramfs.cpio.gz")
rm -rf "$stg"
ls -la "$out/initramfs.cpio.gz"
echo OK
EOF
chmod +x "$B/mkinitramfs.sh"
mkdir -p "$B/initramfs"
cat > "$B/initramfs/init" <<'EOF'
#!/bin/sh
# blmobile initramfs /init: mount the real root and switch_root into it.
# Runs as PID1 with an almost-empty environment; keep absolute paths
# and busybox-local applets only. No lenny, no android, no magic.
export PATH=/bin:/sbin:/usr/bin:/usr/sbin

mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t tmpfs tmpfs /dev
# No devtmpfs here (2.6.29 lacked it; the GALOULA 2.6.32 runs without
# it too) and the archive carries no nodes (built as user): create the
# essentials ourselves (we are uid 0 here), then let mdev fill the rest
# from sysfs.
mknod /dev/console c 5 1
mknod /dev/null c 1 3
mknod /dev/tty c 5 0
# SD nodes, statically: the kernel sees mmcblk0p3 in /proc/partitions
# but mdev has proven unreliable here, and nothing boots without these.
# Major 179 is the fixed MMC block major; minors 0..3 are whole+p1..p3.
mknod /dev/mmcblk0 b 179 0 2>/dev/null
mknod /dev/mmcblk0p1 b 179 1 2>/dev/null
mknod /dev/mmcblk0p2 b 179 2 2>/dev/null
mknod /dev/mmcblk0p3 b 179 3 2>/dev/null
/bin/busybox mdev -s
echo "blmobile initramfs: /dev ready"

# root device from kernel cmdline (root=/dev/...), fallback to the
# board default baked at image time.
root=""
for x in $(cat /proc/cmdline); do
	case "$x" in
		root=*) root="${x#root=}" ;;
	esac
done
[ -n "$root" ] || root="@ROOT@"

# SD/MMC can take seconds to probe; rootdelay equivalent.
i=0
while [ ! -e "$root" ] && [ "$i" -lt 30 ]; do
	sleep 1
	/bin/busybox mdev -s
	i=$((i + 1))
done

for fstype in ext3 ext2 vfat auto; do
	if [ "$fstype" = "auto" ]; then
		mount -o ro "$root" /newroot && break
	else
		mount -t "$fstype" -o ro "$root" /newroot && break
	fi
	echo "mount -t $fstype failed for $root"
done
if [ ! -e /newroot/sbin/init ] && [ ! -e /newroot/init ]; then
	echo "blmobile initramfs: cannot mount root $root"
	echo "--- /dev/mmc* -----------"
	ls /dev/mmc* 2>&1
	echo "--- /proc/partitions ----"
	cat /proc/partitions 2>&1
	echo "--- dmesg (mmc) ----------"
	dmesg 2>&1 | grep -i -E "mmc|msm_sdcc|mmcblk|EXT3|EXT2|FAT|VFS" | tail -15
	echo "--- dropping to shell (rootfs NOT mounted) ---"
	exec /bin/sh
fi
echo "blmobile initramfs: root $root mounted, switching"
exec /bin/busybox switch_root /newroot /sbin/init
EOF
chmod +x "$B/initramfs/init"
echo "mkinitramfs.sh + init ok"

cat > "$B/mk-haret-startup.sh" <<'EOF'
#!/bin/sh
# mk-haret-startup.sh — generate HaRET startup.txt for sd-boot boards.
# Reads board/<codename>/device.yml (boot: loader/mtype/ramaddr+ramsize/
# initrd_offset + kernel cmdline), writes out/<board>/startup.txt.
# POSIX sh only, no root needed. Board is taken from .config (like the
# other mk scripts) so VARIANT suffixing stays consistent.
# Usage: mk-haret-startup.sh [--out <dir>]
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"
config="${KCONFIG_CONFIG:-$here/.config}"

[ -f "$config" ] || { echo "mk-haret-startup.sh: no $config (run: make -C builder defconfig BOARD=<b>)" >&2; exit 1; }

board="$(sed -n 's/^CONFIG_BL_BOARD="\(.*\)"/\1/p' "$config" | head -n1)"
[ -n "$board" ] || { echo "mk-haret-startup.sh: CONFIG_BL_BOARD unset" >&2; exit 1; }

device="$root/board/$board/device.yml"
[ -f "$device" ] || { echo "mk-haret-startup.sh: $device not found" >&2; exit 1; }

method="$(sed -n 's/^  method: //p' "$device" | head -n1)"
[ "$method" = "sd-boot" ] || { echo "mk-haret-startup.sh: $board is '$method', not sd-boot" >&2; exit 1; }

out=""
while [ $# -gt 0 ]; do
	case "$1" in
		--out) out="$2"; shift 2 ;;
		-h|--help) echo "usage: mk-haret-startup.sh [--out dir]"; exit 0 ;;
		*) echo "usage: mk-haret-startup.sh [--out dir]" >&2; exit 1 ;;
	esac
done
[ -n "$out" ] || out="$root/out/$board${VARIANT:+-$VARIANT}"

# boot: values (base doubles as HaRET ramaddr). device.yml value lines
# may carry trailing '# comments' — strip them before use.
get() { sed -n "s/^  $1: //p" "$device" | head -n1 | sed 's/ *#.*$//' | tr -d '"'; }
mtype="$(get mtype)"; ramaddr="$(get base)"; ramsize="$(get ramsize)"
ioff="$(get initrd_offset)"; loader="$(get loader)"
[ -n "$mtype" ] && [ -n "$ramaddr" ] && [ -n "$ramsize" ] && [ -n "$ioff" ] \
	|| { echo "mk-haret-startup.sh: $device boot: needs mtype/ramsize/initrd_offset (+ base)" >&2; exit 1; }
[ "$loader" = "haret" ] || echo "mk-haret-startup.sh: WARNING: loader '$loader' is not haret" >&2

cmdline="$(sed -n 's/^  cmdline: *"\([^"]*\)".*/\1/p' "$device" | head -n1)"
[ -n "$cmdline" ] || { echo "mk-haret-startup.sh: no kernel cmdline in $device" >&2; exit 1; }

mkdir -p "$out"
cat > "$out/startup.txt" <<EOF2
# GENERATED by builder/mk-haret-startup.sh from board/$board/device.yml — do not edit.
# Copy with zImage + initramfs.cpio.gz to the SD p1 FAT32 root, then run
# haret.exe from the stock OS (haret.exe itself is never committed).
set mtype $mtype
set ramaddr $ramaddr
set ramsize $ramsize
set initrd_offset $ioff
set KERNEL zImage
set initrd initramfs.cpio.gz
set cmdline "$cmdline"
boot
EOF2
echo "-- startup.txt -> $out/startup.txt (mtype $mtype, ramaddr $ramaddr)"
echo OK
EOF
chmod +x "$B/mk-haret-startup.sh"
echo "mk-haret-startup.sh ok"

cat > "$B/mk-sd.sh" <<'EOF'
#!/bin/sh
# mk-sd.sh — lay the p1/p2/p3 SD layout and install the blmobile rootfs.
# Layout: p1 FAT32 (sdcard/compat — plus the sd-boot bootfiles:
# zImage + initramfs + startup.txt for HaRET boards), p2 ext3
# (spare/apps), p3 ext3 (rootfs).
# Two modes:
#   mk-sd.sh --dev /dev/sdX --yes      wipe a REAL card (needs root)
#   mk-sd.sh --img out/full.img [--size MB]   build an image file (needs root for loop/mount)
# POSIX sh only. Device wipes require --yes (or I_UNDERSTAND_THIS_WIPES_THE_DISK=1).
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"
config="${KCONFIG_CONFIG:-$here/.config}"

[ -f "$config" ] || { echo "mk-sd.sh: no $config" >&2; exit 1; }
board="$(sed -n 's/^CONFIG_BL_BOARD="\(.*\)"/\1/p' "$config" | head -n1)"
[ -n "$board" ] || { echo "mk-sd.sh: CONFIG_BL_BOARD unset" >&2; exit 1; }

dev=""; img=""; size_mb="${SD_SIZE_MB:-1024}"; yes="${I_UNDERSTAND_THIS_WIPES_THE_DISK:-}"
while [ $# -gt 0 ]; do
	case "$1" in
		--dev) dev="$2"; shift 2 ;;
		--img) img="$2"; shift 2 ;;
		--size) size_mb="$2"; shift 2 ;;
		--yes) yes=1; shift ;;
		-h|--help)
			echo "usage: mk-sd.sh --dev /dev/sdX --yes | --img out/full.img [--size MB] [--yes]"; exit 0 ;;
		*) echo "usage: mk-sd.sh --dev DISK --yes | --img FILE [--size MB]" >&2; exit 1 ;;
	esac
done
[ -n "$dev" ] || [ -n "$img" ] || { echo "mk-sd.sh: need --dev or --img" >&2; exit 1; }
[ -n "$dev" ] && [ -n "$img" ] && { echo "mk-sd.sh: --dev and --img are exclusive" >&2; exit 1; }

out="$root/out/$board${VARIANT:+-$VARIANT}"
tarball="$out/rootfs.tar.gz"
[ -f "$tarball" ] || { echo "mk-sd.sh: no $tarball (run make rootfs first)" >&2; exit 1; }

device="$root/board/$board/device.yml"
method="$(sed -n 's/^  method: //p' "$device" 2>/dev/null | head -n1)"
bootfiles=""
if [ "$method" = "sd-boot" ]; then
	bootfiles="$out/bootfiles"
	[ -d "$bootfiles" ] || { echo "mk-sd.sh: no $bootfiles (run make image first)" >&2; exit 1; }
fi

for t in sfdisk mkfs.vfat mkfs.ext3 losetup; do
	command -v "$t" >/dev/null 2>&1 || { echo "mk-sd.sh: missing host tool: $t" >&2; exit 1; }
done

SIZE_P1=512
SIZE_P2=256

# partition-node helper: mmcblk/loop use pN suffix, sd/hd/vd use N
part() { # <disk> <n>
	case "$1" in
		/dev/mmcblk*|/dev/loop*) printf '%sp%s' "$1" "$2" ;;
		*) printf '%s%s' "$1" "$2" ;;
	esac
}

if [ -n "$dev" ]; then
	[ -b "$dev" ] || { echo "mk-sd.sh: $dev is not a block device" >&2; exit 1; }
	case "$dev" in
		/dev/sd[a-z]|/dev/hd[a-z]|/dev/vd[a-z]|/dev/mmcblk[0-9])
			;;
		*) echo "mk-sd.sh: target must be a whole disk, not a partition: $dev" >&2; exit 1 ;;
	esac
	[ "$yes" = "1" ] || { echo "mk-sd.sh: refusing to wipe $dev without --yes" >&2; exit 1; }
	echo "About to WIPE $dev -> p1 FAT32 ${SIZE_P1}MiB, p2 ext3 ${SIZE_P2}MiB, p3 ext3 (rest)"
	lsblk "$dev" || true
	echo "sleeping 5s — Ctrl-C to abort..."
	sleep 5
	wipefs -a "$dev"
	sfdisk "$dev" <<EOF2
label: dos
,${SIZE_P1}M,c
,${SIZE_P2}M,83
,,83
EOF2
	partprobe "$dev" || true
	sleep 2
	disk="$dev"
	cleanup=""
else
	[ "$yes" = "1" ] || echo "mk-sd.sh: writing image $img (${size_mb}MiB)"
	rm -f "$img"
	dd if=/dev/zero of="$img" bs=1M count="$size_mb" status=none
	sfdisk "$img" <<EOF2
label: dos
,${SIZE_P1}M,c
,${SIZE_P2}M,83
,,83
EOF2
	disk="$(losetup -f --show -P "$img")"
	cleanup="$disk"
	echo "-- loop: $disk <- $img"
fi

p1="$(part "$disk" 1)"; p2="$(part "$disk" 2)"; p3="$(part "$disk" 3)"
mkfs.vfat -F 32 -n "BL-SD" "$p1"
mkfs.ext3 -L "BL-APPS" "$p2"
mkfs.ext3 -L "BL-ROOT" "$p3"

mnt="$(mktemp -d "${TMPDIR:-/tmp}/blm-sd.XXXXXX")"
mount "$p3" "$mnt"
tar -xzf "$tarball" -C "$mnt" --strip-components=1 --numeric-owner
umount "$mnt"
# sd-boot (HaRET): bootfiles go to the p1 FAT32 root next to the
# stock-OS bootloader files (haret.exe itself is never committed).
if [ -n "$bootfiles" ]; then
	mount "$p1" "$mnt"
	cp "$bootfiles"/zImage "$bootfiles"/initramfs.cpio.gz "$bootfiles"/startup.txt "$mnt/"
	ls "$mnt"
	umount "$mnt"
	echo "-- bootfiles -> p1 (zImage + initramfs.cpio.gz + startup.txt)"
fi
rmdir "$mnt"
if [ -n "$cleanup" ]; then
	losetup -d "$cleanup"
	echo "-- detached $cleanup"
fi
blkid "$p1" "$p2" "$p3" 2>/dev/null || true
if [ -n "$img" ]; then echo "OK: $img"; else echo "OK: $dev (phone sees p1..p3 as /dev/mmcblk0p1..p3)"; fi
EOF
chmod +x "$B/mk-sd.sh"
echo "mk-sd.sh ok"

# --- board/qemu-arm (versatilepb; emulated reference + port template) ---
cat > "$root/board/qemu-arm/device.yml" <<'EOF'
codename: qemu-arm
marketing_name: QEMU versatilepb (emulated ARM926EJ-S)
soc: versatile-pb
arch: armv5te
ram_mb: 128
kernel:
  ref: versatile-2.6.32
  defconfig: versatile_defconfig
  fragment: toolchain/configs/versatile-qemu.config
  cmdline: "console=ttyAMA0,115200n8 root=/dev/mmcblk0p3 rootdelay=2"
boot:
  method: qemu
  base: "0x10008000"
  pagesize: 2048
partitions:
  boot: { size_mb: 4 }
  system: { size_mb: 512 }
display: { width: 640, height: 480, panel: pl110-clcd }
input: [ps2-keyboard, ps2-mouse]
serial: ttyAMA0
blobs: []
EOF
cat > "$root/board/qemu-arm/Kconfig" <<'EOF'
# Board-specific tunables for qemu-arm. Hardware truth stays in device.yml.

config BL_BOARD_QEMU_MEM
	string "QEMU RAM size (MB, passed as -m)"
	default "128"
	help
	  Must fit the versatilepb emulated machine (max 256).
	  Used by `buildctl boot qemu-arm`.

config BL_BOARD_QEMU_EXTRA_ARGS
	string "Extra qemu-system-arm arguments"
	default ""
	help
	  Appended to the `buildctl boot` command line, e.g.
	  "-net nic -net user,hostfwd=tcp::2222-:22" for SSH.
EOF
cat > "$root/board/qemu-arm/README.md" <<'EOF'
# QEMU ARM (versatilepb)

Emulated ARM926EJ-S (`armv5te`), PL110 640x480, PL181 MMC, smc91x net,
128 MB RAM. Boots without any hardware:

```sh
buildctl build qemu-arm            # defconfig + rootfs + image
buildctl boot qemu-arm             # qemu-system-arm, serial on stdio
```

Full command (what `buildctl boot` runs):

```sh
qemu-system-arm -M versatilepb -m 128 -kernel out/qemu-arm/zImage \
  -initrd out/qemu-arm/initramfs.cpio.gz -sd out/qemu-arm/full.img \
  -append "console=ttyAMA0,115200n8 root=/dev/mmcblk0p3 rootdelay=2" \
  -nographic
```

Log in on the serial console. Networking is the emulated smc91x
(`eth0`, DHCP/static via the rootfs hooks); add usermode NAT with
`BL_BOARD_QEMU_EXTRA_ARGS="-net nic -net user,hostfwd=tcp::2222-:22"`
and `ssh -p 2222 root@localhost` from the host.

## Port template

This board doubles as the new-port template: copy `board/qemu-arm/`
to `board/<codename>/`, edit `device.yml`, add
`builder/configs/<codename>[_<variant>]_defconfig`, and add the kernel
ref to `toolchain/kernel-refs.yml`. `board/SPEC.md` documents every
`device.yml` key.

## Status

| Part     | State      | Notes |
|----------|------------|-------|
| BOOT     | unverified | direct `-kernel`/`-initrd`, no boot.img; needs a built 2.6.32 tree + qemu on the host |
| DISPLAY  | unverified | PL110 fbcon under graphics mode; `-nographic` runs serial-only |
| INPUT    | unverified | emulated PS/2 kbd/mouse |
| NET      | unverified | smc91x via `-net`; dropbear over it planned |
| MMC      | unverified | PL181 MMCI, `full.img` via `-sd` lands on mmcblk0p1..p3 |

## Notes

- `method: qemu` builds no `boot.img` and no `bootfiles/` — `mkimage`
  only refreshes the initramfs and prints the run command.
- `arch: armv5te` is the ARM9 tier; musl userland, no blobs (`blobs: []`).
EOF
echo "qemu-arm ok"

# --- board/htc-dream (trout/MSM7201A; ARM11 highest tier) ---
cat > "$root/board/htc-dream/device.yml" <<'EOF'
codename: htc-dream
marketing_name: T-Mobile G1 / ADP1 (trout)
soc: msm7201a
arch: armv6
ram_mb: 192
kernel:
  ref: trout-2.6.32-galoula
  cmdline: "console=tty0 no_console_suspend=1 root=/dev/mmcblk0p3 rootdelay=2"
boot:
  method: fastboot
  base: "0x10008000"
  ramdisk: "0x11000000"
  tags: "0x10000100"
  pagesize: 2048
partitions:
  boot: { size_mb: 3 }
  system: { size_mb: 512 }
display: { width: 320, height: 480, panel: trout-mdp22 }
input: [trout-keypad, trackball, synaptics-i2c-rmi, lis3lv02-accel]
serial: none
blobs: [qcom-msm7201a-fw]
EOF
cat > "$root/board/htc-dream/Kconfig" <<'EOF'
# Board-specific tunables for htc-dream (trout). Hardware truth stays in device.yml.
# Kernel is the vendored 2.6.32 GALOULA prebuilt (was: full-lenny-on-dream 2.6.29-donut tree).

config BL_BOARD_DREAM_ROOT
	string "Dream SD root device"
	default "/dev/mmcblk0p3"
	help
	  SD layout: p1 FAT32, p2 ext3 spare, p3 ext3 rootfs.
	  Baked into the kernel via CONFIG_CMDLINE_FORCE.

config BL_BOARD_DREAM_USB_NET
	bool "USB gadget Ethernet (g_ether, usb0 192.168.0.202)"
	default y
	help
	  Primary networking: g_ether module + usb0.
	  WiFi (TI wl1251) is future work — see bin/qcom/msm7201a/BLOB.yml.
EOF
cat > "$root/board/htc-dream/README.md" <<'EOF'
# HTC Dream (trout)

T-Mobile G1 / ADP1. Qualcomm MSM7201A (ARM11 ARMv6, 528 MHz),
Adreno 130, 192 MB RAM, 256 MB NAND, microSD. No NAND flashing for
bring-up — `fastboot boot` only.

Provenance: vendored 2.6.32 GALOULA zImage + matching modules
(`bin/qcom/msm7201a/htc-dream/`, pinned in
`toolchain/kernel-refs.yml#trout-2.6.32-galoula`; upstream:
galoula.net HTC-DREAM-G1 Native_Debian tutorial). Replaces the
2.6.29-donut source build, whose framebuffer froze Xorg.

## Status

| Part     | State      | Notes |
|----------|------------|-------|
| BOOT     | ok         | `fastboot boot` boot.img; raw zImage alone hangs (needs kernel+ramdisk, trout header contract) |
| DISPLAY  | ok         | Xfbdev renders on the 2.6.32 GALOULA framebuffer (bl-xtest box on screen, Sep 2026); portrait fbcon kept as boot indicator, rotation off |
| TOUCH    | unverified | synaptics input check pending against the 2.6.32 input stack |
| GSM      | broken     | voice/radio out of scope; AMSS 6225 assumed |
| WIFI     | broken     | TI wl1251 deferred (compat backport or HTC tiwlan); per-device NVS, extract-only |
| AUDIO    | unverified | |
| KEYBOARD | partial    | Enter/Backspace fixed via full trout.kmap (Sep 2026); Alt sends no usable symbol — physical Alt may sit at an empty matrix position ((0,2)/(1,2)/(4,5)); hexdump event3 to identify |

## Notes

- Backlight patches (`drv/display/trout-panel/`) applied to source
  builds only; the vendored GALOULA kernel predates them — if the
  backlight boot-alive signal regresses, revisit against 2.6.32.
- fbcon runs portrait-only. Rotation stays off until a working boot
  exists to debug it against. The `fbcon=rotate` cmdline parameter is
  deliberately absent (without `ROTATION` it would be ignored anyway).
- Boot header contract: kernel `0x10008000`, ramdisk `0x11000000`,
  tags `0x10000100`, pagesize 2048, image ≤ 8 MB (raised from the lenny
  0x280000 boot-partition size for the 1.9 MB GALOULA zImage; still far
  below the ramdisk address).
- Memory map is GALOULA's (prebuilt): the old 2.6.29 policy (stock
  PMEM GPU1 8 MB + GPU0 7 MB carveouts, no RAM hack, `/dev/hw3d` +
  `/dev/pmem_gpu0/1`, IRQ 20) applied to source builds only — re-verify
  GPU nodes against a booted 2.6.32 before trusting them.
- Networking: `g_ether` on usb0 (`192.168.0.202/24`), SSH with legacy
  `+ssh-rsa` / `diffie-hellman-group14-sha1` flags.
- Backlight: `/sys/class/leds/lcd-backlight/brightness` (0–255).
- `arch: armv6` is the ARM11 highest tier (see `board/SPEC.md`),
  shared with `htc-hd2`. First ARM11 board in the tree.

## Xorg (msm DDX)

The fluxbox variant ships the full Xorg server + `xf86-video-msm`
(ARM11 no-neon build, DDX for the MSM framebuffer) +
`xf86-input-evdev` (all input via `10-evdev.conf` catchalls).
`Xfbdev` stays the default `X`; to run the msm path:

```sh
Xorg :0 -config /etc/X11/xorg.conf
```

(`xorg.conf` selects `Driver "msm"`; depth/mode come from the fb
probe.) If the screen misbehaves, compare against `Xfbdev` and check
`dmesg` for MSMFB ioctl errors — the DDX headers are quic-era while
the kernel is GALOULA 2.6.32 (see the recipe `files/PROVENANCE`).
EOF
echo "htc-dream ok"

# --- board/htc-hd2 (leo/QSD8250; ARM11 highest tier, UNVERIFIED) ---
cat > "$root/board/htc-hd2/device.yml" <<'EOF'
codename: htc-hd2
marketing_name: HTC HD2 (leo)
soc: qsd8250
arch: armv6
ram_mb: 448
kernel:
  ref: leo-2.6.32-froyo
  defconfig: htcleo_defconfig
  fragment: toolchain/configs/qsd8250-leo.config
  cmdline: "console=tty0 no_console_suspend=1 root=/dev/mmcblk0p3 rootdelay=2"
boot:
  method: sd-boot
  loader: haret          # HaRET (haret.exe) run from WinMo reads startup.txt off p1
  base: "0x11800000"     # = HaRET ramaddr (leo convention)
  ramdisk: "0x14000000"
  tags: "0x10000100"
  pagesize: 2048
  mtype: 2524            # HaRET machine type for leo
  ramsize: "0x1E400000"  # leo HaRET convention; confirm on hardware
  initrd_offset: "0x00a00000"  # leo HaRET convention
  bootfiles: [zImage, initramfs.cpio.gz, startup.txt]  # raw files on p1 FAT32
partitions:
  boot: { size_mb: 8 }
  system: { size_mb: 512 }
display: { width: 480, height: 800, panel: leo-atmel-43wvga }
input: [leo-keypad, atmel-mxt-touch, proximity, lis3lv02-accel]
serial: none
blobs: [qcom-qsd8250-fw]
EOF
cat > "$root/board/htc-hd2/Kconfig" <<'EOF'
# Board-specific tunables for htc-hd2 (leo/QSD8250). Hardware truth stays in device.yml.

config BL_BOARD_HD2_ROOT
	string "HD2 SD root device"
	default "/dev/mmcblk0p3"
	help
	  SD layout: p1 FAT32, p2 ext3 spare, p3 ext3 rootfs.
	  Baked into the kernel via CONFIG_CMDLINE_FORCE.

config BL_BOARD_HD2_USB_NET
	bool "USB gadget Ethernet (g_ether, usb0 192.168.0.203)"
	default y
	help
	  Primary networking: g_ether module + usb0.
	  WiFi (BCM4329) is future work — see bin/qcom/qsd8250/BLOB.yml.
EOF
cat > "$root/board/htc-hd2/README.md" <<'EOF'
# HTC HD2 (leo)

HTC HD2. Qualcomm QSD8250 (Scorpion, built here as ARM11/ARMv6 userland —
highest tier, backward compatible), Adreno 200, 448 MB RAM, 512 MB ROM,
4.3" 480x800 capacitive, microSDHC. SD-boot via HaRET: `zImage` +
`initramfs.cpio.gz` + `startup.txt` on the p1 FAT32 partition, `haret.exe`
run from the stock OS (no NAND flashing for bring-up).

Provenance: `leo-2.6.32-froyo` MSM tree (`htcleo_defconfig` +
`toolchain/configs/qsd8250-leo.config` fragment). Addresses/IDs below are
first-boot guesses — confirm against a booting kernel before trusting them.

## Status

| Part     | State      | Notes |
|----------|------------|-------|
| BOOT     | unverified | HaRET sd-boot: p1 FAT32 carries zImage + initramfs.cpio.gz + startup.txt (mtype 2524, ramaddr 0x11800000); p3 ext3 rootfs |
| DISPLAY  | unverified | portrait fbcon kept as boot indicator (logs + backlight = alive); rotation off |
| TOUCH    | unverified | atmel-mxt assumed, input check pending |
| GSM      | broken     | voice/radio out of scope |
| WIFI     | broken     | BCM4329 deferred; per-device NVS, extract-only |
| AUDIO    | unverified | |
| KEYBOARD | unverified | on-screen/volume keys only; hexdump event nodes to identify |

## Notes

- fbcon runs portrait-only. Rotation stays off until a working boot
  exists to debug it against.
- Boot files (`out/htc-hd2/bootfiles/`) are generated from
  `device.yml` by `builder/mk-haret-startup.sh`: `startup.txt` sets
  `mtype 2524`, `ramaddr 0x11800000`, `ramsize 0x1E400000`,
  `initrd_offset 0x00a00000` (leo HaRET convention — confirm on
  hardware). Copy the three files to the p1 FAT32 root next to
  `haret.exe`, run it from the stock OS.
- No `boot.img` is built for this board (`CONFIG_BL_BOOT_IMG` unset).
- Networking plan: `g_ether` on usb0 (`192.168.0.203/24`), SSH with legacy
  `+ssh-rsa` flags (same as trout).
- `arch: armv6` is the ARM11 highest tier (see `board/SPEC.md`). ARM7/ARM9
  (`armv4t`/`armv5te`) builds of some software may fail where this board
  passes.
EOF
echo "htc-hd2 ok"

# --- board/SPEC.md ---
cat > "$root/board/SPEC.md" <<'EOF'
# `board/` — Board Ports

One directory per supported device. This is where hardware truth lives.

## Layout

```text
board/
  SPEC.md
  <codename>/
    device.yml    # hardware truth (required)
    Kconfig       # tunables (optional, sourced via builder/Kconfig.board)
    README.md     # bring-up status
    blobs/        # board-specific extract-only firmware (optional)
```

## `device.yml` spec (v1)

```yaml
codename: qemu-arm
marketing_name: QEMU versatilepb (emulated ARM926EJ-S)
soc: versatile-pb
arch: armv5te            # armv4t|armv5te (arm32l repo) for ARM7/ARM9;
                         # armv6 (arm32 repo) for ARM11 — highest/preferred tier
                         # (htc-dream, htc-hd2)
ram_mb: 128
kernel:
  ref: versatile-2.6.32   # id in toolchain/kernel-refs.yml
  defconfig: versatile_defconfig
  fragment: toolchain/configs/versatile-qemu.config  # optional
  cmdline: "console=ttyAMA0,115200n8 root=/dev/mmcblk0p3 rootdelay=2"
boot:
  method: qemu           # or nand-boot, fastboot (trout), sd-boot (leo), nor-boot
  base: "0x10008000"     # load address (qemu loads -kernel itself; kept truthful)
  pagesize: 2048
partitions:
  boot: { size_mb: 4 }
  system: { size_mb: 512 }
display: { width: 640, height: 480, panel: pl110-clcd }
input: [ps2-keyboard, ps2-mouse]
serial: ttyAMA0
blobs: []
```

## Rules

1. `codename` is lowercase kebab-case. It is the directory name, the
   `BOARD=` value, and the `configs/<codename>[_<variant>]_defconfig` prefix.
2. `arch` is one of `armv4t` (ARM7TDMI), `armv5te` (ARM9), or `armv6`
   (ARM11 — highest/preferred tier; current boards: `htc-dream`,
   `htc-hd2`). ARM7/ARM9 (`armv4t`/`armv5te`) are legacy tiers: certain
   software assumes ARMv6+ and can fail there (illegal instruction or
   missing-feature fallbacks) while passing on ARM11. Gate such recipes
   `arch: [armv6]` with a comment.
3. `kernel.ref` must exist in `toolchain/kernel-refs.yml`.
4. `cmdline` root device must match the `mk-sd.sh` layout for the board.
5. Board READMEs track bring-up status honestly: ok / partial /
   unverified / broken per subsystem.

## sd-boot contract (leo/HaRET)

`method: sd-boot` boards boot raw files off the p1 FAT32 partition —
no `boot.img` is built (`CONFIG_BL_BOOT_IMG` stays unset):

- p1 carries `bootfiles:` (leo: `zImage` + `initramfs.cpio.gz` +
  `startup.txt`, generated by `builder/mk-haret-startup.sh` from the
  `boot:` keys); p3 carries the rootfs.
- `loader:` names the SD bootloader (`haret`); `mtype`/`ramsize`/
  `initrd_offset` are its machine parameters (`base` doubles as the
  HaRET `ramaddr`). Values follow the board's loader convention and
  must be confirmed on hardware before shipping.
- `haret.exe`/`clrcad.exe` run on the stock OS and are never committed
  (same extract-only rule as `bin/` blobs).

## qemu contract

`method: qemu` boards boot with no image packing at all — qemu loads
`-kernel`/`-initrd` directly (`buildctl boot <board>`):

- No `boot.img` (`CONFIG_BL_BOOT_IMG` stays unset) and no `bootfiles/`.
  `mkimage` only refreshes `initramfs.cpio.gz` and prints the run line.
- `full.img` (SD layout, `CONFIG_BL_SD_IMG=y`) is still useful: pass it
  as `-sd` and the board's root device (e.g. `mmcblk0p3`) just works.
- `base`/`pagesize`/`partitions` stay truthful but unused by tooling.
- `qemu-arm` doubles as the port template: copy the directory, edit
  `device.yml`, add defconfig(s) + a kernel ref.
EOF
echo "board SPEC ok"

# --- builder/SPEC.md ---
cat > "$B/SPEC.md" <<'EOF'
# `builder/` — Image Builder

Kconfig-driven frontend (`make defconfig BOARD=<b>`) + shell scripts that
assemble the rootfs and pack boot/SD images. Reuses the downstream
kernel's Kconfig tools — never vendors them.

## Layout

```text
builder/
  SPEC.md
  Makefile           # defconfig/menuconfig/rootfs/image/sdcard targets
  Kconfig            # top menu (board, kernel ref, caps, boot flags)
  Kconfig.profiles   # minimal/phone/desktop + WM choice
  Kconfig.packages   # BL_PKG_* per package (+ X sections)
  Kconfig.board      # GENERATED from board/*/Kconfig (do not edit)
  Kconfig.pkgs       # GENERATED from packages/*/Kconfig (do not edit)
  configs/<board>[_<variant>]_defconfig
  scripts/kconfig-find.sh   # conf/mconf via KERNEL_SRC or system
  mkrootfs.sh        # rootfs from bpm repo + modules + authorized_keys
  mkimage.sh         # boot.img (trout header-clone contract) + full.img, or sd-boot bootfiles/
  mkinitramfs.sh     # our own initramfs (busybox + /init, no android/lenny)
  mk-haret-startup.sh # startup.txt for HaRET sd-boot boards (from device.yml)
  mk-sd.sh           # p1 FAT32 / p2 ext3 / p3 ext3 layout (--dev or --img)
  initramfs/init     # mdev + static nodes + mount root + switch_root
```

Packages, blobs, and drivers are pulled per-board. Blobs stay
extract-only (see `bin/`); GPL modules link from `drv/`.

`BOARD=` selects the board on the make command line. `VARIANT=`
selects a variant defconfig (`configs/<board>-<variant>_defconfig`,
e.g. `VARIANT=fluxbox` for `htc-dream-fluxbox`); `out/` and images
carry the `-<variant>` suffix. Profile rules: openbox/fluxbox on
>=64 MB boards, matchbox below; `device.yml` + defconfig record the
per-board convention, overridable in menuconfig.
EOF
echo "builder SPEC ok"
