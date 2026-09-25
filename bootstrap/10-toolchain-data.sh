#!/bin/sh
# bootstrap/10-toolchain-data.sh — toolchains.yml, kernel-refs.yml,
# trout + leo kernel fragments, toolchain SPEC.
# Usage: sh bootstrap/10-toolchain-data.sh [BLROOT]
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"
mkdir -p "$root/toolchain/configs"

cat > "$root/toolchain/toolchains.yml" <<'EOF'
default: gcc-4.9-musl-armv5te
# CPU tiers (low -> high): ARM7TDMI (armv4t) < ARM9 (armv5te) < ARM11 (armv6, highest).
# ARM11/armv6 is the preferred tier: certain software assumes ARMv6 media/
# unaligned-access instructions and can fail (illegal instruction or
# missing-feature workarounds) on ARM7/ARM9 builds. armv4t/armv5te stay
# supported for 32 MB targets but expect per-package issues there.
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
  - name: gcc-4.4-arm-linux-gnueabi  # ARM11 (armv6) userland: htc-dream (trout), htc-hd2 (leo)
    gcc: "4.4"
    libc: glibc-2.x-armel
    target: arm-linux-gnueabi
    march: armv6
    cflags: "-Os -march=armv6 -msoft-float -marm"
    note: highest tier (ARM11/ARMv6). Preferred for software needing ARMv6+.
EOF

cat > "$root/toolchain/kernel-refs.yml" <<'EOF'
kernels:
  - id: versatile-2.6.32
    repo: https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git
    branch: v2.6.32.27
    tag_or_sha: v2.6.32.27
    base_defconfig: versatile_defconfig
    fragment: toolchain/configs/versatile-qemu.config
    headers_pkg: linux-headers-2.6.32-versatile
    note: mainline exception (qemu needs no downstream tree): highest 2.6.32 stable mirror-kept by kernel.org. Shallow-clones the v2.6.32.27 tag. Builds with the musl cross (gcc 4.9); same timeconst.pl host patch as the MSM trees.
  - id: trout-2.6.32-galoula
    kind: prebuilt
    image: bin/qcom/msm7201a/htc-dream/zImage
    image_sha256: ba0c88a7d555d81b136b5288f7945e86aac09402ed14f281989fd75693fe0e5b
    modules: bin/qcom/msm7201a/htc-dream/Modules-2.6.32_GALOULA-001.tar.bz2
    modules_sha256: 3348c0feb823c34858c45dd3b9f6e6a8e00cb5e47ee47a07851c76964a6ee073
    origin: http://www.galoula.net/fr/Tutoriels/HTC-DREAM-G1/FTP/Native_Debian/2.6.32_GALOULA-001/zImage
    headers_pkg: none (prebuilt image; no headers to install)
    note: vendored 2.6.32 zImage (1985484 bytes ARM zImage) + matching modules (149 .ko incl. g_ether, msm_wifi). Replaces the 2.6.29 source build, whose framebuffer froze Xorg. No compilation, no drv patches; boot.img keeps the proven trout header contract (same SPL).
  - id: leo-2.6.32-froyo
    repo: https://github.com/Andproject/kernel_msm
    branch: android-msm-2.6.32-froyo
    tag_or_sha: TBD-leo-bringup
    base_defconfig: htcleo_defconfig
    fragment: toolchain/configs/qsd8250-leo.config
    headers_pkg: linux-headers-2.6.32-leo
    note: htc-hd2 (leo/QSD8250) bring-up ref, unverified. Pin to a tested SHA on first boot; 2.6.32 builds with the armv6 userland cross (gcc 4.4), no AOSP prebuilt needed. Same timeconst.pl host patch as trout.
EOF

# trout kernel fragment (provenance: full-lenny-on-dream
# kernel/defconfig-trout-lenny; fbcon portrait, no rotation).
cat > "$root/toolchain/configs/msm7201a-trout.config" <<'EOF'
# SUPERSEDED (kept for reference): 2.6.29-donut trout fragment. htc-dream
# now boots the vendored 2.6.32 GALOULA prebuilt (no source build, this
# fragment is inert). Retained because it records hard-won trout policy
# (cmdline force, carveouts, gadget-as-module) a future source tree needs.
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

# htc-hd2 (leo/QSD8250) kernel fragment — UNVERIFIED bring-up defaults.
cat > "$root/toolchain/configs/qsd8250-leo.config" <<'EOF'
# htc-hd2 (leo/QSD8250) kernel fragment. UNVERIFIED bring-up defaults.
# Applied on top of htcleo_defconfig (leo-2.6.32-froyo ref).
# Mirrors the trout policy: fbcon portrait as boot witness, SD root on
# mmcblk0p3, USB gadget Ethernet for SSH. Tune against real boot logs.
#
# Platform
CONFIG_MACH_HTCLEO=y
CONFIG_MSM_QSD8250=y
#
# Boot / console (fbcon stays ON portrait, no rotation: on-screen logs +
# backlight are the boot-alive witnesses, same contract as trout)
CONFIG_CMDLINE="console=tty0 no_console_suspend=1 root=/dev/mmcblk0p3 rootdelay=2"
CONFIG_CMDLINE_FORCE=y
CONFIG_VT=y
CONFIG_VT_CONSOLE=y
CONFIG_FRAMEBUFFER_CONSOLE=y
CONFIG_FB=y
CONFIG_FB_MSM=y
# CONFIG_FRAMEBUFFER_CONSOLE_ROTATION is not set
CONFIG_FONTS=y
CONFIG_FONT_8x16=y
#
# MMC / fs for SD root (p1 FAT32 / p2 ext3 / p3 ext3, see builder/mk-sd.sh)
CONFIG_MMC=y
CONFIG_MMC_MSM=y
CONFIG_EXT3_FS=y
CONFIG_EXT2_FS=y
CONFIG_VFAT_FS=y
CONFIG_FAT_FS=y
CONFIG_NLS_CODEPAGE_437=y
CONFIG_NLS_ISO8859_1=y
CONFIG_NLS_UTF8=y
#
# USB: gadget Ethernet (usb0 192.168.0.203) for SSH/SCP over USB.
# Kept as module so a broken gadget never blocks boot.
CONFIG_USB_GADGET=y
CONFIG_USB_GADGET_MSM_72K=y
CONFIG_USB_ETH=m
CONFIG_USB_ETH_RNDIS=y
#
# Input: leo panel keys + capacitive touch + proximity (verify vs boot log)
CONFIG_INPUT_EVDEV=y
CONFIG_KEYBOARD_GPIO=y
CONFIG_TOUCHSCREEN_ATMEL_MXT=y
#
# Stable release string so modules always match the running kernel
CONFIG_LOCALVERSION="-leo"
# CONFIG_LOCALVERSION_AUTO is not set
#
# Modules go to SD rootfs /lib/modules
CONFIG_MODULES=y
CONFIG_MODULE_UNLOAD=y
EOF

# qemu-arm (versatilepb) kernel fragment — applied on top of
# versatile_defconfig (versatile-2.6.32 mainline ref).
cat > "$root/toolchain/configs/versatile-qemu.config" <<'EOF'
# qemu-arm (versatilepb) kernel fragment. Applied on top of
# versatile_defconfig (versatile-2.6.32 mainline ref).
# Boots: qemu-system-arm -M versatilepb -kernel zImage -initrd
# initramfs.cpio.gz -sd full.img -append "console=ttyAMA0,...".
# CMDLINE is a default on purpose (no FORCE): qemu -append overrides it.
#
# EABI userland (musleabi): AEABI mandatory, OABI_COMPAT harmless.
CONFIG_AEABI=y
CONFIG_OABI_COMPAT=y
#
# Boot / console (ttyAMA0; fbcon PL110 kept as on-screen witness like
# every other board, inert under -nographic)
CONFIG_CMDLINE="console=ttyAMA0,115200n8 root=/dev/mmcblk0p3 rootdelay=2"
# CONFIG_CMDLINE_FORCE is not set
CONFIG_VT=y
CONFIG_VT_CONSOLE=y
CONFIG_SERIAL_AMBA_PL011=y
CONFIG_SERIAL_AMBA_PL011_CONSOLE=y
CONFIG_FRAMEBUFFER_CONSOLE=y
CONFIG_FB=y
CONFIG_FB_ARMCLCD=y
CONFIG_FONTS=y
CONFIG_FONT_8x16=y
#
# versatilepb block: PL181 MMC (full.img via qemu -sd lands on mmcblk0)
CONFIG_MMC=y
CONFIG_MMC_ARMMMCI=y
CONFIG_EXT3_FS=y
CONFIG_EXT2_FS=y
CONFIG_VFAT_FS=y
CONFIG_FAT_FS=y
CONFIG_NLS_CODEPAGE_437=y
CONFIG_NLS_ISO8859_1=y
CONFIG_NLS_UTF8=y
#
# USB gadget Ethernet is trout/leo-only; qemu uses the emulated smc91x
# (CONFIG_SMC91X=y comes from versatile_defconfig) with userspace
# ifup + dropbear instead.
CONFIG_NET=y
CONFIG_INET=y
#
# Stable release string so modules always match the running kernel.
CONFIG_LOCALVERSION="-qemu"
# CONFIG_LOCALVERSION_AUTO is not set
#
# Modules go to the rootfs /lib/modules via modinst.
CONFIG_MODULES=y
CONFIG_MODULE_UNLOAD=y
EOF
echo "toolchain data ok"
