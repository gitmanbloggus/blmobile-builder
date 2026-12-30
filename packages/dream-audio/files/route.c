/* dream-route: set the HTC Dream (trout) audio output over ARM9 RPC
 * (/dev/msm_snd), the way stock Android does it.
 *
 * usage: dream-route [-b] [speaker|headset|handset|both|bt|<id>] [volume 0-7]
 *   -b       also do Android's boot sequence: volume 5 on handset,
 *            speaker, bt and headset, then CURRENT (256)
 *   default  speaker, volume 5
 *
 * Gotchas (dsp/PLAN.md):
 *  - SND_SET_DEVICE must be {dev, ear_mute=1, mic_mute=1}, as Android sends
 *    it. With ear_mute=0 the DSP plays but the speaker stays silent.
 *  - snd.c only accepts SND_METHOD_VOICE (0) for SND_SET_VOLUME.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define SND_IOCTL_MAGIC 's'
struct msm_snd_device_config { uint32_t device, ear_mute, mic_mute; };
struct msm_snd_volume_config { uint32_t device, method, volume; };
#define SND_SET_DEVICE _IOW(SND_IOCTL_MAGIC, 2, void *)
#define SND_SET_VOLUME _IOW(SND_IOCTL_MAGIC, 3, void *)
#define SND_CURRENT 256

static const struct { const char *name; unsigned id; } names[] = {
	{ "handset", 0 }, { "speaker", 1 }, { "headset", 2 }, { "bt", 3 },
	{ "both", 10 },	/* HEADSET_AND_SPEAKER */
};

static int set_vol(int snd, unsigned dev, unsigned vol)
{
	struct msm_snd_volume_config v = { dev, 0, vol };
	if (ioctl(snd, SND_SET_VOLUME, &v) < 0) {
		fprintf(stderr, "dream-route: volume dev %u: %s\n", dev, strerror(errno));
		return -1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	unsigned dev = 1, vol = 5, i;
	int boot = 0, rc = 0, snd;
	struct msm_snd_device_config d;

	if (argc > 1 && !strcmp(argv[1], "-b")) {
		boot = 1;
		argv++;
		argc--;
	}
	if (argc > 1) {
		char *end;
		dev = (unsigned)strtoul(argv[1], &end, 0);
		if (*end) {
			for (i = 0; i < sizeof names / sizeof *names; i++)
				if (!strcmp(argv[1], names[i].name))
					break;
			if (i == sizeof names / sizeof *names) {
				fprintf(stderr, "usage: %s [-b] [speaker|headset|handset|both|bt|<id>] [0-7]\n", argv[0]);
				return 2;
			}
			dev = names[i].id;
		}
	}
	if (argc > 2)
		vol = (unsigned)atoi(argv[2]);
	if (vol > 7)
		vol = 7;

	snd = open("/dev/msm_snd", O_RDWR);
	if (snd < 0) {
		perror("dream-route: /dev/msm_snd");
		return 1;
	}
	d.device = dev;
	d.ear_mute = 1;
	d.mic_mute = 1;
	if (ioctl(snd, SND_SET_DEVICE, &d) < 0) {
		perror("dream-route: SND_SET_DEVICE");
		rc = 1;
	}
	if (boot) {
		static const unsigned bootdevs[] = { 0, 1, 3, 2 };
		for (i = 0; i < 4; i++)
			rc |= set_vol(snd, bootdevs[i], 5) ? 1 : 0;
		rc |= set_vol(snd, SND_CURRENT, vol) ? 1 : 0;
	}
	rc |= set_vol(snd, dev, vol) ? 1 : 0;
	close(snd);
	if (!rc)
		printf("dream-route: device %u volume %u\n", dev, vol);
	return rc;
}
