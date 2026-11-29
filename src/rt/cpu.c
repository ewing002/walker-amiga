/* CPU-side helpers for the recompiled code: status register, the arithmetic instructions that are
 * too long to inline (shifts, division, BCD, movep) and address -> function dispatch. */
#include "rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t D0 GSTATE, D1 GSTATE, D2 GSTATE, D3 GSTATE, D4 GSTATE, D5 GSTATE, D6 GSTATE, D7 GSTATE;
uint32_t A0 GSTATE, A1 GSTATE, A2 GSTATE, A3 GSTATE, A4 GSTATE, A5 GSTATE, A6 GSTATE, A7 GSTATE;
uint32_t USP GSTATE;
uint32_t fX GSTATE, fN GSTATE, fZ GSTATE, fV GSTATE, fC GSTATE;
uint32_t SR_hi GSTATE = 0x27;
uint8_t *MEM;
uint32_t rt_cycles GSTATE;
uint32_t rt_pc GSTATE;
uint64_t rt_cyc GSTATE;

/* ---------------------------------------------------------------- status register */
uint32_t rt_get_sr(void)
{
    return (SR_hi << 8) | (fX << 4) | (fN << 3) | (fZ << 2) | (fV << 1) | fC;
}
void rt_set_ccr(uint32_t v)
{
    fX = (v >> 4) & 1; fN = (v >> 3) & 1; fZ = (v >> 2) & 1; fV = (v >> 1) & 1; fC = v & 1;
}
void rt_set_sr(uint32_t v)
{
    rt_set_ccr(v);
    SR_hi = (v >> 8) & 0xFF;   /* supervisor/user stack switching is not used by the game (always S) */
}

/* ---------------------------------------------------------------- division */
uint32_t rt_divu(uint32_t d, uint32_t s)
{
    s &= 0xFFFF;
    if (!s) { rt_trap(-5, 0); return d; }
    uint32_t q = d / s, r = d % s;
    fC = 0;
    if (q > 0xFFFF) { fV = 1; fN = 1; return d; }
    fV = 0; fN = (q >> 15) & 1; fZ = (q == 0);
    return (r << 16) | q;
}
uint32_t rt_divs(uint32_t d, uint32_t s)
{
    int32_t ss = (int16_t)s, dd = (int32_t)d;
    if (!ss) { rt_trap(-5, 0); return d; }
    if (dd == INT32_MIN && ss == -1) { fV = 1; fC = 0; fN = 1; return d; }
    int32_t q = dd / ss, r = dd % ss;
    fC = 0;
    if (q < -32768 || q > 32767) { fV = 1; fN = 1; return d; }
    fV = 0; fN = ((uint32_t)q >> 15) & 1; fZ = ((q & 0xFFFF) == 0);
    return ((uint32_t)(r & 0xFFFF) << 16) | ((uint32_t)q & 0xFFFF);
}

/* ---------------------------------------------------------------- shifts / rotates */
static inline uint32_t msk(int sz) { return sz == 1 ? 0xFFu : sz == 2 ? 0xFFFFu : 0xFFFFFFFFu; }
static inline int bits(int sz) { return sz * 8; }
static inline void nz(uint32_t r, int sz) { fN = (r >> (bits(sz) - 1)) & 1; fZ = (r & msk(sz)) == 0; }

uint32_t rt_lsl(uint32_t v, uint32_t n, int sz)
{
    v &= msk(sz); fV = 0;
    if (!n) { fC = 0; nz(v, sz); return v; }
    int b = bits(sz);
    fC = n <= (uint32_t)b ? (uint32_t)(((uint64_t)v << n) >> b) & 1 : 0;
    fX = fC;
    v = n >= (uint32_t)b ? 0 : (v << n) & msk(sz);
    nz(v, sz);
    return v;
}
uint32_t rt_lsr(uint32_t v, uint32_t n, int sz)
{
    v &= msk(sz); fV = 0;
    if (!n) { fC = 0; nz(v, sz); return v; }
    int b = bits(sz);
    fC = n <= (uint32_t)b ? (v >> (n - 1)) & 1 : 0;
    fX = fC;
    v = n >= (uint32_t)b ? 0 : v >> n;
    nz(v, sz);
    return v;
}
uint32_t rt_asl(uint32_t v, uint32_t n, int sz)
{
    v &= msk(sz);
    if (!n) { fC = fV = 0; nz(v, sz); return v; }
    int b = bits(sz);
    uint32_t sign = 1u << (b - 1), vv = 0;
    for (uint32_t i = 0; i < n; i++) {
        fC = (v & sign) ? 1 : 0;
        v = (v << 1) & msk(sz);
        if (((v & sign) ? 1u : 0u) != fC) vv = 1;
    }
    fV = vv; fX = fC; nz(v, sz);
    return v;
}
uint32_t rt_asr(uint32_t v, uint32_t n, int sz)
{
    v &= msk(sz); fV = 0;
    if (!n) { fC = 0; nz(v, sz); return v; }
    int b = bits(sz);
    uint32_t sign = v & (1u << (b - 1));
    for (uint32_t i = 0; i < n; i++) { fC = v & 1; v = (v >> 1) | sign; }
    fX = fC; nz(v, sz);
    return v;
}
uint32_t rt_rol(uint32_t v, uint32_t n, int sz)
{
    v &= msk(sz); fV = 0;
    int b = bits(sz);
    if (!n) { fC = 0; nz(v, sz); return v; }
    n %= (uint32_t)b;
    if (n) v = ((v << n) | (v >> (b - n))) & msk(sz);
    fC = v & 1; nz(v, sz);
    return v;
}
uint32_t rt_ror(uint32_t v, uint32_t n, int sz)
{
    v &= msk(sz); fV = 0;
    int b = bits(sz);
    if (!n) { fC = 0; nz(v, sz); return v; }
    n %= (uint32_t)b;
    if (n) v = ((v >> n) | (v << (b - n))) & msk(sz);
    fC = (v >> (b - 1)) & 1; nz(v, sz);
    return v;
}
uint32_t rt_roxl(uint32_t v, uint32_t n, int sz)
{
    v &= msk(sz); fV = 0;
    int b = bits(sz);
    for (uint32_t i = 0; i < n; i++) { uint32_t out = (v >> (b - 1)) & 1; v = ((v << 1) | fX) & msk(sz); fX = out; }
    fC = fX; nz(v, sz);
    return v;
}
uint32_t rt_roxr(uint32_t v, uint32_t n, int sz)
{
    v &= msk(sz); fV = 0;
    int b = bits(sz);
    for (uint32_t i = 0; i < n; i++) { uint32_t out = v & 1; v = (v >> 1) | (fX << (b - 1)); fX = out; }
    fC = fX; nz(v, sz);
    return v;
}

/* ---------------------------------------------------------------- BCD
 * Same algorithm as the real 68000 (as documented by MAME's Musashi core), including the
 * results for invalid BCD digits and the officially undefined V flag. */
uint32_t rt_abcd(uint32_t d, uint32_t s)
{
    uint32_t res = (s & 15) + (d & 15) + fX;
    uint32_t v = ~res;
    if (res > 9) res += 6;
    res += (s & 0xF0) + (d & 0xF0);
    fC = fX = res > 0x99;
    if (fC) res -= 0xA0;
    v &= res;
    fV = (v >> 7) & 1;
    fN = (res >> 7) & 1;
    res &= 0xFF;
    if (res) fZ = 0;
    return res;
}
uint32_t rt_sbcd(uint32_t d, uint32_t s)
{
    uint32_t res = (d & 15) - (s & 15) - fX;
    uint32_t v = ~res;
    if (res > 9) res -= 6;
    res += (d & 0xF0) - (s & 0xF0);
    fC = fX = res > 0x99;
    if (fC) res += 0xA0;
    res &= 0xFF;
    v &= ~res;
    fV = (v >> 7) & 1;
    fN = (res >> 7) & 1;
    if (res) fZ = 0;
    return res;
}
uint32_t rt_nbcd(uint32_t d)
{
    uint32_t res = (0x9A - d - fX) & 0xFF;
    if (res != 0x9A) {
        uint32_t v = ~res;
        if ((res & 0x0F) == 0x0A) res = (res & 0xF0) + 0x10;
        res &= 0xFF;
        v &= res;
        fV = (v >> 7) & 1;
        if (res) fZ = 0;
        fC = fX = 1;
        fN = (res >> 7) & 1;
        return res;
    }
    fV = 0; fC = fX = 0;
    fN = (res >> 7) & 1;
    return d;     /* unchanged when the result would be 0x9A (i.e. 0 with no borrow) */
}

/* ---------------------------------------------------------------- movep */
void rt_movep_w(uint32_t a, uint32_t d, int sz)
{
    if (sz == 4) { WB(a, d >> 24); WB(a + 2, d >> 16); WB(a + 4, d >> 8); WB(a + 6, d); }
    else { WB(a, d >> 8); WB(a + 2, d); }
}
uint32_t rt_movep_r(uint32_t a, uint32_t d, int sz)
{
    if (sz == 4) return (RB(a) << 24) | (RB(a + 2) << 16) | (RB(a + 4) << 8) | RB(a + 6);
    return (d & 0xFFFF0000u) | (RB(a) << 8) | RB(a + 2);
}

/* ---------------------------------------------------------------- debugging */
void rt_dump_state(void)
{
    const char *dp = getenv("WALKER_DUMP");     /* debugging: full memory image on fatal errors */
    if (dp) { FILE *f = fopen(dp, "wb"); if (f) { fwrite(MEM, 1, 1 << 24, f); fclose(f); } }
    fprintf(stderr, "last safe point $%06X  sr %04X\n68k stack:", rt_pc, rt_get_sr());
    for (int k = 0; k < 16; k++) fprintf(stderr, " %08X", RL(A7 + k * 4));
    fprintf(stderr, "\nD:");
    uint32_t d[8] = { D0, D1, D2, D3, D4, D5, D6, D7 }, a[8] = { A0, A1, A2, A3, A4, A5, A6, A7 };
    for (int k = 0; k < 8; k++) fprintf(stderr, " %08X", d[k]);
    fprintf(stderr, "\nA:");
    for (int k = 0; k < 8; k++) fprintf(stderr, " %08X", a[k]);
    fprintf(stderr, "\n");
}

/* ---------------------------------------------------------------- dispatch */
typedef struct { const char *name; const rt_func_t *tab; unsigned n; int resident; const uint32_t *code; unsigned ncode; } unit_t;
static unit_t units[16];
static int nunits;
/* Memory map of the swappable modules: every unpacked code/data file registers its address range
 * with the unit that was recompiled from it. A computed call goes to the unit whose range holds the
 * address (the newest load wins; older code stays valid until it is overwritten). */
typedef struct { uint32_t start, end; const unit_t *u; } region_t;
static region_t regions[32] GSTATE;
static int nregions GSTATE;

void rt_register_unit(const char *name, const rt_func_t *tab, unsigned n, int resident)
{
    units[nunits].name = name; units[nunits].tab = tab; units[nunits].n = n; units[nunits].resident = resident;
    nunits++;
}
static rt_fn find_in(const unit_t *u, uint32_t a)
{
    unsigned lo = 0, hi = u->n;
    while (lo < hi) {
        unsigned m = (lo + hi) / 2;
        if (u->tab[m].addr == a) return u->tab[m].fn;
        if (u->tab[m].addr < a) lo = m + 1; else hi = m;
    }
    return NULL;
}
int rt_map_module(const char *name, uint32_t start, uint32_t len)
{
    const unit_t *u = NULL;
    for (int i = 0; i < nunits; i++)
        if (!units[i].resident && !strcmp(units[i].name, name)) u = &units[i];
    uint32_t end = start + len;
    region_t keep[64];
    int k = 0;
    for (int i = 0; i < nregions; i++) {        /* cut away what the new file overwrote */
        region_t r = regions[i];
        if (r.end <= start || r.start >= end) { keep[k++] = r; continue; }
        if (r.start < start) { keep[k] = r; keep[k].end = start; k++; }
        if (r.end > end) { keep[k] = r; keep[k].start = end; k++; }
    }
    if (k > 31) k = 31;
    for (int i = 0; i < k; i++) regions[i] = keep[i];
    nregions = k;
    if (nregions < 32) { regions[nregions].start = start; regions[nregions].end = end; regions[nregions].u = u; nregions++; }
    if (!u) fprintf(stderr, "rt: no recompiled unit for module %s\n", name);
    return u != NULL;
}
static const region_t *region_at(uint32_t a)
{
    for (int i = nregions - 1; i >= 0; i--)
        if (a >= regions[i].start && a < regions[i].end) return &regions[i];
    return NULL;
}
int (*rt_call_override)(uint32_t addr);

/* name of the module whose code is loaded at this address (NULL if none) */
const char *rt_module_at(uint32_t a)
{
    const region_t *r = region_at(a & ADDR_MASK);
    return r && r->u ? r->u->name : NULL;
}

void rt_register_code(const char *name, const uint32_t *ranges, unsigned n)
{
    for (int i = 0; i < nunits; i++)
        if (!strcmp(units[i].name, name)) { units[i].code = ranges; units[i].ncode = n; }
}

/* self-modifying code detector (debug builds with RT_SMC): is this address an instruction byte of
 * recompiled code that is currently in memory? */
static int in_code(const unit_t *u, uint32_t a)
{
    if (!u || !u->code) return 0;
    unsigned lo = 0, hi = u->ncode;
    while (lo < hi) {
        unsigned m = (lo + hi) / 2;
        if (a < u->code[2 * m]) hi = m;
        else if (a >= u->code[2 * m + 1]) lo = m + 1;
        else return 1;
    }
    return 0;
}
/* hits are collected and reported at exit, keeping only code that is still the loaded module's
 * (writes that merely load a new module over old code are not self-modification) */
typedef struct { uint32_t addr, pc; const unit_t *u; unsigned count; } smc_t;
static smc_t smc[4096];
static int nsmc;
static void smc_report(void)
{
    int shown = 0;
    for (int i = 0; i < nsmc; i++) {
        const region_t *r = region_at(smc[i].addr);
        const unit_t *now = r ? r->u : NULL;
        if (smc[i].u && smc[i].u != now) continue;
        if (shown++ < 200)
            fprintf(stderr, "SMC: %s code $%06X written %u times, first near safe point $%06X\n",
                    smc[i].u ? smc[i].u->name : "gm", smc[i].addr, smc[i].count, smc[i].pc);
    }
    fprintf(stderr, "SMC: %d locations in currently loaded code\n", shown);
}
void rt_smc_check(uint32_t a, int n)
{
    static long watch = -2;
    if (watch == -2) { const char *w = getenv("WALKER_WATCH"); watch = w ? strtol(w, NULL, 16) : -1; }
    if (watch >= 0 && (uint32_t)watch >= a && (uint32_t)watch < a + n) {
        static unsigned shown;
        static long skip = -1;
        extern int hw_line;
        if (skip < 0) { const char *k = getenv("WALKER_WATCH_SKIP"); skip = k ? atol(k) : 0; }
        if (shown++ >= (unsigned long)skip && shown < (unsigned long)skip + 2000)
            fprintf(stderr, "WATCH: line %3d write %d bytes at $%06X, last safe point $%06X, D0=%08X D1=%08X A0=%08X A1=%08X old=%04X\n",
                    hw_line, n, a, rt_pc, D0, D1, A0, A1, ((unsigned)MEM[watch & ~1] << 8) | MEM[(watch & ~1) + 1]);
    }
    for (int k = 0; k < n; k++) {
        uint32_t x = (a + k) & ADDR_MASK;
        const region_t *r = region_at(x);
        const unit_t *u = r ? r->u : NULL;
        int hit = u ? in_code(u, x) : 0;
        for (int i = 0; !hit && i < nunits; i++) if (units[i].resident && in_code(&units[i], x)) { hit = 1; u = NULL; }
        if (!hit) continue;
        uint32_t key = x & ~1u;
        for (int i = nsmc - 1; i >= 0; i--)
            if (smc[i].addr == key && smc[i].u == u) { smc[i].count++; return; }
        if (!nsmc) atexit(smc_report);
        if (nsmc < 4096) { smc[nsmc].addr = key; smc[nsmc].pc = rt_pc; smc[nsmc].u = u; smc[nsmc].count = 1; nsmc++; }
        return;
    }
}

/* Code copied to another address at run time (e.g. a routine moved out of the way before its
 * memory is overwritten): recognise it by its bytes and run the recompiled original. */
typedef struct { uint32_t addr; rt_fn fn; const uint8_t *sig; } alias_t;
static alias_t aliases[64] GSTATE;
static int naliases GSTATE;

static int unit_mapped(const unit_t *u)
{
    if (u->resident) return 1;
    for (int i = 0; i < nregions; i++) if (regions[i].u == u) return 1;
    return 0;
}

static rt_fn find_copy(uint32_t a)
{
    for (int k = 0; k < naliases; k++)
        if (aliases[k].addr == a && !memcmp(MEM + a, aliases[k].sig, 16)) return aliases[k].fn;
    const rt_func_t *hit = NULL;
    const char *hit_unit = NULL;
    int hits = 0;
    for (int i = 0; i < nunits; i++) {
        if (!unit_mapped(&units[i])) continue;
        for (unsigned j = 0; j < units[i].n; j++) {
            const rt_func_t *t = &units[i].tab[j];
            if (t->sig && a + 16 <= 0x1000000 && !memcmp(MEM + a, t->sig, 16)) {
                hits++; hit = t; hit_unit = units[i].name;
            }
        }
    }
    if (hits != 1) return NULL;
    /* inside a loaded module's own area an identical-looking routine is usually a different routine
     * that merely starts the same way: pc-relative code must then be recompiled at its own address */
    if (hit->pcrel && region_at(a) && region_at(a)->u) return NULL;
    fprintf(stderr, "rt: $%06X runs a copy of %s routine $%06X%s\n", a, hit_unit, hit->addr,
            hit->pcrel ? " (WARNING: uses pc-relative addressing)" : "");
    if (naliases < 64) { aliases[naliases].addr = a; aliases[naliases].fn = hit->fn; aliases[naliases].sig = hit->sig; naliases++; }
    return hit->fn;
}

const char *rt_learn_file;
void (*rt_fatal_hook)(const char *msg);

static rt_fn lookup(uint32_t a)
{
    a &= ADDR_MASK;
    rt_fn f = NULL;
    const region_t *r = region_at(a);
    const unit_t *m = r ? r->u : NULL;
    if (m) f = find_in(m, a);
    for (int i = 0; !f && i < nunits; i++)
        if (units[i].resident) f = find_in(&units[i], a);
    if (!f) f = find_copy(a);
    if (!f) {
        /* a jump slot written at run time (jmp abs.l / jmp abs.w / bra.w): follow it */
        static int depth;
        uint32_t op = RW(a), t = 0;
        if (op == 0x4EF9) t = RL(a + 2);
        else if (op == 0x4EF8) t = (uint32_t)(int32_t)(int16_t)RW(a + 2);
        else if (op == 0x6000) t = a + 2 + (uint32_t)(int32_t)(int16_t)RW(a + 2);
        if ((op == 0x4EF9 || op == 0x4EF8 || op == 0x6000) && depth < 4) { depth++; f = lookup(t); depth--; }
        if (f) return f;
    }
    if (!f) {
        fprintf(stderr, "rt: no recompiled function at $%06X (module %s) - add it as an entry point\n",
                a, m ? m->name : "-");
        rt_dump_state();
        if (rt_learn_file && (m || !r)) {
            /* record the address so the recompiler picks it up as an entry point next time */
            FILE *lf = fopen(rt_learn_file, "a");
            if (lf) { fprintf(lf, "%s 0x%06X\n", m ? m->name : "gm", a); fclose(lf); }
        }
        if (rt_fatal_hook) {
            char msg[256];
            snprintf(msg, sizeof msg, "Unknown code address $%06X (module %s).", a, m ? m->name : "-");
            rt_fatal_hook(msg);
        }
        exit(3);
    }
    return f;
}
void rt_call(uint32_t addr) { if (rt_call_override && rt_call_override(addr & ADDR_MASK)) return; lookup(addr)(); }
void rt_jump(uint32_t addr) { lookup(addr)(); }

void rt_bad_return(uint32_t ra, uint32_t sp_before)
{
    fprintf(stderr, "rt: stack mismatch after call returning to $%06X (sp $%06X, expected $%06X)\n", ra, A7, sp_before);
    exit(4);
}
void rt_fallthrough(uint32_t addr) { fprintf(stderr, "rt: flow falls out of recompiled code at $%06X\n", addr); rt_dump_state(); exit(5); }
void rt_illegal(uint32_t pc) { fprintf(stderr, "rt: illegal instruction at $%06X\n", pc); exit(6); }
void rt_chk(uint32_t d, uint32_t bound, uint32_t pc)
{
    int16_t v = (int16_t)d, b = (int16_t)bound;
    if (v < 0 || v > b) { fN = v < 0; rt_trap(-6, pc); }
}
