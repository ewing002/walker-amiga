/* Custom-chip registers as seen by the game code, interrupts and the frame clock.
 *
 * The game's own code runs natively (recompiled). It still describes its screen with a copper
 * list and starts blits by writing registers, so this layer keeps the register values the game
 * writes and acts on them: the display is drawn line by line in step with real time (50 Hz PAL),
 * blits are carried out at once in C, and the game's interrupt handlers are called from the
 * frame clock (VBlank) at safe points (POLL in the generated code).
 */
#include "rt/rt.h"
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint16_t custom[256] GSTATE;
uint16_t dmacon GSTATE, intena GSTATE, intreq GSTATE;
int hw_line GSTATE;
int hw_trace;
uint32_t rt_poll_ctr GSTATE;
uint64_t rt_poll_at GSTATE;
volatile int rt_irq_pending GSTATE;

#define FRAME_T (PAL_LINES * 227.5 / 3546895.0)     /* 20.03 ms */
#define LINE_T  (FRAME_T / PAL_LINES)

static double frame_t0 GSTATE;
static int irq_depth GSTATE;
static unsigned irq_count GSTATE;
unsigned irq_level_count[8] GSTATE;

/* ------------------------------------------------------------------ CIA
 * Ports (fire buttons), interrupt control and the two 16-bit timers per CIA, which count the
 * E clock (709379 Hz PAL). The intro's music is paced by a CIA-B timer interrupt. */
#define E_CLOCK 709379.0
typedef struct {
    uint8_t r[16];
    uint8_t icr_mask, icr_data;
    uint16_t cnt[2], latch[2];
    int irq_bit;             /* INTREQ bit raised when an enabled ICR source fires */
} cia_t;
static cia_t ciaa GSTATE, ciab GSTATE;
static double cia_t0 GSTATE;
uint8_t cia_fire;          /* bit6 = port 1 fire, bit7 = port 2 fire (1 = pressed); set by main.c */
uint16_t joy1dat GSTATE;          /* port 2 joystick counters, set by main.c */
uint16_t joy0dat GSTATE;          /* port 1 mouse counters (Y high byte, X low byte), set by main.c */
uint8_t pot_buttons;       /* bit0 = port 1 right button, bit1 = port 2 second button (1 = pressed) */

/* keyboard: raw key codes go through the CIA-A serial port, one at a time */
static uint8_t keyq[64];
static int keyq_n;
static double key_last GSTATE;
void hw_key_event(int raw, int down)
{
    if (keyq_n < 64) keyq[keyq_n++] = (uint8_t)(raw | (down ? 0 : 0x80));
}
extern int blt_zero;
extern uint64_t blt_busy_until;

static void cia_irq(cia_t *c, int src)
{
    c->icr_data |= (uint8_t)(1 << src);
    if (c->icr_mask & (1 << src)) hw_request_irq(c->irq_bit);
}

static void cia_advance(cia_t *c, uint32_t ticks)
{
    for (int t = 0; t < 2; t++) {
        uint8_t *cr = &c->r[0xE + t];
        if (!(*cr & 1)) continue;
        if (t == 1 && (*cr & 0x60)) continue;          /* timer B counting timer A underflows: unused */
        uint32_t left = ticks;
        while (left) {
            uint32_t cur = c->cnt[t] ? c->cnt[t] : 0x10000;
            if (left < cur) { c->cnt[t] = (uint16_t)(cur - left); break; }
            left -= cur;
            cia_irq(c, t);
            c->cnt[t] = c->latch[t];
            if (*cr & 8) { *cr &= ~1; break; }        /* one-shot */
            if (!c->latch[t]) break;
        }
    }
}

static void cia_update(void)
{
    double now = platform_time();
    uint32_t ticks = (uint32_t)((now - cia_t0) * E_CLOCK);
    if (!ticks) return;
    cia_t0 += ticks / E_CLOCK;
    if (ticks > 200000) ticks = 200000;
    cia_advance(&ciaa, ticks);
    cia_advance(&ciab, ticks);
}

static uint32_t cia_read(cia_t *c, int reg, int is_a)
{
    switch (reg) {
    case 0x0:
        if (is_a) return (c->r[0] & c->r[2]) | (~c->r[2] & (0xFF & ~cia_fire));
        return c->r[0] | ~c->r[2];
    case 0x4: cia_update(); return c->cnt[0] & 0xFF;
    case 0x5: cia_update(); return c->cnt[0] >> 8;
    case 0x6: cia_update(); return c->cnt[1] & 0xFF;
    case 0x7: cia_update(); return c->cnt[1] >> 8;
    case 0xD: { uint8_t v = c->icr_data; c->icr_data = 0; return v ? (v | 0x80) : 0; }
    case 0xC: if (hw_trace && is_a) fprintf(stderr, "SDR read %02X\n", c->r[0xC]); return c->r[0xC];
    default: return c->r[reg];
    }
}
static void cia_write(cia_t *c, int reg, uint32_t v)
{
    cia_update();
    switch (reg) {
    case 0xD:
        if (v & 0x80) c->icr_mask |= v & 0x7F; else c->icr_mask &= ~v;
        if (c->icr_data & c->icr_mask) hw_request_irq(c->irq_bit);
        return;
    case 0x4: case 0x6:
        c->latch[(reg - 4) >> 1] = (c->latch[(reg - 4) >> 1] & 0xFF00) | (uint8_t)v;
        return;
    case 0x5: case 0x7: {
        int t = (reg - 5) >> 1;
        c->latch[t] = (uint16_t)((c->latch[t] & 0xFF) | (v << 8));
        if (hw_trace) fprintf(stderr, "cia%c timer %c latch = %u (%.2f Hz) cra/crb %02X line %d\n", c ==&ciaa ? 'A' : 'B', 'A' + t, c->latch[t], 709379.0 / (c->latch[t] + 1), c->r[0xE + t], hw_line);
        if (!(c->r[0xE + t] & 1)) {                  /* stopped: load counter; one-shot starts */
            c->cnt[t] = c->latch[t];
            if (c->r[0xE + t] & 8) c->r[0xE + t] |= 1;
        }
        return;
    }
    case 0xE: case 0xF: {
        int t = reg - 0xE;
        if (v & 0x10) c->cnt[t] = c->latch[t];       /* force load (strobe) */
        c->r[reg] = (uint8_t)(v & ~0x10);
        return;
    }
    default:
        c->r[reg] = (uint8_t)v;
    }
}

/* ------------------------------------------------------------------ register access */
static uint32_t beam_hpos(void)
{
    double t = platform_time() - frame_t0 - hw_line * LINE_T;
    int h = (int)(t / LINE_T * 227);
    return h < 0 ? 0 : h > 226 ? 226 : h;
}

uint32_t hw_read16(uint32_t a)
{
    if (a >= 0xDFF000 && a < 0xDFF200) {
        int r = a & 0x1FE;
        switch (r) {
        case R_DMACONR: return dmacon | (blt_zero ? 0x2000 : 0) | (rt_cyc < blt_busy_until ? 0x4000 : 0);
        case R_VPOSR: rt_poll(); return 0x8000 | ((hw_line >> 8) & 1);
        case R_VHPOSR: rt_poll(); return ((hw_line & 0xFF) << 8) | beam_hpos();
        case R_JOY0DAT: return joy0dat;
        case R_JOY1DAT: return joy1dat;
        case R_POTGOR: return 0xFF00 & ~((pot_buttons & 1) ? 0x0400 : 0) & ~((pot_buttons & 2) ? 0x4000 : 0);
        case R_INTENAR: return intena;
        case R_INTREQR: rt_poll(); return intreq;
        case R_ADKCONR: return CR(R_ADKCON);
        default: return CR(r);
        }
    }
    if ((a & 0xFFF000) == 0xBFE000 || (a & 0xFFF000) == 0xBFD000)
        return (hw_read8(a) << 8) | hw_read8(a + 1);
    return 0;
}

uint32_t hw_read8(uint32_t a)
{
    if (a >= 0xDFF000 && a < 0xDFF200) {
        uint32_t w = hw_read16(a & ~1u);
        return (a & 1) ? (w & 0xFF) : (w >> 8);
    }
    if ((a & 0xFFF000) == 0xBFE000) return (a & 1) ? cia_read(&ciaa, (a >> 8) & 15, 1) : 0xFF;
    if ((a & 0xFFF000) == 0xBFD000) return (a & 1) ? 0xFF : cia_read(&ciab, (a >> 8) & 15, 0);
    return 0;
}

static void setclr(uint16_t *reg, uint32_t v)
{
    if (v & 0x8000) *reg |= v & 0x7FFF; else *reg &= ~v;
}

void hw_write16(uint32_t a, uint32_t v)
{
    if (a >= 0xDFF000 && a < 0xDFF200) {
        int r = a & 0x1FE;
        v &= 0xFFFF;
        if (hw_trace > 1 && r >= R_COP1LCH && r <= R_COPJMP2)
            fprintf(stderr, "copper reg %03X = %04X at line %d (safe point $%06X)\n", r, v, hw_line, rt_pc);
        switch (r) {
        case R_DMACON: { uint16_t od = dmacon; setclr(&dmacon, v); dmacon &= 0x07FF; audio_dmacon(od, dmacon); return; }
        case R_INTENA: setclr(&intena, v); hw_deliver_irqs(); return;
        case R_INTREQ: setclr(&intreq, v); hw_deliver_irqs(); return;
        case R_ADKCON: setclr(&CR(R_ADKCON), v); return;
        case R_COPJMP1: copper_jump(1); return;
        case R_COPJMP2: copper_jump(2); return;
        case R_BLTSIZE: CR(r) = (uint16_t)v; blitter_start(); return;
        default:
            if (r >= R_SPR0POS && r < R_SPR0POS + 0x40) { sprite_reg_write(r, (uint16_t)v); return; }
            CR(r) = (uint16_t)v; return;
        }
    }
    if ((a & 0xFFF000) == 0xBFE000 || (a & 0xFFF000) == 0xBFD000) {
        hw_write8(a, v >> 8); hw_write8(a + 1, v & 0xFF);
    }
}

void hw_write8(uint32_t a, uint32_t v)
{
    if (a >= 0xDFF000 && a < 0xDFF200) { hw_write16(a & ~1u, (v << 8) | (v & 0xFF)); return; }
    if ((a & 0xFFF000) == 0xBFE000) { if (a & 1) cia_write(&ciaa, (a >> 8) & 15, v); return; }
    if ((a & 0xFFF000) == 0xBFD000) { if (!(a & 1)) cia_write(&ciab, (a >> 8) & 15, v); return; }
}

/* ------------------------------------------------------------------ interrupts */
static int level_of(uint16_t act)
{
    if (act & 0x6000) return 6;
    if (act & 0x1800) return 5;
    if (act & 0x0780) return 4;
    if (act & 0x0070) return 3;
    if (act & 0x0008) return 2;
    return 1;
}

void hw_request_irq(int bit) { intreq |= 1u << bit; }

void hw_deliver_irqs(void)
{
    int guard = 0;
    for (;;) {
        if (!(intena & 0x4000)) return;
        uint16_t act = intena & intreq & 0x3FFF;
        if (!act) return;
        int level = level_of(act);
        if (level <= (int)(SR_hi & 7)) return;
        if (++guard > 64) { fprintf(stderr, "hw: interrupt level %d is never acknowledged\n", level); exit(8); }
        uint32_t sr = rt_get_sr();
        A7 -= 4; WL(A7, 0xFFFFFFFFu);      /* no real return PC: the handler returns via rte */
        A7 -= 2; WW(A7, sr);
        uint32_t sp = A7;
        SR_hi = (SR_hi & 0x58) | 0x20 | level;
        uint32_t vec = RL(0x60 + level * 4);
        irq_depth++; irq_count++; irq_level_count[level]++;
        uint64_t c0 = rt_cyc; int l0 = hw_line;
        rt_call(vec);
        if (rt_cyc - c0 > 9000 && getenv("WALKER_PROF")) fprintf(stderr, "irq: level %d handler $%06X took %u cycles (delivered at line %d, intreq bits %04X)%c", level, vec, (unsigned)(rt_cyc - c0), l0, act, 10);
        irq_depth--;
        if (A7 != sp + 6) { fprintf(stderr, "hw: interrupt handler $%06X unbalanced stack\n", vec); exit(8); }
    }
}

void rt_rte(void)
{
    rt_set_sr(RW(A7));
    A7 += 6;
}

void rt_trap(int n, uint32_t ret)
{
    fprintf(stderr, "rt: trap/exception %d at $%06X not supported\n", n, ret);
    exit(7);
}

void rt_reset(void) { }

/* stop #imm: wait for the next interrupt */
void rt_stop(void)
{
    unsigned c = irq_count;
    while (irq_count == c) { rt_cyc += 256; rt_poll(); }     /* the stopped CPU: time passes */
}

/* ------------------------------------------------------------------ frame clock */
static void end_frame(void)
{
    platform_present();
    platform_events();
    frame_t0 += FRAME_T;
    hw_line = 0;
    display_frame_start();
    hw_request_irq(INT_VERTB);
}

void rt_poll(void)
{
    static int busy;
    rt_poll_at = rt_cyc + 220;        /* next poll: ~half a raster line (454 cycles) later */
    if (busy) return;
    state_service();                  /* F6/F7: save or load at this point (state.c) */
    busy = 1;
    cia_update();
    if (keyq_n && !(ciaa.icr_data & 8)) {
        double t = platform_time();
        if (t - key_last > 0.004) {          /* give the game time to fetch and acknowledge each key */
            uint8_t d = keyq[0];
            for (int k = 1; k < keyq_n; k++) keyq[k - 1] = keyq[k];
            keyq_n--;
            ciaa.r[0xC] = (uint8_t)~((d << 1) | (d >> 7));
            cia_irq(&ciaa, 3);
            key_last = t;
            if (hw_trace) fprintf(stderr, "key %02X -> CIA-A (icr mask %02X, intena %04X)\n", d, ciaa.icr_mask, intena);
        }
    }
    double now = platform_time();
    if (now - frame_t0 > 50 * FRAME_T) {     /* absurd gap: resync instead of replaying it */
        frame_t0 = now - hw_line * LINE_T;
    }
    int target = (int)((now - frame_t0) / LINE_T);
    /* debug: WALKER_PROF=<hex safe point>: per frame, the beam line at which the program first got there
     * (e.g. its wait-for-vblank loop: how long the frame's work took) and the biggest jump between polls */
    static long prof_pc = -2;
    static int prof_first = -1, prof_jump, prof_jline; static uint32_t prof_jpc;
    if (prof_pc == -2) { const char *e = getenv("WALKER_PROF"); prof_pc = e ? strtol(e, NULL, 16) : -1; }
    if (prof_pc >= 0) {
        if (target - hw_line > prof_jump) { prof_jump = target - hw_line; prof_jpc = rt_pc; prof_jline = hw_line; }
        if ((long)rt_pc == prof_pc && prof_first < 0) prof_first = target;
    }
    while (hw_line < target) {
        display_line(hw_line);
        hw_line++;
        if (hw_line >= PAL_LINES) {
            if (prof_pc >= 0) {
                fprintf(stderr, "prof: reached at line %d, max jump %d lines at line %d (safe point $%06X)\n", prof_first, prof_jump, prof_jline, prof_jpc);
                prof_first = -1; prof_jump = 0;
            }
            end_frame(); target -= PAL_LINES;
        }
    }
    audio_run(now);
    busy = 0;
    hw_deliver_irqs();
    platform_sync();          /* real time: wait if the program's clock is ahead of the wall clock */
}

void hw_init(void)
{
    memset(custom, 0, sizeof custom);
    dmacon = intena = intreq = 0;
    memset(&ciaa, 0, sizeof ciaa); memset(&ciab, 0, sizeof ciab);
    ciaa.irq_bit = INT_PORTS; ciab.irq_bit = INT_EXTER;
    frame_t0 = cia_t0 = platform_time();
    hw_line = 0;
    display_frame_start();
}

/* after a load (state.c): keys typed before it belong to the abandoned timeline */
void hw_after_load(void)
{
    keyq_n = 0;
}
