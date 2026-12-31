# QEMU ARM11 (versatilepb + ARM1136)

Emulated ARM1136 (`armv6`) on the Versatile/PB machine: the ARM11 tier used
by the Dream/HD2, so armv6 binaries (the dalvikonblm/Android layer) can be
built and tested under QEMU without a physical phone.

```sh
buildctl build qemu-arm11       # kernel + rootfs + full.img
buildctl boot qemu-arm11        # serial console on stdio, SSH hostfwd on :2222
ssh -p 2222 root@localhost      # dropbear; root key from ~/.ssh/id_rsa.pub
```

Kernel: `versatile-2.6.32` rebuilt with `CONFIG_CPU_V6=y` (fragment
`toolchain/configs/versatile-qemu-arm11.config`, drv patch
`drv/arm/versatile-arm11/`) and GCC 4.8.5 ARMv6 kernel cross.  The default
`qemu-arm` board remains ARM926 (`armv5te`) as the lower-tier template.
`buildctl boot` passes `-cpu arm1136` from `CONFIG_BL_BOARD_QEMU_CPU`.

Board overlay `20-network.sh` brings up the smc91x `eth0` on QEMU user-net
addresses (`10.0.2.15`, gateway `10.0.2.2`, DNS `10.0.2.3`) so the dropbear
hostfwd works.  `mk-sd.sh` also supports a rootless image build for QEMU
(offset `mkfs.fat`/`mke2fs -E offset` + `fakeroot`) when loop devices are
not available to the build user.

## Status

| Part | State | Notes |
|------|-------|-------|
| BOOT | ok | `-M versatilepb -cpu arm1136`, ARMv6 kernel boots to rootfs |
| NET | ok | smc91x + QEMU user net, SSH hostfwd `:2222` |
| ANDROID | ok for Phase 2 | dalvikonblm `dalvikvm` + `core.jar` smoke runs on the guest |
| DISPLAY/INPUT | inherited | PL110 / PS2 via desktop variants if enabled |
