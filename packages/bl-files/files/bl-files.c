/* bl-files — touch-friendly X11 file manager for blmobile.
 *
 * Pure Xlib/Xft (same stack as bl-music): static, no toolkit dependencies,
 * runs under Xorg/Xvfb/Xfbdev and ThymeWM's X11 handoff. Browse directories
 * with touch drag scrolling and tap-to-open; home/up/refresh/hidden buttons
 * in the bottom bar. Files open through xdg-open if available, else built-in
 * handlers for MP3/HTML/images/text.
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xft/Xft.h>
#include <X11/extensions/Xrender.h>
#include <X11/keysym.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- palette (Thyme dark theme) ---- */
#define COL_BG      0x0d1014
#define COL_PANEL   0x1b232c
#define COL_PANEL2  0x151c24
#define COL_BORDER  0x33404d
#define COL_TEXT    0xe6edf3
#define COL_MUTED   0x93a4b5
#define COL_ACCENT  0x33b5e5
#define COL_GREEN   0x8ee6a8
#define COL_TRACK   0x25313d
#define COL_FOLDER  0xf2c14e

#define MAX_ENTRIES 2000

typedef struct {
	const char *path;
	char name[256];
	int is_dir;
	unsigned long long size;
} Entry;

typedef struct {
	XftColor xft;
	unsigned long pixel;
} UiColor;

enum { PK_NONE = 0, PK_LIST, PK_HOME, PK_UP, PK_REFRESH, PK_HIDDEN };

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

	XftFont *f_hdr, *f_title, *f_row, *f_body, *f_small;
	UiColor c_bg, c_panel, c_panel2, c_border, c_text, c_muted;
	UiColor c_accent, c_green, c_track, c_folder;

	char cwd[PATH_MAX];
	Entry *entries;
	int nentries, cap;
	int sel;
	int scroll;
	int show_hidden;
	char msg[160];

	int press_kind;
	int press_y;
	int press_scroll;
	int drag_moved;
	int drag_row;
} App;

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

/* ---- directory handling ---- */
static void clear_entries(App *a)
{
	for (int i = 0; i < a->nentries; i++)
		free((char *)a->entries[i].path);
	a->nentries = 0;
	a->sel = 0;
	a->scroll = 0;
}

static void add_entry(App *a, const char *path, const char *name,
		      int is_dir, unsigned long long size)
{
	if (a->nentries >= MAX_ENTRIES) return;
	if (a->nentries == a->cap) {
		int nc = a->cap ? a->cap * 2 : 64;
		Entry *ne = realloc(a->entries, (size_t)nc * sizeof *ne);
		if (!ne) return;
		a->entries = ne;
		a->cap = nc;
	}
	Entry *e = &a->entries[a->nentries];
	memset(e, 0, sizeof *e);
	e->path = strdup(path);
	if (!e->path) return;
	snprintf(e->name, sizeof e->name, "%s", name);
	e->is_dir = is_dir;
	e->size = size;
	a->nentries++;
}

static int entry_cmp(const void *pa, const void *pb)
{
	const Entry *a = pa, *b = pb;
	if (a->is_dir != b->is_dir) return a->is_dir ? -1 : 1;
	int r = strcasecmp(a->name, b->name);
	return r ? r : strcmp(a->name, b->name);
}

static void load_dir(App *a)
{
	DIR *d;
	struct dirent *de;

	clear_entries(a);
	a->msg[0] = '\0';
	d = opendir(a->cwd);
	if (!d) {
		snprintf(a->msg, sizeof a->msg, "Cannot open: %s", strerror(errno));
		a->need_redraw = 1;
		return;
	}
	while ((de = readdir(d)) != NULL) {
		char path[PATH_MAX];
		struct stat st;
		int is_dir;
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
		if (!a->show_hidden && de->d_name[0] == '.') continue;
		if (snprintf(path, sizeof path, "%s/%s",
			     strcmp(a->cwd, "/") ? a->cwd : "", de->d_name)
		    >= (int)sizeof path)
			continue;
		if (stat(path, &st) != 0) continue;
		is_dir = S_ISDIR(st.st_mode);
		add_entry(a, path, de->d_name, is_dir,
			  is_dir ? 0 : (unsigned long long)st.st_size);
	}
	closedir(d);
	if (a->nentries > 1)
		qsort(a->entries, (size_t)a->nentries, sizeof a->entries[0],
		      entry_cmp);
	if (a->sel >= a->nentries) a->sel = a->nentries ? a->nentries - 1 : 0;
	a->need_redraw = 1;
}

static void go_dir(App *a, const char *path)
{
	char resolved[PATH_MAX];
	if (!realpath(path, resolved)) {
		snprintf(a->msg, sizeof a->msg, "Cannot enter %.80s", path);
		a->need_redraw = 1;
		return;
	}
	struct stat st;
	if (stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
		snprintf(a->msg, sizeof a->msg, "Not a folder: %.80s", path);
		a->need_redraw = 1;
		return;
	}
	snprintf(a->cwd, sizeof a->cwd, "%s", resolved);
	load_dir(a);
}

static void go_home(App *a)
{
	const char *home = getenv("HOME");
	if (!home || !*home) home = "/root";
	go_dir(a, home);
}

static void go_up(App *a)
{
	char parent[PATH_MAX];
	char *slash;
	if (strcmp(a->cwd, "/") == 0) return;
	snprintf(parent, sizeof parent, "%s", a->cwd);
	slash = strrchr(parent, '/');
	if (!slash) return;
	if (slash == parent) parent[1] = '\0';
	else *slash = '\0';
	go_dir(a, parent);
}

/* ---- opening files ---- */
static int has_ext(const char *name, const char *ext)
{
	size_t n = strlen(name), e = strlen(ext);
	return n > e && strcasecmp(name + n - e, ext) == 0;
}

static int run_detached(char *const argv[])
{
	pid_t p = fork();
	if (p < 0) return -1;
	if (p == 0) {
		setsid();
		int dn = open("/dev/null", O_RDONLY);
		if (dn >= 0) {
			dup2(dn, STDIN_FILENO);
			close(dn);
		}
		execv(argv[0], argv);
		_exit(127);
	}
	return 0;
}

static int run_capture(char *const argv[], char *out, size_t cap)
{
	int fds[2];
	if (cap > 0) out[0] = '\0';
	if (pipe(fds) != 0) return -1;
	pid_t p = fork();
	if (p < 0) {
		close(fds[0]); close(fds[1]);
		return -1;
	}
	if (p == 0) {
		setsid();
		int dn = open("/dev/null", O_RDONLY);
		if (dn >= 0) { dup2(dn, STDIN_FILENO); close(dn); }
		dup2(fds[1], STDOUT_FILENO);
		dup2(fds[1], STDERR_FILENO);
		close(fds[0]); close(fds[1]);
		execv(argv[0], argv);
		_exit(127);
	}
	close(fds[1]);
	size_t used = 0;
	ssize_t n;
	while ((n = read(fds[0], out + used, cap - 1 - used)) > 0) {
		used += (size_t)n;
		if (used >= cap - 1) break;
	}
	out[used] = '\0';
	close(fds[0]);
	int st = 0;
	while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0) return 0;
	return -1;
}

static const char *find_apk_installer(void)
{
	static const char *const paths[] = {
		"/opt/dalvik/apk-install",
		"/usr/bin/apk-install",
		"/usr/local/bin/apk-install",
		"/opt/dalvik/tools/apk-install"
	};
	for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++)
		if (access(paths[i], X_OK) == 0) return paths[i];
	return NULL;
}

static void install_apk_file(App *a, const char *path)
{
	const char *inst = find_apk_installer();
	if (!inst) {
		snprintf(a->msg, sizeof a->msg, "APK installer not found");
		a->need_redraw = 1;
		return;
	}
	char *av[] = { (char *)inst, (char *)path, NULL };
	char out[512];
	int rc = run_capture(av, out, sizeof out);
	if (rc == 0) {
		char *line = strstr(out, "Installed ");
		char *nl = line ? strchr(line, '\n') : NULL;
		if (nl) *nl = '\0';
		snprintf(a->msg, sizeof a->msg, "%.100s",
			 line ? line : "APK installed");
	} else {
		char *nl = strchr(out, '\n');
		if (nl) *nl = '\0';
		snprintf(a->msg, sizeof a->msg, "Install failed: %.80s",
			 out[0] ? out : "error");
	}
	a->need_redraw = 1;
}

static void open_entry(App *a, int idx)
{
	Entry *e;
	const char *path;
	char url[PATH_MAX + 16];

	if (idx < 0 || idx >= a->nentries) return;
	e = &a->entries[idx];
	path = e->path;
	if (e->is_dir) {
		go_dir(a, path);
		return;
	}
	if (has_ext(e->name, ".apk")) {
		install_apk_file(a, path);
		return;
	}

	/* Prefer xdg-open when a desktop has installed it. */
	if (access("/usr/bin/xdg-open", X_OK) == 0) {
		char *av[] = { "/usr/bin/xdg-open", (char *)path, NULL };
		if (run_detached(av) == 0) {
			snprintf(a->msg, sizeof a->msg, "Opened %.80s", e->name);
			a->need_redraw = 1;
			return;
		}
	}

	if (has_ext(e->name, ".mp3") &&
	    access("/usr/bin/bl-music", X_OK) == 0) {
		char *av[] = { "/usr/bin/bl-music", "--play",
			       (char *)path, NULL };
		if (run_detached(av) == 0) {
			snprintf(a->msg, sizeof a->msg, "Opening in Music");
			a->need_redraw = 1;
			return;
		}
	}

	if ((has_ext(e->name, ".html") || has_ext(e->name, ".htm") ||
	     has_ext(e->name, ".png") || has_ext(e->name, ".jpg") ||
	     has_ext(e->name, ".jpeg") || has_ext(e->name, ".gif") ||
	     has_ext(e->name, ".webp") || has_ext(e->name, ".svg")) &&
	    access("/usr/bin/netsurf", X_OK) == 0) {
		snprintf(url, sizeof url, "file://%s", path);
		char *av[] = { "/usr/bin/netsurf", url, NULL };
		if (run_detached(av) == 0) {
			snprintf(a->msg, sizeof a->msg, "Opening in Browser");
			a->need_redraw = 1;
			return;
		}
	}

	/* Text-ish files: open in xterm with less (or cat fallback). */
	if (has_ext(e->name, ".txt") || has_ext(e->name, ".log") ||
	    has_ext(e->name, ".md") || has_ext(e->name, ".conf") ||
	    has_ext(e->name, ".cfg") || has_ext(e->name, ".json") ||
	    has_ext(e->name, ".sh") || has_ext(e->name, ".c") ||
	    has_ext(e->name, ".h") || has_ext(e->name, ".csv") ||
	    has_ext(e->name, ".ini")) {
		if (access("/usr/bin/xterm", X_OK) == 0) {
			char *av[] = {
				"/usr/bin/xterm", "-e", "sh", "-c",
				"if command -v less >/dev/null 2>&1; "
				"then less \"$1\"; "
				"else cat \"$1\"; printf '\\n[Enter to close]\\n'; "
				"read x; fi",
				"sh", (char *)path, NULL
			};
			if (run_detached(av) == 0) {
				snprintf(a->msg, sizeof a->msg,
					 "Opening %.60s", e->name);
				a->need_redraw = 1;
				return;
			}
		}
	}

	snprintf(a->msg, sizeof a->msg, "No handler for %.70s", e->name);
	a->need_redraw = 1;
}

/* ---- layout ---- */
typedef struct {
	int hdr_h, list_top, list_bot, list_h, bot_y, bot_h, row_h, compact;
} Layout;

static Layout get_layout(const App *a)
{
	Layout L;
	L.compact = (a->h < 390 || a->w > a->h);
	L.hdr_h = L.compact ? 38 : 52;
	L.bot_h = L.compact ? 40 : 46;
	L.row_h = L.compact ? 46 : 52;
	L.list_top = L.hdr_h;
	L.bot_y = a->h - L.bot_h;
	L.list_bot = L.bot_y;
	L.list_h = L.list_bot - L.list_top;
	if (L.list_h < 0) L.list_h = 0;
	return L;
}

static int max_scroll(const App *a, const Layout *L)
{
	int m = a->nentries * L->row_h - L->list_h;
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

/* ---- drawing ---- */
static void set_fg(App *a, const UiColor *c)
{
	XSetForeground(a->dpy, a->gc, c->pixel);
}

static void fill_rect(App *a, int x, int y, int w, int h, const UiColor *c)
{
	if (w <= 0 || h <= 0) return;
	set_fg(a, c);
	XFillRectangle(a->dpy, a->back, a->gc, x, y,
		       (unsigned)w, (unsigned)h);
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

static void draw_text_raw(App *a, XftFont *f, const UiColor *c, int x,
			  int top_y, const char *str)
{
	if (!f || !str || !*str) return;
	int baseline = top_y + f->ascent;
	XftDrawStringUtf8(a->xft, &c->xft, f, x, baseline,
			  (FcChar8 *)str, (int)strlen(str));
}

static int draw_text(App *a, XftFont *f, const UiColor *c, int x, int top_y,
		     int maxw, const char *str)
{
	char tmp[512];
	const char *out = str;
	size_t len;
	int w = 0;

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
		if (ellw > maxw) ellw = 0;
		while (lo < hi) {
			size_t mid = (lo + hi + 1) / 2;
			while (mid > 0 && mid < len &&
			       ((unsigned char)tmp[mid] & 0xc0) == 0x80)
				mid--;
			if (mid == 0 || mid <= lo) break;
			XftTextExtentsUtf8(a->dpy, f, (FcChar8 *)tmp, (int)mid, &pgi);
			if (pgi.xOff + ellw <= maxw) {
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
		} else {
			tmp[best] = '\0';
			len = best;
		}
		out = tmp;
		w = 0;
	}
	if (w == 0) {
		XGlyphInfo gi;
		XftTextExtentsUtf8(a->dpy, f, (FcChar8 *)out, (int)strlen(out), &gi);
		w = gi.xOff;
	}
	draw_text_raw(a, f, c, x, top_y, out);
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

static void fmt_size(char *dst, size_t cap, unsigned long long sz)
{
	if (sz >= 1024ULL * 1024ULL * 1024ULL)
		snprintf(dst, cap, "%.1f GB", (double)sz / (1024.0 * 1024.0 * 1024.0));
	else if (sz >= 1024ULL * 1024ULL)
		snprintf(dst, cap, "%.1f MB", (double)sz / (1024.0 * 1024.0));
	else if (sz >= 1024ULL)
		snprintf(dst, cap, "%.1f KB", (double)sz / 1024.0);
	else
		snprintf(dst, cap, "%llu B", sz);
}

static void draw_entry_icon(App *a, int idx, int x, int cy)
{
	const Entry *e = &a->entries[idx];
	if (e->is_dir) {
		/* folder tab + body */
		fill_rrect(a, x, cy - 10, 13, 7, 2, &a->c_folder);
		fill_rrect(a, x, cy - 6, 24, 16, 3, &a->c_folder);
	} else {
		/* document with folded top-right corner */
		fill_rrect(a, x + 2, cy - 12, 20, 24, 3, &a->c_border);
		fill_rect(a, x + 4, cy - 10, 16, 20, &a->c_panel);
		fill_rect(a, x + 15, cy - 12, 7, 7, &a->c_bg);
		fill_rect(a, x + 7, cy - 2, 10, 1, &a->c_muted);
		fill_rect(a, x + 7, cy + 3, 10, 1, &a->c_muted);
	}
}

static void draw_bottom(App *a, const Layout *L)
{
	static const char *labels[] = { "HOME", "UP", "REFRESH", "HIDDEN" };
	int margin = 8;
	int bw = (a->w - 2 * margin) / 4;
	int y = L->bot_y;

	fill_rect(a, 0, y, a->w, L->bot_h, &a->c_panel2);
	fill_rect(a, 0, y, a->w, 1, &a->c_border);
	for (int i = 0; i < 4; i++) {
		int bx = margin + i * bw;
		int bh = L->compact ? 24 : 28;
		int by = y + (L->bot_h - bh) / 2;
		bool active = (i == 3 && a->show_hidden);
		fill_rrect(a, bx + 2, by, bw - 4, bh, 6,
			   active ? &a->c_accent : &a->c_track);
		draw_text_center_y(a, a->f_small,
				   active ? &a->c_bg : &a->c_text,
				   bx + 4, by, bh, bw - 8, labels[i]);
	}
}

static void redraw(App *a)
{
	Layout L = get_layout(a);
	char buf[256];
	int margin = L.compact ? 10 : 14;

	if (!a->back || a->w <= 0 || a->h <= 0) return;
	XftDrawChange(a->xft, a->back);
	XSetClipMask(a->dpy, a->gc, None);
	XftDrawSetClip(a->xft, NULL);
	fill_rect(a, 0, 0, a->w, a->h, &a->c_bg);

	/* header */
	fill_rect(a, 0, 0, a->w, L.hdr_h, &a->c_panel);
	draw_text(a, a->f_hdr, &a->c_text, margin, L.compact ? 3 : 6,
		  a->w / 2, "Files");
	if (a->nentries >= 0) {
		snprintf(buf, sizeof buf, "%d item%s", a->nentries,
			 a->nentries == 1 ? "" : "s");
		draw_text(a, a->f_small, &a->c_muted,
			  a->w - margin - 80, L.compact ? 6 : 11, 80, buf);
	}
	if (L.compact) {
		draw_text(a, a->f_small, &a->c_muted, margin, 21,
			  a->w - margin * 2,
			  a->msg[0] ? a->msg : a->cwd);
	} else {
		draw_text(a, a->f_small, &a->c_muted, margin, 29,
			  a->w - margin * 2,
			  a->msg[0] ? a->msg : a->cwd);
	}
	fill_rect(a, 0, L.hdr_h - 1, a->w, 1, &a->c_border);

	/* list */
	if (L.list_h > 0) {
		XRectangle clip;
		int row_start = a->scroll / L.row_h;
		int y = L.list_top - (a->scroll % L.row_h);
		int content_h = a->nentries * L.row_h;

		clip.x = 0;
		clip.y = (short)L.list_top;
		clip.width = (unsigned short)a->w;
		clip.height = (unsigned short)L.list_h;
		XSetClipRectangles(a->dpy, a->gc, 0, 0, &clip, 1, YXBanded);
		XftDrawSetClipRectangles(a->xft, 0, 0, &clip, 1);

		if (a->nentries == 0) {
			const char *empty = a->msg[0] ? a->msg : "Empty folder";
			draw_text(a, a->f_body, &a->c_muted, margin,
				  L.list_top + 20, a->w - margin * 2, empty);
			draw_text(a, a->f_small, &a->c_muted, margin,
				  L.list_top + 42, a->w - margin * 2,
				  "Use UP to go back or HOME to return");
		}

		for (int idx = row_start; idx < a->nentries; idx++, y += L.row_h) {
			const Entry *e = &a->entries[idx];
			int is_sel = (idx == a->sel);
			int icon_x = margin;
			int text_x = margin + 32;
			int maxw = a->w - text_x - margin - 8;
			if (y >= L.list_bot) break;
			if (y + L.row_h <= L.list_top) continue;

			if (is_sel) {
				fill_rrect(a, 6, y + 3, a->w - 12,
					   L.row_h - 6, 8, &a->c_panel);
				fill_rect(a, 6, y + 9, 3, L.row_h - 18,
					  &a->c_accent);
			}
			draw_entry_icon(a, idx, icon_x, y + L.row_h / 2);
			draw_text_center_y(a, a->f_row,
					   e->is_dir ? &a->c_text : &a->c_text,
					   text_x, y + 2, L.row_h / 2,
					   maxw, e->name);
			if (e->is_dir) {
				draw_text_center_y(a, a->f_small, &a->c_muted,
						   text_x, y + L.row_h / 2,
						   L.row_h / 2 - 2, maxw, "Folder");
			} else {
				char sz[32];
				fmt_size(sz, sizeof sz, e->size);
				draw_text_center_y(a, a->f_small, &a->c_muted,
						   text_x, y + L.row_h / 2,
						   L.row_h / 2 - 2, maxw, sz);
			}
			if (idx + 1 < a->nentries)
				fill_rect(a, text_x, y + L.row_h - 1,
					  a->w - text_x - margin, 1,
					  &a->c_panel2);
		}

		if (content_h > L.list_h && L.list_h > 8) {
			int track_h = L.list_h - 8;
			int thumb_h = track_h * L.list_h / content_h;
			int maxs = content_h - L.list_h;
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

	draw_bottom(a, &L);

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

/* ---- input ---- */
static int bottom_slot(const App *a, int x)
{
	int margin = 8;
	int bw = (a->w - 2 * margin) / 4;
	if (bw <= 0 || x < margin || x >= margin + bw * 4) return -1;
	return (x - margin) / bw;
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

	if (ev->y >= L.bot_y) {
		int slot = bottom_slot(a, ev->x);
		if (slot == 0) a->press_kind = PK_HOME;
		else if (slot == 1) a->press_kind = PK_UP;
		else if (slot == 2) a->press_kind = PK_REFRESH;
		else if (slot == 3) a->press_kind = PK_HIDDEN;
		return;
	}
	if (ev->y >= L.list_top && ev->y < L.list_bot) {
		int idx = (ev->y - L.list_top + a->scroll) / L.row_h;
		a->press_kind = PK_LIST;
		a->drag_row = (idx >= 0 && idx < a->nentries) ? idx : -1;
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

	(void)ev;
	a->press_kind = PK_NONE;
	a->drag_moved = 0;
	if (kind == PK_NONE) return;
	if (kind == PK_LIST) {
		if (moved) return;
		if (row >= 0 && row < a->nentries) {
			a->sel = row;
			open_entry(a, row);
		}
		return;
	}
	if (kind == PK_HOME) go_home(a);
	else if (kind == PK_UP) go_up(a);
	else if (kind == PK_REFRESH) load_dir(a);
	else if (kind == PK_HIDDEN) {
		a->show_hidden = !a->show_hidden;
		load_dir(a);
	}
}

static void handle_key(App *a, XKeyEvent *ev)
{
	KeySym ks = XLookupKeysym(ev, 0);
	Layout L = get_layout(a);

	switch (ks) {
	case XK_BackSpace:
	case XK_Left:
		go_up(a);
		break;
	case XK_Home:
		go_home(a);
		break;
	case XK_Down:
		if (a->nentries > 0) {
			a->sel = (a->sel + 1) % a->nentries;
			ensure_visible(a, &L, a->sel);
			a->need_redraw = 1;
		}
		break;
	case XK_Up:
		if (a->nentries > 0) {
			a->sel = (a->sel - 1 + a->nentries) % a->nentries;
			ensure_visible(a, &L, a->sel);
			a->need_redraw = 1;
		}
		break;
	case XK_Return:
	case XK_KP_Enter:
		open_entry(a, a->sel);
		break;
	case XK_h:
		a->show_hidden = !a->show_hidden;
		load_dir(a);
		break;
	case XK_r:
		load_dir(a);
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

static XftFont *open_font(App *a, const char *desc, const char *fallback)
{
	XftFont *f = XftFontOpenName(a->dpy, a->screen, desc);
	if (!f && fallback)
		f = XftFontOpenName(a->dpy, a->screen, fallback);
	return f;
}

int main(int argc, char **argv)
{
	App a;
	Atom wm_del, net_wm_name, utf8;
	XClassHint ch;
	XEvent ev;
	int running = 1;

	memset(&a, 0, sizeof a);
	a.show_hidden = 0;
	a.sel = 0;
	a.scroll = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
			fprintf(stderr,
				"usage: bl-files [directory]\n"
				"Touch file manager (X11/Xft); tap folders/files, "
				"bottom bar Home/Up/Refresh/Hidden.\n");
			return 0;
		}
	}

	{
		const char *home = getenv("HOME");
		const char *start = argc > 1 ? argv[1] : (home && *home ? home : "/");
		char resolved[PATH_MAX];
		if (realpath(start, resolved)) {
			struct stat st;
			if (stat(resolved, &st) == 0 && S_ISREG(st.st_mode)) {
				char *slash = strrchr(resolved, '/');
				if (slash && slash != resolved) {
					*slash = '\0';
				} else {
					snprintf(resolved, sizeof resolved, "/");
				}
			}
			snprintf(a.cwd, sizeof a.cwd, "%s", resolved);
		} else {
			snprintf(a.cwd, sizeof a.cwd, "/");
		}
	}

	a.dpy = XOpenDisplay(NULL);
	if (!a.dpy) {
		fprintf(stderr, "bl-files: cannot open X display\n");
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
	color_init(&a, &a.c_folder, COL_FOLDER);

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
		fprintf(stderr, "bl-files: no usable Xft font (install "
				"font-dejavu-mono/fontconfig)\n");
		return 1;
	}

	XStoreName(a.dpy, a.win, "Files");
	ch.res_name = "bl-files";
	ch.res_class = "BlFiles";
	XSetClassHint(a.dpy, a.win, &ch);
	net_wm_name = XInternAtom(a.dpy, "_NET_WM_NAME", False);
	utf8 = XInternAtom(a.dpy, "UTF8_STRING", False);
	XChangeProperty(a.dpy, a.win, net_wm_name, utf8, 8,
			PropModeReplace, (unsigned char *)"Files", 5);
	wm_del = XInternAtom(a.dpy, "WM_DELETE_WINDOW", False);
	XSetWMProtocols(a.dpy, a.win, &wm_del, 1);

	XSelectInput(a.dpy, a.win,
		     ExposureMask | StructureNotifyMask | KeyPressMask |
		     ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
		     ButtonMotionMask);
	XMapWindow(a.dpy, a.win);

	recreate_backbuffer(&a);
	load_dir(&a);
	a.need_redraw = 1;

	while (running) {
		Layout L = get_layout(&a);
		int xfd = ConnectionNumber(a.dpy);
		fd_set rfds;
		struct timeval tv = { 0, 500000 };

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

		if (a.need_redraw) {
			a.need_redraw = 0;
			redraw(&a);
		}

		FD_ZERO(&rfds);
		FD_SET(xfd, &rfds);
		select(xfd + 1, &rfds, NULL, NULL, &tv);
	}

	clear_entries(&a);
	free(a.entries);
	return 0;
}
