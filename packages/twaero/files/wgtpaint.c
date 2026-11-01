/* See wgtpaint.h. Geometry and behaviour below are taken from each
 * package's own markup, so the native drawing matches what the web view
 * produced rather than being a fresh design. */
#include "wgtpaint.h"

#include <math.h>
#include <string.h>
#include <time.h>

/* --- identity ---------------------------------------------------------- */

#define ID_CLOCK   "SOFJEEULMUCLOCK______001"
#define ID_IDLE    "SOFJEEULMUIDLECLOCK__001"
#define ID_ANALOG  "SOFJEEULMUANALOGCLOCK001"

TwPaintKind tw_paint_kind(const TwWgt *w)
{
    if (!w || !w->id)
        return TW_PAINT_ICON;

    if (!strcmp(w->id, ID_IDLE))
        return TW_PAINT_IDLECLOCK;
    if (!strcmp(w->id, ID_CLOCK))
        return TW_PAINT_CLOCK;
    if (!strcmp(w->id, ID_ANALOG))
        return TW_PAINT_ANALOGCLOCK;

    /* Unknown package: if it carries the idle-clock glyph set, paint it
     * as one anyway -- the sprite sheet is the whole widget. */
    if (w->dir) {
        char *probe = g_build_filename(w->dir, "images", "digit_0.png", NULL);
        gboolean sprites = g_file_test(probe, G_FILE_TEST_EXISTS);
        g_free(probe);
        if (sprites)
            return TW_PAINT_IDLECLOCK;
    }
    return TW_PAINT_ICON;
}

guint tw_paint_interval(TwPaintKind kind)
{
    switch (kind) {
    case TW_PAINT_IDLECLOCK:
    case TW_PAINT_CLOCK:
        return 1000;        /* js/idle.js and js/clock.js both tick at 1s */
    case TW_PAINT_ANALOGCLOCK:
        return 1000;        /* the minute hand creeps, so tick with it */
    default:
        return 0;
    }
}

/* --- shared helpers ---------------------------------------------------- */

/* 12-hour conversion as hourTypeCheck did it: 0 -> 12, >12 -= 12. */
static void split_time(int *h12, int *min, gboolean *pm)
{
    time_t now = time(NULL);
    struct tm tmv;

    localtime_r(&now, &tmv);
    *pm = (tmv.tm_hour >= 12);
    int h = tmv.tm_hour % 12;
    if (h == 0)
        h = 12;
    *h12 = h;
    *min = tmv.tm_min;
}

/* gdk-pixbuf caches nothing itself, and these sheets are reloaded every
 * tick otherwise. Key on the absolute path. */
static GdkPixbuf *cached_png(const char *path)
{
    static GHashTable *cache;
    if (!cache)
        cache = g_hash_table_new_full(g_str_hash, g_str_equal,
                                      g_free, g_object_unref);

    GdkPixbuf *pb = g_hash_table_lookup(cache, path);
    if (pb)
        return pb;

    pb = gdk_pixbuf_new_from_file(path, NULL);
    if (pb)
        g_hash_table_insert(cache, g_strdup(path), pb);
    return pb;
}

static GdkPixbuf *wgt_png(const TwWgt *w, const char *rel)
{
    if (!w->dir)
        return NULL;
    char *p = g_build_filename(w->dir, rel, NULL);
    GdkPixbuf *pb = cached_png(p);
    g_free(p);
    return pb;
}

static void blit(cairo_t *cr, GdkPixbuf *pb, double x, double y,
                 double w, double h)
{
    if (!pb)
        return;
    double sw = gdk_pixbuf_get_width(pb);
    double sh = gdk_pixbuf_get_height(pb);
    if (sw <= 0 || sh <= 0)
        return;

    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, w / sw, h / sh);
    gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
    /* css: image-rendering: pixelated -- the art is pixel work. */
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint(cr);
    cairo_restore(cr);
}

static void draw_text(cairo_t *cr, const char *text, const char *family,
                      double size, double x, double y, double width,
                      PangoAlignment align)
{
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_new();

    pango_font_description_set_family(fd, family);
    pango_font_description_set_absolute_size(fd, size * PANGO_SCALE);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);

    pango_layout_set_text(l, text, -1);
    pango_layout_set_width(l, (int)(width * PANGO_SCALE));
    pango_layout_set_alignment(l, align);

    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
}

/* --- idle clock (152x34) ---------------------------------------------- */
/* images/: ten 24x24 digits, a 6x24 colon, 33x20 AM/PM badges. css/idle.css
 * centres the row and hangs the badge off the top right (align-self:
 * flex-start, margin 4/1). A leading zero on the hour is hidden in
 * 12-hour mode, as the handset did (" 9:05", not "09:05"). */
static void paint_idleclock(cairo_t *cr, const TwWgt *w)
{
    const double DW = 24, DH = 24, CW = 6, MW = 33, MH = 20, GAP = 4;
    int h12, min;
    gboolean pm;

    split_time(&h12, &min, &pm);

    gboolean lead = (h12 / 10) != 0;
    double row = (lead ? DW : 0) + DW + CW + DW + DW + GAP + MW;
    double x = ((double)w->width - row) / 2.0;
    double y = ((double)w->height - DH) / 2.0;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    char rel[32];
    if (lead) {
        g_snprintf(rel, sizeof rel, "images/digit_%d.png", h12 / 10);
        blit(cr, wgt_png(w, rel), x, y, DW, DH);
        x += DW;
    }
    g_snprintf(rel, sizeof rel, "images/digit_%d.png", h12 % 10);
    blit(cr, wgt_png(w, rel), x, y, DW, DH);
    x += DW;

    blit(cr, wgt_png(w, "images/colon.png"), x, y, CW, DH);
    x += CW;

    g_snprintf(rel, sizeof rel, "images/digit_%d.png", min / 10);
    blit(cr, wgt_png(w, rel), x, y, DW, DH);
    x += DW;
    g_snprintf(rel, sizeof rel, "images/digit_%d.png", min % 10);
    blit(cr, wgt_png(w, rel), x, y, DW, DH);
    x += DW + GAP;

    blit(cr, wgt_png(w, pm ? "images/pm.png" : "images/am.png"),
         x, y + 1, MW, MH);
}

/* --- clock (300x200) -------------------------------------------------- */
/* css/clock.css: a 300x120 black panel, 72px sans digits in fixed
 * columns (h1/h2/m1/m2 60px, colon 30px, ampm 60px at 28px with 40px of
 * top padding), then a 24px #ccc date line at y=130. The CSS column run
 * is 330px wide against a 300px widget, which the handset simply
 * clipped; the group is centred here instead so nothing is lost. */
static void paint_clock(cairo_t *cr, const TwWgt *w)
{
    const double PANEL_H = 120, D = 60, C = 30, A = 60;
    int h12, min;
    gboolean pm;
    char buf[8];

    split_time(&h12, &min, &pm);

    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_rectangle(cr, 0, 0, w->width, PANEL_H);
    cairo_fill(cr);

    double run = D + D + C + D + D + A;
    double x = ((double)w->width - run) / 2.0;
    double baseline = (PANEL_H - 72) / 2.0;

    cairo_set_source_rgb(cr, 1, 1, 1);
    g_snprintf(buf, sizeof buf, "%d", h12 / 10);
    if (h12 / 10)                      /* leading zero suppressed */
        draw_text(cr, buf, "sans", 72, x, baseline, D, PANGO_ALIGN_CENTER);
    x += D;
    g_snprintf(buf, sizeof buf, "%d", h12 % 10);
    draw_text(cr, buf, "sans", 72, x, baseline, D, PANGO_ALIGN_CENTER);
    x += D;
    draw_text(cr, ":", "sans", 72, x, baseline, C, PANGO_ALIGN_CENTER);
    x += C;
    g_snprintf(buf, sizeof buf, "%d", min / 10);
    draw_text(cr, buf, "sans", 72, x, baseline, D, PANGO_ALIGN_CENTER);
    x += D;
    g_snprintf(buf, sizeof buf, "%d", min % 10);
    draw_text(cr, buf, "sans", 72, x, baseline, D, PANGO_ALIGN_CENTER);
    x += D;
    draw_text(cr, pm ? "PM" : "AM", "sans", 28, x, baseline + 40, A,
              PANGO_ALIGN_LEFT);

    time_t now = time(NULL);
    struct tm tmv;
    char date[64];
    localtime_r(&now, &tmv);
    strftime(date, sizeof date, "%a %d %b %Y", &tmv);

    cairo_set_source_rgb(cr, 0.8, 0.8, 0.8);
    draw_text(cr, date, "sans", 24, 0, 130, w->width, PANGO_ALIGN_CENTER);
}

/* --- analog clock ----------------------------------------------------- */
/* index.html draws an SVG on viewBox -61.5 -61.5 123 123 and documents
 * the geometry it recovered from the SWF shape bounds: face 123x123
 * (r 61.5), minute hand 39 above the pivot with a 9 tail, hour hand
 * 33/3, hub r4. The gradients are flattened to their mid stops -- there
 * is no visible banding at this size on a 16bpp panel.
 * Angles follow js/analog.js: 6 deg a minute, 30 deg an hour plus half a
 * degree a minute so the hour hand creeps. */
static void hand(cairo_t *cr, double deg, const double pts[8])
{
    cairo_save(cr);
    cairo_rotate(cr, deg * G_PI / 180.0);
    cairo_move_to(cr, pts[0], pts[1]);
    cairo_line_to(cr, pts[2], pts[3]);
    cairo_line_to(cr, pts[4], pts[5]);
    cairo_line_to(cr, pts[6], pts[7]);
    cairo_close_path(cr);
    cairo_set_source_rgb(cr, 0.13, 0.14, 0.16);   /* #handInk mid */
    cairo_fill(cr);
    cairo_restore(cr);
}

static void paint_analogclock(cairo_t *cr, const TwWgt *w)
{
    int h12, min;
    gboolean pm;

    split_time(&h12, &min, &pm);

    double side = MIN(w->width, w->height);
    double s = side / 123.0;

    cairo_save(cr);
    cairo_translate(cr, w->width / 2.0, w->height / 2.0);
    cairo_scale(cr, s, s);

    /* bezel, then the glass it encloses */
    cairo_set_line_width(cr, 6);
    cairo_set_source_rgb(cr, 0.23, 0.25, 0.28);
    cairo_arc(cr, 0, 0, 58.5, 0, 2 * G_PI);
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, 0.93, 0.96, 0.98, 0.32);
    cairo_arc(cr, 0, 0, 55.5, 0, 2 * G_PI);
    cairo_fill(cr);

    cairo_set_line_width(cr, 0.8);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.35);
    cairo_arc(cr, 0, 0, 55.5, 0, 2 * G_PI);
    cairo_stroke(cr);

    /* twelve ticks, set just inside the bezel */
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    for (int i = 0; i < 12; i++) {
        gboolean quarter = (i % 3 == 0);
        cairo_save(cr);
        cairo_rotate(cr, i * 30 * G_PI / 180.0);
        cairo_set_line_width(cr, quarter ? 2.1 : 1.4);
        cairo_set_source_rgba(cr, 0.125, 0.141, 0.165,
                              quarter ? 0.95 : 0.75);
        cairo_move_to(cr, 0, -52);
        cairo_line_to(cr, 0, quarter ? -45 : -47.5);
        cairo_stroke(cr);
        cairo_restore(cr);
    }

    static const double hour_pts[8]   = { -1.9, 3, -1.15, -33, 1.15, -33, 1.9, 3 };
    static const double minute_pts[8] = { -1.35, 9, -0.75, -39, 0.75, -39, 1.35, 9 };

    hand(cr, (h12 % 12) * 30.0 + min * 0.5, hour_pts);
    hand(cr, min * 6.0, minute_pts);

    /* hollow hub: a ring, not a dot */
    cairo_set_line_width(cr, 1.6);
    cairo_set_source_rgb(cr, 0.125, 0.141, 0.165);
    cairo_arc(cr, 0, 0, 3.1, 0, 2 * G_PI);
    cairo_stroke(cr);

    cairo_restore(cr);
}

/* --- fallback --------------------------------------------------------- */
/* Network widgets land here. Showing the package icon and its title is
 * honest about what happened: the widget is installed and placed, it
 * just has no live renderer (and, for these, no live service either). */
static void paint_icon(cairo_t *cr, const TwWgt *w)
{
    cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
    cairo_rectangle(cr, 0, 0, w->width, w->height);
    cairo_fill(cr);

    cairo_set_line_width(cr, 1);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.25);
    cairo_rectangle(cr, 0.5, 0.5, w->width - 1, w->height - 1);
    cairo_stroke(cr);

    double icon = MIN(48, MIN(w->width, w->height) * 0.5);
    GdkPixbuf *pb = w->icon ? cached_png(w->icon) : NULL;
    if (pb)
        blit(cr, pb, (w->width - icon) / 2.0,
             (w->height - icon) / 2.0 - 8, icon, icon);

    if (w->name) {
        cairo_set_source_rgba(cr, 1, 1, 1, 0.85);
        draw_text(cr, w->name, "sans", 11, 0,
                  (w->height + icon) / 2.0 - 4, w->width, PANGO_ALIGN_CENTER);
    }
}

/* --- entry ------------------------------------------------------------ */

void tw_paint_widget(cairo_t *cr, const TwWgt *w, TwPaintKind kind)
{
    if (!cr || !w)
        return;

    switch (kind) {
    case TW_PAINT_IDLECLOCK:    paint_idleclock(cr, w);    break;
    case TW_PAINT_CLOCK:        paint_clock(cr, w);        break;
    case TW_PAINT_ANALOGCLOCK:  paint_analogclock(cr, w);  break;
    default:                    paint_icon(cr, w);         break;
    }
}
