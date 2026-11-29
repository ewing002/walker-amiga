/* Blitter operations, carried out at once in C when the game starts a blit (BLTSIZE write).
 * Area mode with shifts, first/last word masks, ascending/descending order and area fill.
 * The game sees the operation as already finished (BBUSY never set). */
#include "rt/rt.h"
#include "hw.h"
#include <stdio.h>

int blt_zero GSTATE;
static int warned_line;
uint32_t blit_count GSTATE;
int blit_trace;

static inline uint32_t ptr(int r) { return (((uint32_t)CR(r) << 16) | CR(r + 2)) & 0x1FFFFE; }
static inline void setptr(int r, uint32_t v) { CR(r) = (uint16_t)(v >> 16) & 0x1F; CR(r + 2) = (uint16_t)v; }

static inline uint16_t minterm(uint8_t mt, uint16_t a, uint16_t b, uint16_t c)
{
    uint16_t d = 0;
    if (mt & 0x80) d |= a & b & c;
    if (mt & 0x40) d |= a & b & ~c;
    if (mt & 0x20) d |= a & ~b & c;
    if (mt & 0x10) d |= a & ~b & ~c;
    if (mt & 0x08) d |= ~a & b & c;
    if (mt & 0x04) d |= ~a & b & ~c;
    if (mt & 0x02) d |= ~a & ~b & c;
    if (mt & 0x01) d |= ~a & ~b & ~c;
    return d;
}

uint64_t blt_busy_until GSTATE;      /* rt_cyc value at which the current blit is over */

void blitter_start(void)
{
    uint16_t con0 = CR(R_BLTCON0), con1 = CR(R_BLTCON1), size = CR(R_BLTSIZE);
    int h = size >> 6, w = size & 63;
    if (!h) h = 1024;
    if (!w) w = 64;
    blit_count++;
    if (blit_trace)
        fprintf(stderr, "blit #%u con0 %04X con1 %04X size %dx%d A %06X B %06X C %06X D %06X mod A%d B%d C%d D%d fwm %04X lwm %04X adat %04X bdat %04X\n",
                blit_count, con0, con1, w, h,
                ptr(R_BLTAPTH), ptr(R_BLTBPTH), ptr(R_BLTCPTH), ptr(R_BLTDPTH), (int16_t)CR(R_BLTAMOD), (int16_t)CR(R_BLTBMOD),
                (int16_t)CR(R_BLTCMOD), (int16_t)CR(R_BLTDMOD), CR(R_BLTAFWM), CR(R_BLTALWM), CR(R_BLTADAT), CR(R_BLTBDAT));
    if (con1 & 1) {
        if (!warned_line) { warned_line = 1; fprintf(stderr, "blitter: line mode not implemented yet\n"); }
        hw_request_irq(INT_BLIT);
        return;
    }
    int ash = con0 >> 12, bsh = con1 >> 12;
    uint8_t mt = con0 & 0xFF;
    int useA = con0 & 0x800, useB = con0 & 0x400, useC = con0 & 0x200, useD = con0 & 0x100;
    {   /* time: the result is written at once, but the blitter stays "busy" (DMACONR) for as long as the
         * real one took, so the program's own wait loops pass the time - with interrupts running meanwhile,
         * as on the machine. DMA slots (colour clocks = 2 CPU cycles) per word by the channels in use. */
        static const uint8_t slots[16] = { 1, 2, 2, 3, 3, 3, 3, 4, 2, 2, 2, 3, 3, 3, 3, 4 };
        uint64_t from = blt_busy_until > rt_cyc ? blt_busy_until : rt_cyc;
        blt_busy_until = from + (uint64_t)w * h * slots[(con0 >> 8) & 15] * 2;
    }
    int desc = con1 & 2, ife = con1 & 8, efe = con1 & 0x10, fci = (con1 >> 2) & 1;
    uint32_t apt = ptr(R_BLTAPTH), bpt = ptr(R_BLTBPTH), cpt = ptr(R_BLTCPTH), dpt = ptr(R_BLTDPTH);
    int32_t amod = (int16_t)CR(R_BLTAMOD) & ~1, bmod = (int16_t)CR(R_BLTBMOD) & ~1;
    int32_t cmod = (int16_t)CR(R_BLTCMOD) & ~1, dmod = (int16_t)CR(R_BLTDMOD) & ~1;
    uint16_t adat = CR(R_BLTADAT), bdat = CR(R_BLTBDAT), cdat = CR(R_BLTCDAT);
    uint16_t afwm = CR(R_BLTAFWM), alwm = CR(R_BLTALWM);
    int inc = desc ? -2 : 2;
    uint32_t preva = 0, prevb = 0;
    int zero = 1;

    for (int y = 0; y < h; y++) {
        int carry = fci;
        for (int x = 0; x < w; x++) {
            if (useA) { adat = (uint16_t)RW(apt); apt += inc; }
            if (useB) { bdat = (uint16_t)RW(bpt); bpt += inc; }
            if (useC) { cdat = (uint16_t)RW(cpt); cpt += inc; }
            uint16_t a = adat;
            if (x == 0) a &= afwm;
            if (x == w - 1) a &= alwm;
            uint16_t as, bs;
            if (!desc) {
                as = (uint16_t)((((uint32_t)preva << 16) | a) >> ash);
                bs = (uint16_t)((((uint32_t)prevb << 16) | bdat) >> bsh);
            } else {
                as = (uint16_t)(((((uint32_t)a << 16) | preva) << ash) >> 16);
                bs = (uint16_t)(((((uint32_t)bdat << 16) | prevb) << bsh) >> 16);
            }
            preva = a; prevb = bdat;
            uint16_t d = minterm(mt, as, bs, cdat);
            if (ife || efe) {
                uint16_t out = 0;
                for (int bit = 0; bit < 16; bit++) {
                    int in = (d >> bit) & 1;
                    carry ^= in;
                    int o = efe ? carry : (carry | in);
                    out |= (uint16_t)(o << bit);
                }
                d = out;
            }
            if (d) zero = 0;
            if (useD) { WW(dpt, d); dpt += inc; }
        }
        if (desc) { apt -= useA ? amod : 0; bpt -= useB ? bmod : 0; cpt -= useC ? cmod : 0; dpt -= useD ? dmod : 0; }
        else { apt += useA ? amod : 0; bpt += useB ? bmod : 0; cpt += useC ? cmod : 0; dpt += useD ? dmod : 0; }
    }
    setptr(R_BLTAPTH, apt); setptr(R_BLTBPTH, bpt); setptr(R_BLTCPTH, cpt); setptr(R_BLTDPTH, dpt);
    CR(R_BLTADAT) = adat; CR(R_BLTBDAT) = bdat; CR(R_BLTCDAT) = cdat;
    blt_zero = zero;
    hw_request_irq(INT_BLIT);
}
