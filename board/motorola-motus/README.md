# Motorola Backflip (MB300, motus)

Motorola Backflip. Qualcomm MSM7201A (ARM11 ARMv6, soft-float), Adreno 130,
256 MB RAM, 320x480 portrait TPO MDDI panel, ADP5588 slide-out QWERTY keypad,
Quantum touchscreen + LIS331DLH accelerometer, microSD. Bring-up uses an SD
card only: U-Boot's `bootsel` scans p1 FAT32 `/` and `/boot` for `*.img` with
an `ANDROID!` header (ignoring header name `u-boot`) and boots the image via
`fatload mmc 0:1 ${loadaddr} <path> && bootm ${loadaddr}`. No NAND flashing.

Kernel: `toolchain/kernel-refs.yml#motus-7.4-mainline` (`kind: local`),
built by `../htcdreamfulldriverdecomp/backflip/mainline/build.sh` (shared
`dream-mainline` build tree, appended `qcom-msm7201a-motorola-motus.dtb`;
override with `NO_KERNEL_BUILD=1` after building the kernel and its matching
`out/root` modules at least once). The Motus build stages those modules and
copies the initramfs helpers (`keymap-load`, `reboot-bootloader`,
`keymap.tab`, `keymap-motus.tab`) from the shared Dream build.

## Boot image contract

`builder/mkimage.sh` packs `out/motorola-motus/boot.img` as an Android v0
`ANDROID!` image (page 2048; base `0x10000000`, kernel `0x10008000`,
ramdisk `0x11000000`, second `0x10f00000`, tags `0x10000100`; header name
`motus-mainline`). `mk-sd.sh` writes it to p1 FAT32 root as `boot.img`.
Footer SHA1 covers kernel+ramdisk+second sizes per the v0 header.

## Rootfs / display shell

The default `motorola-motus` image uses the desktop profile with ThymeWM
(`CONFIG_BL_WM_THYMEWM`): static ARMv6 musl binary + LVGL, Crazy Home Lite
theme and system-monitor widget installed under `/usr/share/thymewm`.
ThymeWM's direct framebuffer backend drives `/dev/fb0` (default auto-rotation
via the LIS331DLH, touch/key input from evdev) without needing Xorg for the
shell; X11 apps use the offscreen X handoff. The rootfs also carries the
Xfbdev/Xorg server and `xf86-input-evdev`/`xf86-video-msm` DDX for X apps.
The Backflip Alt layer keyboard layout is installed as
`/usr/share/X11/xkb/symbols/motus` by the thymewm package. The `netsurf`
package provides the touch-friendly NetSurf browser (Duktape JavaScript,
large toolbar, drag scrolling, local touch start page) and registers itself
in the ThymeWM app drawer via `.desktop`. While an X11 app is active the
status bar shows a **KB** button that toggles ThymeWM's on-screen keyboard
overlay on top of the app; the app keeps its full allowed surface size.

```sh
buildctl build motorola-motus kernel rootfs image   # or buildctl build motorola-motus
# SD install (p1 FAT32 mounted at "$P1", p3 ext3 mounted at "$P3"):
buildctl install motorola-motus --fat "$P1" "$P3"
# or write the generated image with a root helper:
# dd if=out/motorola-motus/full.img of=/dev/sdX bs=1M status=progress
```

Use `buildctl install-boot motorola-motus --help` for the uboot p1 file
install path; `buildctl boot` is not available for U-Boot (copy to p1 and
boot the phone).

## Status

| Part     | State      | Notes |
|----------|------------|-------|
| BOOT     | unverified | `boot.img` on p1 / or /boot; U-Boot `bootm` loads appended-DTB mainline kernel + initramfs; p3 ext3 rootfs |
| DISPLAY  | unverified | ThymeWM direct fbdev shell on 320x480 RGB565; Xfbdev/Xorg msm DDX for X apps; fbcon boot witness |
| TOUCH    | unverified | Quantum touchscreen via evdev; LIS331DLH orientation for auto-rotate |
| KEYPAD   | unverified | ADP5588 keypad; XKB layout `motus` + keymap-motus.tab |
| USB NET  | unverified | g_ether usb0 `192.168.0.202/24` (SSH via dropbear) |
| AUDIO    | unverified | mainline kernel; no vendor blobs required for basic ALSA |
| WIFI     | experimental interface up | A test driver starts BCM4325 firmware 666.2 and brings up `wlan0` with SDIO interrupt polling. Scans have not found access points; association and automatic startup are unverified. |
| BLUETOOTH | startup verified after reboot | BCM4325 firmware loads automatically, and `motus-bt` reports `UP RUNNING`. BR/EDR inquiry completed with no results; pairing is unverified. |
| CHARGING | USB temperature handoff verified on hardware | PM7500 behind modem RPC; `bq27505` reports actual battery current |

## Charging bring-up

The charger hook starts with the rest of the board's boot hooks. It retries
if the gauge or the modem RPC service is still coming up. With a USB host,
look for `UDC=configured cable=usb: request accepted` in
`/var/log/motus-charger.log` (or `/lib/modules/initramfs/motus-charger.log`
if the rootfs is read-only). Check `dmesg` for the charger RPC version
and errors. Compare the battery's `current_now`, `voltage_now`, and `status`
under `/sys/class/power_supply/` before charging, after the request, and
after unplugging. `charger/online` only records a successful modem request.

The modem also needs the live bq27505 temperature in Motorola's shared
battery-info item. On the Backflip the modem was seeing 65.0 °C while the
gauge was near 32 °C, and charging stopped after each brief burst. A live
test forwarding the actual temperature sustained about +283 mA on USB.
The driver now publishes the gauge reading when applying or refreshing
an active request and uses Motorola's 65.0 °C inhibit value if it cannot
read the gauge.

The Motus gadget advertises 500 mA to its host. The charger hook requests
it only after USB configuration, and withdraws the request when the link
is suspended or detached. For a separate test on a known dedicated wall
supply, add `motus.wall_charger=1` to the kernel command line. In that test
mode, a continuously powered, unconfigured UDC can request 1500 mA. Leave
the option off for host testing; the UDC state cannot identify the supply.

## Notes

- SD layout: p1 FAT32 (contains `boot.img`), p2 ext3 spare, p3 ext3 rootfs.
- U-Boot only scans top-level `/` and `/boot` on p1, non-recursively,
  case-insensitive `.img`; `boot.img` at p1 root is always found. The header
  name must not be `u-boot` (ours is `motus-mainline`).
- Kernel cmdline keeps `console=tty0 no_console_suspend=1` (fbcon remains the
  boot-alive witness); root is `/dev/mmcblk0p3`.
- Bring-up diagnostics: the board overlay installs
  `00-motus-boot-diag.sh`, which retries the Backflip module set after the
  rootfs is up and writes `/var/log/motus-boot.log`; the initramfs also
  copies its own log to `/var/log/initramfs.log`. Mount p3 on a PC to read
  them when USB/SSH is dead.
- `bl-splash` is a BusyBox `fbsplash` loading screen: a compressed 320x480
  PPM (~2 KiB on disk), a progress bar, and rc.local start/stop hooks.
- Wi-Fi tools are split: `iw` is packaged here (nl80211), while `iwlist`
  comes from `wireless-tools` when that package is selected. Bluetooth is
  still an open stack question.
- BCM4325 firmware is fetched at build time by package recipes (no
  binaries in git): `b43-firmware` uses OpenWrt's
  `broadcom-wl-5.100.138.tar.bz2` plus the host `b43-fwcutter` tool and
  installs the LP-PHY set under `/lib/firmware/b43/`;
  `bcm4325-bt-firmware` installs the pinned Motorola vendor `.hcd` under
  `/lib/firmware/brcm/` and `/etc/firmware/`. Both are selected by
  `motorola-motus_defconfig`. `02-motus-wifi.sh` loads the b43 chain with
  `ssb xtalfreq=38400`. The `.hcd` still needs a Broadcom patchram loader;
  the in-tree `hci_ll` is a TI driver, not a BCM loader.
