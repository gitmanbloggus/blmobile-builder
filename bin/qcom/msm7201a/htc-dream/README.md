# htc-dream vendored kernel (GALOULA 2.6.32)

Prebuilt 2.6.32 kernel + matching modules for trout. Used as-is (no
recompilation); `toolchain/build-kernel.sh --board htc-dream`
SHA-verifies these files against `toolchain/kernel-refs.yml`
(`trout-2.6.32-galoula`) and stages them to `out/htc-dream/`.

- `zImage` (1985484 bytes, ARM zImage)
  sha256: ba0c88a7d555d81b136b5288f7945e86aac09402ed14f281989fd75693fe0e5b
- `Modules-2.6.32_GALOULA-001.tar.bz2` (149 .ko under
  `lib/modules/2.6.32_GALOULA-001/`, incl. `g_ether.ko`, `msm_wifi.ko`)
  sha256: 3348c0feb823c34858c45dd3b9f6e6a8e00cb5e47ee47a07851c76964a6ee073

Origin: galoula.net HTC-DREAM-G1 Native_Debian tutorial
(`.../FTP/Native_Debian/2.6.32_GALOULA-001/zImage` + modules tarball).

Exception to the `bin/` no-binaries rule (see `bin/SPEC.md`): a full
2.6.32 trout source tree for this kernel is not available, and the
previous 2.6.29 source build's framebuffer froze Xorg. If a matching
source tree surfaces, move back to a source ref and drop these files.
(NOTE: `*.tar.bz2` is in `.gitignore`; `git add -f` these files if the
tree ever lands in git.)
