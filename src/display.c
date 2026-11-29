/* Display: the game describes each frame with a copper list (register writes at given beam
 * positions) and planar bitplanes. This file walks that list in step with the beam and turns the
 * bitplanes into RGB pixels, one line at a time. Supports lores 1-6 planes, HAM6, EHB and dual
 * playfield. Hardware sprites are drawn in a later milestone. */
#include "rt/rt.h"
#include <stdlib.h>
#include "hw.h"
#include <stdio.h>
#include <string.h>

uint32_t framebuffer[FB_H][FB_W] GSTATE;

static uint32_t cop_pc GSTATE;
static int cop_waiting GSTATE;
static uint32_t cop_wv GSTATE, cop_wh GSTATE, cop_ve GSTATE, cop_he GSTATE;

static int warned_hires;

static void spr_resetframe(void);

void display_frame_start(void)
{
    cop_pc = ((uint32_t)CR(R_COP1LCH) << 16) | CR(R_COP1LCH + 2);
    cop_waiting = 0;
    spr_resetframe();
}

void copper_jump(int which)
{
    int r = which == 1 ? R_COP1LCH : R_COP2LCH;
    cop_pc = ((uint32_t)CR(r) << 16) | CR(r + 2);
    cop_waiting = 0;
}

static int cop_reached(int line, int h)
{
    uint32_t v = (uint32_t)line & 0xFF;
    uint32_t vm = cop_ve, hm = cop_he;
    if ((v & vm) > (cop_wv & vm)) return 1;
    if ((v & vm) < (cop_wv & vm)) return 0;
    return ((uint32_t)h & hm) >= (cop_wh & hm);
}

static void copper_move(uint32_t reg, uint32_t val)
{
    if (reg < 0x40) return;                       /* protected registers (COPCON danger bit not used) */
    if (reg == R_INTREQ) { if (val & 0x8000) intreq |= val & 0x7FFF; else intreq &= ~val; return; }
    if (reg == R_INTENA) { if (val & 0x8000) intena |= val & 0x7FFF; else intena &= ~val; return; }
    hw_write16(0xDFF000 + reg, val);
}

/* run the copper until it waits for a beam position beyond (line, h) */
static void copper_run(int line, int h)
{
    if ((dmacon & 0x0280) != 0x0280) return;      /* DMAEN + COPEN */
    for (int guard = 0; guard < 4096; guard++) {
        if (cop_waiting) {
            if (!cop_reached(line, h)) return;
            cop_waiting = 0;
        }
        uint32_t i1 = RW(cop_pc), i2 = RW(cop_pc + 2);
        cop_pc += 4;
        if (!(i1 & 1)) {
            copper_move(i1 & 0x1FE, i2);
            continue;
        }
        cop_wv = (i1 >> 8) & 0xFF; cop_wh = i1 & 0xFE;
        cop_ve = ((i2 >> 8) & 0x7F) | 0x80; cop_he = i2 & 0xFE;
        if (i2 & 1) {                             /* SKIP */
            if (cop_reached(line, h)) cop_pc += 4;
            continue;
        }
        if (cop_wv == 0xFF && cop_wh == 0xFE) { cop_waiting = 1; cop_wv = 0x1FF; return; }   /* end of list */
        cop_waiting = 1;
    }
}

static inline uint32_t rgb12(uint16_t c)
{
    uint32_t r = (c >> 8) & 15, g = (c >> 4) & 15, b = c & 15;
    return (r * 17u << 16) | (g * 17u << 8) | (b * 17u);
}

/* ------------------------------------------------------------------ hardware sprites
 * 8 sprites, 16 pixels wide, 3 colours + transparent (or 15 when an odd sprite is attached to its
 * even neighbour). Sprite DMA reads POS/CTL from the sprite pointer, then one DATA/DATB pair per
 * line between VSTART and VSTOP, then the next POS/CTL (so one channel can show several sprites). */
enum { SPR_CTL, SPR_WAIT, SPR_ACTIVE, SPR_DONE };
typedef struct { int state, vstart, vstop, hstart, attach, armed, manual; uint16_t da, db; } spr_t;
static spr_t spr[8] GSTATE;
#define SPR_FIRST_LINE 25

static void spr_resetframe(void)
{
    for (int s = 0; s < 8; s++) { spr[s].state = SPR_CTL; spr[s].armed = 0; spr[s].manual = 0; }
}

static uint32_t spr_pt(int s) { return ((uint32_t)CR(R_SPR0PTH + s * 4) << 16) | CR(R_SPR0PTH + s * 4 + 2); }
static void spr_setpt(int s, uint32_t v) { CR(R_SPR0PTH + s * 4) = (uint16_t)(v >> 16) & 0x1F; CR(R_SPR0PTH + s * 4 + 2) = (uint16_t)v; }

static void spr_poscl(int s, uint16_t pos, uint16_t ctl)
{
    spr_t *p = &spr[s];
    CR(R_SPR0POS + s * 8) = pos; CR(R_SPR0POS + s * 8 + 2) = ctl;
    p->vstart = (pos >> 8) | ((ctl & 4) << 6);
    p->vstop = (ctl >> 8) | ((ctl & 2) << 7);
    p->hstart = ((pos & 0xFF) << 1) | (ctl & 1);
    p->attach = (ctl >> 7) & 1;
}

/* CPU/copper writes to SPRxPOS/CTL/DATA/DATB. The game sets position and height of its sprites
 * directly from the copper list and points SPRxPT at bare image data: DMA then fetches data lines
 * from VSTART to VSTOP. Writing CTL disarms a sprite; writing DATA arms it (manual mode). */
void sprite_reg_write(int reg, uint16_t v)
{
    int s = (reg - R_SPR0POS) >> 3, k = (reg >> 1) & 3;
    spr_t *p = &spr[s];
    CR(reg) = v;
    switch (k) {
    case 0:
    case 1:
        spr_poscl(s, CR(R_SPR0POS + s * 8), CR(R_SPR0POS + s * 8 + 2));
        if (k == 1) { p->manual = 0; p->armed = 0; }
        if (p->state != SPR_ACTIVE || k == 1) p->state = SPR_WAIT;
        break;
    case 2: p->da = v; p->manual = 1; break;
    case 3: p->db = v; break;
    }
}

/* fetch this line's sprite data; returns the number of sprites showing pixels on it */
static int sprites_line(int line)
{
    int n = 0;
    if ((dmacon & 0x0220) != 0x0220 || line < SPR_FIRST_LINE) {
        for (int s = 0; s < 8; s++) spr[s].armed = 0;
        return 0;
    }
    for (int s = 0; s < 8; s++) {
        spr_t *p = &spr[s];
        p->armed = 0;
        for (int step = 0; step < 2; step++) {
            if (p->state == SPR_CTL) {
                uint32_t pt = spr_pt(s);
                uint16_t pos = (uint16_t)RW(pt), ctl = (uint16_t)RW(pt + 2);
                spr_setpt(s, pt + 4);
                spr_poscl(s, pos, ctl);
                p->state = (pos | ctl) ? SPR_WAIT : SPR_DONE;
            }
            if (p->state == SPR_WAIT && line >= p->vstart && p->vstart != p->vstop && line < p->vstop)
                p->state = SPR_ACTIVE;
            if (p->state == SPR_WAIT && p->manual) { p->armed = 1; n++; }
            if (p->state == SPR_ACTIVE) {
                if (line >= p->vstop) { p->state = SPR_CTL; continue; }   /* next sprite in this channel */
                uint32_t pt = spr_pt(s);
                p->da = (uint16_t)RW(pt); p->db = (uint16_t)RW(pt + 2);
                spr_setpt(s, pt + 4);
                p->armed = 1;
                n++;
            }
            break;
        }
    }
    return n;
}

/* colour of the frontmost sprite at this hpos (pair number for priority); lower sprites win */
static void sprite_pixel(int hp, int *pair, int *col)
{
    for (int s = 0; s < 8; s += 2) {
        spr_t *e = &spr[s], *o = &spr[s + 1];
        int ce = 0, co = 0;
        int ie = hp - e->hstart - 1, io = hp - o->hstart - 1;
        if (e->armed && ie >= 0 && ie < 16) ce = ((e->da >> (15 - ie)) & 1) | (((e->db >> (15 - ie)) & 1) << 1);
        if (o->armed && io >= 0 && io < 16) co = ((o->da >> (15 - io)) & 1) | (((o->db >> (15 - io)) & 1) << 1);
        if (o->attach && (ce || co)) {
            *pair = s >> 1; *col = 16 + (ce | (co << 2));
            return;
        }
        if (ce) { *pair = s >> 1; *col = 16 + (s >> 1) * 4 + ce; return; }
        if (co) { *pair = s >> 1; *col = 16 + (s >> 1) * 4 + co; return; }
    }
}

void display_line(int line)
{
    copper_run(line, 0x3F);

    uint16_t con0 = CR(R_BPLCON0);
    int nbp = (con0 >> 12) & 7;
    if (nbp > 6) nbp = 6;
    int hires = con0 & 0x8000, ham = (con0 & 0x800) && nbp == 6, dpf = con0 & 0x400;
    int ehb = nbp == 6 && !ham && !dpf;

    uint16_t ds = CR(R_DIWSTRT), de = CR(R_DIWSTOP);
    int vstart = ds >> 8, vstop = (de >> 8) | ((de & 0x8000) ? 0 : 0x100);
    int hstart = ds & 0xFF, hstop = (de & 0xFF) | 0x100;
    int dma = (dmacon & 0x0300) == 0x0300 && nbp > 0 && line >= vstart && line < vstop;

    static uint16_t planes[6][64];
    int words = 0, first = 0;
    if (dma) {
        int ddfs = CR(R_DDFSTRT) & 0xFC, ddfe = CR(R_DDFSTOP) & 0xFC;
        if (hires && !warned_hires) { warned_hires = 1; fprintf(stderr, "display: hires screen not supported yet\n"); }
        words = ((ddfe - ddfs) >> 3) + 1;
        if (words < 0) words = 0;
        if (words > 64) words = 64;
        first = ddfs * 2 + 17;
        for (int p = 0; p < nbp; p++) {
            int r = R_BPL1PTH + p * 4;
            uint32_t pt = ((uint32_t)CR(r) << 16) | CR(r + 2);
            for (int w = 0; w < words; w++) planes[p][w] = (uint16_t)RW(pt + w * 2);
            int16_t mod = (int16_t)CR((p & 1) ? R_BPL2MOD : R_BPL1MOD);
            pt += words * 2 + mod;
            CR(r) = (uint16_t)(pt >> 16) & 0x1F; CR(r + 2) = (uint16_t)pt;
        }
    }
    int nspr = sprites_line(line);
    int in_vwin = line >= vstart && line < vstop;

    int y = line - FB_Y0;
    if (y >= 0 && y < FB_H) {
        uint32_t pal[32];
        for (int k = 0; k < 32; k++) pal[k] = rgb12(CR(R_COLOR00 + k * 2));
        uint16_t con1 = CR(R_BPLCON1);
        int d1 = con1 & 15, d2 = (con1 >> 4) & 15;
        uint16_t con2 = CR(R_BPLCON2);
        int pf2pri = con2 & 0x40, pf1p = con2 & 7, pf2p = (con2 >> 3) & 7;
        uint32_t *row = framebuffer[y];
        uint32_t hold = pal[0];
        uint16_t c12 = CR(R_COLOR00);
        for (int x = 0; x < FB_W; x++) {
            int hp = FB_X0 + x;
            int inwin = in_vwin && hp >= hstart && hp < hstop;
            int spair = -1, scol = 0;
            if (nspr && inwin) sprite_pixel(hp, &spair, &scol);
            if (!dma || !inwin) {
                row[x] = spair >= 0 ? pal[scol] : pal[0];
                hold = pal[0]; c12 = CR(R_COLOR00);
                continue;
            }
            int idx = 0;
            for (int p = 0; p < nbp; p++) {
                int i = hp - first - ((p & 1) ? d2 : d1);
                if (i >= 0 && i < words * 16 && ((planes[p][i >> 4] >> (15 - (i & 15))) & 1)) idx |= 1 << p;
            }
            if (spair >= 0) {
                /* sprite in front of a playfield when its pair number is below that playfield's priority */
                int p1 = dpf ? ((idx & 1) | ((idx >> 1) & 2) | ((idx >> 2) & 4)) : idx;
                int p2 = dpf ? (((idx >> 1) & 1) | ((idx >> 2) & 2) | ((idx >> 3) & 4)) : 0;
                int front = 1;
                if (dpf) {
                    if (p1 && spair >= pf1p) front = 0;
                    if (p2 && spair >= pf2p) front = 0;
                } else if (idx && spair >= pf2p) {
                    front = 0;
                }
                if (front) {
                    if (ham) {   /* sprite pixels replace the HAM output but do not change the hold colour */
                        int v = idx & 15;
                        switch (idx >> 4) {
                        case 0: c12 = CR(R_COLOR00 + v * 2); break;
                        case 1: c12 = (c12 & 0xFF0) | v; break;
                        case 2: c12 = (c12 & 0x0FF) | (v << 8); break;
                        case 3: c12 = (c12 & 0xF0F) | (v << 4); break;
                        }
                    }
                    row[x] = pal[scol];
                    continue;
                }
            }
            if (ham) {
                int v = idx & 15;
                switch (idx >> 4) {
                case 0: c12 = CR(R_COLOR00 + v * 2); break;
                case 1: c12 = (c12 & 0xFF0) | v; break;
                case 2: c12 = (c12 & 0x0FF) | (v << 8); break;
                case 3: c12 = (c12 & 0xF0F) | (v << 4); break;
                }
                hold = rgb12(c12);
                row[x] = hold;
            } else if (dpf) {
                int p1 = (idx & 1) | ((idx >> 1) & 2) | ((idx >> 2) & 4);
                int p2 = ((idx >> 1) & 1) | ((idx >> 2) & 2) | ((idx >> 3) & 4);
                int c;
                if (pf2pri) c = p2 ? p2 + 8 : p1;
                else c = p1 ? p1 : (p2 ? p2 + 8 : 0);
                row[x] = pal[c];
            } else if (ehb && idx >= 32) {
                uint16_t c = (CR(R_COLOR00 + (idx & 31) * 2) >> 1) & 0x777;
                row[x] = rgb12(c);
            } else {
                row[x] = pal[idx & 31];
            }
        }
        (void)hold;
    }

    copper_run(line, 0xE2);
}
