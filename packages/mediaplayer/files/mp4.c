/* mp4: minimal ISO-BMFF demuxer (see mp4.h). Reads the whole moov box into
 * memory and builds per-track sample tables (offset, size, time). */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "mp4.h"

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
#define FCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

/* Iterate child boxes of [p, end). */
struct box { const uint8_t *body; uint64_t len; uint32_t type; };
static int next_box(const uint8_t **p, const uint8_t *end, struct box *b)
{
	uint64_t sz;
	size_t hdr = 8;
	if (end - *p < 8)
		return 0;
	sz = be32(*p);
	b->type = be32(*p + 4);
	if (sz == 1) {
		if (end - *p < 16) return 0;
		sz = be64(*p + 8);
		hdr = 16;
	} else if (sz == 0)
		sz = (uint64_t)(end - *p);
	if (sz < hdr || sz > (uint64_t)(end - *p))
		return 0;
	b->body = *p + hdr;
	b->len = sz - hdr;
	*p += sz;
	return 1;
}
static int find(const uint8_t *p, const uint8_t *end, uint32_t type, struct box *out)
{
	struct box b;
	while (next_box(&p, end, &b))
		if (b.type == type) { *out = b; return 1; }
	return 0;
}

/* esds: walk descriptors to DecoderConfigDescriptor (tag 4) -> oti. */
static int esds_oti(const uint8_t *p, const uint8_t *end)
{
	p += 4;	/* version/flags */
	while (p < end) {
		int tag = *p++;
		uint32_t len = 0;
		for (int i = 0; i < 4 && p < end; i++) {
			uint8_t c = *p++;
			len = len << 7 | (c & 0x7f);
			if (!(c & 0x80)) break;
		}
		if (tag == 3) { p += 3; continue; }	/* ES_ID, flags: descend */
		if (tag == 4) return p < end ? p[0] : -1;
		p += len;
	}
	return -1;
}

static int parse_stsd(struct mp4_track *t, const struct box *stsd, int is_video)
{
	const uint8_t *p = stsd->body + 8, *end = stsd->body + stsd->len;
	struct box e, c;
	if (!next_box(&p, end, &e))
		return -1;
	t->codec = e.type;
	if (is_video) {
		const uint8_t *q;
		if (e.type != FCC('a','v','c','1')) {
			fprintf(stderr, "mp4: video codec %c%c%c%c unsupported (need avc1)\n",
				(int)(e.type >> 24), (int)(e.type >> 16 & 0xff), (int)(e.type >> 8 & 0xff), (int)(e.type & 0xff));
			return -1;
		}
		t->width = be16(e.body + 24);
		t->height = be16(e.body + 26);
		q = e.body + 78;
		if (!find(q, e.body + e.len, FCC('a','v','c','C'), &c))
			return -1;
		q = c.body;
		t->nal_len_size = (q[4] & 3) + 1;
		{
			int ns = q[5] & 0x1f, np, i;
			const uint8_t *r = q + 6;
			for (i = 0; i < ns; i++) {
				uint16_t l = be16(r);
				if (t->nsps < 4) { t->sps[t->nsps] = malloc(l); memcpy(t->sps[t->nsps], r + 2, l); t->sps_len[t->nsps++] = l; }
				r += 2 + l;
			}
			np = *r++;
			for (i = 0; i < np; i++) {
				uint16_t l = be16(r);
				if (t->npps < 4) { t->pps[t->npps] = malloc(l); memcpy(t->pps[t->npps], r + 2, l); t->pps_len[t->npps++] = l; }
				r += 2 + l;
			}
		}
	} else {
		if (e.type == FCC('.','m','p','3') || e.type == FCC('m','s','\0','U')) {
			t->is_mp3 = 1;
		} else if (e.type == FCC('m','p','4','a')) {
			if (find(e.body + 28, e.body + e.len, FCC('e','s','d','s'), &c))
				t->oti = esds_oti(c.body, c.body + c.len);
			t->is_mp3 = t->oti == 0x6B || t->oti == 0x69;
		}
	}
	return 0;
}

static int parse_trak(struct mp4 *m, const struct box *trak)
{
	struct box mdia, mdhd, hdlr, minf, stbl, b;
	struct mp4_track *t;
	uint32_t handler, ts, i;
	const uint8_t *stts = NULL, *stsc = NULL, *stsz = NULL, *stco = NULL;
	int co64 = 0;

	if (!find(trak->body, trak->body + trak->len, FCC('m','d','i','a'), &mdia) ||
	    !find(mdia.body, mdia.body + mdia.len, FCC('m','d','h','d'), &mdhd) ||
	    !find(mdia.body, mdia.body + mdia.len, FCC('h','d','l','r'), &hdlr) ||
	    !find(mdia.body, mdia.body + mdia.len, FCC('m','i','n','f'), &minf) ||
	    !find(minf.body, minf.body + minf.len, FCC('s','t','b','l'), &stbl))
		return 0;
	handler = be32(hdlr.body + 8);
	if (handler == FCC('v','i','d','e'))
		t = &m->video;
	else if (handler == FCC('s','o','u','n'))
		t = &m->audio;
	else
		return 0;
	if (t->present)
		return 0;	/* first track of each kind only */
	ts = mdhd.body[0] == 1 ? be32(mdhd.body + 20) : be32(mdhd.body + 12);
	t->timescale = ts;
	{
		const uint8_t *p = stbl.body, *end = stbl.body + stbl.len;
		while (next_box(&p, end, &b)) {
			switch (b.type) {
			case FCC('s','t','s','d'):
				if (parse_stsd(t, &b, t == &m->video)) return -1;
				break;
			case FCC('s','t','t','s'): stts = b.body; break;
			case FCC('s','t','s','c'): stsc = b.body; break;
			case FCC('s','t','s','z'): stsz = b.body; break;
			case FCC('s','t','c','o'): stco = b.body; break;
			case FCC('c','o','6','4'): stco = b.body; co64 = 1; break;
			}
		}
	}
	if (!stts || !stsc || !stsz || !stco) {
		fprintf(stderr, "mp4: incomplete sample table\n");
		return -1;
	}
	t->n = be32(stsz + 8);
	t->s = calloc(t->n ? t->n : 1, sizeof *t->s);
	{	/* sizes */
		uint32_t fixed = be32(stsz + 4);
		for (i = 0; i < t->n; i++)
			t->s[i].size = fixed ? fixed : be32(stsz + 12 + 4 * i);
	}
	{	/* times */
		uint32_t ne = be32(stts + 4), k = 0;
		uint64_t dts = 0;
		for (uint32_t e = 0; e < ne && k < t->n; e++) {
			uint32_t cnt = be32(stts + 8 + 8 * e), delta = be32(stts + 12 + 8 * e);
			for (uint32_t j = 0; j < cnt && k < t->n; j++, k++) {
				t->s[k].t = (double)dts / ts;
				dts += delta;
			}
		}
		if ((double)dts / ts > m->duration)
			m->duration = (double)dts / ts;
	}
	{	/* offsets: chunks via stsc */
		uint32_t nchunks = be32(stco + 4), nsc = be32(stsc + 4), k = 0;
		for (uint32_t c = 0; c < nchunks && k < t->n; c++) {
			uint64_t off = co64 ? be64(stco + 8 + 8 * c) : be32(stco + 8 + 4 * c);
			uint32_t per = 0;
			for (uint32_t e = 0; e < nsc; e++)
				if (be32(stsc + 8 + 12 * e) <= c + 1)
					per = be32(stsc + 12 + 12 * e);
			for (uint32_t j = 0; j < per && k < t->n; j++, k++) {
				t->s[k].off = off;
				off += t->s[k].size;
			}
		}
		if (k < t->n) {
			fprintf(stderr, "mp4: only %u of %u samples located\n", k, t->n);
			t->n = k;
		}
	}
	t->present = 1;
	return 0;
}

int mp4_open(struct mp4 *m, const char *path)
{
	uint8_t hdr[16], *moov = NULL;
	uint64_t pos = 0, sz;
	memset(m, 0, sizeof *m);
	m->f = fopen(path, "rb");
	if (!m->f) { perror(path); return -1; }
	for (;;) {	/* scan top-level boxes for moov */
		if (fseeko(m->f, (off_t)pos, SEEK_SET) || fread(hdr, 1, 8, m->f) != 8)
			break;
		sz = be32(hdr);
		if (sz == 1) {
			if (fread(hdr + 8, 1, 8, m->f) != 8) break;
			sz = be64(hdr + 8);
		}
		if (sz < 8) break;
		if (be32(hdr + 4) == FCC('m','o','o','v')) {
			moov = malloc(sz);
			fseeko(m->f, (off_t)pos, SEEK_SET);
			if (fread(moov, 1, sz, m->f) != sz) { free(moov); moov = NULL; }
			break;
		}
		pos += sz;
	}
	if (!moov) {
		fprintf(stderr, "mp4: no moov box (not an MP4/3GP file?)\n");
		return -1;
	}
	{
		const uint8_t *p = moov + 8, *end = moov + sz;
		struct box b;
		while (next_box(&p, end, &b))
			if (b.type == FCC('t','r','a','k') && parse_trak(m, &b) < 0) {
				free(moov);
				return -1;
			}
	}
	free(moov);
	if (!m->video.present) {
		fprintf(stderr, "mp4: no video track\n");
		return -1;
	}
	return 0;
}

/* pread on the raw fd: thread-safe (no shared file offset / stdio buffer),
 * so the audio thread and the video loop can read concurrently. */
int mp4_read(struct mp4 *m, const struct mp4_track *t, uint32_t i, uint8_t *buf)
{
	size_t got = 0;
	if (i >= t->n)
		return -1;
	while (got < t->s[i].size) {
		ssize_t r = pread(fileno(m->f), buf + got, t->s[i].size - got,
				  (off_t)(t->s[i].off + got));
		if (r <= 0)
			return -1;
		got += (size_t)r;
	}
	return 0;
}

void mp4_close(struct mp4 *m)
{
	if (m->f) fclose(m->f);
	free(m->video.s);
	free(m->audio.s);
	for (int i = 0; i < 4; i++) {
		free(m->video.sps[i]);
		free(m->video.pps[i]);
	}
}
