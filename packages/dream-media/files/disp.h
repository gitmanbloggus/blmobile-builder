/* disp: show NV21 frames from pmem on fb0 via the MDP PPP (CSC/scale/rotate). */
#ifndef DREAM_DISP_H
#define DREAM_DISP_H
#include "vdec.h"
struct disp;
/* landscape: rotate 90 degrees and scale to fill the panel's long side. */
struct disp *disp_open(int landscape, unsigned mdp_fmt);
int disp_show(struct disp *d, const struct vdec_frame *f);
void disp_clear(struct disp *d);
void disp_close(struct disp *d);
#endif
