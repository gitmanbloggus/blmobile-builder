/* vdec: HTC Dream ADSP VIDEOTASK H.264 Baseline decoder (no Android code).
 *
 * Protocol, captured from stock Android (dsp/trace) and verified byte-exact
 * (121/121 packets) plus bit-exact output (240/240 frames vs ffmpeg):
 *  queue 4 (VDecCmdQueue): init {0x0000, 0x0bad} -> event 0
 *  queue 5 (VDecPktQueue): per frame a 17-word VIDDEC_CMD_SUBFRAME_PKT
 *    {0, seq, inst, words hi/lo, pkt addr hi/lo, 0,0,6,c020,9c2c,0,2,1,8,1}
 *    -> events 2 then 4. Size is in 16-bit WORDS.
 *  packet:
 *    b201 W H W frame_info(0x0a88 first frame of stream, else 0x0288)
 *         8 ref buffers (ring, W*H*3/2 apart) 8x zero, output (slot) 7fff
 *    b202 0 qp|0x200(I)|0x800(pad) 0x018c [P: nref-1, 4 ref-list words]
 *         padded payload len hi/lo, slice header bits, 7fff
 *    NAL minus its header byte, padded to even, 16-bit word-swapped
 *  ref list: persistent 4 nibbles (init 1,2,3,3); each frame overwrites the
 *    first c with the newest output slots (P: since last IDR, IDR: all).
 *  end of stream: packet {b203, 7fff}.
 * Output: NV21 (Y plane, then V,U interleaved), linear.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "vdec.h"

#define ADSP_IOCTL_MAGIC 'q'
struct adsp_command_t { uint16_t queue; uint32_t len; uint8_t *data; };
struct adsp_event_t {
	uint16_t type; uint32_t timeout_ms; uint16_t msg_id; uint16_t flags;
	uint32_t len; uint8_t *data;
};
struct adsp_pmem_info { int fd; void *vaddr; };
#define ADSP_IOCTL_ENABLE        _IOR(ADSP_IOCTL_MAGIC, 1, unsigned)
#define ADSP_IOCTL_DISABLE       _IOR(ADSP_IOCTL_MAGIC, 2, unsigned)
#define ADSP_IOCTL_WRITE_COMMAND _IOR(ADSP_IOCTL_MAGIC, 4, struct adsp_command_t *)
#define ADSP_IOCTL_GET_EVENT     _IOWR(ADSP_IOCTL_MAGIC, 5, struct adsp_event_data_t *)
#define ADSP_IOCTL_REGISTER_PMEM _IOW(ADSP_IOCTL_MAGIC, 13, unsigned)

#define Q_CMD 4
#define Q_PKT 5
#define PM_SIZE   (4u << 20)
#define FB_AREA   (3u << 20)	/* 8 frames: up to ~480x320 */
#define PKT_OFF   FB_AREA
#define PKT_SLOT  (128u << 10)
#define PKT_SLOTS 4
#define NSLOT 8
#define INST 0xe778

int vdec_verbose;
int vdec_event_timeout_ms = 1000;

struct sps_t { int ok, log2_fn, poc_type, log2_poc, nref, mbw, mbh; };
struct pps_t { int ok, init_qp, deblock_ctrl, redundant; };

struct vdec {
	int fd, pm_fd;
	uint8_t *pm;
	struct sps_t S;
	struct pps_t P;
	int W, H;
	uint32_t fsz;
	int hist[16], nhist, allh[16], nall, L[4];
	int ndec;
	uint16_t seq;
};

static double now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
static void sethl(uint16_t *w, uint32_t v) { w[0] = (uint16_t)(v >> 16); w[1] = (uint16_t)v; }

static int send_cmd(struct vdec *v, uint16_t q, const void *data, uint32_t len)
{
	struct adsp_command_t c = { q, len, (uint8_t *)data };
	if (ioctl(v->fd, ADSP_IOCTL_WRITE_COMMAND, &c) < 0) {
		fprintf(stderr, "vdec: WRITE_COMMAND q%u: %s\n", q, strerror(errno));
		return -1;
	}
	return 0;
}

static int wait_for(struct vdec *v, int want)
{
	uint16_t p[32];
	for (int i = 0; i < 8; i++) {
		struct adsp_event_t e;
		memset(&e, 0, sizeof e);
		e.timeout_ms = (uint32_t)vdec_event_timeout_ms;
		e.len = sizeof p;
		e.data = (uint8_t *)p;
		if (ioctl(v->fd, ADSP_IOCTL_GET_EVENT, &e) < 0) {
			fprintf(stderr, "vdec: GET_EVENT (want %#x): %s\n", want, strerror(errno));
			return -1;
		}
		if (vdec_verbose > 1)
			fprintf(stderr, "vdec: event %#x %04x %04x\n", e.msg_id, p[0], p[1]);
		if (e.msg_id == want)
			return 0;
	}
	fprintf(stderr, "vdec: event %#x never came\n", want);
	return -1;
}

/* ---- bitstream ---- */
struct bits { const uint8_t *b; size_t n, p; int err; };
static unsigned bu(struct bits *r, int k)
{
	unsigned v = 0;
	while (k--) {
		if (r->p >= r->n * 8) { r->err = 1; return 0; }
		v = (v << 1) | ((r->b[r->p >> 3] >> (7 - (r->p & 7))) & 1);
		r->p++;
	}
	return v;
}
static unsigned bue(struct bits *r)
{
	int z = 0;
	while (!bu(r, 1) && !r->err && z < 32) z++;
	return (1u << z) - 1 + bu(r, z);
}
static int bse(struct bits *r)
{
	unsigned k = bue(r);
	return (k & 1) ? (int)((k + 1) / 2) : -(int)(k / 2);
}
static size_t to_rbsp(const uint8_t *n, size_t len, uint8_t *out, size_t max)
{
	size_t o = 0, z = 0;
	for (size_t i = 1; i < len && o < max; i++) {
		if (z >= 2 && n[i] == 3) { z = 0; continue; }
		out[o++] = n[i];
		z = n[i] ? 0 : z + 1;
	}
	return o;
}

static struct vdec *vdec_open1(void);

/* Re-enabling VIDEOTASK shortly after a previous user closed it sometimes
 * never produces the init event (seen ~1 in 3 back-to-back runs), so retry
 * with a fresh open after a pause. */
struct vdec *vdec_open(void)
{
	for (int attempt = 1; attempt <= 3; attempt++) {
		struct vdec *v = vdec_open1();
		if (v)
			return v;
		if (attempt < 3) {
			fprintf(stderr, "vdec: init failed, retrying (%d/3)\n", attempt + 1);
			usleep(500000);
		}
	}
	return NULL;
}

static struct vdec *vdec_open1(void)
{
	struct vdec *v = calloc(1, sizeof *v);
	struct adsp_pmem_info pi;
	static const uint16_t init[2] = { 0x0000, 0x0bad };

	v->L[0] = 1; v->L[1] = 2; v->L[2] = 3; v->L[3] = 3;
	v->fd = open("/dev/adsp/VIDEOTASK", O_RDWR);
	if (v->fd < 0)
		v->fd = open("/dev/VIDEOTASK", O_RDWR);
	if (v->fd < 0) {
		perror("vdec: VIDEOTASK");
		goto fail;
	}
	v->pm_fd = open("/dev/pmem_adsp", O_RDWR);
	if (v->pm_fd < 0) {
		perror("vdec: /dev/pmem_adsp");
		goto fail;
	}
	v->pm = mmap(NULL, PM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, v->pm_fd, 0);
	if (v->pm == MAP_FAILED) {
		perror("vdec: mmap pmem_adsp");
		goto fail;
	}
	memset(v->pm, 0, PM_SIZE);
	pi.fd = v->pm_fd;
	pi.vaddr = v->pm;
	if (ioctl(v->fd, ADSP_IOCTL_REGISTER_PMEM, &pi) < 0) {
		perror("vdec: REGISTER_PMEM");
		goto fail;
	}
	if (ioctl(v->fd, ADSP_IOCTL_ENABLE, 0) < 0) {
		perror("vdec: ADSP_IOCTL_ENABLE");
		goto fail;
	}
	{	/* Right after a previous session the first open never gets its init
	 * event (not even after 5 s), while a fresh reopen gets it in ~5 ms,
	 * so vdec_open() retries with a short timeout. */
		int saved = vdec_event_timeout_ms, rc;
		double t0 = now_ms();
		vdec_event_timeout_ms = 500;	/* fresh: ~5 ms; stale: never */
		rc = send_cmd(v, Q_CMD, init, sizeof init) || wait_for(v, 0);
		vdec_event_timeout_ms = saved;
		if (vdec_verbose)
			fprintf(stderr, "vdec: init event after %.0f ms\n", now_ms() - t0);
		if (rc) {
			ioctl(v->fd, ADSP_IOCTL_DISABLE, 0);
			goto fail;
		}
	}
	return v;
fail:
	if (v->pm && v->pm != MAP_FAILED)
		munmap(v->pm, PM_SIZE);
	if (v->pm_fd > 0)
		close(v->pm_fd);
	if (v->fd > 0)
		close(v->fd);
	free(v);
	return NULL;
}

static int parse_sps(struct vdec *v, struct bits *r)
{
	struct sps_t *S = &v->S;
	int prof = (int)bu(r, 8);
	bu(r, 16); bue(r);
	if (prof != 66 && v->ndec == 0)
		fprintf(stderr, "vdec: profile %d (only Baseline 66 tested)\n", prof);
	S->log2_fn = (int)bue(r) + 4;
	S->poc_type = (int)bue(r);
	if (S->poc_type == 0) S->log2_poc = (int)bue(r) + 4;
	else if (S->poc_type == 1) { fprintf(stderr, "vdec: POC type 1 unsupported\n"); return -1; }
	S->nref = (int)bue(r); bu(r, 1);
	S->mbw = (int)bue(r) + 1; S->mbh = (int)bue(r) + 1;
	if (r->err) return -1;
	if (v->W && (v->W != S->mbw * 16 || v->H != S->mbh * 16)) {
		fprintf(stderr, "vdec: resolution change unsupported\n");
		return -1;
	}
	v->W = S->mbw * 16; v->H = S->mbh * 16;
	v->fsz = (uint32_t)v->W * (uint32_t)v->H * 3 / 2;
	if (NSLOT * v->fsz > FB_AREA) {
		fprintf(stderr, "vdec: %dx%d too large for the frame area\n", v->W, v->H);
		return -1;
	}
	S->ok = 1;
	return 0;
}

static int parse_pps(struct vdec *v, struct bits *r)
{
	struct pps_t *P = &v->P;
	bue(r); bue(r);
	if (bu(r, 1)) { fprintf(stderr, "vdec: CABAC unsupported (Baseline only)\n"); return -1; }
	bu(r, 1);
	if (bue(r) != 0) { fprintf(stderr, "vdec: slice groups unsupported\n"); return -1; }
	bue(r); bue(r); bu(r, 3);
	P->init_qp = bse(r) + 26; bse(r); bse(r);
	P->deblock_ctrl = (int)bu(r, 1); bu(r, 1); P->redundant = (int)bu(r, 1);
	if (r->err) return -1;
	P->ok = 1;
	return 0;
}

int vdec_nal(struct vdec *v, const uint8_t *nal, size_t len, struct vdec_frame *out)
{
	uint8_t rb[512];
	struct bits r;
	int t, st, qp, isI, c, pad, slot, k, ref_idc;
	uint32_t plen, words, base = (uint32_t)(uintptr_t)v->pm;
	uint16_t *w, cmd[17];
	double t0;

	while (len && nal[len - 1] == 0)
		len--;
	if (!len)
		return 0;
	t = nal[0] & 0x1f;
	r = (struct bits){ rb, to_rbsp(nal, len, rb, sizeof rb), 0, 0 };
	if (t == 7)
		return parse_sps(v, &r);
	if (t == 8)
		return parse_pps(v, &r);
	if (t != 1 && t != 5)
		return 0;
	if (!v->S.ok || !v->P.ok)
		return 0;	/* no parameter sets yet: skip */

	ref_idc = (nal[0] >> 5) & 3;
	bue(&r); st = (int)(bue(&r) % 5); bue(&r);
	bu(&r, v->S.log2_fn);
	if (t == 5) bue(&r);
	if (v->S.poc_type == 0) bu(&r, v->S.log2_poc);
	if (v->P.redundant) bue(&r);
	if (st == 0) {
		if (bu(&r, 1)) bue(&r);
		if (bu(&r, 1)) { fprintf(stderr, "vdec: ref list modification unsupported\n"); return -1; }
	} else if (st != 2) {
		fprintf(stderr, "vdec: slice type %d unsupported\n", st);
		return -1;
	}
	if (ref_idc) {
		if (t == 5) bu(&r, 2);
		else if (bu(&r, 1)) { fprintf(stderr, "vdec: adaptive ref marking unsupported\n"); return -1; }
	}
	qp = v->P.init_qp + bse(&r);
	if (v->P.deblock_ctrl && bue(&r) != 1) { bse(&r); bse(&r); }
	if (r.err) { fprintf(stderr, "vdec: slice header parse error\n"); return -1; }

	isI = st == 2;
	if (t == 5) v->nhist = 0;
	slot = v->ndec % NSLOT;
	{
		int *src = t == 5 ? v->allh : v->hist, ns = t == 5 ? v->nall : v->nhist;
		c = ns < v->S.nref ? ns : v->S.nref;
		if (c > 4) c = 4;
		for (k = 0; k < c; k++) v->L[k] = src[k];
	}
	plen = (uint32_t)len - 1;
	pad = (int)(plen & 1);
	plen += (uint32_t)pad;
	{
		uint32_t hw = isI ? 48 : 53;
		if (hw * 2 + plen > PKT_SLOT) {
			fprintf(stderr, "vdec: NAL of %zu bytes exceeds packet slot\n", len);
			return -1;
		}
	}
	w = (uint16_t *)(v->pm + PKT_OFF + (v->seq % PKT_SLOTS) * PKT_SLOT);
	k = 0;
	w[k++] = 0xb201; w[k++] = (uint16_t)v->W; w[k++] = (uint16_t)v->H; w[k++] = (uint16_t)v->W;
	w[k++] = v->ndec == 0 ? 0x0a88 : 0x0288;
	for (int j = 0; j < NSLOT; j++) { sethl(w + k, base + (uint32_t)j * v->fsz); k += 2; }
	memset(w + k, 0, 32); k += 16;
	sethl(w + k, base + (uint32_t)slot * v->fsz); k += 2;
	w[k++] = 0x7fff;
	w[k++] = 0xb202; w[k++] = 0;
	w[k++] = (uint16_t)(qp | (isI ? 0x200 : 0) | (pad ? 0x800 : 0));
	w[k++] = 0x018c;
	if (!isI) {
		int nib[16] = { v->L[0], v->L[1], v->L[2], v->L[3], 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
		w[k++] = (uint16_t)(c - 1);
		for (int j = 0; j < 4; j++)
			w[k++] = (uint16_t)(nib[4*j] << 12 | nib[4*j+1] << 8 | nib[4*j+2] << 4 | nib[4*j+3]);
	}
	w[k++] = (uint16_t)(plen >> 16); w[k++] = (uint16_t)plen;
	w[k++] = (uint16_t)r.p;
	w[k++] = 0x7fff;
	{
		uint8_t *p = (uint8_t *)(w + k);
		for (uint32_t j = 0; j < plen; j += 2) {
			p[j] = j + 2 < (uint32_t)len ? nal[j + 2] : 0;
			p[j + 1] = nal[j + 1];
		}
	}
	words = (uint32_t)k + plen / 2;
	memset(cmd, 0, sizeof cmd);
	cmd[1] = v->seq++; cmd[2] = INST;
	sethl(cmd + 3, words); sethl(cmd + 5, (uint32_t)(uintptr_t)w);
	cmd[9] = 6; cmd[10] = 0xc020; cmd[11] = 0x9c2c;
	cmd[13] = 2; cmd[14] = 1; cmd[15] = 8; cmd[16] = 1;

	t0 = now_ms();
	if (send_cmd(v, Q_PKT, cmd, sizeof cmd) || wait_for(v, 4))
		return -1;

	memmove(v->hist + 1, v->hist, 15 * sizeof *v->hist); v->hist[0] = slot;
	if (v->nhist < 16) v->nhist++;
	memmove(v->allh + 1, v->allh, 15 * sizeof *v->allh); v->allh[0] = slot;
	if (v->nall < 16) v->nall++;
	v->ndec++;

	out->data = v->pm + (uint32_t)slot * v->fsz;
	out->pmem_offset = (uint32_t)slot * v->fsz;
	out->pmem_fd = v->pm_fd;
	out->width = v->W;
	out->height = v->H;
	out->dsp_ms = now_ms() - t0;
	return 1;
}

void vdec_close(struct vdec *v)
{
	if (!v)
		return;
	if (v->ndec) {
		uint16_t *w = (uint16_t *)(v->pm + PKT_OFF + (v->seq % PKT_SLOTS) * PKT_SLOT);
		uint16_t cmd[17];
		w[0] = 0xb203; w[1] = 0x7fff;
		memset(cmd, 0, sizeof cmd);
		cmd[1] = v->seq++; cmd[2] = INST;
		sethl(cmd + 3, 2); sethl(cmd + 5, (uint32_t)(uintptr_t)w);
		cmd[9] = 6; cmd[10] = 0xc020; cmd[11] = 0x9c2c;
		cmd[13] = 2; cmd[14] = 1; cmd[15] = 8; cmd[16] = 1;
		if (send_cmd(v, Q_PKT, cmd, sizeof cmd) == 0)
			wait_for(v, 4);
	}
	ioctl(v->fd, ADSP_IOCTL_DISABLE, 0);
	munmap(v->pm, PM_SIZE);
	close(v->pm_fd);
	close(v->fd);
	free(v);
}
