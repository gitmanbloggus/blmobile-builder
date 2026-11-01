/* Native painters for the TouchWiz home-screen widgets.
 *
 * Upstream twaero hosts each .wgt in a WebKitWebView, because a .wgt is
 * a W3C widget package: HTML/CSS/JS in a zip. WebKit is not available on
 * this target (gcc 4.9 / musl / 192MB ARM11), so the widgets that matter
 * are drawn directly instead.
 *
 * That is a smaller loss than it sounds. Of the seven packages shipped
 * with the WM only two declare access network="false" -- Clock and
 * AnalogClock. The rest (AccuWeather, moreWidgets2, Twitter,
 * AdvancedFacebook, CoreMyspace) talk to services that no longer exist,
 * so they render empty with or without a browser engine; they fall back
 * to TW_PAINT_ICON here so they are at least visible on the desktop.
 */
#ifndef TWAERO_WGTPAINT_H
#define TWAERO_WGTPAINT_H

#include <gtk/gtk.h>

#include "wgt.h"

typedef enum {
    TW_PAINT_ICON = 0,      /* fallback: icon + title */
    TW_PAINT_CLOCK,         /* SOFJEEULMUCLOCK______001  (300x200, text) */
    TW_PAINT_IDLECLOCK,     /* SOFJEEULMUIDLECLOCK__001  (152x34, sprites) */
    TW_PAINT_ANALOGCLOCK    /* SOFJEEULMUANALOGCLOCK001  (square face) */
} TwPaintKind;

/* Which painter a package gets, decided on config.xml's widget@id and
 * then on what the unpacked tree actually contains. */
TwPaintKind tw_paint_kind(const TwWgt *w);

/* Draw into `cr` using the widget's own declared coordinate system
 * (0,0)..(w->width, w->height); the caller scales `cr` beforehand. */
void tw_paint_widget(cairo_t *cr, const TwWgt *w, TwPaintKind kind);

/* Repaint period in ms, or 0 for a static widget. */
guint tw_paint_interval(TwPaintKind kind);

#endif
