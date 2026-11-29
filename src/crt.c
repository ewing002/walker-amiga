/* Scanline and CRT display effects, drawn with the SDL renderer (no shaders).
 *
 * The picture is composed at the window's real pixel size in a target texture:
 *   1. the game picture (with the chosen filter),
 *   2. scanlines: every pixel row is multiplied by the brightness of an electron beam profile centred on
 *      its game line (one texture column, computed per row - always aligned to the game lines, no moire),
 *   3. CRT only: an aperture grille (columns tinted R, G, B, multiplied) and a glow (a blurred copy of the
 *      picture added on top, which also gives back the brightness the scanlines and the mask took),
 * and the result goes to the window flat, or for the curved CRT on a bent grid of triangles
 * (SDL_RenderGeometry) whose vertex colours darken the edges and corners (vignette). */
#include <SDL2/SDL.h>
#include <math.h>
#include "crt.h"

int crt_effect;                 /* CRT_OFF, CRT_SCANLINES, CRT_FLAT, CRT_CURVED */
int crt_strength = 60;          /* scanline darkness, percent */
int crt_curve = 50;             /* screen curvature for CRT_CURVED, percent (50 = a typical TV) */

static SDL_Renderer *owner;
static SDL_Texture *comp, *rows, *cols, *half, *quarter;
static int comp_w, comp_h;                      /* size of comp / cols */
static int rows_h, rows_lines, rows_str;        /* what rows was computed for */
static int glow_w, glow_h;

#define GX 48
#define GY 36
static SDL_Vertex mesh[(GX + 1) * (GY + 1)];
static int mesh_idx[GX * GY * 6];
static int mesh_lw, mesh_lh, mesh_curve;

/* dst += src * colour mod. (SDL's own ADD weighs by the source alpha, and the game's pixels have alpha 0.) */
static SDL_BlendMode add_one(void)
{
    return SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
                                      SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
}

static void drop(SDL_Texture **t) { if (*t) { SDL_DestroyTexture(*t); *t = NULL; } }

void crt_reset(void)
{
    drop(&comp); drop(&rows); drop(&cols); drop(&half); drop(&quarter);
    comp_w = comp_h = rows_h = glow_w = mesh_lw = 0;
}

static SDL_Texture *make(SDL_Renderer *ren, int access, int w, int h, SDL_ScaleMode sm, SDL_BlendMode bm)
{
    SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, access, w, h);
    if (t) { SDL_SetTextureScaleMode(t, sm); SDL_SetTextureBlendMode(t, bm); }
    return t;
}

/* brightness of each output row: a beam centred on its game line, dark between the lines */
static void build_rows(SDL_Renderer *ren, int h, int lines)
{
    drop(&rows);
    rows = make(ren, SDL_TEXTUREACCESS_STATIC, 1, h, SDL_ScaleModeNearest, SDL_BLENDMODE_MOD);
    if (!rows) return;
    Uint32 *px = SDL_malloc(sizeof(Uint32) * h);
    double r = (double)h / lines;                       /* output rows per game line */
    double c = r > 1 ? 0.5 - 0.25 / r : 0.5;            /* beam centre; off-centre so that 2 rows per line still alternate */
    double s = crt_strength / 100.0;
    for (int y = 0; y < h; y++) {
        double f = (y + 0.5) / r;
        f -= floor(f);
        double d = fabs(f - c);
        if (d > 0.5) d = 1 - d;                         /* distance to the nearest beam centre, 0..0.5 */
        d *= 2;
        double b = 1 - s * pow(d, 1.4);
        int v = (int)(b * 255 + 0.5);
        if (v < 0) v = 0;
        if (v > 255) v = 255;
        px[y] = 0xFF000000u | (Uint32)v << 16 | (Uint32)v << 8 | (Uint32)v;
    }
    SDL_UpdateTexture(rows, NULL, px, 4);
    SDL_free(px);
    rows_h = h; rows_lines = lines; rows_str = crt_strength;
}

/* aperture grille: every output column passes one of red, green, blue in full and dims the other two */
static void build_cols(SDL_Renderer *ren, int w)
{
    drop(&cols);
    cols = make(ren, SDL_TEXTUREACCESS_STATIC, w, 1, SDL_ScaleModeNearest, SDL_BLENDMODE_MOD);
    if (!cols) return;
    Uint32 *px = SDL_malloc(sizeof(Uint32) * w);
    const Uint32 lo = 200;
    for (int x = 0; x < w; x++) {
        Uint32 rr = lo, gg = lo, bb = lo;
        if (x % 3 == 0) rr = 255; else if (x % 3 == 1) gg = 255; else bb = 255;
        px[x] = 0xFF000000u | rr << 16 | gg << 8 | bb;
    }
    SDL_UpdateTexture(cols, NULL, px, w * 4);
    SDL_free(px);
}

/* the bent screen: texture coordinates on an even grid, positions pulled in towards the corners */
static void build_mesh(int lw, int lh)
{
    const double kx = 0.09 * crt_curve / 100, ky = 0.12 * crt_curve / 100;
    for (int j = 0; j <= GY; j++)
        for (int i = 0; i <= GX; i++) {
            double u = (double)i / GX, v = (double)j / GY;
            double x = 2 * u - 1, y = 2 * v - 1;
            double xs = x * (1 - kx * y * y), ys = y * (1 - ky * x * x);
            double vg = 16 * u * (1 - u) * v * (1 - v);  /* 1 in the middle, 0 at the edges */
            double br = 0.55 + 0.45 * pow(vg, 0.3);
            Uint8 cb = (Uint8)(br * 255 + 0.5);
            SDL_Vertex *p = &mesh[j * (GX + 1) + i];
            p->position.x = (float)((xs + 1) * 0.5 * lw);
            p->position.y = (float)((ys + 1) * 0.5 * lh);
            p->color.r = p->color.g = p->color.b = cb; p->color.a = 255;
            p->tex_coord.x = (float)u; p->tex_coord.y = (float)v;
        }
    int n = 0;
    for (int j = 0; j < GY; j++)
        for (int i = 0; i < GX; i++) {
            int a = j * (GX + 1) + i, b = a + 1, c = a + GX + 1, d = c + 1;
            mesh_idx[n++] = a; mesh_idx[n++] = b; mesh_idx[n++] = c;
            mesh_idx[n++] = b; mesh_idx[n++] = d; mesh_idx[n++] = c;
        }
    mesh_lw = lw; mesh_lh = lh; mesh_curve = crt_curve;
}

void crt_present(SDL_Renderer *ren, SDL_Texture *src, const SDL_Rect *sr, int lw, int lh)
{
    if (ren != owner) { crt_reset(); owner = ren; }
    float sx, sy;
    SDL_RenderGetScale(ren, &sx, &sy);
    int w = (int)(lw * sx + 0.5f), h = (int)(lh * sy + 0.5f);   /* the picture's size in window pixels */
    if (w != comp_w || h != comp_h) {
        drop(&comp);
        comp = make(ren, SDL_TEXTUREACCESS_TARGET, w, h, SDL_ScaleModeLinear, SDL_BLENDMODE_NONE);
        build_cols(ren, w);
        comp_w = w; comp_h = h; rows_h = 0;
    }
    if (h != rows_h || lh != rows_lines || crt_strength != rows_str) build_rows(ren, h, lh);
    int glow = crt_effect >= CRT_FLAT;
    if (glow && (glow_w != lw / 2 || glow_h != lh / 2)) {
        drop(&half); drop(&quarter);
        half = make(ren, SDL_TEXTUREACCESS_TARGET, lw / 2, lh / 2, SDL_ScaleModeLinear, SDL_BLENDMODE_NONE);
        quarter = make(ren, SDL_TEXTUREACCESS_TARGET, lw / 4, lh / 4, SDL_ScaleModeLinear, add_one());
        glow_w = lw / 2; glow_h = lh / 2;
    }
    if (!comp || !rows || (glow && (!half || !quarter || !cols))) { SDL_RenderCopy(ren, src, sr, NULL); return; }

    SDL_BlendMode sb;
    SDL_ScaleMode ss;
    SDL_GetTextureBlendMode(src, &sb);
    SDL_GetTextureScaleMode(src, &ss);
    SDL_SetTextureBlendMode(src, SDL_BLENDMODE_NONE);
    if (glow) {             /* blurred copy: halve twice with bilinear filtering */
        SDL_SetTextureScaleMode(src, SDL_ScaleModeLinear);
        SDL_SetRenderTarget(ren, half);
        SDL_RenderCopy(ren, src, sr, NULL);
        SDL_SetRenderTarget(ren, quarter);
        SDL_RenderCopy(ren, half, NULL, NULL);
        SDL_SetTextureScaleMode(src, ss);
    }
    /* The scanlines (on average 1 - s/2.4) and the mask (0.86) darken the picture; a real CRT is driven
     * brighter to make up for it. Here: the picture is added once more, weighted (brightness up to 2x;
     * bright colours clip, which also makes their lines look fuller, as on a CRT). */
    double s = crt_strength / 100.0, keep = (1 - s / 2.4) * (glow ? 0.86 : 1);
    int extra = (int)((1 / keep - 1) * 255 * (glow ? 0.6 : 0.7) + 0.5);   /* not all of it: clipping shifts bright hues (CRT: the glow gives more) */
    if (extra > 255) extra = 255;
    SDL_SetRenderTarget(ren, comp);
    SDL_RenderCopy(ren, src, sr, NULL);
    if (extra > 0) {
        SDL_SetTextureBlendMode(src, add_one());
        SDL_SetTextureColorMod(src, extra, extra, extra);
        SDL_RenderCopy(ren, src, sr, NULL);
        SDL_SetTextureColorMod(src, 255, 255, 255);
    }
    SDL_RenderCopy(ren, rows, NULL, NULL);
    if (glow) {
        SDL_RenderCopy(ren, cols, NULL, NULL);
        SDL_SetTextureColorMod(quarter, 80, 80, 80);
        SDL_RenderCopy(ren, quarter, NULL, NULL);
    }
    SDL_SetRenderTarget(ren, NULL);
    SDL_SetTextureBlendMode(src, sb);

    if (crt_effect == CRT_CURVED) {
        if (lw != mesh_lw || lh != mesh_lh || crt_curve != mesh_curve) build_mesh(lw, lh);
        SDL_RenderGeometry(ren, comp, mesh, (GX + 1) * (GY + 1), mesh_idx, GX * GY * 6);
    } else {
        SDL_RenderCopy(ren, comp, NULL, NULL);
    }
}
