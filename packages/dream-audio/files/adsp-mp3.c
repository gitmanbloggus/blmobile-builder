/* adsp-mp3: play an MP3 file on the MSM7201A ADSP (qdsp5 AUDPLAY0 + AUDPP)
 * through /dev/msm_mp3, routed with /dev/msm_snd. No CPU decoding.
 *
 * usage: adsp-mp3 [-d device] [-v vol0-7] [-l] file.mp3
 *   -d  SND device id (1=SPEAKER default, 2=HEADSET, 0=HANDSET)
 *   -v  SND volume 0..7 (default 5)
 *   -l  list SND endpoints and exit
 *
 * Kernel ABI: SHR 2.6.32 include/linux/msm_audio.h (copied below).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define AUDIO_IOCTL_MAGIC 'a'
#define AUDIO_START      _IOW(AUDIO_IOCTL_MAGIC, 0, unsigned)
#define AUDIO_STOP       _IOW(AUDIO_IOCTL_MAGIC, 1, unsigned)
#define AUDIO_GET_CONFIG _IOR(AUDIO_IOCTL_MAGIC, 3, unsigned)
#define AUDIO_SET_CONFIG _IOW(AUDIO_IOCTL_MAGIC, 4, unsigned)
#define AUDIO_GET_STATS  _IOR(AUDIO_IOCTL_MAGIC, 5, unsigned)

struct msm_audio_config {
	uint32_t buffer_size, buffer_count, channel_count, sample_rate, type;
	uint32_t unused[3];
};
struct msm_audio_stats { uint32_t byte_count, sample_count, unused[2]; };

#define SND_IOCTL_MAGIC 's'
struct msm_snd_device_config { uint32_t device, ear_mute, mic_mute; };
struct msm_snd_volume_config { uint32_t device, method, volume; };
struct msm_snd_endpoint { int id; char name[64]; };
/* The kernel declares these with pointer-typed size args (4 bytes on ARM). */
#define SND_SET_DEVICE        _IOW(SND_IOCTL_MAGIC, 2, void *)
#define SND_SET_VOLUME        _IOW(SND_IOCTL_MAGIC, 3, void *)
#define SND_GET_NUM_ENDPOINTS _IOR(SND_IOCTL_MAGIC, 4, unsigned *)
#define SND_GET_ENDPOINT      _IOWR(SND_IOCTL_MAGIC, 5, void *)
/* snd.c rejects anything but SND_METHOD_VOICE (0), even for media. */
#define SND_METHOD_AUDIO 0

/* Find the first MPEG audio frame header; return rate/channels. Skips ID3v2. */
static int mp3_probe(const uint8_t *b, size_t n, unsigned *rate, unsigned *ch,
		     size_t *off)
{
	static const unsigned rates[3][3] = {
		{ 44100, 48000, 32000 },	/* MPEG1 */
		{ 22050, 24000, 16000 },	/* MPEG2 */
		{ 11025, 12000, 8000 },		/* MPEG2.5 */
	};
	size_t i = 0;

	if (n >= 10 && !memcmp(b, "ID3", 3))
		i = 10 + ((size_t)(b[6] & 0x7f) << 21 | (size_t)(b[7] & 0x7f) << 14 |
			  (size_t)(b[8] & 0x7f) << 7 | (b[9] & 0x7f));
	for (; i + 4 <= n; i++) {
		unsigned ver, ri;
		if (b[i] != 0xff || (b[i + 1] & 0xe0) != 0xe0)
			continue;
		ver = (b[i + 1] >> 3) & 3;	/* 3=MPEG1 2=MPEG2 0=MPEG2.5 */
		ri = (b[i + 2] >> 2) & 3;
		if (ver == 1 || ri == 3 || ((b[i + 1] >> 1) & 3) != 1)
			continue;		/* reserved / not Layer III */
		*rate = rates[ver == 3 ? 0 : ver == 2 ? 1 : 2][ri];
		*ch = ((b[i + 3] >> 6) == 3) ? 1 : 2;
		*off = i;
		return 0;
	}
	return -1;
}

static void list_endpoints(int snd)
{
	unsigned n = 0, i;
	if (ioctl(snd, SND_GET_NUM_ENDPOINTS, &n) < 0) {
		perror("SND_GET_NUM_ENDPOINTS");
		return;
	}
	for (i = 0; i < n; i++) {
		struct msm_snd_endpoint ep = { .id = (int)i };
		if (ioctl(snd, SND_GET_ENDPOINT, &ep) == 0)
			printf("%3d  %s\n", ep.id, ep.name);
	}
}

int main(int argc, char **argv)
{
	unsigned dev = 1, vol = 5, rate, ch;
	int list = 0, opt, snd, fd, in;
	struct msm_audio_config cfg;
	struct msm_audio_stats st;
	uint8_t *buf;
	size_t off, chunk, total = 0;
	ssize_t r;
	struct timespec t0, t1;

	setvbuf(stdout, NULL, _IONBF, 0);
	while ((opt = getopt(argc, argv, "d:v:l")) != -1) {
		if (opt == 'd') dev = (unsigned)atoi(optarg);
		else if (opt == 'v') vol = (unsigned)atoi(optarg);
		else if (opt == 'l') list = 1;
		else goto usage;
	}

	snd = open("/dev/msm_snd", O_RDWR);
	if (snd < 0)
		perror("open /dev/msm_snd (routing skipped)");
	if (list) {
		if (snd >= 0)
			list_endpoints(snd);
		return snd < 0;
	}
	if (optind >= argc)
		goto usage;
	if (snd >= 0) {
		struct msm_snd_device_config d = { dev, 1, 1 };	/* Android: ear_mute=1 */
		struct msm_snd_volume_config v = { dev, SND_METHOD_AUDIO, vol };
		if (ioctl(snd, SND_SET_DEVICE, &d) < 0)
			perror("SND_SET_DEVICE");
		if (ioctl(snd, SND_SET_VOLUME, &v) < 0)
			perror("SND_SET_VOLUME");
	}

	in = open(argv[optind], O_RDONLY);
	if (in < 0) {
		perror(argv[optind]);
		return 1;
	}
	buf = malloc(65536);
	r = read(in, buf, 65536);
	if (r <= 0 || mp3_probe(buf, (size_t)r, &rate, &ch, &off) < 0) {
		fprintf(stderr, "no MPEG Layer III frame found in first 64K\n");
		return 1;
	}
	printf("mp3: %u Hz, %u ch, first frame at %zu\n", rate, ch, off);

	fd = open("/dev/msm_mp3", O_RDWR);
	if (fd < 0) {
		perror("open /dev/msm_mp3");
		return 1;
	}
	if (ioctl(fd, AUDIO_GET_CONFIG, &cfg) < 0) {
		perror("AUDIO_GET_CONFIG");
		return 1;
	}
	chunk = cfg.buffer_size ? cfg.buffer_size : 4096;
	printf("dsp: buffer %u x %u\n", cfg.buffer_size, cfg.buffer_count);
	cfg.sample_rate = rate;
	cfg.channel_count = ch;
	if (ioctl(fd, AUDIO_SET_CONFIG, &cfg) < 0) {
		perror("AUDIO_SET_CONFIG");
		return 1;
	}
	if (ioctl(fd, AUDIO_START, 0) < 0) {
		perror("AUDIO_START");
		return 1;
	}
	/* audmgr_enable (inside AUDIO_START) reconfigures the codec over
	 * ARM9 RPC and may reset the output path, so route again now. */
	if (snd >= 0) {
		struct msm_snd_device_config d = { dev, 1, 1 };	/* Android: ear_mute=1 */
		struct msm_snd_volume_config v = { dev, SND_METHOD_AUDIO, vol };
		if (ioctl(snd, SND_SET_DEVICE, &d) < 0)
			perror("SND_SET_DEVICE (post-start)");
		if (ioctl(snd, SND_SET_VOLUME, &v) < 0)
			perror("SND_SET_VOLUME (post-start)");
	}
	clock_gettime(CLOCK_MONOTONIC, &t0);
	printf("started; routed to %u vol %u; writing\n", dev, vol);

	/* First chunk from the probe buffer, starting at the first frame. */
	memmove(buf, buf + off, (size_t)r - off);
	r -= (ssize_t)off;
	do {
		uint8_t *p = buf;
		while (r > 0) {
			ssize_t w = write(fd, p, (size_t)r < chunk ? (size_t)r : chunk);
			if (w < 0) {
				if (errno == EINTR)
					continue;
				perror("write /dev/msm_mp3");
				goto out;
			}
			p += w;
			r -= w;
			total += (size_t)w;
		}
	} while ((r = read(in, buf, 65536)) > 0);
	/* audio_mp3 has no .fsync: drain by polling the DSP's consumed-byte
	 * counter. Bounded: give up after 0.8 s without progress (a trailing partial frame is never consumed). */
	{
		uint32_t last = 0;
		int idle = 0;
		while (idle < 8 && ioctl(fd, AUDIO_GET_STATS, &st) == 0 &&
		       st.byte_count < total) {
			idle = st.byte_count == last ? idle + 1 : 0;
			last = st.byte_count;
			usleep(100000);
		}
		usleep(300000);	/* let AUDPP flush its last PCM block */
	}

out:
	clock_gettime(CLOCK_MONOTONIC, &t1);
	if (ioctl(fd, AUDIO_GET_STATS, &st) == 0)
		printf("dsp: %u bytes consumed, %u samples\n", st.byte_count,
		       st.sample_count);
	printf("played %.1f s\n", (double)(t1.tv_sec - t0.tv_sec) +
	       (double)(t1.tv_nsec - t0.tv_nsec) / 1e9);
	ioctl(fd, AUDIO_STOP, 0);
	close(fd);
	return 0;
usage:
	fprintf(stderr, "usage: %s [-d dev] [-v 0-7] [-l] file.mp3\n", argv[0]);
	return 2;
}
