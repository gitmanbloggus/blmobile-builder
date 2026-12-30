/* disp: NV21 (pmem) -> fb0 through MSMFB_BLIT. MDP format 2
 * (MDP_Y_CBCR_H2V2) is NV21 on this driver: its chroma names are swapped
 * relative to Android's NV21 convention (verified with mdp-blit.c). */
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "disp.h"

#define MSMFB_BLIT _IOW('m', 2, unsigned int)
#define MDP_RGB_565 0
#define MDP_ROT_90 0x4
struct mdp_rect { uint32_t x, y, w, h; };
struct mdp_img { uint32_t width, height, format, offset; int memory_id; };
struct mdp_blit_req { struct mdp_img src, dst; struct mdp_rect src_rect, dst_rect;
		      uint32_t alpha, transp_mask, flags; };
struct blit1 { uint32_t count; struct mdp_blit_req req; };

struct disp {
	int fd, landscape, warned;
	unsigned fmt;
	struct fb_var_screeninfo vi;
	struct fb_fix_screeninfo fi;
};

struct disp *disp_open(int landscape, unsigned mdp_fmt)
{
	struct disp *d = calloc(1, sizeof *d);
	d->fd = open("/dev/fb0", O_RDWR);
	if (d->fd < 0 || ioctl(d->fd, FBIOGET_VSCREENINFO, &d->vi) < 0 ||
	    ioctl(d->fd, FBIOGET_FSCREENINFO, &d->fi) < 0) {
		perror("disp: /dev/fb0");
		free(d);
		return NULL;
	}
	d->landscape = landscape;
	d->fmt = mdp_fmt;
	disp_clear(d);
	return d;
}

void disp_clear(struct disp *d)
{
	size_t sz = (size_t)d->fi.line_length * d->vi.yres;
	uint8_t *p = mmap(NULL, d->fi.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, 0);
	if (p == MAP_FAILED)
		return;
	memset(p + d->vi.yoffset * d->fi.line_length, 0, sz);
	munmap(p, d->fi.smem_len);
}

int disp_show(struct disp *d, const struct vdec_frame *f)
{
	struct blit1 b;
	unsigned sw = d->vi.xres, sh = d->vi.yres;
	memset(&b, 0, sizeof b);
	b.count = 1;
	b.req.src = (struct mdp_img){ (uint32_t)f->width, (uint32_t)f->height, d->fmt,
				      f->pmem_offset, f->pmem_fd };
	b.req.dst = (struct mdp_img){ sw, sh, MDP_RGB_565,
				      d->vi.yoffset * d->fi.line_length, d->fd };
	b.req.src_rect = (struct mdp_rect){ 0, 0, (uint32_t)f->width, (uint32_t)f->height };
	b.req.alpha = 0xff;
	b.req.transp_mask = 0xffffffff;
	if (d->landscape) {
		/* video width runs along the panel's height */
		unsigned h = sh, w = (unsigned)((unsigned long)sh * f->height / f->width);
		if (w > sw) { w = sw; h = (unsigned)((unsigned long)sw * f->width / f->height); }
		w &= ~1u; h &= ~1u;
		b.req.dst_rect = (struct mdp_rect){ (sw - w) / 2, (sh - h) / 2, w, h };
		b.req.flags = MDP_ROT_90;
	} else {
		unsigned w = (unsigned)f->width < sw ? (unsigned)f->width : sw;
		unsigned h = (unsigned)f->height < sh ? (unsigned)f->height : sh;
		b.req.dst_rect = (struct mdp_rect){ (sw - w) / 2, (sh - h) / 2, w, h };
	}
	if (ioctl(d->fd, MSMFB_BLIT, &b) < 0) {
		if (!d->warned++)
			perror("disp: MSMFB_BLIT");
		return -1;
	}
	return 0;
}

void disp_close(struct disp *d)
{
	if (d) {
		close(d->fd);
		free(d);
	}
}
