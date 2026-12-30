/* stscale.h - force-included into every SuperTux 0.1.3 source file.
 * The game draws a fixed 640x480 screen; on small panels (the Dream is
 * 320x480) that surface becomes an offscreen buffer which is scaled into
 * a window that fits the desktop. See stscale.c. */
#ifndef STSCALE_H
#define STSCALE_H
#include <SDL.h>
#ifdef __cplusplus
extern "C" {
#endif
SDL_Surface *st_SetVideoMode(int w, int h, int bpp, Uint32 flags);
int st_Flip(SDL_Surface *s);
void st_UpdateRect(SDL_Surface *s, Sint32 x, Sint32 y, Uint32 w, Uint32 h);
Uint8 st_GetMouseState(int *x, int *y);
#ifdef __cplusplus
}
#endif
#ifndef STSCALE_IMPL
#define SDL_SetVideoMode st_SetVideoMode
#define SDL_Flip st_Flip
#define SDL_UpdateRect st_UpdateRect
#define SDL_GetMouseState st_GetMouseState
#endif
#endif
