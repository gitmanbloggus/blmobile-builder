/* Donut-observed hw3d/pmem ABI used by libhgl.so.
 * Constants lifted from kernel/gpu-abi-check/gpu-abi-check.c (hardware-verified). */
#ifndef HGL_HW3D_ABI_H
#define HGL_HW3D_ABI_H

#define HW3D_DEV_HW3D   "/dev/hw3d"
#define HW3D_DEV_GPU0   "/dev/pmem_gpu0"
#define HW3D_DEV_GPU1   "/dev/pmem_gpu1"

#define HW3D_REGS_SIZE  0x100000UL   /* 1 MiB register window */
#define HW3D_SMI_SIZE   0x700000UL   /* 7 MiB pmem_gpu0 (SMI) */
#define HW3D_EBI_SIZE   0x800000UL   /* 8 MiB pmem_gpu1 (EBI) */

#define HW3D_OPEN_FLAGS 0x1002       /* O_RDWR|O_SYNC as libhgl passes it */

#define HW3D_IOCTL_PMEM_GET_PHYS 0x40047001UL
#define HW3D_IOCTL_UNREGISTER    0x40047008UL
#define HW3D_IOCTL_REGISTER      0x40047009UL
#define HW3D_IOCTL_WAIT          0x4004700AUL

#define HW3D_REG_RBBM       0x140UL
#define HW3D_REG_IRQ_EN     0x200UL
#define HW3D_REG_IRQ_ST     0x204UL
#define HW3D_REG_DOORBELL   0x220UL
#define HW3D_REG_TIMESTAMP  0x260UL

static inline const char *hw3d_ioctl_name(unsigned long cmd)
{
	switch (cmd) {
	case HW3D_IOCTL_PMEM_GET_PHYS: return "PMEM_GET_PHYS";
	case HW3D_IOCTL_UNREGISTER:    return "HW3D_UNREGISTER";
	case HW3D_IOCTL_REGISTER:      return "HW3D_REGISTER";
	case HW3D_IOCTL_WAIT:          return "HW3D_WAIT";
	default:                       return 0;
	}
}

#endif
