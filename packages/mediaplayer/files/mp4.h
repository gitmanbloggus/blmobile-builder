/* mp4: minimal ISO-BMFF (MP4/3GP/MOV) demuxer for dream-play.
 * One H.264 (avc1/avcC) video track, one MP3 audio track. No fragments,
 * no edit lists, no B-frame reordering (ctts ignored: Baseline has none). */
#ifndef DREAM_MP4_H
#define DREAM_MP4_H
#include <stdint.h>
#include <stdio.h>

struct mp4_sample { uint64_t off; uint32_t size; double t; /* seconds */ };

struct mp4_track {
	int present;
	uint32_t timescale;
	struct mp4_sample *s;
	uint32_t n;
	/* video */
	int width, height, nal_len_size;
	uint8_t *sps[4], *pps[4];
	uint16_t sps_len[4], pps_len[4];
	int nsps, npps;
	/* audio */
	int is_mp3;
	uint32_t codec;		/* sample entry fourcc */
	int oti;		/* esds objectTypeIndication */
};

struct mp4 {
	FILE *f;
	struct mp4_track video, audio;
	double duration;
};

/* Returns 0 on success; prints why on failure. */
int mp4_open(struct mp4 *m, const char *path);
/* Read sample i of track t into buf (must hold s[i].size). */
int mp4_read(struct mp4 *m, const struct mp4_track *t, uint32_t i, uint8_t *buf);
void mp4_close(struct mp4 *m);
#endif
