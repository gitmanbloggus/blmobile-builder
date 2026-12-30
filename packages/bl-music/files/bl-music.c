/* bl-music — touch-friendly X11 music player for blmobile.
 *
 * UI: pure Xlib + Xft (runs under Xorg, including ThymeWM's offscreen X
 * handoff). Touch scroll + tap to play, big transport buttons, 8-step volume
 * and speaker/headset toggle.
 *
 * Audio: plays MP3 through the HTC Dream ADSP decoder by spawning
 * /usr/bin/dream-mp3 (dream-audio package, /dev/msm_mp3). Pause/resume is
 * SIGSTOP/SIGCONT on that child; volume is adjusted live through
 * /dev/msm_snd when available. With no dream-audio/ADSP device the UI still
 * works and shows a clear status line instead of pretending to play.
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/Xft/Xft.h>
#include <X11/extensions/Xrender.h>
#include <X11/keysym.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/soundcard.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

/* ---- palette (matches Thyme Browser/ThymeWM dark theme) ---- */
#define COL_BG      0x0d1014
#define COL_PANEL   0x1b232c
#define COL_PANEL2  0x151c24
#define COL_BORDER  0x33404d
#define COL_TEXT    0xe6edf3
#define COL_MUTED   0x93a4b5
#define COL_ACCENT  0x33b5e5
#define COL_GREEN   0x8ee6a8
#define COL_TRACK   0x25313d

#define MAX_TRACKS 1024
#define MAX_TITLE  160
#define MAX_ARTIST 100

typedef struct {
	const char *path;
	char title[MAX_TITLE];
	char artist[MAX_ARTIST];
} Track;

typedef struct {
	XftColor xft;
	unsigned long pixel;
} UiColor;

enum { ST_IDLE = 0, ST_PLAYING, ST_PAUSED };
enum { BK_NONE = 0, BK_HW, BK_SOFT };
enum {
	PK_NONE = 0, PK_LIST, PK_PREV, PK_PLAY, PK_STOP, PK_NEXT, PK_VOL, PK_DEV
};

typedef struct {
	Display *dpy;
	int screen;
	Window win;
	Visual *visual;
	int depth;
	Colormap cmap;
	GC gc;
	XftDraw *xft;
	Pixmap back;
	int w, h;
	int need_redraw;
	int autoplay;

	XftFont *f_hdr, *f_title, *f_row, *f_body, *f_small;
	UiColor c_bg, c_panel, c_panel2, c_border, c_text, c_muted;
	UiColor c_accent, c_green, c_track;

	Track *tracks;
	int ntracks, cap;
	int sel;
	int scroll;

	int state;
	int playing;
	int backend;
	pid_t child;
	pthread_t soft_tid;
	volatile int soft_running;
	volatile int soft_stop;
	volatile int soft_paused;
	volatile int soft_done;
	volatile int soft_err;
	volatile int soft_silent;
	volatile int soft_vol;
	int volume;		/* 0..7 */
	int dev;		/* 1=speaker, 2=headset */
	double elapsed_base;
	double play_t0;
	double duration;
	char msg[160];

	/* press / drag state */
	int press_kind;
	int press_y;
	int press_scroll;
	int drag_moved;
	int drag_row;

	double last_elapsed_draw;
} App;

static double now_mono(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* ---- colour allocation (depth-safe: XAllocColor + XftColor) ---- */
static void color_init(App *a, UiColor *c, unsigned int rgb)
{
	XRenderColor xr;
	XColor xc;

	xr.red = (unsigned short)(((rgb >> 16) & 0xff) * 257);
	xr.green = (unsigned short)(((rgb >> 8) & 0xff) * 257);
	xr.blue = (unsigned short)((rgb & 0xff) * 257);
	xr.alpha = 0xffff;
	memset(&xc, 0, sizeof xc);
	xc.red = xr.red;
	xc.green = xr.green;
	xc.blue = xr.blue;
	xc.flags = DoRed | DoGreen | DoBlue;
	if (!XAllocColor(a->dpy, a->cmap, &xc))
		xc.pixel = rgb;
	c->pixel = xc.pixel;
	XftColorAllocValue(a->dpy, a->visual, a->cmap, &xr, &c->xft);
}

/* ---- small UTF-8 / ID3 helpers ---- */
static void append_utf8(char *dst, size_t cap, size_t *o, unsigned cp)
{
	if (cp < 0x80) {
		if (*o + 1 < cap) dst[(*o)++] = (char)cp;
	} else if (cp < 0x800) {
		if (*o + 2 < cap) {
			dst[(*o)++] = (char)(0xc0 | (cp >> 6));
			dst[(*o)++] = (char)(0x80 | (cp & 0x3f));
		}
	} else if (cp < 0x10000) {
		if (*o + 3 < cap) {
			dst[(*o)++] = (char)(0xe0 | (cp >> 12));
			dst[(*o)++] = (char)(0x80 | ((cp >> 6) & 0x3f));
			dst[(*o)++] = (char)(0x80 | (cp & 0x3f));
		}
	} else if (cp <= 0x10ffff) {
		if (*o + 4 < cap) {
			dst[(*o)++] = (char)(0xf0 | (cp >> 18));
			dst[(*o)++] = (char)(0x80 | ((cp >> 12) & 0x3f));
			dst[(*o)++] = (char)(0x80 | ((cp >> 6) & 0x3f));
			dst[(*o)++] = (char)(0x80 | (cp & 0x3f));
		}
	}
}

static void trim_tail(char *s)
{
	size_t n = strlen(s);
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
			 s[n - 1] == '\r' || s[n - 1] == '\n'))
		s[--n] = '\0';
}

static void latin1_to_utf8(const unsigned char *src, size_t n,
			   char *dst, size_t cap)
{
	size_t i, o = 0;
	if (cap == 0) return;
	for (i = 0; i < n && src[i]; i++) {
		unsigned c = src[i];
		if (c < 0x80) {
			if (o + 1 < cap) dst[o++] = (char)c;
		} else if (o + 2 < cap) {
			dst[o++] = (char)(0xc0 | (c >> 6));
			dst[o++] = (char)(0x80 | (c & 0x3f));
		}
	}
	dst[o] = '\0';
	trim_tail(dst);
}

static void utf16_to_utf8(const unsigned char *src, size_t n, int big,
			  char *dst, size_t cap)
{
	size_t i = 0, o = 0;
	if (cap == 0) return;
	while (i + 1 < n) {
		unsigned u = big ? ((unsigned)src[i] << 8) | src[i + 1]
				 : (unsigned)src[i] | ((unsigned)src[i + 1] << 8);
		i += 2;
		if (u == 0) break;
		if (u >= 0xd800 && u <= 0xdbff && i + 1 < n) {
			unsigned lo = big ? ((unsigned)src[i] << 8) | src[i + 1]
					  : (unsigned)src[i] | ((unsigned)src[i + 1] << 8);
			if (lo >= 0xdc00 && lo <= 0xdfff) {
				u = 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00);
				i += 2;
			}
		}
		append_utf8(dst, cap, &o, u);
	}
	dst[o] = '\0';
	trim_tail(dst);
}

static void id3_text(const unsigned char *data, size_t size,
		     char *dst, size_t cap)
{
	unsigned enc;
	const unsigned char *p;
	size_t n;

	if (cap == 0) return;
	dst[0] = '\0';
	if (size < 2) return;
	enc = data[0];
	p = data + 1;
	n = size - 1;

	if (enc == 0) {
		latin1_to_utf8(p, n, dst, cap);
	} else if (enc == 3) {
		size_t i, o = 0;
		for (i = 0; i < n && p[i]; i++) {
			if (o + 1 < cap) dst[o++] = (char)p[i];
		}
		dst[o] = '\0';
		trim_tail(dst);
	} else if (enc == 1 || enc == 2) {
		int big = 0;
		if (enc == 1) {
			if (n >= 2 && p[0] == 0xfe && p[1] == 0xff) {
				big = 1; p += 2; n -= 2;
			} else if (n >= 2 && p[0] == 0xff && p[1] == 0xfe) {
				big = 0; p += 2; n -= 2;
			}
		} else {
			big = 1;
		}
		utf16_to_utf8(p, n, big, dst, cap);
	}
}

static void read_id3v1(const char *path, char *title, char *artist,
		       size_t tcap, size_t acap)
{
	FILE *f = fopen(path, "rb");
	unsigned char tag[128];

	if (!f) return;
	if (fseek(f, -128, SEEK_END) == 0 && fread(tag, 1, 128, f) == 128 &&
	    memcmp(tag, "TAG", 3) == 0) {
		char buf[MAX_ARTIST];
		latin1_to_utf8(tag + 3, 30, buf, sizeof buf);
		if (buf[0] && !title[0])
			snprintf(title, tcap, "%s", buf);
		latin1_to_utf8(tag + 33, 30, buf, sizeof buf);
		if (buf[0] && !artist[0])
			snprintf(artist, acap, "%s", buf);
	}
	fclose(f);
}

static void read_id3v2(const char *path, char *title, char *artist,
		       size_t tcap, size_t acap)
{
	FILE *f = fopen(path, "rb");
	unsigned char hdr[10], *tag, *p, *end;
	unsigned ver;
	size_t tsize, got;

	if (!f) return;
	if (fread(hdr, 1, 10, f) != 10 || memcmp(hdr, "ID3", 3) != 0) {
		fclose(f);
		return;
	}
	ver = hdr[3];
	if (ver < 2 || ver > 4) {
		fclose(f);
		return;
	}
	tsize = ((size_t)(hdr[6] & 0x7f) << 21) |
		((size_t)(hdr[7] & 0x7f) << 14) |
		((size_t)(hdr[8] & 0x7f) << 7) |
		(size_t)(hdr[9] & 0x7f);
	if (tsize < 4) {
		fclose(f);
		return;
	}
	if (tsize > 65536) tsize = 65536;
	tag = malloc(tsize);
	if (!tag) {
		fclose(f);
		return;
	}
	got = fread(tag, 1, tsize, f);
	fclose(f);
	p = tag;
	end = tag + got;
	while (p < end) {
		char id[5];
		size_t fsz;

		if (ver == 2) {
			if (p + 6 > end) break;
			memcpy(id, p, 3);
			id[3] = '\0';
			fsz = ((size_t)p[3] << 16) | ((size_t)p[4] << 8) | p[5];
			p += 6;
		} else {
			if (p + 10 > end) break;
			memcpy(id, p, 4);
			id[4] = '\0';
			if (ver == 4)
				fsz = ((size_t)(p[4] & 0x7f) << 21) |
				      ((size_t)(p[5] & 0x7f) << 14) |
				      ((size_t)(p[6] & 0x7f) << 7) |
				      (size_t)(p[7] & 0x7f);
			else
				fsz = ((size_t)p[4] << 24) | ((size_t)p[5] << 16) |
				      ((size_t)p[6] << 8) | p[7];
			p += 10;
		}
		if (!id[0]) break;
		if (fsz > (size_t)(end - p)) break;
		if ((!strcmp(id, "TIT2") || !strcmp(id, "TT2")) && !title[0])
			id3_text(p, fsz, title, tcap);
		else if ((!strcmp(id, "TPE1") || !strcmp(id, "TP1")) && !artist[0])
			id3_text(p, fsz, artist, acap);
		p += fsz;
	}
	free(tag);
}

static void track_metadata(const char *path, char *title, char *artist,
			   size_t tcap, size_t acap)
{
	title[0] = artist[0] = '\0';
	read_id3v2(path, title, artist, tcap, acap);
	read_id3v1(path, title, artist, tcap, acap);
	if (!title[0]) {
		const char *base = strrchr(path, '/');
		const char *dot;
		size_t n;
		base = base ? base + 1 : path;
		dot = strrchr(base, '.');
		n = dot ? (size_t)(dot - base) : strlen(base);
		if (n >= tcap) n = tcap - 1;
		memcpy(title, base, n);
		title[n] = '\0';
		for (size_t i = 0; title[i]; i++)
			if (title[i] == '_') title[i] = ' ';
		trim_tail(title);
	}
	if (!artist[0])
		snprintf(artist, acap, "MP3");
}

/* ---- playlist scan ---- */
static int is_mp3(const char *name)
{
	const char *dot = strrchr(name, '.');
	return dot && strcasecmp(dot, ".mp3") == 0;
}

static void add_track(App *a, const char *path)
{
	Track *t;
	int i;

	if (a->ntracks >= MAX_TRACKS) return;
	/* dedup exact path */
	for (i = 0; i < a->ntracks; i++)
		if (!strcmp(a->tracks[i].path, path)) return;
	if (a->ntracks == a->cap) {
		int nc = a->cap ? a->cap * 2 : 64;
		Track *nt = realloc(a->tracks, (size_t)nc * sizeof *nt);
		if (!nt) return;
		a->tracks = nt;
		a->cap = nc;
	}
	t = &a->tracks[a->ntracks];
	memset(t, 0, sizeof *t);
	t->path = strdup(path);
	if (!t->path) return;
	track_metadata(path, t->title, t->artist, sizeof t->title, sizeof t->artist);
	a->ntracks++;
}

static void scan_path(App *a, const char *path, int depth)
{
	struct stat st;

	if (stat(path, &st) != 0) return;
	if (S_ISREG(st.st_mode)) {
		if (is_mp3(path))
			add_track(a, path);
		return;
	}
	if (!S_ISDIR(st.st_mode) || depth > 4) return;
	{
		struct dirent **list = NULL;
		int n = scandir(path, &list, NULL, alphasort);
		if (n < 0) return;
		for (int i = 0; i < n; i++) {
			const char *name = list[i]->d_name;
			char child[PATH_MAX];
			if (name[0] == '.') {
				free(list[i]);
				continue;
			}
			if (snprintf(child, sizeof child, "%s/%s", path, name)
			    < (int)sizeof child)
				scan_path(a, child, depth + 1);
			free(list[i]);
		}
		free(list);
	}
}

static int track_cmp(const void *pa, const void *pb)
{
	const Track *a = pa, *b = pb;
	int r = strcasecmp(a->title, b->title);
	return r ? r : strcmp(a->path, b->path);
}

/* ---- MP3 duration (frame walk, no decoding) ---- */
static double mp3_duration(const char *path)
{
	static const unsigned br1[16] = {
		0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0
	};
	static const unsigned br2[16] = {
		0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0
	};
	static const unsigned sr_tab[3] = { 44100, 48000, 32000 };
	FILE *f = fopen(path, "rb");
	unsigned char hdr[10];
	unsigned char buf[32768];
	size_t pos = 0, len = 0;
	int eof = 0;
	double dur = 0;

	if (!f) return 0;
	if (fread(hdr, 1, 10, f) == 10 && memcmp(hdr, "ID3", 3) == 0) {
		size_t sz = ((size_t)(hdr[6] & 0x7f) << 21) |
			    ((size_t)(hdr[7] & 0x7f) << 14) |
			    ((size_t)(hdr[8] & 0x7f) << 7) |
			    (size_t)(hdr[9] & 0x7f);
		long skip = 10 + (long)sz + ((hdr[5] & 0x10) ? 10 : 0);
		fseek(f, skip, SEEK_SET);
	} else {
		fseek(f, 0, SEEK_SET);
	}

	for (int guard = 0; guard < 500000; guard++) {
		unsigned char *h;
		unsigned ver, layer, bi, si, pad, br, sr, samps;
		unsigned flen, avail;

		while (len - pos < 4 && !eof) {
			size_t r;
			if (pos > 0) {
				memmove(buf, buf + pos, len - pos);
				len -= pos;
				pos = 0;
			}
			r = fread(buf + len, 1, sizeof(buf) - len, f);
			if (r == 0) eof = 1;
			len += r;
		}
		if (len - pos < 4) break;
		h = buf + pos;
		if (h[0] != 0xff || (h[1] & 0xe0) != 0xe0) {
			pos++;
			continue;
		}
		ver = (h[1] >> 3) & 3;
		layer = (h[1] >> 1) & 3;
		bi = (h[2] >> 4) & 0xf;
		si = (h[2] >> 2) & 3;
		pad = (h[2] >> 1) & 1;
		if (ver == 1 || layer != 1 || bi == 0 || bi == 15 || si == 3) {
			pos++;
			continue;
		}
		br = (ver == 3) ? br1[bi] : br2[bi];
		sr = sr_tab[si];
		if (ver == 2) sr /= 2;
		else if (ver == 0) sr /= 4;
		flen = ((ver == 3) ? 144u : 72u) * br * 1000u / sr + pad;
		if (flen < 4 || flen > 8192) {
			pos++;
			continue;
		}
		samps = (ver == 3) ? 1152 : 576;
		dur += (double)samps / (double)sr;
		avail = (unsigned)(len - pos);
		if (flen <= avail) {
			pos += flen;
		} else {
			fseek(f, (long)(flen - avail), SEEK_CUR);
			pos = len = 0;
		}
	}
	fclose(f);
	return dur;
}

/* ---- software playback: minimp3 -> OSS /dev/dsp ---- */
static int dsp_write_all(App *a, int fd, const unsigned char *p, size_t n)
{
	while (n > 0) {
		ssize_t w;
		if (a->soft_stop) return -1;
		if (a->soft_paused) {
			usleep(5000);
			continue;
		}
		w = write(fd, p, n);
		if (w > 0) {
			p += w;
			n -= (size_t)w;
			continue;
		}
		if (w < 0 && errno == EINTR) continue;
		if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			usleep(2000);
			continue;
		}
		return -1;
	}
	return 0;
}

static int open_dsp(int rate, int channels, int *file_sink)
{
	const char *dev = getenv("BL_MUSIC_DSP");
	struct stat st;
	int fd, fmt = AFMT_S16_LE, ch = channels, sp = rate;
	int frag = (4 << 16) | 10;	/* 4 x 1 KiB fragments if supported */

	*file_sink = 0;
	if (!dev || !*dev) dev = "/dev/dsp";
	/* Regular file sink: write raw S16 decoded PCM (useful for tests/offline). */
	if (stat(dev, &st) == 0 && S_ISREG(st.st_mode)) {
		fd = open(dev, O_WRONLY | O_TRUNC);
		if (fd < 0) return -1;
		*file_sink = 1;
		return fd;
	}
	fd = open(dev, O_WRONLY | O_NONBLOCK);
	if (fd < 0) return -1;
	ioctl(fd, SNDCTL_DSP_SETFRAGMENT, &frag);
	if (ioctl(fd, SNDCTL_DSP_SETFMT, &fmt) < 0 || fmt != AFMT_S16_LE ||
	    ioctl(fd, SNDCTL_DSP_CHANNELS, &ch) < 0 || ch != channels ||
	    ioctl(fd, SNDCTL_DSP_SPEED, &sp) < 0 || sp != rate) {
		close(fd);
		return -1;
	}
	return fd;
}

static void *soft_thread_fn(void *arg)
{
	App *a = arg;
	static const float gains[8] = {
		0.0f, 0.12f, 0.25f, 0.38f, 0.50f, 0.63f, 0.78f, 1.0f
	};
	char *path = NULL;
	FILE *f = NULL;
	unsigned char *data = NULL;
	long sz = 0;
	mp3dec_t dec;
	mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
	int dsp = -1, rate = 0, ch = 0, silent = 0, configured = 0;
	int dsp_is_file = 0;
	size_t pos = 0;

	if (a->playing >= 0 && a->playing < a->ntracks)
		path = strdup(a->tracks[a->playing].path);
	f = path ? fopen(path, "rb") : NULL;
	if (f) {
		fseek(f, 0, SEEK_END);
		sz = ftell(f);
		fseek(f, 0, SEEK_SET);
	}
	if (!f || sz <= 0 || sz > 64 * 1024 * 1024L) {
		if (f) fclose(f);
		free(path);
		a->soft_err = 1;
		a->soft_done = 1;
		return NULL;
	}
	data = malloc((size_t)sz);
	if (!data || fread(data, 1, (size_t)sz, f) != (size_t)sz) {
		free(data);
		fclose(f);
		free(path);
		a->soft_err = 1;
		a->soft_done = 1;
		return NULL;
	}
	fclose(f);
	free(path);

	mp3dec_init(&dec);
	while (pos < (size_t)sz && !a->soft_stop) {
		mp3dec_frame_info_t info;
		int samples, vol, total, i;
		float g;

		samples = mp3dec_decode_frame(&dec, data + pos,
					      (int)((size_t)sz - pos),
					      pcm, &info);
		if (info.frame_bytes > 0) {
			pos += (size_t)info.frame_bytes;
		} else if (samples <= 0) {
			if ((size_t)sz - pos < 4096) break;
			pos++;
			continue;
		} else {
			pos += 4;
		}
		if (samples <= 0) continue;

		if (!configured) {
			rate = info.hz > 0 ? info.hz : 44100;
			ch = info.channels > 0 ? info.channels : 2;
			configured = 1;
			dsp = open_dsp(rate, ch, &dsp_is_file);
			if (dsp < 0) {
				silent = 1;
				a->soft_silent = 1;
			}
		}
		while (a->soft_paused && !a->soft_stop) usleep(10000);
		if (a->soft_stop) break;

		vol = a->soft_vol;
		if (vol < 0) vol = 0;
		if (vol > 7) vol = 7;
		g = gains[vol];
		total = samples * ch;
		if (g != 1.0f) {
			if (g == 0.0f) {
				memset(pcm, 0, (size_t)total * sizeof(*pcm));
			} else {
				for (i = 0; i < total; i++) {
					int v = (int)(pcm[i] * g);
					if (v > 32767) v = 32767;
					if (v < -32768) v = -32768;
					pcm[i] = (mp3d_sample_t)v;
				}
			}
		}
		if (!silent && dsp >= 0) {
			if (dsp_write_all(a, dsp, (const unsigned char *)pcm,
					  (size_t)total * sizeof(*pcm)) < 0) {
				close(dsp);
				dsp = -1;
				silent = 1;
				a->soft_silent = 1;
			} else if (dsp_is_file) {
				/* keep realtime pacing for the file sink */
				usleep((useconds_t)((double)samples * 1e6 /
						    (double)(rate > 0 ? rate : 44100)));
			}
		} else {
			/* no audio device: pace like real playback */
			usleep((useconds_t)((double)samples * 1e6 /
					    (double)(rate > 0 ? rate : 44100)));
		}
	}
	if (dsp >= 0) close(dsp);
	free(data);
	a->soft_done = 1;
	return NULL;
}

static int choose_backend(void)
{
	const char *bk = getenv("BL_MUSIC_BACKEND");
	if (bk && !strcmp(bk, "soft")) return BK_SOFT;
	if (bk && !strcmp(bk, "hw")) return BK_HW;
	if (access("/dev/msm_mp3", R_OK | W_OK) == 0 &&
	    access("/usr/bin/dream-mp3", X_OK) == 0)
		return BK_HW;
	return BK_SOFT;
}

static int start_soft(App *a)
{
	a->soft_stop = 0;
	a->soft_paused = 0;
	a->soft_done = 0;
	a->soft_err = 0;
	a->soft_silent = 0;
	a->soft_vol = a->volume;
	a->soft_running = 1;
	a->backend = BK_SOFT;
	if (pthread_create(&a->soft_tid, NULL, soft_thread_fn, a) != 0) {
		a->soft_running = 0;
		a->backend = BK_NONE;
		snprintf(a->msg, sizeof a->msg, "pthread_create failed");
		return -1;
	}
	return 0;
}

/* ---- audio backend: dream-mp3 on HTC Dream ADSP ---- */
#define SND_SET_VOLUME _IOW('s', 3, void *)
struct msm_snd_volume_config {
	uint32_t device, method, volume;
};

static void apply_volume_live(App *a)
{
	int snd = open("/dev/msm_snd", O_RDWR);
	if (snd >= 0) {
		struct msm_snd_volume_config v = {
			(uint32_t)a->dev, 0, (uint32_t)a->volume
		};
		ioctl(snd, SND_SET_VOLUME, &v);
		close(snd);
	}
}

static void kill_child(App *a)
{
	if (a->backend == BK_SOFT) {
		a->soft_stop = 1;
		a->soft_paused = 0;
		if (a->soft_running) {
			pthread_join(a->soft_tid, NULL);
			a->soft_running = 0;
		}
		a->backend = BK_NONE;
	}
	if (a->child > 0) {
		pid_t p = a->child;
		int st;
		double t0;
		a->child = -1;
		kill(p, SIGTERM);
		kill(p, SIGCONT);
		t0 = now_mono();
		for (;;) {
			pid_t r = waitpid(p, &st, WNOHANG);
			if (r == p || r < 0) break;
			if (now_mono() - t0 > 0.4) {
				kill(p, SIGKILL);
				waitpid(p, &st, 0);
				break;
			}
			usleep(10000);
		}
	}
}

static int spawn_player(App *a, const char *path)
{
	const char *player = getenv("BL_MUSIC_PLAYER");
	char ds[16], vs[16];
	pid_t p;

	if (!player || !*player) player = "/usr/bin/dream-mp3";
	if (access(player, X_OK) != 0) {
		snprintf(a->msg, sizeof a->msg,
			 "dream-mp3 missing - install dream-audio");
		return -1;
	}
	if (strcmp(player, "/usr/bin/dream-mp3") == 0 &&
	    access("/dev/msm_mp3", R_OK | W_OK) != 0) {
		snprintf(a->msg, sizeof a->msg,
			 "No ADSP audio (/dev/msm_mp3) - Dream + dream-audio needed");
		return -1;
	}
	snprintf(ds, sizeof ds, "%d", a->dev);
	snprintf(vs, sizeof vs, "%d", a->volume);
	p = fork();
	if (p < 0) {
		snprintf(a->msg, sizeof a->msg, "fork failed: %s", strerror(errno));
		return -1;
	}
	if (p == 0) {
		if (!getenv("BL_MUSIC_DEBUG")) {
			int dn = open("/dev/null", O_WRONLY);
			if (dn >= 0) {
				dup2(dn, STDOUT_FILENO);
				dup2(dn, STDERR_FILENO);
				close(dn);
			}
		}
		execl(player, "dream-mp3", "-d", ds, "-v", vs, path,
		      (char *)NULL);
		_exit(127);
	}
	a->child = p;
	return 0;
}

static void play_track(App *a, int idx)
{
	if (idx < 0 || idx >= a->ntracks) return;
	kill_child(a);
	a->state = ST_IDLE;
	a->playing = idx;
	a->sel = idx;
	a->msg[0] = '\0';
	a->duration = mp3_duration(a->tracks[idx].path);
	a->elapsed_base = 0;
	a->backend = BK_NONE;
	if (choose_backend() == BK_HW) {
		if (spawn_player(a, a->tracks[idx].path) == 0)
			a->backend = BK_HW;
		else
			start_soft(a);
	} else {
		start_soft(a);
	}
	if (a->backend != BK_NONE && a->state != ST_PLAYING) {
		a->state = ST_PLAYING;
		a->play_t0 = now_mono();
	} else if (a->backend == BK_NONE) {
		a->playing = -1;
		a->duration = 0;
	}
	a->need_redraw = 1;
}

static void toggle_play(App *a)
{
	if (a->state == ST_PLAYING) {
		if (a->backend == BK_HW && a->child > 0)
			kill(a->child, SIGSTOP);
		else if (a->backend == BK_SOFT)
			a->soft_paused = 1;
		a->elapsed_base += now_mono() - a->play_t0;
		a->state = ST_PAUSED;
		snprintf(a->msg, sizeof a->msg, "Paused");
	} else if (a->state == ST_PAUSED) {
		if (a->backend == BK_HW && a->child > 0)
			kill(a->child, SIGCONT);
		else if (a->backend == BK_SOFT)
			a->soft_paused = 0;
		a->play_t0 = now_mono();
		a->state = ST_PLAYING;
		a->msg[0] = '\0';
	} else {
		if (a->ntracks <= 0) {
			snprintf(a->msg, sizeof a->msg, "No MP3 files found");
		} else {
			int idx = (a->sel >= 0 && a->sel < a->ntracks) ? a->sel : 0;
			play_track(a, idx);
		}
	}
	a->need_redraw = 1;
}

static void stop_play(App *a)
{
	kill_child(a);
	a->state = ST_IDLE;
	a->playing = -1;
	a->elapsed_base = 0;
	a->duration = 0;
	a->msg[0] = '\0';
	a->need_redraw = 1;
}

static void step_track(App *a, int dir)
{
	int base, n;
	if (a->ntracks <= 0) return;
	base = (a->state != ST_IDLE && a->playing >= 0) ? a->playing : a->sel;
	n = (base + dir + a->ntracks) % a->ntracks;
	if (n < 0) n = 0;
	play_track(a, n);
}

static void poll_child(App *a)
{
	int st;
	pid_t r;

	if (a->backend == BK_SOFT && a->soft_running && a->soft_done) {
		int err = a->soft_err;
		int done = a->playing;
		pthread_join(a->soft_tid, NULL);
		a->soft_running = 0;
		a->backend = BK_NONE;
		a->state = ST_IDLE;
		a->elapsed_base = 0;
		if (err) {
			a->playing = -1;
			a->duration = 0;
			snprintf(a->msg, sizeof a->msg,
				 "Software decode failed");
			a->need_redraw = 1;
		} else if (done >= 0 && done + 1 < a->ntracks) {
			play_track(a, done + 1);
		} else {
			a->playing = -1;
			a->duration = 0;
			a->msg[0] = '\0';
			a->need_redraw = 1;
		}
		return;
	}
	if (a->backend != BK_HW || a->child <= 0 || a->state == ST_PAUSED)
		return;
	r = waitpid(a->child, &st, WNOHANG);
	if (r != a->child) return;
	a->child = -1;
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
		int done = a->playing;
		a->state = ST_IDLE;
		a->elapsed_base = 0;
		if (done >= 0 && done + 1 < a->ntracks) {
			play_track(a, done + 1);
		} else {
			a->playing = -1;
			a->duration = 0;
			a->msg[0] = '\0';
			a->need_redraw = 1;
		}
	} else {
		a->state = ST_IDLE;
		a->playing = -1;
		a->duration = 0;
		a->elapsed_base = 0;
		snprintf(a->msg, sizeof a->msg,
			 "Playback failed (ADSP audio unavailable?)");
		a->need_redraw = 1;
	}
}

static double elapsed_now(App *a)
{
	if (a->state == ST_PLAYING)
		return a->elapsed_base + (now_mono() - a->play_t0);
	if (a->state == ST_PAUSED)
		return a->elapsed_base;
	return 0;
}

/* ---- layout ---- */
typedef struct {
	int hdr_h, now_y, now_h, trans_y, trans_h, bot_y, bot_h;
	int list_top, list_bot, list_h, row_h;
	int compact;
} Layout;

static Layout get_layout(const App *a)
{
	Layout L;
	L.compact = (a->h < 390 || a->w > a->h);
	if (L.compact) {
		L.hdr_h = 34;
		L.now_h = 78;
		L.trans_h = 58;
		L.bot_h = 40;
		L.row_h = 42;
	} else {
		L.hdr_h = 44;
		L.now_h = 100;
		L.trans_h = 74;
		L.bot_h = 46;
		L.row_h = 48;
	}
	L.now_y = L.hdr_h;
	L.trans_y = L.now_y + L.now_h;
	L.list_top = L.trans_y + L.trans_h;
	L.bot_y = a->h - L.bot_h;
	L.list_bot = L.bot_y;
	L.list_h = L.list_bot - L.list_top;
	if (L.list_h < 0) L.list_h = 0;
	return L;
}

static int max_scroll(const App *a, const Layout *L)
{
	int m = a->ntracks * L->row_h - L->list_h;
	return m > 0 ? m : 0;
}

static void clamp_scroll(App *a, const Layout *L)
{
	int m = max_scroll(a, L);
	if (a->scroll < 0) a->scroll = 0;
	if (a->scroll > m) a->scroll = m;
}

static void ensure_visible(App *a, const Layout *L, int idx)
{
	int y0 = idx * L->row_h;
	int y1 = y0 + L->row_h;
	if (y0 < a->scroll) a->scroll = y0;
	if (y1 > a->scroll + L->list_h) a->scroll = y1 - L->list_h;
	clamp_scroll(a, L);
}

/* ---- drawing primitives ---- */
static void set_fg(App *a, const UiColor *c)
{
	XSetForeground(a->dpy, a->gc, c->pixel);
}

static void fill_rect(App *a, int x, int y, int w, int h, const UiColor *c)
{
	if (w <= 0 || h <= 0) return;
	set_fg(a, c);
	XFillRectangle(a->dpy, a->back, a->gc, x, y, (unsigned)w, (unsigned)h);
}

static void fill_rrect(App *a, int x, int y, int w, int h, int r,
		       const UiColor *c)
{
	if (w <= 0 || h <= 0) return;
	set_fg(a, c);
	if (r * 2 > w) r = w / 2;
	if (r * 2 > h) r = h / 2;
	XFillRectangle(a->dpy, a->back, a->gc, x + r, y,
		       (unsigned)(w - 2 * r), (unsigned)h);
	XFillRectangle(a->dpy, a->back, a->gc, x, y + r,
		       (unsigned)w, (unsigned)(h - 2 * r));
	if (r > 0) {
		XFillArc(a->dpy, a->back, a->gc, x, y,
			 (unsigned)(2 * r), (unsigned)(2 * r), 90 * 64, 90 * 64);
		XFillArc(a->dpy, a->back, a->gc, x + w - 2 * r, y,
			 (unsigned)(2 * r), (unsigned)(2 * r), 0, 90 * 64);
		XFillArc(a->dpy, a->back, a->gc, x, y + h - 2 * r,
			 (unsigned)(2 * r), (unsigned)(2 * r), 180 * 64, 90 * 64);
		XFillArc(a->dpy, a->back, a->gc, x + w - 2 * r, y + h - 2 * r,
			 (unsigned)(2 * r), (unsigned)(2 * r), 270 * 64, 90 * 64);
	}
}

static void outline_rrect(App *a, int x, int y, int w, int h, int r,
			  const UiColor *c)
{
	/* simple 1px frame: enough for cards/buttons without double work */
	if (w <= 0 || h <= 0) return;
	fill_rect(a, x + r, y, w - 2 * r, 1, c);
	fill_rect(a, x + r, y + h - 1, w - 2 * r, 1, c);
	fill_rect(a, x, y + r, 1, h - 2 * r, c);
	fill_rect(a, x + w - 1, y + r, 1, h - 2 * r, c);
}

static void fill_circle(App *a, int cx, int cy, int r, const UiColor *c)
{
	if (r <= 0) return;
	set_fg(a, c);
	XFillArc(a->dpy, a->back, a->gc, cx - r, cy - r,
		 (unsigned)(2 * r), (unsigned)(2 * r), 0, 360 * 64);
}

/* draw UTF-8 text clipped to maxw, top-left at (x, top_y); returns width */
static int draw_text(App *a, XftFont *f, const UiColor *c, int x, int top_y,
		     int maxw, const char *str)
{
	char tmp[512];
	const char *out = str;
	size_t len;
	int w = 0, baseline;

	if (!f || !str || !*str || maxw <= 0) return 0;
	len = strlen(str);
	if (len >= sizeof tmp) len = sizeof tmp - 1;
	memcpy(tmp, str, len);
	tmp[len] = '\0';
	{
		XGlyphInfo gi;
		XftTextExtentsUtf8(a->dpy, f, (FcChar8 *)tmp, (int)len, &gi);
		w = gi.xOff;
	}
	if (w > maxw) {
		static const char ell[] = "\xe2\x80\xa6";
		XGlyphInfo egi, pgi;
		int ellw;
		size_t lo = 0, hi = len, best = 0;

		XftTextExtentsUtf8(a->dpy, f, (FcChar8 *)ell, 3, &egi);
		ellw = egi.xOff;
		if (ellw > maxw) {
			ellw = 0;
		}
		while (lo < hi) {
			size_t mid = (lo + hi + 1) / 2;
			int ww;
			/* back up to a UTF-8 codepoint boundary */
			while (mid > 0 && mid < len &&
			       ((unsigned char)tmp[mid] & 0xc0) == 0x80)
				mid--;
			if (mid == 0 || mid <= lo) break;
			XftTextExtentsUtf8(a->dpy, f, (FcChar8 *)tmp, (int)mid, &pgi);
			ww = pgi.xOff;
			if (ww + ellw <= maxw) {
				best = mid;
				lo = mid;
			} else {
				if (mid <= 1) break;
				hi = mid - 1;
			}
		}
		if (ellw > 0) {
			memcpy(tmp + best, ell, 4);
			len = best + 3;
			tmp[len] = '\0';
			w = 0;
		} else {
			tmp[best] = '\0';
			len = best;
			w = 0;
		}
		out = tmp;
	}
	if (w == 0) {
		XGlyphInfo gi;
		XftTextExtentsUtf8(a->dpy, f, (FcChar8 *)out, (int)strlen(out), &gi);
		w = gi.xOff;
	}
	baseline = top_y + f->ascent;
	XftDrawStringUtf8(a->xft, &c->xft, f, x, baseline,
			  (FcChar8 *)out, (int)strlen(out));
	return w;
}

static int draw_text_center_y(App *a, XftFont *f, const UiColor *c,
			      int x, int row_y, int row_h, int maxw,
			      const char *str)
{
	if (!f) return 0;
	return draw_text(a, f, c, x,
			 row_y + (row_h - (f->ascent + f->descent)) / 2,
			 maxw, str);
}

static void fmt_time(char *dst, size_t cap, double sec)
{
	int s = (int)sec;
	if (s < 0) s = 0;
	snprintf(dst, cap, "%d:%02d", s / 60, s % 60);
}

static void draw_transport_icon(App *a, int kind, int cx, int cy, int s,
				const UiColor *c)
{
	XPoint pts[3];
	set_fg(a, c);
	if (kind == PK_PLAY && a->state == ST_PLAYING) {
		fill_rect(a, cx - s / 2 - 2, cy - s / 2, s / 3, s, c);
		fill_rect(a, cx + s / 6 + 2, cy - s / 2, s / 3, s, c);
	} else if (kind == PK_PLAY) {
		pts[0].x = cx - s / 3; pts[0].y = cy - s / 2;
		pts[1].x = cx - s / 3; pts[1].y = cy + s / 2;
		pts[2].x = cx + s / 2; pts[2].y = cy;
		XFillPolygon(a->dpy, a->back, a->gc, pts, 3, Convex,
			     CoordModeOrigin);
	} else if (kind == PK_STOP) {
		fill_rect(a, cx - s / 2, cy - s / 2, s, s, c);
	} else if (kind == PK_PREV) {
		fill_rect(a, cx - s / 2 - 2, cy - s / 2, 3, s, c);
		pts[0].x = cx + s / 2; pts[0].y = cy - s / 2;
		pts[1].x = cx + s / 2; pts[1].y = cy + s / 2;
		pts[2].x = cx - s / 2 + 1; pts[2].y = cy;
		XFillPolygon(a->dpy, a->back, a->gc, pts, 3, Convex,
			     CoordModeOrigin);
	} else if (kind == PK_NEXT) {
		fill_rect(a, cx + s / 2 - 1, cy - s / 2, 3, s, c);
		pts[0].x = cx - s / 2; pts[0].y = cy - s / 2;
		pts[1].x = cx - s / 2; pts[1].y = cy + s / 2;
		pts[2].x = cx + s / 2 - 2; pts[2].y = cy;
		XFillPolygon(a->dpy, a->back, a->gc, pts, 3, Convex,
			     CoordModeOrigin);
	}
}

static int transport_slot(const App *a, int x)
{
	int margin = 12;
	int slot_w = (a->w - 2 * margin) / 4;
	if (slot_w <= 0) return -1;
	if (x < margin || x >= margin + slot_w * 4) return -1;
	return (x - margin) / slot_w;
}

static int transport_cx(const App *a, int slot)
{
	int margin = 12;
	int slot_w = (a->w - 2 * margin) / 4;
	return margin + slot_w * slot + slot_w / 2;
}

static void draw_volume_bar(App *a, const Layout *L, int *out_x, int *out_w,
			    int *out_sw)
{
	int x, w, seg_w, y, h;
	int dev_w = L->compact ? 58 : 68;
	int margin = L->compact ? 10 : 12;
	int avail = a->w - margin * 2 - dev_w - 8;
	int label_w = 30;

	if (avail < 40) avail = 40;
	seg_w = (avail - label_w) / 8;
	if (seg_w < 4) seg_w = 4;
	x = margin + label_w;
	w = seg_w * 8;
	y = L->bot_y + (L->bot_h - (L->compact ? 20 : 24)) / 2;
	h = L->compact ? 20 : 24;
	if (out_x) *out_x = x;
	if (out_w) *out_w = w;
	if (out_sw) *out_sw = seg_w;
	for (int i = 0; i < 8; i++) {
		const UiColor *c = (i < a->volume) ? &a->c_accent : &a->c_track;
		fill_rrect(a, x + i * seg_w, y, seg_w - 2, h, 3, c);
	}
}

static void redraw(App *a)
{
	Layout L = get_layout(a);
	char buf[256], t1[80];
	int margin, list_h, content_h, sb_w = 0;

	if (!a->back || a->w <= 0 || a->h <= 0) return;
	XftDrawChange(a->xft, a->back);
	XSetClipMask(a->dpy, a->gc, None);
	XftDrawSetClip(a->xft, NULL);

	fill_rect(a, 0, 0, a->w, a->h, &a->c_bg);

	/* header */
	margin = L.compact ? 10 : 14;
	draw_text(a, a->f_hdr, &a->c_text, margin,
		  (L.hdr_h - (a->f_hdr->ascent + a->f_hdr->descent)) / 2,
		  a->w / 2, "Music");
	if (a->ntracks > 0) {
		snprintf(buf, sizeof buf, "%d track%s", a->ntracks,
			 a->ntracks == 1 ? "" : "s");
		draw_text(a, a->f_small, &a->c_muted,
			  a->w / 2 - margin - 80,
			  (L.hdr_h - (a->f_small->ascent + a->f_small->descent)) / 2,
			  80, buf);
	}
	fill_rect(a, 0, L.hdr_h - 1, a->w, 1, &a->c_border);

	/* now-playing card */
	fill_rect(a, 0, L.now_y, a->w, L.now_h, &a->c_panel2);
	{
		int cx = margin;
		int cw = a->w - margin * 2;
		int title_y = L.now_y + (L.compact ? 5 : 9);
		int sub_y = title_y + (L.compact ? 18 : 22);
		int prog_y = L.now_y + L.now_h - (L.compact ? 24 : 28);
		const Track *tr = (a->playing >= 0 && a->playing < a->ntracks)
				  ? &a->tracks[a->playing] : NULL;
		const char *title = tr ? tr->title : "Nothing playing";
		const char *sub = a->msg[0] ? a->msg
				       : (a->backend == BK_SOFT && a->soft_silent
					  ? "No /dev/dsp - silent software playback"
					  : (tr ? tr->artist
						: "Pick a track below"));
		int tw = draw_text(a, a->f_title,
				   tr ? &a->c_text : &a->c_muted,
				   cx, title_y, cw, title);
		(void)tw;
		draw_text(a, a->f_body,
			  a->msg[0] ? &a->c_green : &a->c_muted,
			  cx, sub_y, cw, sub);

		/* progress bar */
		{
			int bw = cw;
			double el = elapsed_now(a);
			double ratio = 0;
			char left[32], right[32];
			if (a->duration > 0) {
				ratio = el / a->duration;
				if (ratio < 0) ratio = 0;
				if (ratio > 1) ratio = 1;
			}
			fill_rrect(a, cx, prog_y, bw, 5, 2, &a->c_track);
			if (ratio > 0) {
				int fw = (int)(bw * ratio + 0.5);
				if (fw < 2) fw = 2;
				fill_rrect(a, cx, prog_y, fw, 5, 2, &a->c_accent);
			}
			fmt_time(left, sizeof left, el);
			if (a->duration > 0) {
				fmt_time(right, sizeof right, a->duration);
				snprintf(t1, sizeof t1, "%s / %s", left, right);
			} else {
				snprintf(t1, sizeof t1, "%s", left);
			}
			draw_text(a, a->f_small,
				  a->state == ST_IDLE ? &a->c_muted : &a->c_muted,
				  cx, prog_y + 7, cw / 2, t1);
			if (a->state == ST_PLAYING)
				draw_text(a, a->f_small, &a->c_green,
					  a->w / 2, prog_y + 7, cw / 2,
					  a->backend == BK_SOFT ? "Playing (SW)"
							       : "Playing");
			else if (a->state == ST_PAUSED)
				draw_text(a, a->f_small, &a->c_accent,
					  a->w / 2, prog_y + 7, cw / 2, "Paused");
		}
	}

	/* transport row */
	fill_rect(a, 0, L.trans_y, a->w, L.trans_h, &a->c_panel);
	fill_rect(a, 0, L.trans_y, a->w, 1, &a->c_border);
	{
		int cy = L.trans_y + L.trans_h / 2;
		int r = (L.trans_h - 14) / 2;
		if (r > 24) r = 24;
		if (r < 10) r = 10;
		int play_cx = transport_cx(a, 1);
		fill_circle(a, play_cx, cy, r, &a->c_accent);
		{
			UiColor dark = a->c_bg;
			int s = (int)(r * 0.9);
			draw_transport_icon(a, PK_PLAY, play_cx, cy, s, &dark);
		}
		draw_transport_icon(a, PK_PREV, transport_cx(a, 0), cy,
				    (int)(r * 0.75), &a->c_text);
		draw_transport_icon(a, PK_STOP, transport_cx(a, 2), cy,
				    (int)(r * 0.65), &a->c_text);
		draw_transport_icon(a, PK_NEXT, transport_cx(a, 3), cy,
				    (int)(r * 0.75), &a->c_text);
	}

	/* playlist */
	list_h = L.list_h;
	content_h = a->ntracks * L.row_h;
	if (list_h > 0) {
		XRectangle clip;
		int row_start = a->scroll / L.row_h;
		int y = L.list_top - (a->scroll % L.row_h);
		int idx;

		clip.x = 0;
		clip.y = (short)L.list_top;
		clip.width = (unsigned short)a->w;
		clip.height = (unsigned short)list_h;
		XSetClipRectangles(a->dpy, a->gc, 0, 0, &clip, 1, YXBanded);
		XftDrawSetClipRectangles(a->xft, 0, 0, &clip, 1);

		if (a->ntracks == 0) {
			const char *empty = a->msg[0] ? a->msg
				: "No MP3s yet - copy files to ~/Music";
			draw_text(a, a->f_body, &a->c_muted, margin,
				  L.list_top + 18, a->w - margin * 2, empty);
			draw_text(a, a->f_small, &a->c_muted, margin,
				  L.list_top + 40, a->w - margin * 2,
				  "You can also pass a file or folder to bl-music");
		}
		for (idx = row_start; idx < a->ntracks; idx++, y += L.row_h) {
			const Track *tr = &a->tracks[idx];
			int is_sel = (idx == a->sel);
			int is_playing = (idx == a->playing);
			int text_x = margin + 14;

			if (y >= L.list_bot) break;
			if (y + L.row_h <= L.list_top) continue;

			if (is_sel || is_playing) {
				fill_rrect(a, 6, y + 3, a->w - 12 - sb_w,
					   L.row_h - 6, 8,
					   is_playing ? &a->c_panel
						      : &a->c_panel2);
				fill_rect(a, 6, y + 8, 3, L.row_h - 16,
					  is_playing ? &a->c_accent : &a->c_border);
			}
			if (is_playing) {
				/* small speaker/note indicator */
				int ix = margin + 2;
				int iy = y + L.row_h / 2;
				fill_circle(a, ix, iy, 3, &a->c_accent);
			}
			draw_text_center_y(a, a->f_row,
					   is_playing ? &a->c_accent : &a->c_text,
					   text_x, y + 2, L.row_h / 2,
					   a->w - text_x - margin - sb_w,
					   tr->title);
			draw_text_center_y(a, a->f_small, &a->c_muted, text_x,
					   y + L.row_h / 2, L.row_h / 2 - 2,
					   a->w - text_x - margin - sb_w,
					   tr->artist);
			if (idx + 1 < a->ntracks)
				fill_rect(a, text_x, y + L.row_h - 1,
					  a->w - text_x - margin, 1,
					  &a->c_panel2);
		}
		/* scrollbar */
		if (content_h > list_h && list_h > 8) {
			int track_h = list_h - 8;
			int thumb_h = track_h * list_h / content_h;
			int maxs = content_h - list_h;
			int thumb_y;
			if (thumb_h < 18) thumb_h = 18;
			if (thumb_h > track_h) thumb_h = track_h;
			thumb_y = L.list_top + 4 +
				  (track_h - thumb_h) * a->scroll /
				  (maxs > 0 ? maxs : 1);
			fill_rrect(a, a->w - 5, thumb_y, 3, thumb_h, 1,
				   &a->c_border);
		}

		XSetClipMask(a->dpy, a->gc, None);
		XftDrawSetClip(a->xft, NULL);
	}

	/* bottom volume/output bar */
	fill_rect(a, 0, L.bot_y, a->w, L.bot_h, &a->c_panel2);
	fill_rect(a, 0, L.bot_y, a->w, 1, &a->c_border);
	{
		int vx, vw, sw;
		int dev_w = L.compact ? 58 : 68;
		int dev_x = a->w - (L.compact ? 10 : 12) - dev_w;
		int y = L.bot_y + (L.bot_h - 24) / 2;
		draw_text(a, a->f_small, &a->c_muted, margin,
			  L.bot_y + (L.bot_h -
				     (a->f_small->ascent + a->f_small->descent)) / 2,
			  28, "VOL");
		draw_volume_bar(a, &L, &vx, &vw, &sw);
		(void)vx; (void)vw; (void)sw;
		fill_rrect(a, dev_x, y, dev_w, 24, 6, &a->c_track);
		outline_rrect(a, dev_x, y, dev_w, 24, 6, &a->c_border);
		draw_text_center_y(a, a->f_small, &a->c_text, dev_x + 8, y, 24,
				   dev_w - 12,
				   a->dev == 2 ? "HEADSET" : "SPEAKER");
	}

	XCopyArea(a->dpy, a->back, a->win, a->gc, 0, 0,
		  (unsigned)a->w, (unsigned)a->h, 0, 0);
	XFlush(a->dpy);
}

static void recreate_backbuffer(App *a)
{
	if (a->xft) {
		XftDrawDestroy(a->xft);
		a->xft = NULL;
	}
	if (a->back) {
		XFreePixmap(a->dpy, a->back);
		a->back = 0;
	}
	if (a->w <= 0 || a->h <= 0) return;
	a->back = XCreatePixmap(a->dpy, a->win, (unsigned)a->w,
				(unsigned)a->h, (unsigned)a->depth);
	a->xft = XftDrawCreate(a->dpy, a->back, a->visual, a->cmap);
	a->need_redraw = 1;
}

/* ---- input handling ---- */
static void set_volume(App *a, int v)
{
	if (v < 0) v = 0;
	if (v > 7) v = 7;
	if (v == a->volume) return;
	a->volume = v;
	a->soft_vol = v;
	if (a->backend == BK_HW)
		apply_volume_live(a);
	a->need_redraw = 1;
}

static void handle_button_press(App *a, XButtonEvent *ev)
{
	Layout L = get_layout(a);

	if (ev->button == Button4) {
		a->scroll -= L.row_h;
		clamp_scroll(a, &L);
		a->need_redraw = 1;
		return;
	}
	if (ev->button == Button5) {
		a->scroll += L.row_h;
		clamp_scroll(a, &L);
		a->need_redraw = 1;
		return;
	}
	if (ev->button != Button1) return;

	a->press_kind = PK_NONE;
	a->press_y = ev->y;
	a->press_scroll = a->scroll;
	a->drag_moved = 0;
	a->drag_row = -1;

	if (ev->y >= L.trans_y && ev->y < L.trans_y + L.trans_h) {
		int slot = transport_slot(a, ev->x);
		if (slot == 0) a->press_kind = PK_PREV;
		else if (slot == 1) a->press_kind = PK_PLAY;
		else if (slot == 2) a->press_kind = PK_STOP;
		else if (slot == 3) a->press_kind = PK_NEXT;
		return;
	}
	if (ev->y >= L.bot_y) {
		int dev_w = L.compact ? 58 : 68;
		int margin = L.compact ? 10 : 12;
		int dev_x = a->w - margin - dev_w;
		if (ev->x >= dev_x) {
			a->press_kind = PK_DEV;
			return;
		}
		{
			int vx, vw, sw;
			draw_volume_bar(a, &L, &vx, &vw, &sw);
			if (ev->x >= vx && ev->x < vx + vw) {
				a->press_kind = PK_VOL;
				a->drag_row = (ev->x - vx) / sw;
				return;
			}
		}
		return;
	}
	if (ev->y >= L.list_top && ev->y < L.list_bot) {
		int idx = (ev->y - L.list_top + a->scroll) / L.row_h;
		a->press_kind = PK_LIST;
		a->drag_row = (idx >= 0 && idx < a->ntracks) ? idx : -1;
	}
}

static void handle_motion(App *a, XMotionEvent *ev)
{
	Layout L;

	if (a->press_kind != PK_LIST) return;
	if (abs(ev->y - a->press_y) <= 6) return;
	a->drag_moved = 1;
	L = get_layout(a);
	a->scroll = a->press_scroll - (ev->y - a->press_y);
	clamp_scroll(a, &L);
	a->need_redraw = 1;
}

static void handle_button_release(App *a, XButtonEvent *ev)
{
	int kind = a->press_kind;
	int row = a->drag_row;
	int moved = a->drag_moved;

	a->press_kind = PK_NONE;
	a->drag_moved = 0;
	if (kind == PK_NONE) return;
	if (kind == PK_LIST) {
		if (moved) return;
		if (row >= 0 && row < a->ntracks) {
			Layout L = get_layout(a);
			a->sel = row;
			ensure_visible(a, &L, row);
			play_track(a, row);
		}
		return;
	}
	if (kind == PK_PREV) step_track(a, -1);
	else if (kind == PK_PLAY) toggle_play(a);
	else if (kind == PK_STOP) stop_play(a);
	else if (kind == PK_NEXT) step_track(a, 1);
	else if (kind == PK_VOL) set_volume(a, row);
	else if (kind == PK_DEV) {
		a->dev = (a->dev == 1) ? 2 : 1;
		if (a->state == ST_PLAYING || a->state == ST_PAUSED) {
			/* dream-mp3 sets the route at start; restart track */
			int idx = a->playing;
			if (idx >= 0) {
				play_track(a, idx);
				return;
			}
		}
		a->need_redraw = 1;
	}
	(void)ev;
}

static void handle_key(App *a, XKeyEvent *ev)
{
	KeySym ks = XLookupKeysym(ev, 0);
	switch (ks) {
	case XK_space:
		toggle_play(a);
		break;
	case XK_Return:
	case XK_KP_Enter:
		toggle_play(a);
		break;
	case XK_s:
		stop_play(a);
		break;
	case XK_Down:
		if (a->ntracks > 0) {
			Layout L = get_layout(a);
			a->sel = (a->sel + 1) % a->ntracks;
			ensure_visible(a, &L, a->sel);
			a->need_redraw = 1;
		}
		break;
	case XK_Up:
		if (a->ntracks > 0) {
			Layout L = get_layout(a);
			a->sel = (a->sel - 1 + a->ntracks) % a->ntracks;
			ensure_visible(a, &L, a->sel);
			a->need_redraw = 1;
		}
		break;
	case XK_Right:
		step_track(a, 1);
		break;
	case XK_Left:
		step_track(a, -1);
		break;
	case XK_plus:
	case XK_equal:
	case XK_KP_Add:
		set_volume(a, a->volume + 1);
		break;
	case XK_minus:
	case XK_KP_Subtract:
		set_volume(a, a->volume - 1);
		break;
	case XK_q:
	case XK_Escape:
	{
		Atom wm_del = XInternAtom(a->dpy, "WM_DELETE_WINDOW", False);
		XEvent ce;
		memset(&ce, 0, sizeof ce);
		ce.xclient.type = ClientMessage;
		ce.xclient.window = a->win;
		ce.xclient.message_type = XInternAtom(a->dpy, "WM_PROTOCOLS", False);
		ce.xclient.format = 32;
		ce.xclient.data.l[0] = (long)wm_del;
		ce.xclient.data.l[1] = CurrentTime;
		XSendEvent(a->dpy, a->win, False, NoEventMask, &ce);
		break;
	}
	}
}

/* ---- fonts / startup ---- */
static XftFont *open_font(App *a, const char *desc, const char *fallback)
{
	XftFont *f = XftFontOpenName(a->dpy, a->screen, desc);
	if (!f && fallback)
		f = XftFontOpenName(a->dpy, a->screen, fallback);
	return f;
}

static void scan_default_dirs(App *a, int argc, char **argv)
{
	if (argc > 1) {
		for (int i = 1; i < argc; i++)
			scan_path(a, argv[i], 0);
		return;
	}
	{
		const char *envd = getenv("BL_MUSIC_DIR");
		if (envd && *envd) {
			scan_path(a, envd, 0);
			return;
		}
	}
	{
		const char *home = getenv("HOME");
		char hd[PATH_MAX];
		static const char *dirs[] = {
			"/mnt/sdcard/Music", "/mnt/sdcard/music",
			"/media/sdcard/Music", "/storage/sdcard0/Music",
			"/data/media/Music", "/usr/share/music"
		};
		if (home && *home) {
			snprintf(hd, sizeof hd, "%s/Music", home);
			scan_path(a, hd, 0);
		}
		scan_path(a, "/home/user/Music", 0);
		for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++)
			scan_path(a, dirs[i], 0);
	}
}

int main(int argc, char **argv)
{
	App a;
	Atom wm_del, net_wm_name, utf8;
	XClassHint ch;
	XEvent ev;
	int running = 1;

	memset(&a, 0, sizeof a);
	a.sel = 0;
	a.playing = -1;
	a.child = -1;
	a.backend = BK_NONE;
	a.soft_vol = 5;
	a.volume = 5;
	a.dev = 1;
	a.state = ST_IDLE;

	{
		int autoplay = 0, narg = 1;
		for (int i = 1; i < argc; i++) {
			if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
				fprintf(stderr,
					"usage: bl-music [--play] [dir-or-mp3 ...]\n"
					"Plays MP3s: software minimp3 -> /dev/dsp, or\n"
					"dream-mp3 on HTC Dream ADSP when available.\n"
					"  --play  start playing the first track immediately\n"
					"Keys: space play/pause, arrows select/change track, "
					"s stop, +/- volume, q quit.\n");
				return 0;
			}
			if (!strcmp(argv[i], "--play")) {
				autoplay = 1;
			} else {
				argv[narg++] = argv[i];
			}
		}
		argc = narg;
		a.autoplay = autoplay;
	}

	scan_default_dirs(&a, argc, argv);
	if (a.ntracks > 0)
		qsort(a.tracks, (size_t)a.ntracks, sizeof *a.tracks, track_cmp);
	else
		snprintf(a.msg, sizeof a.msg,
			 "No MP3s found - put files in ~/Music or pass a path");

	a.dpy = XOpenDisplay(NULL);
	if (!a.dpy) {
		fprintf(stderr, "bl-music: cannot open X display\n");
		return 1;
	}
	a.screen = DefaultScreen(a.dpy);
	a.visual = DefaultVisual(a.dpy, a.screen);
	a.depth = DefaultDepth(a.dpy, a.screen);
	a.cmap = DefaultColormap(a.dpy, a.screen);

	color_init(&a, &a.c_bg, COL_BG);
	color_init(&a, &a.c_panel, COL_PANEL);
	color_init(&a, &a.c_panel2, COL_PANEL2);
	color_init(&a, &a.c_border, COL_BORDER);
	color_init(&a, &a.c_text, COL_TEXT);
	color_init(&a, &a.c_muted, COL_MUTED);
	color_init(&a, &a.c_accent, COL_ACCENT);
	color_init(&a, &a.c_green, COL_GREEN);
	color_init(&a, &a.c_track, COL_TRACK);

	a.w = 320;
	a.h = 480;
	a.win = XCreateSimpleWindow(a.dpy, RootWindow(a.dpy, a.screen),
				    0, 0, (unsigned)a.w, (unsigned)a.h, 0,
				    a.c_bg.pixel, a.c_bg.pixel);
	a.gc = XCreateGC(a.dpy, a.win, 0, NULL);

	a.f_hdr = open_font(&a, "DejaVu Sans:pixelsize=15:bold",
			    "DejaVu Sans:pixelsize=15");
	a.f_title = open_font(&a, "DejaVu Sans:pixelsize=13:bold",
			      "DejaVu Sans:pixelsize=13");
	a.f_row = open_font(&a, "DejaVu Sans:pixelsize=12:bold",
			    "DejaVu Sans:pixelsize=12");
	a.f_body = open_font(&a, "DejaVu Sans:pixelsize=11",
			     "DejaVu Sans:pixelsize=11");
	a.f_small = open_font(&a, "DejaVu Sans:pixelsize=9",
			      "DejaVu Sans:pixelsize=9");
	if (!a.f_title) {
		fprintf(stderr, "bl-music: no usable Xft font (install "
				"font-dejavu-mono/fontconfig)\n");
		return 1;
	}

	XStoreName(a.dpy, a.win, "Music");
	ch.res_name = "bl-music";
	ch.res_class = "BlMusic";
	XSetClassHint(a.dpy, a.win, &ch);
	net_wm_name = XInternAtom(a.dpy, "_NET_WM_NAME", False);
	utf8 = XInternAtom(a.dpy, "UTF8_STRING", False);
	XChangeProperty(a.dpy, a.win, net_wm_name, utf8, 8,
			PropModeReplace, (unsigned char *)"Music", 5);
	wm_del = XInternAtom(a.dpy, "WM_DELETE_WINDOW", False);
	XSetWMProtocols(a.dpy, a.win, &wm_del, 1);

	XSelectInput(a.dpy, a.win,
		     ExposureMask | StructureNotifyMask | KeyPressMask |
		     ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
		     ButtonMotionMask);
	XMapWindow(a.dpy, a.win);

	recreate_backbuffer(&a);
	a.need_redraw = 1;
	a.last_elapsed_draw = -1;
	if (a.autoplay && a.ntracks > 0)
		play_track(&a, a.sel);

	while (running) {
		Layout L = get_layout(&a);
		int timeout_ms = (a.state == ST_PLAYING) ? 200 : 500;
		int xfd = ConnectionNumber(a.dpy);
		fd_set rfds;
		struct timeval tv;

		while (XPending(a.dpy)) {
			XNextEvent(a.dpy, &ev);
			switch (ev.type) {
			case Expose:
				if (ev.xexpose.count == 0)
					a.need_redraw = 1;
				break;
			case ConfigureNotify:
				if (ev.xconfigure.width != a.w ||
				    ev.xconfigure.height != a.h) {
					a.w = ev.xconfigure.width;
					a.h = ev.xconfigure.height;
					recreate_backbuffer(&a);
					clamp_scroll(&a, &L);
				}
				a.need_redraw = 1;
				break;
			case ButtonPress:
				handle_button_press(&a, &ev.xbutton);
				break;
			case MotionNotify:
				handle_motion(&a, &ev.xmotion);
				break;
			case ButtonRelease:
				handle_button_release(&a, &ev.xbutton);
				break;
			case KeyPress:
				handle_key(&a, &ev.xkey);
				break;
			case ClientMessage:
				if ((Atom)ev.xclient.data.l[0] == wm_del)
					running = 0;
				break;
			}
		}

		poll_child(&a);
		if (a.state == ST_PLAYING) {
			double el = elapsed_now(&a);
			if ((int)el != (int)a.last_elapsed_draw) {
				a.last_elapsed_draw = el;
				a.need_redraw = 1;
			}
		}
		if (a.need_redraw) {
			a.need_redraw = 0;
			redraw(&a);
		}

		FD_ZERO(&rfds);
		FD_SET(xfd, &rfds);
		tv.tv_sec = timeout_ms / 1000;
		tv.tv_usec = (timeout_ms % 1000) * 1000;
		select(xfd + 1, &rfds, NULL, NULL, &tv);
	}

	kill_child(&a);
	return 0;
}
