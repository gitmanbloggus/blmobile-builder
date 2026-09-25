/* no-neon-memsets.c — plain-C memset16/memset32 for ARM11 (no NEON).
 *
 * Replaces neon_memsets.c (inline NEON asm, ARMv7-only) when building
 * xf86-video-msm for MSM7201A/ARM11. Same signatures, plain loops;
 * callers (msm-swfill.c) are unchanged. See patches/0004-no-neon-arm11.
 */
#include <stdint.h>

void memset16(uint16_t dst[], uint16_t value, int count)
{
	int i;
	for (i = 0; i < count; i++)
		dst[i] = value;
}

void memset32(uint32_t dst[], uint32_t value, int count)
{
	int i;
	for (i = 0; i < count; i++)
		dst[i] = value;
}
