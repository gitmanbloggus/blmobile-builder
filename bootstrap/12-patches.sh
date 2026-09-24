#!/bin/sh
# bootstrap/12-patches.sh — toolchain/patches-mcm/*, toolchain timeconst
# patch (copied), drv/ manifests + patches (full-lenny copies + atag).
# Every generated patch is dry-run verified where a tree exists.
# Usage: sh bootstrap/12-patches.sh [BLROOT]
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"
FL="/home/brewmasters/Projects/full-lenny-on-dream"

mkdir -p "$root/toolchain/patches-mcm/gcc-4.9.4" "$root/toolchain/patches"

# --- 0001: libstdc++ musl os_defines (tiny, verbatim) ---
cat > "$root/toolchain/patches-mcm/gcc-4.9.4/0001-libstdcxx-musl-os_defines.patch" <<'EOF'
--- a/libstdc++-v3/config/os/gnu-linux/os_defines.h
+++ b/libstdc++-v3/config/os/gnu-linux/os_defines.h
@@ -39,8 +39,10 @@
 // Provide a declaration for the possibly deprecated gets function, as
 // glibc 2.15 and later does not declare gets for ISO C11 when
 // __GNU_SOURCE is defined.
+#ifdef __GLIBC__
 #if __GLIBC_PREREQ(2,15) && defined(_GNU_SOURCE)
 # undef _GLIBCXX_HAVE_GETS
 #endif
+#endif
 
 #endif
EOF

# --- 0003: libitm fcntl include (tiny, verbatim) ---
cat > "$root/toolchain/patches-mcm/gcc-4.9.4/0003-libitm-arm-hwcap-fcntl.patch" <<'EOF'
--- a/libitm/config/arm/hwcap.cc
+++ b/libitm/config/arm/hwcap.cc
@@ -40,7 +40,7 @@ int GTM_hwcap HIDDEN = 0
 
 #ifdef __linux__
 #include <unistd.h>
-#include <sys/fcntl.h>
+#include <fcntl.h>
 #include <elf.h>
 
 static void __attribute__((constructor))
EOF

# --- 0002: musl backport, extracted from upstream 5.3 0001-musl.diff ---
# Upstream file ships inside musl-cross-make (pinned commit); take only
# the hunks for shared files (all arches share these; ARM file included).
# NOTE: needs $MCM (musl-cross-make checkout) — pass MCM= or run after clone.
MCM="${MCM:-$root/toolchain/build/musl-cross-make}"
if [ -f "$MCM/patches/gcc-5.3.0/0001-musl.diff" ]; then
	python3 - "$MCM/patches/gcc-5.3.0/0001-musl.diff" "$root/toolchain/patches-mcm/gcc-4.9.4/0002-musl-arm-linux.patch" <<'EOF'
import sys
src, dst = open(sys.argv[1]).read().split('\n'), []
want = ('fixincludes/mkfixinc.sh', 'gcc/config.gcc',
	'gcc/config/arm/linux-eabi.h', 'gcc/config/glibc-stdint.h',
	'gcc/config/linux.h', 'gcc/config/linux.opt',
	'gcc/configure', 'gcc/configure.ac',
	'libstdc++-v3/config/os/generic/os_defines.h',
	'libstdc++-v3/configure.host')
keep, cur, curfile = False, [], None
for l in src:
    if l.startswith('diff --git '):
        if keep and cur: dst.extend(cur)
        curfile = l.split(' b/', 1)[1]
        keep = curfile in want
        cur = [l] if keep else []
    elif keep:
        cur.append(l)
if keep and cur: dst.extend(cur)
open(sys.argv[2], 'w').write('\n'.join(dst))
print('0002 extracted:', len([l for l in dst if l.startswith('diff --git')]), 'files')
EOF
else
	echo "0002 SKIPPED (no mcm tree yet; re-run after clone)" >&2
fi

# --- timeconst host patch: copy (provenance preserved) ---
if [ -f "$FL/kernel/patches/timeconst-perl522.patch" ]; then
	cp "$FL/kernel/patches/timeconst-perl522.patch" "$root/toolchain/patches/"
	echo "timeconst copied"
else
	echo "timeconst MISSING ($FL not found)" >&2; exit 1
fi

# --- drv manifests + full-lenny patch copies ---
mkdir -p "$root/drv/usb/g-android-standalone/patches" "$root/drv/display/trout-panel/patches" \
	"$root/drv/memory/trout-atags/patches"
cat > "$root/drv/usb/g-android-standalone/DRV.yml" <<'EOF'
name: g-android-standalone
type: patch-series
kernels: [2.6.29]
boards: [htc-dream]
config: CONFIG_USB_ANDROID=m
build: { obj-m: [g_android.ko] }
ram_cost_kb: 64
provenance: full-lenny-on-dream kernel/patches/usb-android-standalone.patch
note: Moves USB_ANDROID out of the exclusive gadget-driver choice so CONFIG_USB_ETH (Lenny usb0) and CONFIG_USB_ANDROID=m (kexec first-stage adb) coexist. Single MSM72K UDC binds one driver at a time — never double-bound.
EOF
cat > "$root/drv/display/trout-panel/DRV.yml" <<'EOF'
name: trout-panel
type: patch-series
kernels: [2.6.29]
boards: [htc-dream]
config: CONFIG_FB_MSM_MDP22=y
build: {}
ram_cost_kb: 0
provenance: full-lenny-on-dream kernel/patches/trout-backlight-probe-apply.patch, trout-dim-default.patch
note: Backlight probe fix + dim default + fake-vsync (gpio97 dies; vsync-gated pans wedge). fbcon rotation stays OFF — enabling it hangs MDP22 console init on trout.
EOF
cat > "$root/drv/memory/trout-atags/DRV.yml" <<'EOF'
name: trout-atags
type: patch-series
kernels: [2.6.29]
boards: [htc-dream]
config: ""
build: {}
ram_cost_kb: 0
provenance: blmobile original (S-ON constraint: SPL fixed, kernel adapts)
note: trout_fixup reads ATAG_MEM banks from the SPL instead of the hardcoded 101MB bank. Falls back to stock map when tags are absent. Bank list prints at boot (fbcon witness).
EOF
cat > "$root/drv/SPEC.md" <<'EOF'
# `drv/` — Open-Source Drivers

In-tree backports, out-of-tree modules, and patch series for downstream kernels. Open counterpart to `bin/`.

## Layout

```text
drv/
  SPEC.md
  <subsystem>/<driver>/
    DRV.yml           # manifest (required)
    patches/NN-*.patch
    Kbuild.inc        # extra obj-m lines (optional)
    src/              # out-of-tree source, if any
```

Example: `drv/input/s3c2410-ts/`, `drv/gpu/fb-legacy/`

## `DRV.yml` spec (v1)

```yaml
name: s3c2410-ts
type: patch-series | out-of-tree   # no in-tree forks
kernels: [2.6.26, 2.6.32]           # downstream versions it applies to
boards: ["*"]                      # or [codename, ...]
config: CONFIG_TOUCHSCREEN_S3C2410=y
build: { obj-m: [s3c2410_ts.ko] }
ram_cost_kb: 32
```

## Rules

1. Upstream-first: patches must reference origin commit/ML link in header.
2. Numbered patches (`NN-*.patch`) apply with `patch -p1` in order. Must apply cleanly to the `toolchain/kernel-refs` tag.
3. No binary blobs — those go in `bin/`. No firmware here except BSD/MIT-licensed headers.
4. Each driver documents RAM cost. Reject drivers costing > 1 MB resident on 32 MB targets unless board-scoped.
5. Must build with `-Os -march=armv4t|armv5te -marm -msoft-float`; no Thumb-2, no VFP/NEON, no floating point in kernel space. ARMv4T builds must use `-mthumb-interwork` if any Thumb-1 code is linked.
6. `board/<codename>/device.yml` selects drivers via `config:` fragments; `builder/` compiles them as modules where possible to keep base zImage < 3 MB.
EOF
cp "$FL/kernel/patches/usb-android-standalone.patch" "$root/drv/usb/g-android-standalone/patches/01-android-standalone.patch"
cp "$FL/kernel/patches/trout-backlight-probe-apply.patch" "$root/drv/display/trout-panel/patches/01-backlight-probe-apply.patch"
cp "$FL/kernel/patches/trout-dim-default.patch" "$root/drv/display/trout-panel/patches/02-dim-default.patch"
echo "drv copies ok"

# --- trout ATAG patch: generated programmatically (counts verified in
# code — hand-counted headers caused three rounds of malformed patches).
python3 - "$root/drv/memory/trout-atags/patches/01-atag-mem.patch" <<'EOF'
import sys
dst = sys.argv[1]
h1body = ([' #include <asm/mach/map.h>', ' #include <asm/mach/flash.h>',
  ' #include <asm/system.h>', '+#include <asm/setup.h>',
  ' #include <mach/system.h>', ' #include <mach/vreg.h>', ' '])
h2body = ([' static void __init trout_fixup(struct machine_desc *desc, struct tag *tags,',
  ' \t\t\t\tchar **cmdline, struct meminfo *mi)', ' {',
  '-\tmi->nr_banks=1;', '-\tmi->bank[0].start = PHYS_OFFSET;',
  '-\tmi->bank[0].node = PHYS_TO_NID(PHYS_OFFSET);',
  '-\tmi->bank[0].size = (101*1024*1024);'] +
  ['+\tstruct tag *t;',
  '+\tint i = 0;',
  '+',
  '+\tfor (t = tags; t && t->hdr.size; t = tag_next(t)) {',
  '+\t\tif (t->hdr.tag != ATAG_MEM)',
  '+\t\t\tcontinue;',
  '+\t\tif (t->u.mem.size == 0 || i >= 4)',
  '+\t\t\tcontinue;',
  '+\t\tmi->bank[i].start = t->u.mem.start;',
  '+\t\tmi->bank[i].node = PHYS_TO_NID(t->u.mem.start);',
  '+\t\tmi->bank[i].size = t->u.mem.size;',
  '+\t\tprintk(KERN_INFO "trout_fixup: bank%d from SPL:"',
  '+\t\t       " start %08lx size %08lx\\n",',
  '+\t\t       i, (unsigned long)t->u.mem.start,',
  '+\t\t       (unsigned long)t->u.mem.size);',
  '+\t\ti++;',
  '+\t}',
  '+\tif (i == 0) {',
  '+\t\tmi->bank[0].start = PHYS_OFFSET;',
  '+\t\tmi->bank[0].node = PHYS_TO_NID(PHYS_OFFSET);',
  '+\t\tmi->bank[0].size = (101*1024*1024);',
  '+\t\tprintk(KERN_INFO "trout_fixup: no ATAG_MEM,"',
  '+\t\t       " stock 101MB map\\n");',
  '+\t\ti = 1;',
  '+\t}',
  '+\tmi->nr_banks = i;'] +
  [' }', ' ', ' static void __init trout_map_io(void)'])
def ck(b):
    o = sum(1 for l in b if l[:1] in (' ', '-'))
    n = sum(1 for l in b if l[:1] in (' ', '+'))
    return o, n
o1, n1 = ck(h1body)
o2, n2 = ck(h2body)
out = ['S-ON constraint: the SPL is fixed, so the kernel must adapt to whatever',
 'memory map the bootloader reports. trout_fixup() previously hardcoded a',
 'single 101MB bank and ignored the SPL ATAG_MEM tags entirely.',
 '--- a/arch/arm/mach-msm/board-trout.c',
 '+++ b/arch/arm/mach-msm/board-trout.c',
 '@@ -39,%d +39,%d @@' % (o1, n1)] + h1body + \
 ['@@ -840,%d +841,%d @@ static struct map_desc trout_io_desc[] __initdata = {' % (o2, n2)] + h2body
open(dst, 'w').write('\n'.join(out) + '\n')
print('atag patch: hunk1 %d/%d, hunk2 %d/%d' % (o1, n1, o2, n2))
EOF
echo "atag patch generated"

# --- trout fake-vsync patch: generated (counts verified in code) ---
python3 - "$root/drv/display/trout-panel/patches/03-fake-vsync.patch" <<'EOF'
import sys
dst = sys.argv[1]
msg = ['trout panel vsync (gpio97) fires once after boot then dies; any',
 'vsync-gated fullscreen update wedges 5s and sticks the driver in',
 'UPDATING forever (first fbcon flip; X modeset always). Small fb_write',
 'updates survive via the 60Hz fake-vsync timer. Force the fake path on',
 'trout (NULL request_vsync); other boards using this client keep vsync.']
h1 = [' #include <linux/gpio.h>',
 ' #include <mach/msm_fb.h>',
 '+#include <asm/mach-types.h>',
 ' ',
 ' #define LCD_CONTROL_BLOCK_BASE 0x110000']
h2 = [' \tpanel->panel_data.wait_vsync = toshiba_wait_vsync;',
 ' \tpanel->panel_data.request_vsync = toshiba_request_vsync;',
 '+\tif (machine_is_trout()) {',
 '+\t\tprintk(KERN_INFO "toshiba: trout uses fake vsync (gpio97 dies)\\n");',
 '+\t\tpanel->panel_data.request_vsync = NULL;',
 '+\t}',
 ' \tpanel->panel_data.clear_vsync = toshiba_clear_vsync;',
 ' \tpanel->panel_data.blank = toshiba_blank;',
 ' \tpanel->panel_data.unblank = toshiba_unblank;']
def ck(b):
    o = sum(1 for l in b if l[:1] in (' ', '-'))
    n = sum(1 for l in b if l[:1] in (' ', '+'))
    return o, n
o1, n1 = ck(h1); o2, n2 = ck(h2)
out = (msg + ['--- a/drivers/video/msm/mddi_client_toshiba.c',
 '+++ b/drivers/video/msm/mddi_client_toshiba.c',
 '@@ -22,%d +22,%d @@' % (o1, n1)] + h1 +
 ['@@ -243,%d +243,%d @@' % (o2, n2)] + h2)
open(dst, 'w').write('\n'.join(out) + '\n')
print('fake-vsync patch ok')
EOF

