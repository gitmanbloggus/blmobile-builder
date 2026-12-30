/* vdec-h264: decode a raw Annex-B H.264 Baseline stream on the HTC Dream's
 * ADSP (vdec.c) and optionally show it via the MDP (disp.c).
 * usage: vdec-h264 [-n frames] [-o dir] [-d] [-l] [-y fmt] [-p fps] [-v] file.264
 *   -o DIR  write each frame as DIR/fNNN.yuv (NV21)
 *   -d      show on fb0;  -l  landscape (rotate + scale to fill)
 *   -y FMT  MDP source format (default 2 = NV21 on this driver)
 *   -p FPS  pace output (default: as fast as the DSP goes)
 * For trace replay (RE work) see vdec-replay.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "vdec.h"
#include "disp.h"

static double now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int main(int argc, char **argv)
{
	const char *dumpdir = NULL;
	int maxf = 1 << 30, show = 0, land = 0, opt, frames = 0, rc = 0;
	unsigned yfmt = 2;
	double fps = 0, tstart = 0, tdsp = 0;
	FILE *f;
	uint8_t *d;
	long n;
	size_t s, e;
	struct vdec *v;
	struct disp *ds = NULL;

	setvbuf(stdout, NULL, _IONBF, 0);
	while ((opt = getopt(argc, argv, "n:o:dly:p:vw:")) != -1) {
		switch (opt) {
		case 'n': maxf = atoi(optarg); break;
		case 'o': dumpdir = optarg; break;
		case 'd': show = 1; break;
		case 'l': land = 1; break;
		case 'y': yfmt = (unsigned)atoi(optarg); break;
		case 'p': fps = atof(optarg); break;
		case 'v': vdec_verbose++; break;
		case 'w': vdec_event_timeout_ms = atoi(optarg); break;
		default: goto usage;
		}
	}
	if (optind >= argc)
		goto usage;
	f = fopen(argv[optind], "rb");
	if (!f) { perror(argv[optind]); return 1; }
	fseek(f, 0, SEEK_END); n = ftell(f); rewind(f);
	d = malloc((size_t)n);
	if (fread(d, 1, (size_t)n, f) != (size_t)n) { perror("read"); return 1; }
	fclose(f);

	v = vdec_open();
	if (!v)
		return 1;
	if (show && !(ds = disp_open(land, yfmt)))
		show = 0;
	for (s = 0; s + 3 <= (size_t)n && frames < maxf; ) {
		struct vdec_frame fr;
		int r;
		if (!(d[s] == 0 && d[s + 1] == 0 && d[s + 2] == 1)) { s++; continue; }
		s += 3;
		for (e = s; e + 3 <= (size_t)n && !(d[e] == 0 && d[e + 1] == 0 && d[e + 2] == 1); e++)
			;
		if (e + 3 > (size_t)n)
			e = (size_t)n;
		r = vdec_nal(v, d + s, e - s, &fr);
		s = e;
		if (r < 0) { rc = 1; break; }
		if (r == 0)
			continue;
		frames++;
		tdsp += fr.dsp_ms;
		if (dumpdir) {
			char p[256];
			FILE *o;
			snprintf(p, sizeof p, "%s/f%03d.yuv", dumpdir, frames - 1);
			if ((o = fopen(p, "wb"))) {
				fwrite(fr.data, 1, (size_t)fr.width * fr.height * 3 / 2, o);
				fclose(o);
			}
		}
		if (fps > 0) {
			if (frames == 1)
				tstart = now_ms();
			while (now_ms() < tstart + (frames - 1) * 1000.0 / fps)
				usleep(1000);
		}
		if (show)
			disp_show(ds, &fr);
	}
	vdec_close(v);
	disp_close(ds);
	printf("decoded %d frames, avg DSP time %.2f ms/frame%s\n", frames,
	       frames ? tdsp / frames : 0, rc ? " (stopped on error)" : "");
	return rc || !frames;
usage:
	fprintf(stderr, "usage: %s [-n frames] [-o dir] [-d] [-l] [-y fmt] [-p fps] [-v] file.264\n", argv[0]);
	return 2;
}
