#pragma once
#include <SDL2/SDL.h>

enum { CRT_OFF, CRT_SCANLINES, CRT_FLAT, CRT_CURVED, CRT_MODES };
extern int crt_effect;          /* walker.ini effect=0..3, Shift+F8 cycles */
extern int crt_strength;        /* walker.ini scanlines=0..100 */
extern int crt_curve;           /* walker.ini curve=0..100 (CRT curved) */

/* draw src (rectangle sr, lw x lh game pixels) to the window through the chosen effect */
void crt_present(SDL_Renderer *ren, SDL_Texture *src, const SDL_Rect *sr, int lw, int lh);
void crt_reset(void);           /* forget the textures (renderer recreated / device lost) */
