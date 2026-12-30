/* Portable stand-ins for the few NEON intrinsics the msm DDX still uses
 * after 0004-no-neon-arm11.patch (ARM11 has no NEON). They are only
 * 128-bit loads/stores and a splat, so plain C copies are equivalent.
 * Force-included via CFLAGS (-include) by the recipe. */
#ifndef BL_NEON_COMPAT_H
#define BL_NEON_COMPAT_H
/* Also: msm.h uses gid_t before any header provides it under musl. */
#include <sys/types.h>
#include <stdint.h>
#include <string.h>

typedef struct { uint32_t v[4]; } uint32x4_t;
typedef struct { uint16_t v[8]; } uint16x8_t;

static inline uint32x4_t vld1q_u32(const uint32_t *p)
{
	uint32x4_t r;
	memcpy(&r, p, sizeof r);
	return r;
}

static inline void vst1q_u32(uint32_t *p, uint32x4_t v)
{
	memcpy(p, &v, sizeof v);
}

static inline uint16x8_t vdupq_n_u16(uint16_t x)
{
	uint16x8_t r;
	for (int i = 0; i < 8; i++)
		r.v[i] = x;
	return r;
}

static inline void vst1q_u16(uint16_t *p, uint16x8_t v)
{
	memcpy(p, &v, sizeof v);
}

#endif
