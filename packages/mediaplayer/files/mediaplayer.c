/* mediaplayer — BL-mobile full-screen video player (X11/Xft + MSM72xx ADSP).
 *
 * See ../SPEC.md for the command line and stdin/stdout IPC contract.
 * The UI is a static Xlib/Xft application like bl-music/bl-files.  On MSM72xx
 * (HTC Dream) H.264 Baseline is decoded on the ADSP into pmem and converted to
 * the X11 software surface; MP3 audio goes through /dev/msm_mp3.  Other
 * hardware gets a UI-only fallback with the same transport/protocol so
 * dalvikonblm and desktop tests work without the DSP.
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/Xft/Xft.h>
#include <X11/extensions/Xrender.h>
#include <X11/keysym.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "mp4.h"
#include "vdec.h"
#include "direct_surface.h"
#include "font8x14.h"

#define COL_BG      0x000000
#define COL_BAR     0x0d1014
#define COL_BORDER  0x33404d
#define COL_TEXT    0xe6edf3
#define COL_MUTED   0x93a4b5
#define COL_ACCENT  0x33b5e5
#define COL_GREEN   0x8ee6a8

#define AUDIO_IOCTL_MAGIC 'a'
#define AUDIO_START      _IOW(AUDIO_IOCTL_MAGIC, 0, unsigned)
#define AUDIO_STOP       _IOW(AUDIO_IOCTL_MAGIC, 1, unsigned)
#define AUDIO_GET_CONFIG _IOR(AUDIO_IOCTL_MAGIC, 3, unsigned)
#define AUDIO_SET_CONFIG _IOW(AUDIO_IOCTL_MAGIC, 4, unsigned)
#define SND_SET_DEVICE _IOW('s', 2, void *)
#define SND_SET_VOLUME _IOW('s', 3, void *)
struct msm_audio_config {
    uint32_t buffer_size, buffer_count, channel_count, sample_rate, type, unused[3];
};

typedef struct { XftColor xft; unsigned long pixel; } UiColor;

enum { ST_IDLE = 0, ST_PREPARED, ST_PLAYING, ST_PAUSED, ST_STOPPED, ST_COMPLETED, ST_ERROR };

typedef struct App {
    Display *dpy;
    int screen;
    Window win;
    Visual *visual;
    int depth;
    Colormap cmap;
    GC gc;
    XImage *img;
    XftDraw *xft;
    XftFont *f_title, *f_small;
    UiColor c_bg, c_bar, c_border, c_text, c_muted, c_accent, c_green;
    int w, h;
    int rshift, gshift, bshift;
    int need_redraw;
    int running;

    /* direct shared-memory LVGL surface (ThymeWM media overlay) */
    int direct_ui;
    int direct_fd;
    uint8_t *direct_map;
    size_t direct_size;
    thyme_surf_header_t *direct_hdr;
    uint16_t *direct_pixels;
    int direct_w, direct_h;
    char direct_path[PATH_MAX];
    double last_direct_draw;

    /* options / identity */
    int ipc;
    int headless;
    int paused_flag;
    int start_ms;
    int rotate;
    int downloaded;
    char source[PATH_MAX];
    char path[PATH_MAX];
    char title[256];
    char errmsg[256];

    /* protocol state */
    int state;
    double duration_ms;
    int width, height;
    double pos_base;
    double play_t0;
    double last_progress_emit;
    int loop;

    /* input */
    char inbuf[1024];
    size_t inlen;

    /* media / MSM72xx backend */
    struct mp4 M;
    int has_media;
    int has_hw;
    struct vdec *vd;
    uint32_t video_idx;
    uint32_t video_next;
    uint8_t *sample_buf;
    size_t sample_cap;
    uint8_t *rgb;
    int rgb_w, rgb_h;
    int have_frame;
    double last_hw_wall;
    uint32_t last_hw_pos_ms;
    int hw_clock_valid;
    int hw_audio_clock;
    int audio_ready;
    int audio_started;
    int audio_afd;
    unsigned audio_rate;
    uint32_t audio_next;
    int audio_err;
    pthread_t audio_tid;
    volatile int audio_pause;
    volatile int audio_stop;
    pthread_mutex_t mp4_lock;
    int volume_permille;
} App;

static double now_mono(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void emit_event(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    fflush(stdout);
}

static void set_err(App *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->errmsg, sizeof a->errmsg, fmt, ap);
    va_end(ap);
}

/* ---- colours / fonts ---- */
static void color_init(App *a, UiColor *c, unsigned int rgb)
{
    XRenderColor xr;
    XColor xc;
    xr.red = (unsigned short)(((rgb >> 16) & 0xff) * 257);
    xr.green = (unsigned short)(((rgb >> 8) & 0xff) * 257);
    xr.blue = (unsigned short)((rgb & 0xff) * 257);
    xr.alpha = 0xffff;
    memset(&xc, 0, sizeof xc);
    xc.red = xr.red; xc.green = xr.green; xc.blue = xr.blue;
    xc.flags = DoRed | DoGreen | DoBlue;
    if (!XAllocColor(a->dpy, a->cmap, &xc))
        xc.pixel = rgb;
    c->pixel = xc.pixel;
    XftColorAllocValue(a->dpy, a->visual, a->cmap, &xr, &c->xft);
}

static void color_free(App *a, UiColor *c)
{
    XftColorFree(a->dpy, a->visual, a->cmap, &c->xft);
}

static XftFont *open_font(App *a, const char *desc, const char *fallback)
{
    XftFont *f = XftFontOpenName(a->dpy, a->screen, desc);
    if (!f && fallback)
        f = XftFontOpenName(a->dpy, a->screen, fallback);
    return f;
}

static void visual_shifts(App *a)
{
    Visual *v = a->visual;
    int rs = 0, gs = 0, bs = 0;
    while (rs < 32 && !((v->red_mask >> rs) & 1)) rs++;
    while (gs < 32 && !((v->green_mask >> gs) & 1)) gs++;
    while (bs < 32 && !((v->blue_mask >> bs) & 1)) bs++;
    a->rshift = rs > 8 ? rs - 8 : 0;
    a->gshift = gs > 8 ? gs - 8 : 0;
    a->bshift = bs > 8 ? bs - 8 : 0;
}

/* compute visual channel bit widths once per render call instead of per pixel */
struct Pack {
    int rbits, gbits, bbits, rshift, gshift, bshift;
};

static void pack_init(struct Pack *p, App *a)
{
    Visual *v = a->visual;
    unsigned long m;
    int rs = 0, gs = 0, bs = 0;
    p->rbits = p->gbits = p->bbits = 0;
    for (m = v->red_mask; m; m >>= 1) p->rbits++;
    for (m = v->green_mask; m; m >>= 1) p->gbits++;
    for (m = v->blue_mask; m; m >>= 1) p->bbits++;
    while (rs < 32 && !((v->red_mask >> rs) & 1)) rs++;
    while (gs < 32 && !((v->green_mask >> gs) & 1)) gs++;
    while (bs < 32 && !((v->blue_mask >> bs) & 1)) bs++;
    p->rshift = rs; p->gshift = gs; p->bshift = bs;
}

static inline unsigned long pack_fast(const struct Pack *p, unsigned r, unsigned g, unsigned b)
{
    if (p->rbits < 8) r >>= 8 - p->rbits;
    if (p->gbits < 8) g >>= 8 - p->gbits;
    if (p->bbits < 8) b >>= 8 - p->bbits;
    return ((unsigned long)r << p->rshift) |
           ((unsigned long)g << p->gshift) |
           ((unsigned long)b << p->bshift);
}

/* ---- NV21 -> RGB888 ---- */
static void nv21_to_rgb(const uint8_t *nv, int w, int h, uint8_t *rgb)
{
    const uint8_t *y = nv;
    const uint8_t *uv = nv + w * h;
    for (int j = 0; j < h; j++) {
        const uint8_t *yr = y + j * w;
        const uint8_t *uvr = uv + (j / 2) * w;
        uint8_t *o = rgb + j * w * 3;
        for (int i = 0; i < w; i++) {
            int Y = yr[i];
            int U = uvr[(i & ~1)] - 128;
            int V = uvr[(i & ~1) + 1] - 128;
            int r = Y + ((1436 * V) >> 10);
            int g = Y - ((352 * U + 731 * V) >> 10);
            int b = Y + ((1815 * U) >> 10);
            if (r < 0) r = 0; else if (r > 255) r = 255;
            if (g < 0) g = 0; else if (g > 255) g = 255;
            if (b < 0) b = 0; else if (b > 255) b = 255;
            o[0] = (uint8_t)r; o[1] = (uint8_t)g; o[2] = (uint8_t)b;
            o += 3;
        }
    }
}

/* ---- audio (MSM72xx /dev/msm_mp3, copied from dream-play) ---- */
static int mp3_rate(const uint8_t *b, size_t n, unsigned *rate, unsigned *ch)
{
    static const unsigned r[3][3] = {
        { 44100, 48000, 32000 }, { 22050, 24000, 16000 }, { 11025, 12000, 8000 }
    };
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

static void *audio_thread(void *arg)
{
    App *a = arg;
    static const size_t BATCH = 16 << 10;
    uint8_t *buf = malloc(BATCH + 8192);
    size_t fill = 0;
    uint32_t i = a->audio_next;
    if (!buf) return NULL;
    while (i < a->M.audio.n && !a->audio_stop) {
        if (a->audio_pause || a->state != ST_PLAYING) {
            usleep(10000);
            continue;
        }
        uint32_t sz = a->M.audio.s[i].size;
        if (sz > 8192) { a->audio_err = 1; break; }
        pthread_mutex_lock(&a->mp4_lock);
        int r = mp4_read(&a->M, &a->M.audio, i, buf + fill);
        pthread_mutex_unlock(&a->mp4_lock);
        if (r) { a->audio_err = 1; break; }
        fill += sz;
        i++;
        if (fill >= BATCH || i >= a->M.audio.n) {
            uint8_t *p = buf;
            while (fill && !a->audio_stop) {
                if (a->audio_pause || a->state != ST_PLAYING) {
                    usleep(10000);
                    continue;
                }
                ssize_t w = write(a->audio_afd, p, fill);
                if (w < 0) {
                    if (errno == EINTR) continue;
                    a->audio_err = 1;
                    goto out;
                }
                p += w; fill -= (size_t)w;
            }
        }
    }
    a->audio_next = i;
out:
    free(buf);
    return NULL;
}

static void audio_volume_apply(App *a)
{
    int snd = open("/dev/msm_snd", O_RDWR);
    if (snd < 0) return;
    unsigned dev = 1, vol = (unsigned)((a->volume_permille * 7 + 500) / 1000);
    if (vol > 7) vol = 7;
    uint32_t d[3] = { dev, 1, 1 };
    uint32_t v[3] = { dev, 0, vol };
    ioctl(snd, SND_SET_DEVICE, d);
    ioctl(snd, SND_SET_VOLUME, v);
    close(snd);
}

static void audio_start(App *a)
{
    if (!a->has_hw || !a->has_media || !a->M.audio.present || !a->M.audio.is_mp3)
        return;
    if (a->audio_started) {
        a->audio_pause = 0;
        return;
    }
    if (a->M.audio.s[0].size > 8192) {
        a->audio_ready = 0;
        return;
    }
    uint8_t first[8192];
    pthread_mutex_lock(&a->mp4_lock);
    int rr = mp4_read(&a->M, &a->M.audio, 0, first);
    pthread_mutex_unlock(&a->mp4_lock);
    unsigned ch;
    if (rr || mp3_rate(first, a->M.audio.s[0].size, &a->audio_rate, &ch)) {
        a->audio_ready = 0;
        return;
    }
    a->audio_afd = open("/dev/msm_mp3", O_RDWR);
    if (a->audio_afd < 0) {
        a->audio_ready = 0;
        return;
    }
    struct msm_audio_config cfg;
    memset(&cfg, 0, sizeof cfg);
    if (ioctl(a->audio_afd, AUDIO_GET_CONFIG, &cfg) < 0) {
        close(a->audio_afd); a->audio_afd = -1; a->audio_ready = 0; return;
    }
    cfg.sample_rate = a->audio_rate;
    cfg.channel_count = ch;
    if (ioctl(a->audio_afd, AUDIO_SET_CONFIG, &cfg) < 0 ||
        ioctl(a->audio_afd, AUDIO_START, 0) < 0) {
        close(a->audio_afd); a->audio_afd = -1; a->audio_ready = 0; return;
    }
    audio_volume_apply(a);
    a->audio_ready = 1;
    a->audio_next = 0;
    a->audio_pause = 0;
    a->audio_stop = 0;
    if (pthread_create(&a->audio_tid, NULL, audio_thread, a) == 0)
        a->audio_started = 1;
}

static void audio_stop_thread(App *a)
{
    if (!a->audio_started) return;
    a->audio_stop = 1;
    pthread_join(a->audio_tid, NULL);
    a->audio_started = 0;
    if (a->audio_afd >= 0) {
        ioctl(a->audio_afd, AUDIO_STOP, 0);
        close(a->audio_afd);
        a->audio_afd = -1;
    }
}

/* ---- protocol / transport ---- */
static double current_pos_ms(App *a)
{
    if (a->state == ST_PLAYING) {
        double elapsed = (now_mono() - a->play_t0) * 1000.0;
        if (elapsed < 0) elapsed = 0;
        double p = a->pos_base + elapsed;
        if (a->has_hw && a->hw_clock_valid) {
            /* prefer the DSP/interpolated clock when video is running */
            double hw = a->last_hw_pos_ms + (now_mono() - a->last_hw_wall) * 1000.0;
            if (hw >= 0 && hw < p + 250) p = hw;
        }
        if (a->duration_ms > 0 && p > a->duration_ms) p = a->duration_ms;
        return p;
    }
    return a->pos_base;
}

static void emit_progress(App *a, double now)
{
    double pos = current_pos_ms(a);
    emit_event("progress position=%.0f duration=%.0f", pos, a->duration_ms);
    a->last_progress_emit = now;
}

static void start_playback(App *a, int emit)
{
    if (!a->has_media) return;
    if (a->state == ST_PLAYING) return;
    if (a->state == ST_COMPLETED || a->state == ST_STOPPED || a->state == ST_IDLE) {
        if (a->state != ST_PREPARED) {
            a->pos_base = 0;
            a->video_idx = 0;
            a->audio_next = 0;
            a->hw_clock_valid = 0;
        }
    }
    a->play_t0 = now_mono();
    a->state = ST_PLAYING;
    if (a->has_hw) {
        audio_start(a);
        a->audio_pause = 0;
    }
    if (emit) emit_event("state playing");
    a->need_redraw = 1;
}

static void pause_playback(App *a)
{
    if (a->state == ST_PLAYING) {
        a->pos_base = current_pos_ms(a);
        a->hw_clock_valid = 0;
    }
    a->state = ST_PAUSED;
    a->audio_pause = 1;
    emit_event("state paused");
    a->need_redraw = 1;
}

static void stop_playback(App *a, int emit)
{
    if (a->has_hw) audio_stop_thread(a);
    a->pos_base = 0;
    a->video_idx = 0;
    a->audio_next = 0;
    a->hw_clock_valid = 0;
    a->state = ST_STOPPED;
    a->audio_pause = 1;
    if (emit) emit_event("state stopped");
    a->need_redraw = 1;
}

static void finish_playback(App *a)
{
    if (a->state != ST_PLAYING) return;
    a->pos_base = a->duration_ms > 0 ? a->duration_ms : current_pos_ms(a);
    a->state = ST_COMPLETED;
    a->audio_pause = 1;
    emit_event("state completed");
    emit_event("event ended");
    emit_event("progress position=%.0f duration=%.0f", a->pos_base, a->duration_ms);
    if (a->loop) {
        a->pos_base = 0;
        a->video_idx = 0;
        a->audio_next = 0;
        a->hw_clock_valid = 0;
        a->play_t0 = now_mono();
        a->state = ST_PLAYING;
        a->audio_pause = 0;
        a->need_redraw = 1;
    }
}

static void seek_to(App *a, double ms)
{
    if (ms < 0) ms = 0;
    if (a->duration_ms > 0 && ms > a->duration_ms) ms = a->duration_ms;
    a->pos_base = ms;
    a->play_t0 = now_mono();
    a->hw_clock_valid = 0;
    if (a->has_media && a->M.video.present) {
        uint32_t i = 0;
        while (i + 1 < a->M.video.n && a->M.video.s[i].t * 1000.0 < ms) i++;
        a->video_idx = i;
    }
    if (a->state == ST_COMPLETED && a->duration_ms > ms) a->state = ST_PAUSED;
    emit_progress(a, a->play_t0);
    a->need_redraw = 1;
}

static void handle_command(App *a, char *line)
{
    while (*line == ' ' || *line == '\t') line++;
    char *nl = strpbrk(line, "\r\n");
    if (nl) *nl = '\0';
    if (!*line) return;
    if (!strcmp(line, "play")) {
        if (a->state == ST_PAUSED || a->state == ST_PREPARED || a->state == ST_STOPPED || a->state == ST_COMPLETED)
            start_playback(a, 1);
    } else if (!strcmp(line, "pause")) {
        pause_playback(a);
    } else if (!strcmp(line, "stop")) {
        stop_playback(a, 1);
    } else if (!strcmp(line, "quit") || !strcmp(line, "exit")) {
        a->running = 0;
    } else if (!strncmp(line, "seek", 4)) {
        double ms = atof(line + 4);
        seek_to(a, ms);
    } else if (!strncmp(line, "volume", 6)) {
        float l = 1.0f, r = 1.0f;
        if (sscanf(line + 6, "%f %f", &l, &r) >= 1) {
            if (l < 0) l = 0; if (l > 1) l = 1;
            if (r < 0) r = 0; if (r > 1) r = 1;
            a->volume_permille = (int)((l + r) * 500.0f + 0.5f);
            if (a->has_hw) audio_volume_apply(a);
        }
    } else if (!strncmp(line, "loop", 4)) {
        a->loop = atoi(line + 4) != 0;
    }
}

static void process_stdin(App *a)
{
    char buf[512];
    ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
    if (n <= 0) {
        if (n == 0) a->running = 0;
        return;
    }
    for (ssize_t i = 0; i < n; i++) {
        char c = buf[i];
        if (c == '\n') {
            a->inbuf[a->inlen] = '\0';
            handle_command(a, a->inbuf);
            a->inlen = 0;
            if (!a->running) return;
        } else if (a->inlen + 1 < sizeof a->inbuf) {
            a->inbuf[a->inlen++] = c;
        }
    }
}

/* ---- source open ---- */
static int run_downloader(char *const argv[], const char *out)
{
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDOUT_FILENO); dup2(devnull, STDERR_FILENO); close(devnull); }
        execvp(argv[0], argv);
        _exit(127);
    }
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) return -1;
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) return -1;
    struct stat sb;
    if (stat(out, &sb) != 0 || sb.st_size <= 0) return -1;
    return 0;
}

static int download_url(App *a, const char *url)
{
    char out[PATH_MAX];
    snprintf(out, sizeof out, "/tmp/mediaplayer-%d.mp4", (int)getpid());
    char *curl[] = { "curl", "-L", "-s", "-S", "-o", out, (char *)url, NULL };
    if (run_downloader(curl, out) == 0) {
        snprintf(a->path, sizeof a->path, "%s", out);
        a->downloaded = 1;
        return 0;
    }
    unlink(out);
    char *wget[] = { "wget", "-q", "-O", out, (char *)url, NULL };
    if (run_downloader(wget, out) == 0) {
        snprintf(a->path, sizeof a->path, "%s", out);
        a->downloaded = 1;
        return 0;
    }
    unlink(out);
    return -1;
}

static int hw_present(void)
{
    return access("/dev/adsp/VIDEOTASK", R_OK | W_OK) == 0 ||
           access("/dev/VIDEOTASK", R_OK | W_OK) == 0;
}

static void open_source(App *a)
{
    if (a->source[0] == '\0') {
        a->state = ST_IDLE;
        return;
    }
    if (!strncasecmp(a->source, "http://", 7) ||
        !strncasecmp(a->source, "https://", 8)) {
        if (download_url(a, a->source) != 0) {
            set_err(a, "cannot download %s", a->source);
            a->state = ST_ERROR;
            emit_event("event error code=1 message=%s", a->errmsg);
            return;
        }
    } else {
        const char *p = a->source;
        if (!strncmp(p, "file://", 7)) p += 7;
        snprintf(a->path, sizeof a->path, "%s", p);
    }

    if (mp4_open(&a->M, a->path) == 0) {
        a->has_media = 1;
        a->duration_ms = a->M.duration * 1000.0;
        a->width = a->M.video.width;
        a->height = a->M.video.height;
        if (a->duration_ms <= 0) a->duration_ms = 1;
        if (hw_present()) {
            a->vd = vdec_open();
            if (a->vd) {
                int ok = 1;
                for (int i = 0; i < a->M.video.nsps && ok; i++)
                    if (vdec_nal(a->vd, a->M.video.sps[i], a->M.video.sps_len[i], NULL) < 0) ok = 0;
                for (int i = 0; i < a->M.video.npps && ok; i++)
                    if (vdec_nal(a->vd, a->M.video.pps[i], a->M.video.pps_len[i], NULL) < 0) ok = 0;
                if (ok) a->has_hw = 1;
                else { vdec_close(a->vd); a->vd = NULL; }
            }
        }
        if (!a->has_hw)
            set_err(a, "MSM72xx ADSP/MDP unavailable (UI fallback)");
    } else {
        set_err(a, "cannot open media (need MP4 H.264 Baseline + MP3)");
        a->has_media = 0;
        a->state = ST_ERROR;
        emit_event("event error code=1 message=%s", a->errmsg);
        return;
    }

    emit_event("event prepared duration=%.0f width=%d height=%d",
               a->duration_ms, a->width, a->height);
    a->pos_base = a->start_ms;
    a->state = ST_PREPARED;
    if (a->start_ms > 0) seek_to(a, a->start_ms);
    if (!a->paused_flag) start_playback(a, 1);
    else emit_event("state paused");
    a->need_redraw = 1;
}

/* ---- video decode tick ---- */
static void decode_video_sample(App *a, uint32_t idx)
{
    struct mp4_sample *s = &a->M.video.s[idx];
    if (s->size > a->sample_cap) {
        size_t ncap = (size_t)s->size * 2 + 4096;
        uint8_t *nb = realloc(a->sample_buf, ncap);
        if (!nb) return;
        a->sample_buf = nb;
        a->sample_cap = ncap;
    }
    pthread_mutex_lock(&a->mp4_lock);
    int rr = mp4_read(&a->M, &a->M.video, idx, a->sample_buf);
    pthread_mutex_unlock(&a->mp4_lock);
    if (rr) return;
    int got = 0;
    struct vdec_frame fr;
    memset(&fr, 0, sizeof fr);
    uint32_t o = 0, sz = s->size;
    int nls = a->M.video.nal_len_size;
    while (o + (uint32_t)nls <= sz) {
        uint32_t l = 0;
        for (int k = 0; k < nls; k++) l = (l << 8) | a->sample_buf[o + k];
        o += (uint32_t)nls;
        if (l > sz - o) break;
        int r = vdec_nal(a->vd, a->sample_buf + o, l, &fr);
        o += l;
        if (r < 0) { a->has_hw = 0; set_err(a, "ADSP decode error"); break; }
        if (r == 1) got = 1;
    }
    if (got) {
        if (fr.width != a->rgb_w || fr.height != a->rgb_h) {
            uint8_t *nr = realloc(a->rgb, (size_t)fr.width * fr.height * 3);
            if (!nr) return;
            a->rgb = nr;
            a->rgb_w = fr.width;
            a->rgb_h = fr.height;
        }
        if (a->rgb) {
            nv21_to_rgb(fr.data, fr.width, fr.height, a->rgb);
            a->have_frame = 1;
            a->need_redraw = 1;
        }
    }
}

static void playback_tick(App *a)
{
    double now = now_mono();
    if (a->state != ST_PLAYING || !a->has_media) return;
    double pos = current_pos_ms(a);
    if (a->has_hw) {
        a->last_hw_wall = now;
        a->last_hw_pos_ms = (uint32_t)pos;
        a->hw_clock_valid = 1;
        if (a->M.video.present) {
            uint32_t guard = 0;
            while (a->video_idx < a->M.video.n && guard++ < 200) {
                double ft = a->M.video.s[a->video_idx].t * 1000.0;
                if (ft > pos + 35.0) break;
                decode_video_sample(a, a->video_idx);
                a->video_idx++;
                if (!a->has_hw) break;
            }
        }
    }
    if (a->duration_ms > 0 && pos >= a->duration_ms - 20.0)
        finish_playback(a);
    if (now - a->last_progress_emit >= 0.5) {
        emit_progress(a, now);
    }
}

/* ---- X11 presentation ---- */
static int effective_rotation(App *a)
{
    if (a->rotate >= 0) return a->rotate % 360;
    if (a->rgb_w > a->rgb_h && a->h > a->w) return 90;
    return 0;
}

static void compose_frame(App *a)
{
    if (!a->img) return;
    int bpp = a->img->bits_per_pixel / 8;
    /* black background */
    memset(a->img->data, 0, (size_t)a->img->bytes_per_line * a->h);
    if (!a->have_frame || !a->rgb || a->rgb_w <= 0 || a->rgb_h <= 0) return;
    struct Pack pk;
    pack_init(&pk, a);
    int vw = a->rgb_w, vh = a->rgb_h;
    int rot = effective_rotation(a);
    int dw = (rot == 90 || rot == 270) ? vh : vw;
    int dh = (rot == 90 || rot == 270) ? vw : vh;
    if (dw <= 0 || dh <= 0) return;
    int outw = a->w, outh = (int)((long long)a->w * dh / dw);
    if (outh > a->h) { outh = a->h; outw = (int)((long long)a->h * dw / dh); }
    int x0 = (a->w - outw) / 2, y0 = (a->h - outh) / 2;
    if (outw <= 0 || outh <= 0) return;
    for (int ty = 0; ty < outh; ty++) {
        int sy_rot = (int)((long long)ty * dh / outh);
        unsigned char *row = (unsigned char *)a->img->data +
                             (size_t)(y0 + ty) * a->img->bytes_per_line + (size_t)x0 * bpp;
        for (int tx = 0; tx < outw; tx++) {
            int sx_rot = (int)((long long)tx * dw / outw);
            int sx, sy;
            switch (rot) {
            case 90:  sx = sy_rot; sy = vh - 1 - sx_rot; break;
            case 180: sx = vw - 1 - sx_rot; sy = vh - 1 - sy_rot; break;
            case 270: sx = vw - 1 - sy_rot; sy = sx_rot; break;
            default:  sx = sx_rot; sy = sy_rot; break;
            }
            const uint8_t *src = a->rgb + ((size_t)sy * vw + sx) * 3;
            unsigned long px = pack_fast(&pk, src[0], src[1], src[2]);
            if (bpp == 4) {
                ((uint32_t *)row)[tx] = (uint32_t)px;
            } else if (bpp == 3) {
                row[tx * 3 + 0] = (unsigned char)(px & 0xff);
                row[tx * 3 + 1] = (unsigned char)((px >> 8) & 0xff);
                row[tx * 3 + 2] = (unsigned char)((px >> 16) & 0xff);
            } else if (bpp == 2) {
                ((uint16_t *)row)[tx] = (uint16_t)px;
            }
        }
    }
}

static void battery_text(char *out, size_t cap)
{
    static const char *paths[] = {
        "/sys/class/power_supply/battery/capacity",
        "/sys/class/power_supply/BAT0/capacity",
        "/sys/class/power_supply/BAT1/capacity"
    };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        FILE *f = fopen(paths[i], "r");
        if (!f) continue;
        int v = -1;
        if (fscanf(f, "%d", &v) == 1 && v >= 0 && v <= 100) {
            snprintf(out, cap, "%d%%", v);
            fclose(f);
            return;
        }
        fclose(f);
    }
    snprintf(out, cap, "--%%");
}

static void draw_text_clip(App *a, XftDraw *d, XftFont *font, UiColor *col,
                           int x, int y, int maxw, const char *s)
{
    if (!font || !s || !*s || maxw <= 0) return;
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", s);
    int len = (int)strlen(tmp);
    while (len > 1) {
        XGlyphInfo gi;
        XftTextExtentsUtf8(a->dpy, font, (const FcChar8 *)tmp, len, &gi);
        if ((int)gi.xOff <= maxw) break;
        tmp[--len] = '\0';
    }
    XftDrawStringUtf8(d, &col->xft, font, x, y, (const FcChar8 *)tmp, len);
}

static void redraw(App *a)
{
    if (!a->dpy || !a->win) return;
    compose_frame(a);
    if (a->img)
        XPutImage(a->dpy, a->win, a->gc, a->img, 0, 0, 0, 0,
                  (unsigned)a->w, (unsigned)a->h);
    if (!a->have_frame) {
        int cy = a->h / 2;
        const char *title = a->title[0] ? a->title : "MediaPlayer";
        if (a->f_title) {
            XGlyphInfo gi;
            XftTextExtentsUtf8(a->dpy, a->f_title, (const FcChar8 *)title,
                               (int)strlen(title), &gi);
            draw_text_clip(a, a->xft, a->f_title, &a->c_text,
                           (a->w - gi.xOff) / 2, cy - 18, a->w - 16, title);
        }
        if (a->f_small) {
            const char *line2 = a->errmsg[0] ? a->errmsg :
                (a->has_hw ? "Loading video..." :
                 a->state == ST_PLAYING ? "Playing" :
                 a->state == ST_PAUSED ? "Paused" :
                 a->state == ST_PREPARED ? "Prepared" : "Space: play/pause");
            XGlyphInfo gi;
            XftTextExtentsUtf8(a->dpy, a->f_small, (const FcChar8 *)line2,
                               (int)strlen(line2), &gi);
            draw_text_clip(a, a->xft, a->f_small, &a->c_muted,
                           (a->w - gi.xOff) / 2, cy + 8, a->w - 16, line2);
            const char *hint = "Space: play/pause   Left/Right: seek";
            XftTextExtentsUtf8(a->dpy, a->f_small, (const FcChar8 *)hint,
                               (int)strlen(hint), &gi);
            draw_text_clip(a, a->xft, a->f_small, &a->c_muted,
                           (a->w - gi.xOff) / 2, cy + 28, a->w - 16, hint);
        }
    }
    XFlush(a->dpy);
}

static void recreate_image(App *a)
{
    if (a->img) {
        if (a->img->data) free(a->img->data);
        a->img->data = NULL;
        XDestroyImage(a->img);
        a->img = NULL;
    }
    if (a->w <= 0 || a->h <= 0) return;
    int bpp = (a->depth + 7) / 8;
    if (bpp < 2) bpp = 2;
    size_t sz = (size_t)a->w * (size_t)a->h * (size_t)bpp;
    unsigned char *data = calloc(1, sz);
    if (!data) return;
    a->img = XCreateImage(a->dpy, a->visual, (unsigned)a->depth, ZPixmap, 0,
                          (char *)data, (unsigned)a->w, (unsigned)a->h, 32, 0);
    if (!a->img) { free(data); return; }
    a->need_redraw = 1;
}

static void handle_key(App *a, XKeyEvent *ev)
{
    KeySym ks = XLookupKeysym(ev, 0);
    switch (ks) {
    case XK_space:
    case XK_Return:
    case XK_KP_Enter:
    case XK_p:
        if (a->state == ST_PLAYING) pause_playback(a);
        else start_playback(a, 1);
        break;
    case XK_Left:
        seek_to(a, current_pos_ms(a) - 5000.0);
        break;
    case XK_Right:
        seek_to(a, current_pos_ms(a) + 5000.0);
        break;
    case XK_q:
    case XK_Escape:
        a->running = 0;
        break;
    default:
        break;
    }
}

static void handle_button_press(App *a, XButtonEvent *ev)
{
    /* Fullscreen chrome reveal (double tap) is handled by ThymeWM. */
    (void)a;
    (void)ev;
}

/* ---- direct shared-memory surface (no X server) ---- */
static unsigned short rgb565(unsigned r, unsigned g, unsigned b)
{
    return (unsigned short)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static unsigned short hex565(unsigned rgb)
{
    return rgb565((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff);
}

static void direct_put_pixel(App *a, int x, int y, unsigned short c)
{
    if (!a->direct_pixels || x < 0 || y < 0 ||
        x >= a->direct_w || y >= a->direct_h) return;
    a->direct_pixels[(size_t)y * a->direct_w + x] = c;
}

static void direct_draw_text(App *a, const char *s, int y, int scale,
                             unsigned short color)
{
    if (!a || !s || scale < 1 || !a->direct_pixels) return;
    int len = (int)strlen(s);
    int cw = 8 * scale, ch = 14 * scale;
    int max_cols = (a->direct_w - 8) / cw;
    if (max_cols < 1) return;
    if (len > max_cols) len = max_cols;
    int x = (a->direct_w - len * cw) / 2;
    if (x < 4) x = 4;
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 32 || c > 126) c = '?';
        const unsigned char *g = mp_font8x14[c - 32];
        for (int gy = 0; gy < 14; gy++) {
            unsigned char row = g[gy];
            for (int gx = 0; gx < 8; gx++) {
                if (!(row & (1 << (7 - gx)))) continue;
                for (int sy = 0; sy < scale; sy++) {
                    for (int sx = 0; sx < scale; sx++) {
                        direct_put_pixel(a, x + i * cw + gx * scale + sx,
                                         y + gy * scale + sy, color);
                    }
                }
            }
        }
    }
}

static void direct_redraw(App *a)
{
    if (!a || !a->direct_pixels) return;
    size_t bytes = (size_t)a->direct_w * (size_t)a->direct_h * 2U;
    memset(a->direct_pixels, 0, bytes);
    int vw = a->rgb_w, vh = a->rgb_h;
    if (a->have_frame && a->rgb && vw > 0 && vh > 0) {
        int rot = effective_rotation(a);
        int dw = (rot == 90 || rot == 270) ? vh : vw;
        int dh = (rot == 90 || rot == 270) ? vw : vh;
        int outw = a->direct_w;
        int outh = (int)((long long)a->direct_w * dh / dw);
        if (outh > a->direct_h) {
            outh = a->direct_h;
            outw = (int)((long long)a->direct_h * dw / dh);
        }
        int x0 = (a->direct_w - outw) / 2, y0 = (a->direct_h - outh) / 2;
        if (outw > 0 && outh > 0) {
            for (int ty = 0; ty < outh; ty++) {
                int sy_rot = (int)((long long)ty * dh / outh);
                for (int tx = 0; tx < outw; tx++) {
                    int sx_rot = (int)((long long)tx * dw / outw);
                    int sx, sy;
                    switch (rot) {
                    case 90:  sx = sy_rot; sy = vh - 1 - sx_rot; break;
                    case 180: sx = vw - 1 - sx_rot; sy = vh - 1 - sy_rot; break;
                    case 270: sx = vw - 1 - sy_rot; sy = sx_rot; break;
                    default:  sx = sx_rot; sy = sy_rot; break;
                    }
                    const uint8_t *src = a->rgb + ((size_t)sy * vw + sx) * 3;
                    direct_put_pixel(a, x0 + tx, y0 + ty,
                                     rgb565(src[0], src[1], src[2]));
                }
            }
        }
    } else {
        int cy = a->direct_h / 2;
        const char *title = a->title[0] ? a->title : "MediaPlayer";
        direct_draw_text(a, title, cy - 28, 2, hex565(COL_TEXT));
        const char *line2 = a->errmsg[0] ? a->errmsg :
            (a->has_hw ? "Loading video..." :
             a->state == ST_PLAYING ? "Playing" :
             a->state == ST_PAUSED ? "Paused" :
             a->state == ST_PREPARED ? "Prepared" : "Space: play/pause");
        direct_draw_text(a, line2, cy + 8, 1, hex565(COL_MUTED));
        direct_draw_text(a, "Space: play/pause   Left/Right: seek", cy + 28, 1,
                         hex565(COL_MUTED));
    }
    if (a->duration_ms > 0.0) {
        double pos = (a->state == ST_PLAYING) ? current_pos_ms(a) : a->pos_base;
        if (pos < 0) pos = 0;
        if (pos > a->duration_ms) pos = a->duration_ms;
        int bw = (int)((long long)a->direct_w * (long long)pos /
                       (long long)a->duration_ms);
        int y = a->direct_h - 4;
        for (int x = 0; x < a->direct_w; x++)
            for (int k = 0; k < 4; k++)
                direct_put_pixel(a, x, y + k, x < bw ? hex565(COL_ACCENT)
                                                     : hex565(COL_BAR));
    }
    __sync_synchronize();
    if (a->direct_hdr) {
        a->direct_hdr->frame_seq++;
        __sync_synchronize();
    }
}

static void direct_player_key(App *a, int code)
{
    switch (code) {
    case 57: /* KEY_SPACE */
    case 28: /* KEY_ENTER */
    case 96: /* KEY_KPENTER */
    case 25: /* KEY_P */
        if (a->state == ST_PLAYING) pause_playback(a);
        else start_playback(a, 1);
        break;
    case 105: /* KEY_LEFT */
        seek_to(a, current_pos_ms(a) - 5000.0);
        break;
    case 106: /* KEY_RIGHT */
        seek_to(a, current_pos_ms(a) + 5000.0);
        break;
    case 16: /* KEY_Q */
    case 1:  /* KEY_ESC */
        a->running = 0;
        break;
    default:
        break;
    }
}

static void direct_poll_input(App *a)
{
    if (!a->direct_hdr) return;
    __sync_synchronize();
    if (a->direct_hdr->close_request) {
        a->running = 0;
        return;
    }
    uint32_t tail = a->direct_hdr->in_tail;
    uint32_t head = a->direct_hdr->in_head;
    while (tail != head) {
        thyme_surf_event_t ev = a->direct_hdr->in_ring[tail % THYME_SURFACE_RING];
        tail++;
        a->direct_hdr->in_tail = tail;
        __sync_synchronize();
        if (ev.type == THYME_SURF_EV_KEY_DOWN && ev.key > 0)
            direct_player_key(a, (int)ev.key);
        if (!a->running) break;
    }
}

/* Returns 1 if direct surface opened, 0 if not requested, -1 on error. */
static int direct_init(App *a)
{
    const char *path = getenv("THYMEWM_MEDIA_SURFACE");
    if (!path || !path[0]) return 0;
    int w = 320, h = 480;
    const char *e = getenv("THYMEWM_SCREEN_WIDTH");
    if (e && atoi(e) > 0) w = atoi(e);
    e = getenv("THYMEWM_SCREEN_HEIGHT");
    if (e && atoi(e) > 0) h = atoi(e);
    if (w < 64 || h < 64) { w = 320; h = 480; }
    size_t size = THYME_SURFACE_PIXELS_OFFSET + (size_t)w * (size_t)h * 2U;
    int fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0600);
    if (fd < 0) {
        fprintf(stderr, "mediaplayer: cannot create media surface %s: %s\n",
                path, strerror(errno));
        return -1;
    }
    if (ftruncate(fd, (off_t)size) != 0) {
        fprintf(stderr, "mediaplayer: cannot size media surface %s: %s\n",
                path, strerror(errno));
        close(fd);
        unlink(path);
        return -1;
    }
    uint8_t *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        fprintf(stderr, "mediaplayer: cannot map media surface %s: %s\n",
                path, strerror(errno));
        close(fd);
        unlink(path);
        return -1;
    }
    memset(map, 0, size);
    thyme_surf_header_t *hdr = (thyme_surf_header_t *)map;
    hdr->magic = THYME_SURFACE_MAGIC;
    hdr->version = THYME_SURFACE_VERSION;
    hdr->width = (uint32_t)w;
    hdr->height = (uint32_t)h;
    hdr->stride = (uint32_t)(w * 2);
    hdr->format = THYME_SURFACE_FORMAT_RGB565;
    hdr->owner_pid = (uint32_t)getpid();
    __sync_synchronize();
    a->direct_ui = 1;
    a->headless = 1;
    a->direct_fd = fd;
    a->direct_map = map;
    a->direct_size = size;
    a->direct_hdr = hdr;
    a->direct_pixels = (uint16_t *)(map + THYME_SURFACE_PIXELS_OFFSET);
    a->direct_w = w;
    a->direct_h = h;
    a->w = w;
    a->h = h;
    a->need_redraw = 1;
    snprintf(a->direct_path, sizeof(a->direct_path), "%s", path);
    return 1;
}

/* ---- startup / main ---- */
static void usage(FILE *o, const char *p)
{
    fprintf(o,
        "usage: %s [--source MEDIA] [--title TEXT] [--start-ms N]\n"
        "          [--paused] [--rotate DEG] [--ipc] [--fullscreen]\n"
        "          [--headless]\n"
        "Full-screen BL-mobile media player (ThymeWM reveals chrome on double tap).\n",
        p);
}

int main(int argc, char **argv)
{
    App a;
    memset(&a, 0, sizeof a);
    a.rotate = -1;
    a.volume_permille = 1000;
    a.audio_afd = -1;
    a.state = ST_IDLE;
    pthread_mutex_init(&a.mp4_lock, NULL);

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage(stdout, argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "--ipc")) {
            a.ipc = 1;
        } else if (!strcmp(argv[i], "--headless")) {
            a.headless = 1;
        } else if (!strcmp(argv[i], "--paused")) {
            a.paused_flag = 1;
        } else if (!strcmp(argv[i], "--fullscreen")) {
            /* default */
        } else if (!strcmp(argv[i], "--source") && i + 1 < argc) {
            snprintf(a.source, sizeof a.source, "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--title") && i + 1 < argc) {
            snprintf(a.title, sizeof a.title, "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--start-ms") && i + 1 < argc) {
            a.start_ms = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--rotate") && i + 1 < argc) {
            a.rotate = atoi(argv[++i]);
            if (a.rotate < 0) a.rotate = 0;
        } else if (argv[i][0] != '-' && a.source[0] == '\0') {
            snprintf(a.source, sizeof a.source, "%s", argv[i]);
        } else {
            fprintf(stderr, "mediaplayer: unknown option %s\n", argv[i]);
            usage(stderr, argv[0]);
            return 2;
        }
    }
    if (a.title[0] == '\0' && a.source[0]) {
        const char *slash = strrchr(a.source, '/');
        snprintf(a.title, sizeof a.title, "%s", slash && slash[1] ? slash + 1 : a.source);
    }

    if (a.headless) {
        a.w = 320;
        a.h = 480;
    } else if (direct_init(&a) == 1) {
        /* direct LVGL shared surface; a.headless is set */
    } else if (a.headless) {
        a.w = 320;
        a.h = 480;
    } else {
        a.dpy = XOpenDisplay(NULL);
        if (!a.dpy) {
            fprintf(stderr, "mediaplayer: cannot open X display; continuing headless\n");
            a.headless = 1;
            a.w = 320;
            a.h = 480;
        } else {
        a.screen = DefaultScreen(a.dpy);
        a.visual = DefaultVisual(a.dpy, a.screen);
        a.depth = DefaultDepth(a.dpy, a.screen);
        a.cmap = DefaultColormap(a.dpy, a.screen);
        visual_shifts(&a);
        a.w = DisplayWidth(a.dpy, a.screen);
        a.h = DisplayHeight(a.dpy, a.screen);
        }
    }

    Atom wm_del = None;
    if (!a.headless) {
        color_init(&a, &a.c_bg, COL_BG);
        color_init(&a, &a.c_bar, COL_BAR);
        color_init(&a, &a.c_border, COL_BORDER);
        color_init(&a, &a.c_text, COL_TEXT);
        color_init(&a, &a.c_muted, COL_MUTED);
        color_init(&a, &a.c_accent, COL_ACCENT);
        color_init(&a, &a.c_green, COL_GREEN);

        a.win = XCreateSimpleWindow(a.dpy, RootWindow(a.dpy, a.screen),
                                    0, 0, (unsigned)a.w, (unsigned)a.h, 0,
                                    a.c_bg.pixel, a.c_bg.pixel);
        a.gc = XCreateGC(a.dpy, a.win, 0, NULL);
        a.f_title = open_font(&a, "DejaVu Sans:pixelsize=12:bold",
                              "DejaVu Sans:pixelsize=12");
        a.f_small = open_font(&a, "DejaVu Sans:pixelsize=10",
                              "DejaVu Sans:pixelsize=10");
        a.xft = XftDrawCreate(a.dpy, a.win, a.visual, a.cmap);

        XStoreName(a.dpy, a.win, "MediaPlayer");
        XClassHint ch;
        ch.res_name = "mediaplayer";
        ch.res_class = "BlMediaPlayer";
        XSetClassHint(a.dpy, a.win, &ch);
        Atom net_wm_name = XInternAtom(a.dpy, "_NET_WM_NAME", False);
        Atom utf8 = XInternAtom(a.dpy, "UTF8_STRING", False);
        XChangeProperty(a.dpy, a.win, net_wm_name, utf8, 8, PropModeReplace,
                        (unsigned char *)"MediaPlayer", 11);
        wm_del = XInternAtom(a.dpy, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(a.dpy, a.win, &wm_del, 1);
        /* Ask ThymeWM/Xorg for fullscreen, no decorations. */
        Atom state = XInternAtom(a.dpy, "_NET_WM_STATE", False);
        Atom fs = XInternAtom(a.dpy, "_NET_WM_STATE_FULLSCREEN", False);
        XChangeProperty(a.dpy, a.win, state, XA_ATOM, 32, PropModeReplace,
                        (unsigned char *)&fs, 1);
        Atom motif = XInternAtom(a.dpy, "_MOTIF_WM_HINTS", False);
        long hints[5] = { 2, 0, 0, 0, 0 };
        XChangeProperty(a.dpy, a.win, motif, motif, 32, PropModeReplace,
                        (unsigned char *)hints, 5);
        XSelectInput(a.dpy, a.win,
                     ExposureMask | StructureNotifyMask | KeyPressMask |
                     ButtonPressMask | ButtonReleaseMask);
        XMapWindow(a.dpy, a.win);
        recreate_image(&a);
    }

    open_source(&a);
    a.running = 1;

    while (a.running) {
        if (a.direct_ui) direct_poll_input(&a);
        if (a.dpy) {
            XEvent ev;
            while (XPending(a.dpy)) {
                XNextEvent(a.dpy, &ev);
                switch (ev.type) {
                case Expose:
                    if (ev.xexpose.count == 0) a.need_redraw = 1;
                    break;
                case ConfigureNotify:
                    if (ev.xconfigure.width != a.w || ev.xconfigure.height != a.h) {
                        a.w = ev.xconfigure.width;
                        a.h = ev.xconfigure.height;
                        recreate_image(&a);
                    }
                    a.need_redraw = 1;
                    break;
                case KeyPress:
                    handle_key(&a, &ev.xkey);
                    break;
                case ButtonPress:
                    handle_button_press(&a, &ev.xbutton);
                    break;
                case ClientMessage:
                    if ((Atom)ev.xclient.data.l[0] == wm_del)
                        a.running = 0;
                    break;
                default:
                    break;
                }
            }
        }

        playback_tick(&a);
        if (a.direct_ui && a.state == ST_PLAYING) {
            double nd = now_mono();
            if (nd - a.last_direct_draw >= 0.1) a.need_redraw = 1;
        }
        if (a.headless && !a.ipc &&
            (a.state == ST_COMPLETED || a.state == ST_ERROR))
            a.running = 0;

        if (a.need_redraw && (a.dpy || a.direct_ui)) {
            a.need_redraw = 0;
            if (a.dpy) redraw(&a);
            else if (a.direct_ui) {
                direct_redraw(&a);
                a.last_direct_draw = now_mono();
            }
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        int maxfd = -1;
        int xfd = -1;
        if (a.dpy) {
            xfd = ConnectionNumber(a.dpy);
            FD_SET(xfd, &rfds);
            maxfd = xfd;
        }
        if (a.ipc) {
            FD_SET(STDIN_FILENO, &rfds);
            if (STDIN_FILENO > maxfd) maxfd = STDIN_FILENO;
        }
        if (maxfd < 0) {
            usleep(20000);
            continue;
        }
        int timeout_ms = (a.state == ST_PLAYING) ? 40 : 250;
        struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
        int r = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        if (r > 0 && a.ipc && FD_ISSET(STDIN_FILENO, &rfds))
            process_stdin(&a);
    }

    audio_stop_thread(&a);
    if (a.direct_hdr) {
        a.direct_hdr->close_request = 1;
        __sync_synchronize();
    }
    if (a.direct_path[0]) unlink(a.direct_path);
    if (a.direct_map && a.direct_map != MAP_FAILED)
        munmap(a.direct_map, a.direct_size);
    if (a.direct_fd >= 0) close(a.direct_fd);
    if (a.vd) vdec_close(a.vd);
    if (a.has_media) mp4_close(&a.M);
    if (a.downloaded && a.path[0]) unlink(a.path);
    if (a.rgb) free(a.rgb);
    if (a.sample_buf) free(a.sample_buf);
    if (a.img) {
        if (a.img->data) free(a.img->data);
        a.img->data = NULL;
        XDestroyImage(a.img);
    }
    if (a.dpy) {
        if (a.xft) XftDrawDestroy(a.xft);
        if (a.f_title) XftFontClose(a.dpy, a.f_title);
        if (a.f_small) XftFontClose(a.dpy, a.f_small);
        color_free(&a, &a.c_bg); color_free(&a, &a.c_bar);
        color_free(&a, &a.c_border); color_free(&a, &a.c_text);
        color_free(&a, &a.c_muted); color_free(&a, &a.c_accent);
        color_free(&a, &a.c_green);
        if (a.gc) XFreeGC(a.dpy, a.gc);
        if (a.win) XDestroyWindow(a.dpy, a.win);
        XCloseDisplay(a.dpy);
    }
    return 0;
}
