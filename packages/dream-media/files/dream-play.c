/* dream-play: MP4/3GP player for the HTC Dream on blmobile, all in hardware.
 *   video: H.264 Baseline on the ADSP VIDEOTASK (vdec.c) -> NV21 in pmem
 *          -> MDP PPP colour conversion/scale/rotate -> fb0 (disp.c)
 *   audio: MP3 on the ADSP AUDPLAY0/AUDPP (/dev/msm_mp3), routed over ARM9
 *          RPC (/dev/msm_snd, ear_mute=1 as Android does)
 *   sync:  audio is the master clock: the DSP's AV-sync sample counter
 *          (AUDIO_GET_STATS, updated every 22050 samples by audio_mp3.c),
 *          interpolated with CLOCK_MONOTONIC between updates.
 * Files: H.264 Baseline (CAVLC) + MP3 in MP4/3GP. AAC isn't supported (the
 * kernel doesn't build audio_aac); transcode with e.g.
 *   ffmpeg -i in -vf scale=320:-16 -c:v libx264 -profile:v baseline -bf 0 \
 *          -c:a libmp3lame -ar 44100 -b:a 128k out.mp4
 * usage: dream-play [-l] [-n] [-V vol0-7] [-D snddev] [-v] file.mp4
 *   -l landscape (rotate + scale to fill)   -n no audio (wall clock)
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "mp4.h"
#include "vdec.h"
#include "disp.h"

#define AUDIO_IOCTL_MAGIC 'a'
#define AUDIO_START      _IOW(AUDIO_IOCTL_MAGIC, 0, unsigned)
#define AUDIO_STOP       _IOW(AUDIO_IOCTL_MAGIC, 1, unsigned)
#define AUDIO_GET_CONFIG _IOR(AUDIO_IOCTL_MAGIC, 3, unsigned)
#define AUDIO_SET_CONFIG _IOW(AUDIO_IOCTL_MAGIC, 4, unsigned)
#define AUDIO_GET_STATS  _IOR(AUDIO_IOCTL_MAGIC, 5, unsigned)
struct msm_audio_config { uint32_t buffer_size, buffer_count, channel_count, sample_rate, type, unused[3]; };
struct msm_audio_stats { uint32_t byte_count, sample_count, unused[2]; };
#define SND_SET_DEVICE _IOW('s', 2, void *)
#define SND_SET_VOLUME _IOW('s', 3, void *)

static double now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

/* ---- audio ---- */
static struct mp4 M;
static int afd = -1;
static unsigned arate;
static volatile int audio_done, audio_err;
static uint64_t audio_bytes;

static void *audio_thread(void *arg)
{
	enum { BATCH = 16 << 10 };
	uint8_t *buf = malloc(BATCH + 8192);
	size_t fill = 0;
	(void)arg;
	for (uint32_t i = 0; i < M.audio.n; i++) {
		uint32_t sz = M.audio.s[i].size;
		if (sz > 8192 || mp4_read(&M, &M.audio, i, buf + fill)) { audio_err = 1; break; }
		fill += sz;
		if (fill >= BATCH || i + 1 == M.audio.n) {
			uint8_t *p = buf;
			while (fill) {
				ssize_t w = write(afd, p, fill);
				if (w < 0) {
					if (errno == EINTR) continue;
					audio_err = 1;
					goto out;
				}
				p += w; fill -= (size_t)w; audio_bytes += (uint64_t)w;
			}
		}
	}
out:
	free(buf);
	audio_done = 1;
	return NULL;
}

static int mp3_rate(const uint8_t *b, size_t n, unsigned *rate, unsigned *ch)
{
	static const unsigned r[3][3] = { { 44100, 48000, 32000 }, { 22050, 24000, 16000 }, { 11025, 12000, 8000 } };
	for (size_t i = 0; i + 4 <= n; i++) {
		unsigned ver, ri;
		if (b[i] != 0xff || (b[i + 1] & 0xe0) != 0xe0) continue;
		ver = (b[i + 1] >> 3) & 3; ri = (b[i + 2] >> 2) & 3;
		if (ver == 1 || ri == 3) continue;
		*rate = r[ver == 3 ? 0 : ver == 2 ? 1 : 2][ri];
		*ch = (b[i + 3] >> 6) == 3 ? 1 : 2;
		return 0;
	}
	return -1;
}

static int audio_open(unsigned dev, unsigned vol)
{
	struct msm_audio_config cfg;
	uint8_t first[8192];
	unsigned ch;
	int snd;
	if (!M.audio.present || !M.audio.is_mp3) {
		fprintf(stderr, "audio: %s; playing video only\n",
			M.audio.present ? "not MP3 (transcode to MP3)" : "no audio track");
		return -1;
	}
	if (M.audio.s[0].size > sizeof first || mp4_read(&M, &M.audio, 0, first) ||
	    mp3_rate(first, M.audio.s[0].size, &arate, &ch)) {
		fprintf(stderr, "audio: cannot read first MP3 frame\n");
		return -1;
	}
	if ((snd = open("/dev/msm_snd", O_RDWR)) >= 0) {
		uint32_t d[3] = { dev, 1, 1 }, v[3] = { dev, 0, vol };
		ioctl(snd, SND_SET_DEVICE, d);
		ioctl(snd, SND_SET_VOLUME, v);
		close(snd);
	}
	afd = open("/dev/msm_mp3", O_RDWR);
	if (afd < 0) { perror("audio: /dev/msm_mp3"); return -1; }
	if (ioctl(afd, AUDIO_GET_CONFIG, &cfg) < 0) { perror("audio: GET_CONFIG"); return -1; }
	cfg.sample_rate = arate;
	cfg.channel_count = ch;
	if (ioctl(afd, AUDIO_SET_CONFIG, &cfg) < 0 || ioctl(afd, AUDIO_START, 0) < 0) {
		perror("audio: start");
		return -1;
	}
	printf("audio: MP3 %u Hz %u ch, %u frames\n", arate, ch, M.audio.n);
	return 0;
}

/* Master clock (seconds of media time). */
static double clk_t0, clk_base, clk_bt;
static uint32_t clk_last;
static double media_clock(void)
{
	double t = now_s();
	if (afd < 0)
		return t - clk_t0;
	{
		struct msm_audio_stats st;
		if (ioctl(afd, AUDIO_GET_STATS, &st) == 0 && st.sample_count != clk_last) {
			if (vdec_verbose)
				printf("clk: t=%.3f samples=%u bytes=%u (%.3f s) interp was %.3f\n",
				       t - clk_t0, st.sample_count, st.byte_count,
				       (double)st.sample_count / arate,
				       clk_base + fmin(t - clk_bt, 22050.0 / arate + 0.05));
			clk_last = st.sample_count;
			clk_base = (double)st.sample_count / arate;
			clk_bt = t;
		}
	}
	/* interpolate, but never more than one update interval (0.5 s) ahead */
	return clk_base + fmin(t - clk_bt, 22050.0 / arate + 0.05);
}

int main(int argc, char **argv)
{
	int land = 0, noaudio = 0, opt;
	unsigned dev = 1, vol = 5;
	struct vdec *v;
	struct disp *ds;
	pthread_t at;
	uint8_t *buf = NULL;
	size_t bufsz = 0;
	int decoded = 0, shown = 0, dropped = 0;
	double tdsp = 0, off_sum = 0, off_max = 0, t_start;

	setvbuf(stdout, NULL, _IONBF, 0);
	while ((opt = getopt(argc, argv, "lnV:D:v")) != -1) {
		switch (opt) {
		case 'l': land = 1; break;
		case 'n': noaudio = 1; break;
		case 'V': vol = (unsigned)atoi(optarg); break;
		case 'D': dev = (unsigned)atoi(optarg); break;
		case 'v': vdec_verbose++; break;
		default: goto usage;
		}
	}
	if (optind >= argc)
		goto usage;
	if (mp4_open(&M, argv[optind]))
		return 1;
	printf("%s: %dx%d, %u video frames, %.1f s\n", argv[optind], M.video.width,
	       M.video.height, M.video.n, M.duration);

	if (!(v = vdec_open()))
		return 1;
	for (int i = 0; i < M.video.nsps; i++)
		if (vdec_nal(v, M.video.sps[i], M.video.sps_len[i], NULL) < 0) return 1;
	for (int i = 0; i < M.video.npps; i++)
		if (vdec_nal(v, M.video.pps[i], M.video.pps_len[i], NULL) < 0) return 1;
	ds = disp_open(land, 2);

	if (noaudio || audio_open(dev, vol) < 0) {
		if (afd >= 0) close(afd);
		afd = -1;
	}
	clk_t0 = clk_bt = t_start = now_s();
	if (afd >= 0)
		pthread_create(&at, NULL, audio_thread, NULL);

	for (uint32_t i = 0; i < M.video.n; i++) {
		struct mp4_sample *s = &M.video.s[i];
		struct vdec_frame fr;
		int got = 0;
		if (s->size > bufsz) {
			bufsz = s->size * 2;
			buf = realloc(buf, bufsz);
		}
		double tr0 = now_s(), tr1;
		if (mp4_read(&M, &M.video, i, buf)) { fprintf(stderr, "read error\n"); break; }
		tr1 = now_s();
		for (uint32_t o = 0; o + (uint32_t)M.video.nal_len_size <= s->size; ) {
			uint32_t l = 0;
			int r;
			for (int k = 0; k < M.video.nal_len_size; k++) l = l << 8 | buf[o + k];
			o += (uint32_t)M.video.nal_len_size;
			if (l > s->size - o) break;
			r = vdec_nal(v, buf + o, l, &fr);
			o += l;
			if (r < 0) goto stop;
			if (r == 1) got = 1;
		}
		if (!got)
			continue;
		decoded++;
		tdsp += fr.dsp_ms;
		{	/* present at s->t on the master clock */
			double c = media_clock(), off;
			while (c < s->t) {
				double d = s->t - c;
				usleep((useconds_t)(fmin(d, 0.01) * 1e6));
				c = media_clock();
			}
			off = c - s->t;
			if (off > 0.1 && i + 1 < M.video.n) {
				dropped++;	/* late: decoded (it is a reference) but not shown */
				if (vdec_verbose)
					printf("drop: frame %u pts %.3f clock %.3f late %.0f ms; read %.1f ms, decode %.1f ms (dsp %.1f)\n",
					       i, s->t, c, 1e3 * off, 1e3 * (tr1 - tr0), 1e3 * (now_s() - tr1), fr.dsp_ms);
				continue;
			}
			if (ds) disp_show(ds, &fr);
			shown++;
			off_sum += off;
			if (off > off_max) off_max = off;
		}
	}
stop:
	if (afd >= 0) {
		struct msm_audio_stats st = { 0 };
		uint32_t last = 0;
		int idle = 0;
		pthread_join(at, NULL);
		while (idle < 8 && ioctl(afd, AUDIO_GET_STATS, &st) == 0 && st.byte_count < audio_bytes) {
			idle = st.byte_count == last ? idle + 1 : 0;
			last = st.byte_count;
			usleep(100000);
		}
		ioctl(afd, AUDIO_STOP, 0);
		close(afd);
		printf("audio: %u samples played (%.2f s)%s\n", st.sample_count,
		       (double)st.sample_count / arate, audio_err ? ", write error" : "");
	}
	vdec_close(v);
	disp_close(ds);
	printf("video: %d decoded, %d shown, %d dropped; DSP %.2f ms/frame; "
	       "A/V offset at blit: mean %.1f ms, max %.1f ms; wall %.2f s\n",
	       decoded, shown, dropped, decoded ? tdsp / decoded : 0,
	       shown ? 1e3 * off_sum / shown : 0, 1e3 * off_max, now_s() - t_start);
	mp4_close(&M);
	return 0;
usage:
	fprintf(stderr, "usage: %s [-l] [-n] [-V vol0-7] [-D snddev] [-v] file.mp4\n", argv[0]);
	return 2;
}
