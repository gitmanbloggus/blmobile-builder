/* pcm-out: play a generated tone through /dev/msm_pcm_out (AUDPP host-PCM
 * path, the one stock Android uses), with Android's exact routing sequence.
 *
 * usage: pcm-out [-s seconds] [-f hz] [-r rate] [-n]
 *   -n  skip routing (leave /dev/msm_snd alone)
 * Routing mirrors Android/trout boot (from its dmesg):
 *   snd_set_device 1 1 1; snd_set_volume {0,1,3,2} 0 5; snd_set_volume 256 0 5
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define AUDIO_IOCTL_MAGIC 'a'
#define AUDIO_START      _IOW(AUDIO_IOCTL_MAGIC, 0, unsigned)
#define AUDIO_STOP       _IOW(AUDIO_IOCTL_MAGIC, 1, unsigned)
#define AUDIO_GET_CONFIG _IOR(AUDIO_IOCTL_MAGIC, 3, unsigned)
#define AUDIO_SET_CONFIG _IOW(AUDIO_IOCTL_MAGIC, 4, unsigned)
struct msm_audio_config {
	uint32_t buffer_size, buffer_count, channel_count, sample_rate, type;
	uint32_t unused[3];
};

#define SND_IOCTL_MAGIC 's'
struct msm_snd_device_config { uint32_t device, ear_mute, mic_mute; };
struct msm_snd_volume_config { uint32_t device, method, volume; };
#define SND_SET_DEVICE _IOW(SND_IOCTL_MAGIC, 2, void *)
#define SND_SET_VOLUME _IOW(SND_IOCTL_MAGIC, 3, void *)

static void snd_vol(int snd, unsigned dev, unsigned vol)
{
	struct msm_snd_volume_config v = { dev, 0, vol };
	if (ioctl(snd, SND_SET_VOLUME, &v) < 0)
		fprintf(stderr, "SND_SET_VOLUME %u: %s\n", dev, strerror(errno));
}

static void android_routing(void)
{
	static const unsigned devs[] = { 0, 1, 3, 2 };
	struct msm_snd_device_config d = { 1, 1, 1 };
	int snd = open("/dev/msm_snd", O_RDWR);
	unsigned i;

	if (snd < 0) {
		perror("/dev/msm_snd");
		return;
	}
	if (ioctl(snd, SND_SET_DEVICE, &d) < 0)
		perror("SND_SET_DEVICE");
	for (i = 0; i < 4; i++)
		snd_vol(snd, devs[i], 5);
	snd_vol(snd, 256, 5);
	close(snd);
}

int main(int argc, char **argv)
{
	double secs = 5, hz = 440, ph = 0;
	unsigned rate = 44100, starts = 2;
	int route = 1, opt, fd;
	struct msm_audio_config cfg;
	int16_t *buf;
	size_t frames, total, done = 0, i;

	setvbuf(stdout, NULL, _IONBF, 0);
	while ((opt = getopt(argc, argv, "s:f:r:n")) != -1) {
		if (opt == 's') secs = atof(optarg);
		else if (opt == 'f') hz = atof(optarg);
		else if (opt == 'r') rate = (unsigned)atoi(optarg);
		else if (opt == 'n') route = 0;
		else {
			fprintf(stderr, "usage: %s [-s sec] [-f hz] [-r rate] [-n]\n", argv[0]);
			return 2;
		}
	}
	if (route)
		android_routing();

	fd = open("/dev/msm_pcm_out", O_RDWR);
	if (fd < 0) {
		perror("/dev/msm_pcm_out");
		return 1;
	}
	if (ioctl(fd, AUDIO_GET_CONFIG, &cfg) < 0) {
		perror("AUDIO_GET_CONFIG");
		return 1;
	}
	printf("pcm_out: buffer %u x %u\n", cfg.buffer_size, cfg.buffer_count);
	cfg.channel_count = 2;
	cfg.sample_rate = rate;
	if (ioctl(fd, AUDIO_SET_CONFIG, &cfg) < 0) {
		perror("AUDIO_SET_CONFIG");
		return 1;
	}
	frames = cfg.buffer_size / 4;
	buf = malloc(cfg.buffer_size);
	total = (size_t)(secs * rate);
	while (done < total) {
		for (i = 0; i < frames; i++) {
			int16_t s = (int16_t)(12000 * sin(ph));
			ph += 2 * M_PI * hz / rate;
			buf[2 * i] = buf[2 * i + 1] = s;
		}
		if (write(fd, buf, cfg.buffer_size) != (ssize_t)cfg.buffer_size) {
			perror("write /dev/msm_pcm_out");
			break;
		}
		done += frames;
		/* Like Android's AudioStreamOutMSM72xx: prime both DMA buffers,
		 * then AUDIO_START. */
		if (starts && --starts == 0) {
			if (ioctl(fd, AUDIO_START, 0) < 0) {
				perror("AUDIO_START");
				return 1;
			}
			printf("started\n");
		}
	}
	printf("wrote %.2f s\n", (double)done / rate);
	usleep(200000);
	ioctl(fd, AUDIO_STOP, 0);
	close(fd);
	return 0;
}
