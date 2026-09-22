#!/bin/sh
# bootstrap/10-toolchain-data.sh — toolchains.yml, kernel-refs.yml,
# trout kernel fragment, toolchain SPEC.
# Usage: sh bootstrap/10-toolchain-data.sh [BLROOT]
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"
mkdir -p "$root/toolchain/configs"

cat > "$root/toolchain/toolchains.yml" <<'EOF'
default: gcc-4.9-musl-armv5te
toolchains:
  - name: gcc-4.9-musl-armv5te   # ARM9 primary
    gcc: "4.9.4"
    libc: musl-1.1.24
    target: arm-linux-musleabi
    march: armv5te
    cflags: "-Os -march=armv5te -mtune=arm926ej-s -msoft-float -marm"
  - name: gcc-4.9-musl-armv4t    # ARM7TDMI fallback
    gcc: "4.9.4"
    libc: musl-1.1.24
    target: arm-linux-musleabi
    march: armv4t
    cflags: "-Os -march=armv4t -msoft-float -marm -mthumb-interwork"
  - name: gcc-4.3.1-arm-eabi     # htc-dream (trout) kernel only
    gcc: "4.3.1"
    libc: none
    target: arm-eabi
    march: armv6
    cflags: "-Os -march=armv6 -mtune=arm1136j-s -msoft-float -marm"
    source: AOSP platform/prebuilt, branch donut-release, sparse linux-x86/toolchain/arm-eabi-4.3.1
    note: 32-bit x86 binaries — need IA32 compat or the i386 container. 2.6.29 fails on modern GCC.
  - name: gcc-4.4-arm-linux-gnueabi  # htc-dream (trout) userland
    gcc: "4.4"
    libc: glibc-2.x-armel
    target: arm-linux-gnueabi
    march: armv6
    cflags: "-Os -march=armv6 -msoft-float -marm"
EOF

cat > "$root/toolchain/kernel-refs.yml" <<'EOF'
kernels:
  - id: s3c24xx-2.6.32
    repo: https://github.com/.../s3c24xx-2.6.32.git
    tag_or_sha: abc1234
    headers_pkg: linux-headers-2.6.32-s3c24xx
  - id: trout-2.6.29-donut
    repo: https://github.com/Andproject/kernel_msm
    branch: android-msm-2.6.29-donut
    tag_or_sha: a8089eb4931cbf63877963ecb09e6330c5888cdb
    base_defconfig: msm_defconfig
    fragment: toolchain/configs/msm7201a-trout.config
    headers_pkg: linux-headers-2.6.29-trout
    note: upstream android.git.kernel.org msm branch is gone; googlesource keeps 2.6.35+ only. Host patch needed: kernel/timeconst.pl defined(@array) for Perl >= 5.22.
EOF

# trout kernel fragment (provenance: full-lenny-on-dream
# kernel/defconfig-trout-lenny; fbcon portrait, no rotation).
cat > "$root/toolchain/configs/msm7201a-trout.config" <<'EOF'
# Provenance: full-lenny-on-dream kernel/defconfig-trout-lenny
# (2.6.29-donut trout tree). Applied on top of msm_defconfig.
# Required Kconfig symbols for trout Lenny SD boot (fragment applied on top of msm_defconfig
# by scripts/30-build-kernel-2.6.29.sh via scripts/41-kconfig-set.sh).
#
# Platform
CONFIG_MACH_TROUT=y
# CONFIG_MACH_HALIBUT is fine to leave enabled from msm_defconfig; keep trout enabled.
CONFIG_MSM_AMSS_VERSION_6225=y
#
# Boot / console
CONFIG_CMDLINE="console=tty0 no_console_suspend=1 root=/dev/mmcblk0p3 rootdelay=2"
CONFIG_CMDLINE_FORCE=y
CONFIG_VT=y
CONFIG_VT_CONSOLE=y
# fbcon stays ON (portrait, no rotation): on-screen logs + backlight
# changes are the primary proof the kernel is alive on trout.
# Rotation remains off (fbcon=rotate historically hangs here).
CONFIG_FRAMEBUFFER_CONSOLE=y
CONFIG_FB=y
CONFIG_FB_MSM=y
CONFIG_FB_MSM_MDP22=y
# CONFIG_FRAMEBUFFER_CONSOLE_ROTATION is not set
CONFIG_FONTS=y
CONFIG_FONT_8x16=y
#
# MMC / fs for SD root (symbol is MSM7X00A on this tree)
CONFIG_MMC=y
CONFIG_MMC_MSM7X00A=y
CONFIG_EXT3_FS=y
CONFIG_EXT2_FS=y
CONFIG_VFAT_FS=y
CONFIG_FAT_FS=y
CONFIG_NLS_CODEPAGE_437=y
CONFIG_NLS_ISO8859_1=y
CONFIG_NLS_UTF8=y
#
# USB: gadget Ethernet (usb0) for the test pipeline (ssh/scp/ftp
# over USB). The gadget-side MSM72K UDC + USB_ETH collide at link with
# the FUNCTION HSUSB UDC (duplicate usb_ept_alloc_req), so the
# FUNCTION stack (adb/mass-storage) stays OFF: no adbd under Lenny
# anyway, and ssh replaces adb for file transfer.
# NOTE: ETH is =m, not =y, on purpose. 2.6.29's tristate "USB Gadget
# Drivers" choice re-prompts under oldconfig whenever it goes NEW (any
# fragment/Kconfig change touching the menu) and an empty answer
# resolves the whole choice to M mode, capping members at =m. Lenny
# modprobes g_ether via /etc/modules, so =m is fully working — do NOT
# "fix" this back to =y without pinning every other choice member.
# The full Android gadget (CONFIG_USB_ANDROID, drivers/usb/gadget/android.c)
# is a SEPARATE driver from the FUNCTION stack — no link conflict — and is
# built as a MODULE for the kexec first-stage image: the firststage ramdisk
# carries g_android.ko + insmods it (stock ramdisk has no module support).
# (Patched Kconfig keeps ANDROID as a standalone symbol so the choice
# lottery can't touch it; see kernel/patches/usb-android-standalone.patch.)
# On Lenny only g_ether ever loads (android never binds there), on the
# firststage only g_android — the single MSM72K UDC is never double-bound.
CONFIG_USB_ANDROID=m
CONFIG_USB_GADGET=y
CONFIG_USB_GADGET_MSM_72K=y
CONFIG_USB_ETH=m
CONFIG_USB_ETH_RNDIS=y
# CONFIG_USB_FUNCTION is not set
# CONFIG_USB_FUNCTION_MSM_HSUSB is not set
# CONFIG_USB_FUNCTION_ADB is not set
# CONFIG_USB_FUNCTION_MASS_STORAGE is not set
#
#
# Input
CONFIG_INPUT_EVDEV=y
CONFIG_KEYBOARD_GPIO=y
CONFIG_TOUCHSCREEN_SYNAPTICS_I2C_RMI=y
#
# kexec menu experiment
CONFIG_KEXEC=y
CONFIG_ATAGS_PROC=y
#
# Memory map policy: STOCK trout carveouts, NO 10MB RAM hack.
# Keep MSM_PMEM_GPU1 8MB + GPU0 7MB intact for full Adreno 130 3D speed.
# See docs/ram-hack.md. Do not raise MSM_LINUX_SIZE at GPU1's expense.
#
# GPU ABI nodes (/dev/hw3d + /dev/pmem_gpu0/1). Stock msm_defconfig
# already sets these; pinned here so the GPU check never silently
# loses its devices.
CONFIG_MSM_HW3D=y
CONFIG_ANDROID_PMEM=y
# x86-ism that oldconfig defaults may enable behind VT/FONTS: keep off.
# (DUMMY_CONSOLE stays at its default y: generic fallback, harmless on
# ARM. Do not try to force it off — oldconfig re-enables it because its
# default is y once VGA is disabled.)
# CONFIG_VGA_CONSOLE is not set
#
# Stable release string: every build must say 2.6.29-lenny so modules
# always match the running kernel. (LOCALVERSION_AUTO appends a git
# hash that varies with tree state — that skew caused "vermagic wrong"
# with a bare-2.6.29 kernel on device.)
CONFIG_LOCALVERSION="-lenny"
# CONFIG_LOCALVERSION_AUTO is not set
#
# Modules go to SD rootfs /lib/modules
CONFIG_MODULES=y
CONFIG_MODULE_UNLOAD=y
EOF
echo "toolchain data ok"
