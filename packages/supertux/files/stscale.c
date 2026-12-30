/* stscale.c - fit SuperTux's fixed 640x480 screen into a smaller window.
 *
 * st_SetVideoMode() opens the real window at the largest size with the
 * game's aspect that fits the desktop (SDL_GetVideoInfo current_w/h; or
 * SUPERTUX_W/SUPERTUX_H), and hands the game an offscreen surface of the
 * size it asked for, in the window's pixel format so SDL_DisplayFormat'd
 * images still blit fast. Flip/UpdateRect scale the dirty area with
 * nearest neighbour; an event filter and st_GetMouseState map pointer
 * coordinates back to game space. If the window fits 1:1 it is a no-op. */
#define STSCALE_IMPL
#include "stscale.h"
#include <stdlib.h>

static SDL_Surface *real, *virt;
static int *xmap, *ymap;   /* real pixel -> virt pixel */

static int to_virt_x(int x) { return real ? x * virt->w / real->w : x; }
static int to_virt_y(int y) { return real ? y * virt->h / real->h : y; }

static int filter(const SDL_Event *ce)
{
    SDL_Event *e = (SDL_Event *)ce;
    if (!virt) return 1;
    if (e->type == SDL_MOUSEMOTION) {
        e->motion.x = to_virt_x(e->motion.x);
        e->motion.y = to_virt_y(e->motion.y);
        e->motion.xrel = e->motion.xrel * virt->w / real->w;
        e->motion.yrel = e->motion.yrel * virt->h / real->h;
    } else if (e->type == SDL_MOUSEBUTTONDOWN || e->type == SDL_MOUSEBUTTONUP) {
        e->button.x = to_virt_x(e->button.x);
        e->button.y = to_virt_y(e->button.y);
    }
    return 1;
}

SDL_Surface *st_SetVideoMode(int w, int h, int bpp, Uint32 flags)
{
    const SDL_VideoInfo *vi = SDL_GetVideoInfo();
    int dw = vi && vi->current_w > 0 ? vi->current_w : w;
    int dh = vi && vi->current_h > 0 ? vi->current_h : h;
    const char *ew = getenv("SUPERTUX_W"), *eh = getenv("SUPERTUX_H");
    if (ew && eh) { dw = atoi(ew); dh = atoi(eh); }
    flags &= ~(SDL_FULLSCREEN | SDL_OPENGL | SDL_HWSURFACE | SDL_DOUBLEBUF);

    if (dw >= w && dh >= h) {   /* fits: plain passthrough */
        real = virt = NULL;
        return SDL_SetVideoMode(w, h, bpp, flags);
    }
    int ow = dw, oh = dw * h / w;          /* keep the game's aspect */
    if (oh > dh) { oh = dh; ow = dh * w / h; }

    if (virt) SDL_FreeSurface(virt);
    real = SDL_SetVideoMode(ow, oh, bpp, flags | SDL_SWSURFACE);
    if (!real) return NULL;
    SDL_PixelFormat *f = real->format;
    virt = SDL_CreateRGBSurface(SDL_SWSURFACE, w, h, f->BitsPerPixel,
                                f->Rmask, f->Gmask, f->Bmask, f->Amask);
    if (!virt) return NULL;
    free(xmap); free(ymap);
    xmap = malloc(sizeof(int) * ow); ymap = malloc(sizeof(int) * oh);
    for (int i = 0; i < ow; i++) xmap[i] = i * w / ow;
    for (int i = 0; i < oh; i++) ymap[i] = i * h / oh;
    SDL_SetEventFilter(filter);
    return virt;
}

/* Scale the virt rect [x,y,w,h] into real and push it to the window. */
static void present(int x, int y, int w, int h)
{
    int x0 = x * real->w / virt->w, y0 = y * real->h / virt->h;
    int x1 = ((x + w) * real->w + virt->w - 1) / virt->w;
    int y1 = ((y + h) * real->h + virt->h - 1) / virt->h;
    if (x1 > real->w) x1 = real->w;
    if (y1 > real->h) y1 = real->h;
    if (x0 >= x1 || y0 >= y1) return;
    int bpp = real->format->BytesPerPixel;
    if (SDL_MUSTLOCK(real)) SDL_LockSurface(real);
    for (int ry = y0; ry < y1; ry++) {
        Uint8 *src = (Uint8 *)virt->pixels + ymap[ry] * virt->pitch;
        Uint8 *dst = (Uint8 *)real->pixels + ry * real->pitch;
        if (bpp == 2) {
            Uint16 *s = (Uint16 *)src, *d = (Uint16 *)dst;
            for (int rx = x0; rx < x1; rx++) d[rx] = s[xmap[rx]];
        } else if (bpp == 4) {
            Uint32 *s = (Uint32 *)src, *d = (Uint32 *)dst;
            for (int rx = x0; rx < x1; rx++) d[rx] = s[xmap[rx]];
        } else {
            for (int rx = x0; rx < x1; rx++)
                for (int b = 0; b < bpp; b++)
                    dst[rx * bpp + b] = src[xmap[rx] * bpp + b];
        }
    }
    if (SDL_MUSTLOCK(real)) SDL_UnlockSurface(real);
    SDL_UpdateRect(real, x0, y0, x1 - x0, y1 - y0);
}

int st_Flip(SDL_Surface *s)
{
    if (!virt || s != virt) return SDL_Flip(s);
    present(0, 0, virt->w, virt->h);
    return 0;
}

void st_UpdateRect(SDL_Surface *s, Sint32 x, Sint32 y, Uint32 w, Uint32 h)
{
    if (!virt || s != virt) { SDL_UpdateRect(s, x, y, w, h); return; }
    if (w == 0 && h == 0) { w = virt->w; h = virt->h; x = y = 0; }
    present(x, y, w, h);
}

Uint8 st_GetMouseState(int *x, int *y)
{
    int rx, ry;
    Uint8 b = SDL_GetMouseState(&rx, &ry);
    if (x) *x = to_virt_x(rx);
    if (y) *y = to_virt_y(ry);
    return b;
}
