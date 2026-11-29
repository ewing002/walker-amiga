/* Native replacements for gmanager routines that talked to the floppy drive. */
#include "rt/rt.h"
#include "hw.h"
#include "rnc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char data_dir[512];
int rt_map_module(const char *name, uint32_t start, uint32_t len);
int gm_load_time = 250;            /* percent of the simulated disk/decrunch time; 0 = instant (walker.ini loadtime=) */
static char last_name[256] GSTATE;

/* Loading takes time on the real machine, and the game shows an animation meanwhile: the dots of the LOADING
 * screen are moved by the frame interrupt towards a new shape at every step of the loading code, so the
 * animation needs frames to pass. The native loader is instant; let the machine run for the time the
 * work would take (bytes at bytes_per_sec) so those interrupts get their turn. */
void f_gm_2017C2(void);             /* gm+$7C2: moves every dot a few units towards its target shape (called by the frame interrupt) */
static void load_delay(double bytes, double bytes_per_sec)
{
    if (gm_load_time <= 0 || bytes <= 0) return;
    uint64_t until = rt_cyc + (uint64_t)(bytes / bytes_per_sec * 7093790.0 * gm_load_time / 100.0);
    uint64_t frame = rt_cyc / 141876;
    while (rt_cyc < until) {
        rt_cyc += 2000; rt_poll();
        if (rt_cyc / 141876 != frame) {
            frame = rt_cyc / 141876;
            /* The dots take about 85 frames to settle into a new shape at the game's own speed, which is as long
             * as a loading step lasts here, so the letters would hardly ever stand still. Let them move 4 times
             * as fast: the shape is mostly formed, and readable, while the loading goes on. */
            uint32_t tgt = RL(0x207828);
            if (tgt >= 0x202000 && tgt < 0x204000) {
                uint32_t d[8] = { D0, D1, D2, D3, D4, D5, D6, D7 }, a[8] = { A0, A1, A2, A3, A4, A5, A6, A7 };
                uint32_t sr = rt_get_sr();
                for (int k = 0; k < 3; k++) { PUSH_RET(0); f_gm_2017C2(); }
                D0 = d[0]; D1 = d[1]; D2 = d[2]; D3 = d[3]; D4 = d[4]; D5 = d[5]; D6 = d[6]; D7 = d[7];
                A0 = a[0]; A1 = a[1]; A2 = a[2]; A3 = a[3]; A4 = a[4]; A5 = a[5]; A6 = a[6]; A7 = a[7];
                rt_set_sr(sr);
            }
        }
    }
}
static uint32_t last_addr GSTATE = 0xFFFFFFFFu;

static void name_from_mem(uint32_t a, char *out, size_t n)
{
    size_t k = 0;
    for (; k + 1 < n; k++) {
        uint8_t c = MEM[(a + k) & ADDR_MASK];
        if (!c) break;
        out[k] = (char)c;
    }
    out[k] = 0;
}

/* gm+$51DA: disk/DOS dispatcher. d0 = command; command 0 = load file (a0 = "df0:dir/name",
 * a1 = destination) -> d0 = error (0 = ok), d1 = length. Other registers are preserved. */
void nat_gm_dos(void)
{
    uint32_t cmd = D0 & 0xFF;
    uint32_t err = 0;
    if (cmd == 0) {
        char name[256], path[1024];
        name_from_mem(A0, name, sizeof name);
        const char *base = name;
        for (const char *p = name; *p; p++)
            if (*p == ':' || *p == '/') base = p + 1;
        /* debug/test: WALKER_LEVEL=1..4 loads that level where the game asks for the first one (nwlev4) */
        char redirected[64];
        const char *lv = getenv("WALKER_LEVEL");
        if (lv && *lv >= '1' && *lv <= '4' && !strncmp(base, "nwlev4.", 7)) {
            snprintf(redirected, sizeof redirected, "nwlev%c.%s", *lv, base + 7);
            base = redirected;
        }
        snprintf(path, sizeof path, "%s/%s", data_dir, base);
        FILE *f = fopen(path, "rb");
        if (!f) {
            fprintf(stderr, "dos: cannot open %s (%s)\n", path, name);
            err = 0xFFFFFFFFu;
        } else {
            fseek(f, 0, SEEK_END);
            long len = ftell(f);
            fseek(f, 0, SEEK_SET);
            uint32_t dst = A1 & ADDR_MASK;
            if (len < 0 || dst + (uint32_t)len > 0x1000000u || fread(MEM + dst, 1, (size_t)len, f) != (size_t)len)
                err = 0xFFFFFFFEu;
            fclose(f);
            D1 = (uint32_t)len;
            if (hw_trace) fprintf(stderr, "dos: loaded %s -> $%06X (%ld bytes)\n", base, dst, len);
            /* remember the file: when it is unpacked, its module takes over that memory area */
            snprintf(last_name, sizeof last_name, "%s", base);
            last_addr = dst;
            load_delay((double)len, 150000.0);        /* reading the file */
        }
    } else {
        fprintf(stderr, "dos: command %u not implemented (a0=$%06X)\n", cmd, A0);
    }
    D0 = err;
    fN = D0 >> 31; fZ = D0 == 0; fV = fC = 0;
    A7 += 4;   /* rts */
}

/* gm+$61FA: RNC unpack. d0 = key, a0 = packed data, a1 = destination -> d0 = unpacked length
 * (0 on error); other registers preserved. Source and destination may overlap. */
void nat_gm_unpack(void)
{
    uint32_t src = A0 & ADDR_MASK, dst = A1 & ADDR_MASK;
    uint16_t key = (uint16_t)D0;
    rnc_info inf;
    uint32_t len = 0;
    if (src == last_addr && !strncmp(last_name, "nwlev", 5) && getenv("WALKER_LEVEL")) {
        /* a redirected level file: use its own key (the game passes nwlev4's) */
        static const struct { const char *f; uint16_t k; } lk[] = {
            { "nwlev1.ppc", 0x000B }, { "nwlev1.ppp", 0x0001 }, { "nwlev2.ppc", 0x0016 }, { "nwlev2.ppp", 0x0002 },
            { "nwlev3.ppc", 0x06F5 }, { "nwlev3.ppp", 0x1078 }, { "nwlev4.ppc", 0x002C }, { "nwlev4.ppp", 0x0004 } };
        for (size_t k = 0; k < sizeof lk / sizeof lk[0]; k++) if (!strcmp(last_name, lk[k].f)) key = lk[k].k;
    }
    if (!rnc_header(MEM + src, 0x1000000 - src, &inf) && dst + inf.unpacked <= 0x1000000) {
        size_t n = inf.packed + 18;
        uint8_t *tmp = malloc(n);
        memcpy(tmp, MEM + src, n);
        int e = rnc_unpack(tmp, n, MEM + dst, 0x1000000 - dst, key);
        free(tmp);
        if (e) fprintf(stderr, "unpack: error %d (key %04X, $%06X -> $%06X)\n", e, key, src, dst);
        else len = inf.unpacked;
    }
    /* which file was unpacked: by its key (unique per file), else by the last file loaded there */
    static const struct { uint16_t key; uint32_t size; const char *file; } keys[] = {
        { 0x0309, 409126, "ends.ppc" }, { 0x004D, 299058, "ends.ppd" }, { 0x0007, 3384, "ends.ppp" },
        { 0x11F4, 461654, "frontend.ppc" }, { 0x1C5F, 378220, "frontend.ppd" }, { 0x220C, 13054, "frontend.ppp" },
        { 0x029A, 152896, "gameover.ppc" }, { 0x0042, 168, "gameover.ppd" }, { 0x0006, 978, "gameover.ppp" },
        { 0x03F5, 230526, "logo.ppc" }, { 0x115C, 76294, "nwalker.ppc" }, { 0x09B2, 377704, "nwalker.ppd" },
        { 0x15D1, 23736, "nwalker.ppp" }, { 0x000B, 334922, "nwlev1.ppc" }, { 0x0001, 82600, "nwlev1.ppp" },
        { 0x0016, 332488, "nwlev2.ppc" }, { 0x0002, 92334, "nwlev2.ppp" }, { 0x06F5, 335824, "nwlev3.ppc" },
        { 0x1078, 84198, "nwlev3.ppp" }, { 0x002C, 320648, "nwlev4.ppc" }, { 0x0004, 93360, "nwlev4.ppp" },
        { 0x2382, 268470, "speech.ppp" },
    };
    const char *file = src == last_addr ? last_name : NULL;
    for (size_t k = 0; k < sizeof keys / sizeof keys[0]; k++)
        if (keys[k].key == key && keys[k].size == len) file = keys[k].file;
    if (len && !file && hw_trace)       /* blocks embedded in a loaded file (level graphics/code) */
        fprintf(stderr, "unpack: embedded block key %04X $%06X -> $%06X (%u bytes)\n", key, src, dst, len);
    if (len && file) {
        char mod[256];
        snprintf(mod, sizeof mod, "%s", file);
        char *dot = strrchr(mod, '.');
        if (dot && (!strcmp(dot, ".ppp") || !strcmp(dot, ".ppc") || !strcmp(dot, ".ppd"))) {
            *dot = 0;
            if (strcmp(mod, "gmanager")) rt_map_module(mod, dst, len);
        }
        if (hw_trace) fprintf(stderr, "unpack: %s -> $%06X (%u bytes)\n", file, dst, len);
    }
    load_delay((double)len, 400000.0);                /* decrunching */
    D0 = len;
    A7 += 4;   /* rts */
}
