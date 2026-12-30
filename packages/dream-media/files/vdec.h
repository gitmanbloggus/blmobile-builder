/* vdec: HTC Dream (MSM7201A) ADSP VIDEOTASK H.264 Baseline decoder.
 * Protocol: dsp/PLAN.md and the comment in vdec.c. Output is NV21 in
 * pmem_adsp (feed it to the MDP as MDP_Y_CBCR_H2V2 = 2).
 */
#ifndef DREAM_VDEC_H
#define DREAM_VDEC_H
#include <stddef.h>
#include <stdint.h>

struct vdec;

struct vdec_frame {
	uint8_t *data;		/* NV21, width*height*3/2 bytes, in pmem */
	uint32_t pmem_offset;	/* offset of data in the pmem_adsp mapping */
	int pmem_fd;		/* for MSMFB_BLIT src.memory_id */
	int width, height;
	double dsp_ms;		/* time the DSP took for this frame */
};

/* Open VIDEOTASK + pmem_adsp and send the init command. NULL on error
 * (message printed). */
struct vdec *vdec_open(void);
/* Feed one NAL unit (no start code / length prefix). SPS/PPS are parsed,
 * slices are decoded. Returns 1 with *out filled when a frame was decoded,
 * 0 for non-picture NALs, -1 on error. */
int vdec_nal(struct vdec *v, const uint8_t *nal, size_t len, struct vdec_frame *out);
/* Send end-of-stream, disable the task, unmap. */
void vdec_close(struct vdec *v);

extern int vdec_verbose;
extern int vdec_event_timeout_ms;

#endif
