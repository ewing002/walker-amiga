/* Walker (Amiga, 1993) — native port. Entry point, SDL2 window, input and the boot sequence that
 * replaces the original loader ("Walker" file): unpack gmanager into memory and start it. */
#include <SDL2/SDL.h>
#include "rt/rt.h"
#include "rnc.h"
#include "hw.h"
#include "crt.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>

#define G 0x201000u                 /* gmanager load address (must match tools/recomp/layout.py) */

char data_dir[512];
static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;           /* the framebuffer, nearest-neighbour */
static SDL_Texture *tex_up;        /* it, pre-scaled 4x with nearest, for the smooth modes */
static int filter_mode;            /* 0 sharp (integer scale), 1 bilinear, 2 sharp-bilinear; F8 cycles, --filter n */
#define UP 4
static const char *poke_env;
static int frame_no, exit_after = -1, shot_every = 0, dump_at = -1;
static const char *dump_path;
static char shot_dir[512] = ".";
static int shot_dir_set;
static const char *start_mode = "normal";
static int no_gun_priority;       /* --no-gun-priority: the original channel stealing (for comparison) */
extern uint8_t cia_fire;
extern uint16_t joy1dat;

#define UNIT(n) extern const rt_func_t rt_tab_##n[]; extern const unsigned rt_tab_##n##_n; extern const uint32_t rt_code_##n[]; extern const unsigned rt_code_##n##_n;
UNIT(gm) UNIT(gameover) UNIT(logo) UNIT(frontend) UNIT(nwalker) UNIT(ends)
UNIT(speech)
UNIT(nwlev1) UNIT(nwlev2) UNIT(nwlev3) UNIT(nwlev4)
void f_gm_2011D6(void);

extern int (*rt_call_override)(uint32_t addr);
extern const char *rt_learn_file;
extern void (*rt_fatal_hook)(const char *msg);
static char learn_default[600];
int input_event(const SDL_Event *e);
void input_bind(const char *action, const char *keyname);
void input_frame(int frame);
void input_init(double speed);
int input_add_press(const char *spec);
int input_add_move(const char *spec);
static double mouse_speed = 0.5;

/* Time base: the 68000 clock cycles the program has spent (rt_cyc, added up by the recompiled code).
 * All hardware timing (frame clock, CIA timers, audio) derives from it, as on the real machine, so the
 * speed of everything that was CPU-bound on an Amiga 500 (animation decoding, busy scenes) is the
 * original one, and runs are repeatable. platform_sync() ties that clock to real time: when the program
 * is ahead of the wall clock it sleeps. --fast and the intro fast-forward (turbo) simply do not wait. */
static int fast_clock, headless;
static int logo_since = -1;
static int turbo;                 /* fast-forward through the intro screens after a key/button press */

static void intro_skip(void);
static void toggle_fullscreen(void);
static void ini_save(const char *key, int val);
static const char *wav_path;
/* What part of the 352x288 framebuffer the window shows. In a level only the area the game draws on
 * (measured over all four levels: picture + HUD), so there is no black border; elsewhere (intro, menu,
 * end sequence) the whole framebuffer, as those screens use different areas. The window is sized to an
 * exact whole-number multiple of the shown area, so there are no black bars either (unless maximized). */
static const SDL_Rect view_game = { 33, 8, 311, 216 };
static const SDL_Rect view_full = { 0, 0, FB_W, FB_H };
static SDL_Rect vis = { 0, 0, FB_W, FB_H };
static int fixed_scale;                 /* --scale n: always n; 0 = largest that fits the desktop */

static int fit_scale(const SDL_Rect *r)
{
    SDL_DisplayMode dm;
    int k = 3;
    if (fixed_scale > 0) return fixed_scale;
    if (SDL_GetDesktopDisplayMode(win ? SDL_GetWindowDisplayIndex(win) : 0, &dm) == 0) {
        int kx = (dm.w - 40) / r->w, ky = (dm.h - 90) / r->h;
        k = kx < ky ? kx : ky;
    }
    return k < 1 ? 1 : k;
}

static void update_view(void)
{
    const char *m = rt_module_at(G + 0x71E8);
    const SDL_Rect *want = (m && !strcmp(m, "nwalker")) ? &view_game : &view_full;
    if (want->x == vis.x && want->y == vis.y && want->w == vis.w && want->h == vis.h) return;
    vis = *want;
    if (!ren) return;
    SDL_RenderSetLogicalSize(ren, vis.w, vis.h);
    /* the window keeps its size: it was sized for the level picture at start-up (see main) */
}
static char dump_dir[800] = "snap";             /* F10 snapshots: next to the exe (set in main) */
static int no_sound, no_speech;
static int cheat;                 /* F9: infinite shield, no gun heat */
static double cpu_speed = 1.0;    /* --cpu: 1 = Amiga 500 (7.09 MHz 68000) */
#define CPU_HZ 7093790.0

double platform_time(void)
{
    return (double)rt_cyc / (CPU_HZ * cpu_speed);
}

#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
static void sleep_for(double seconds)
{
    static HANDLE timer;
    static int tried;
    if (!tried) {
        tried = 1;
        timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    }
    if (timer) {
        LARGE_INTEGER due;
        due.QuadPart = -(LONGLONG)(seconds * 1e7);      /* relative, in 100 ns units */
        if (due.QuadPart < 0 && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) {
            WaitForSingleObject(timer, INFINITE);
            return;
        }
    }
    Sleep(0);
}

/* called from rt_poll: keep the program's clock from running ahead of real time */
static int synced;
void platform_sync(void)
{
    static uint64_t freq, f0;
    static double off;
    if (fast_clock || turbo) { synced = 0; return; }
    if (!freq) { freq = SDL_GetPerformanceFrequency(); f0 = SDL_GetPerformanceCounter(); }
    double wall = (double)(SDL_GetPerformanceCounter() - f0) / (double)freq;
    double emu = platform_time();
    if (!synced) { synced = 1; off = wall - emu; }
    double ahead = emu + off - wall;
    if (ahead < -0.05) { off = wall - emu; return; }    /* the host fell behind (file loading, debugger): no catch-up burst */
    if (ahead > 0.0003) sleep_for(ahead > 0.02 ? 0.02 : ahead);
}

static void fatal_box(const char *msg)
{
    char text[1200];
    snprintf(text, sizeof text,
             "%s\n\nThe address was saved to:\n%s\n\nPlease send this file along; the next build will handle it.",
             msg, rt_learn_file ? rt_learn_file : "-");
    if (win) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Walker", text, win);
}

/* walker.log next to the exe: what the game state did (module changes, level result flags). Small, for bug reports. */
static FILE *evlog;
void ev(const char *fmt, ...)
{
    if (!evlog) {
        char *b = SDL_GetBasePath();
        char fn[800];
        snprintf(fn, sizeof fn, "%s%s", b ? b : "", "walker.log");
        evlog = fopen(fn, "w");
        if (b) SDL_free(b);
        if (!evlog) return;
    }
    va_list ap;
    va_start(ap, fmt);
    fprintf(evlog, "[frame %6d] ", frame_no);
    vfprintf(evlog, fmt, ap);
    fputc('\n', evlog);
    fflush(evlog);
    va_end(ap);
}

extern unsigned audio_underruns, audio_dropped;
static void log_state(void)
{
    /* the game's sound engine keeps one record per Amiga channel: word at +4 = priority of the sound that holds it
     * (0 = free). A new sound only gets a channel if one is free or holds a lower priority. */
    static uint16_t lp[4] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
    static const uint32_t slot[4] = { 0x207C2C, 0x207D9C, 0x207F0C, 0x20807C };
    for (int k = 0; k < 4; k++) {
        uint16_t pr = RW(slot[k]);
        if (pr != lp[k] && lp[k] != 0xFFFF && frame_no > 3000) { ev("sound slot %d: priority %u -> %u", k, lp[k], pr); }
        lp[k] = pr;
    }
    /* The game's sound engine has only the four Amiga channels. A new sound takes the channel of the
     * lowest-priority one, so when several sounds play at once the continuous gun sound (priority 93; sample
     * headers at $8E7A and, as its follow-up, $C6EA) is cut off by an explosion or impact and does not come
     * back while the fire button stays held. Give the gun sound a priority above the other effects (below
     * speech, 1000): the slot record holds the priority at +4 and the sample header address at +$24. */
    if (!no_gun_priority) {
        for (int k = 0; k < 4; k++) {
            uint32_t rec = slot[k] - 4;
            uint32_t smp = RL(rec + 0x24);
            if ((smp == 0x8E7A || smp == 0xC6EA) && RW(rec + 4) != 0 && RW(rec + 4) < 400) WW(rec + 4, 400);
        }
    }
    static unsigned lu, ld;
    if ((audio_underruns != lu || audio_dropped != ld) && frame_no % 50 == 0) {
        ev("audio: %u gaps (device ran dry), %u blocks dropped (queue full) so far", audio_underruns, audio_dropped);
        lu = audio_underruns; ld = audio_dropped;
    }
    static char last_mod[32];
    static uint16_t last_c = 0xFFFE, last_e = 0xFFFE, last_lives = 0xFFFE, last_lvl;
    const char *m = rt_module_at(G + 0x71E8), *l = rt_module_at(0x26A200);
    char cur[32];
    snprintf(cur, sizeof cur, "%s/%s", m ? m : "-", (l && !strncmp(l, "nwlev", 5)) ? l : "-");
    if (strcmp(cur, last_mod)) { ev("module %s  (lives %u, flags c=%04X e=%04X)", cur, RW(0x2076FE), RW(0x207708), RW(0x20770A)); snprintf(last_mod, sizeof last_mod, "%s", cur); }
    uint16_t c = RW(0x207708), e = RW(0x20770A), lv = RW(0x2076FE);
    if (c != last_c) { ev("died-flag $207708 = %04X", c); last_c = c; }
    if (e != last_e) { ev("level-done flag $20770A = %04X", e); last_e = e; }
    if (lv != last_lives) { ev("lives $2076FE = %u", lv); last_lives = lv; }
    (void)last_lvl;
}

static void save_shot(void)
{
    char path[700];
    _mkdir(shot_dir);
    snprintf(path, sizeof path, "%s/frame_%05d.bmp", shot_dir, frame_no);
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(framebuffer, FB_W, FB_H, 32, FB_W * 4, SDL_PIXELFORMAT_ARGB8888);
    if (s) { SDL_SaveBMP(s, path); SDL_FreeSurface(s); }
}

static void set_filter(int m)
{
    filter_mode = m;
    if (!ren) return;
    SDL_RenderSetIntegerScale(ren, m == 0 ? SDL_TRUE : SDL_FALSE);   /* smooth modes fill the window, keeping the aspect */
    /* texture filtering is chosen when a texture is created */
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    if (tex) SDL_DestroyTexture(tex);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);
    if (tex_up) { SDL_DestroyTexture(tex_up); tex_up = NULL; }
    if (m == 1) {
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
        SDL_DestroyTexture(tex);
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);
    } else if (m == 2) {
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
        tex_up = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, FB_W * UP, FB_H * UP);
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    char t[96];
    snprintf(t, sizeof t, "Walker [%s]", m == 0 ? "sharp" : m == 1 ? "bilinear" : "sharp bilinear");
    if (win) SDL_SetWindowTitle(win, cheat ? "Walker [CHEAT: infinite shield, no gun heat, infinite lives]" : t);
}

/* window title: the filter/cheat state, or for a while the result of a save/load */
static int title_msg_until;
static void set_title(const char *msg)
{
    if (!win) return;
    char t[200];
    const char *base = cheat ? "Walker [CHEAT: infinite shield, no gun heat, infinite lives]" : "Walker";
    if (msg) { snprintf(t, sizeof t, "%s  -  %s", base, msg); title_msg_until = frame_no + 150; }
    else snprintf(t, sizeof t, "%s", base);
    SDL_SetWindowTitle(win, t);
}

/* state.c: a snapshot was just loaded; host-side things that follow the wall clock start over */
void state_after_load(void)
{
    synced = 0;                       /* platform_sync: re-anchor the cycle clock to the wall clock */
    audio_after_load();
    hw_after_load();
    logo_since = -1; turbo = 0;
    ev("snapshot loaded (lives %u)", RW(0x2076FE));
}

/* Frame pacing check, for bug reports: a frame that reaches the screen much later than its 20 ms
 * (host hiccup: the program fell behind real time) is counted and noted in walker.log. */
static void pacing_check(void)
{
    static uint64_t last;
    static int late, lates_logged;
    uint64_t now = SDL_GetPerformanceCounter();
    if (last && !turbo && !fast_clock) {
        double gap = (double)(now - last) / (double)SDL_GetPerformanceFrequency();
        if (gap > 0.045) {
            late++;
            if (lates_logged < 200) { lates_logged++; ev("late frame: %.0f ms since the previous one (%d so far)", gap * 1000, late); }
        }
    }
    last = now;
}

void platform_present(void)
{
    if (!poke_env) poke_env = getenv("WALKER_POKE") ? getenv("WALKER_POKE") : "";
    frame_no++;
    pacing_check();
    {   /* debug: WALKER_PCS=from:to prints the safe point of each frame in that range */
        static int pf = -2, pt;
        if (pf == -2) { const char *e = getenv("WALKER_PCS"); pf = -1; if (e) sscanf(e, "%d:%d", &pf, &pt); }
        if (pf >= 0 && frame_no >= pf && frame_no <= pt) fprintf(stderr, "pc frame %d: $%06X intena %04X dma %04X target $%06X\n", frame_no, rt_pc, intena, dmacon, RL(0x207828));
    }
    {   /* tests: WALKER_SAVE_AT / WALKER_LOAD_AT = frame number: as if F6 / F7 were pressed then */
        static int save_at = -2, load_at = -2;
        if (save_at == -2) { const char *s = getenv("WALKER_SAVE_AT"), *l = getenv("WALKER_LOAD_AT"); save_at = s ? atoi(s) : -1; load_at = l ? atoi(l) : -1; }
        if (frame_no == save_at) state_request(1);
        if (frame_no == load_at) state_request(2);
    }
    {
        const char *sm = state_message();
        if (sm) { set_title(sm); ev("%s", sm); }
        else if (title_msg_until && frame_no >= title_msg_until) { title_msg_until = 0; set_title(NULL); }
    }
    update_view();
    log_state();
    if (ren && (!turbo || frame_no % 6 == 0)) {
        SDL_UpdateTexture(tex, NULL, framebuffer, FB_W * 4);
        SDL_RenderClear(ren);
        SDL_Texture *src = tex;
        SDL_Rect sr = vis;
        if (filter_mode == 2 && tex_up) {
            /* sharp bilinear: scale 4x with nearest first (hard pixel edges), then smooth the rest of the way */
            SDL_Rect big = { vis.x * UP, vis.y * UP, vis.w * UP, vis.h * UP };
            SDL_SetRenderTarget(ren, tex_up);
            SDL_RenderCopy(ren, tex, NULL, NULL);
            SDL_SetRenderTarget(ren, NULL);
            src = tex_up; sr = big;
        }
        if (crt_effect) crt_present(ren, src, &sr, vis.w, vis.h);    /* scanlines / CRT (crt.c) */
        else SDL_RenderCopy(ren, src, &sr, NULL);
        {   /* tests: WALKER_WINSHOT=frame:file.bmp saves what the window shows (after filter and effect) */
            static int ws_at = -2; static char ws_path[600];
            if (ws_at == -2) { const char *e = getenv("WALKER_WINSHOT"); ws_at = -1; if (e) sscanf(e, "%d:%599s", &ws_at, ws_path); }
            if (frame_no == ws_at) {
                int ow, oh;
                SDL_GetRendererOutputSize(ren, &ow, &oh);
                SDL_Surface *ss = SDL_CreateRGBSurfaceWithFormat(0, ow, oh, 32, SDL_PIXELFORMAT_ARGB8888);
                if (ss && SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_ARGB8888, ss->pixels, ss->pitch) == 0) SDL_SaveBMP(ss, ws_path);
                if (ss) SDL_FreeSurface(ss);
            }
        }
        SDL_RenderPresent(ren);
    }
    { static int shot_from = -1; if (shot_from < 0) { const char *sf = getenv("WALKER_SHOT_FROM"); shot_from = sf ? atoi(sf) : 0; }
      if (shot_every && frame_no >= shot_from && frame_no % shot_every == 0) save_shot(); }
    {   /* when did the intro (module "logo") start? presses in its first 2 s (e.g. the fire button that ended a
         * game) must not fast-forward it */
        const char *lm = rt_module_at(0x7000);
        if (!(lm && !strcmp(lm, "logo"))) { logo_since = -1; turbo = 0; }
        else if (logo_since < 0) logo_since = frame_no;
    }
    audio_mute = turbo || fast_clock;
    if (turbo) {
        const char *f = rt_module_at(G + 0x71E8);
        if (f && !strcmp(f, "frontend") && RW(0x7A68) >= 0x3C) { turbo = 0; if (hw_trace) fprintf(stderr, "turbo off at frame %d\n", frame_no); }
    }
    if (cheat) {
        const char *lv = rt_module_at(0x26A200);
        if (lv && !strncmp(lv, "nwlev", 5)) {                /* a level is loaded: player state at $20FD70 / $20FD78 */
            if (RW(0x20FD70) < 360) WW(0x20FD70, 360);       /* gun temperature: 360 = cold, 0 = shut down */
            if (RW(0x20FD78) < 74) WW(0x20FD78, 74);         /* shield: 74 = full */
            if (RW(0x2076FE) < 3) WW(0x2076FE, 3);           /* lives: the HUD shows 3 blue icons */
        }
    }
    if (poke_env) {                                  /* debug: WALKER_POKE="frame:addr:val,..." (hex addr/val, word write at that frame) */
        const char *q = poke_env;
        while (*q) {
            int fr; unsigned ad, va; int n = 0;
            if (sscanf(q, "%d:%x:%x%n", &fr, &ad, &va, &n) < 3 || n <= 0) break;
            if (fr == frame_no) WW(ad, va);
            q += n; if (*q == ',') q++;
        }
    }
    if (frame_no == dump_at && dump_path) { FILE *df = fopen(dump_path, "wb"); if (df) { fwrite(MEM, 1, 0x80000, df); fwrite(custom, 2, 256, df); fclose(df); } }
    if (hw_trace && frame_no % 50 == 0) {
        extern unsigned irq_level_count[8];
        fprintf(stderr, "frame %d: safe point $%06X sr %04X intena %04X intreq %04X dmacon %04X irqs L2 %u L3 %u L4 %u L6 %u\n",
                frame_no, rt_pc, rt_get_sr(), intena, intreq, dmacon, irq_level_count[2], irq_level_count[3],
                irq_level_count[4], irq_level_count[6]);
    }
    if (exit_after >= 0 && frame_no >= exit_after) {
        fprintf(stderr, "exit after %d frames, last safe point $%06X, irq mask %d, intena %04X\n", frame_no, rt_pc,
                SR_hi & 7, intena);
        { extern void audio_dump_state(void); audio_dump_state(); }
        fprintf(stderr, "intreq %04X\n", intreq);
        fprintf(stderr, "68k stack at $%06X:", A7);
        for (int k = 0; k < 24; k++) fprintf(stderr, " %08X", RL(A7 + k * 4));
        fprintf(stderr, "\nD0-7:");
        uint32_t d[8] = { D0, D1, D2, D3, D4, D5, D6, D7 }, a[8] = { A0, A1, A2, A3, A4, A5, A6, A7 };
        for (int k = 0; k < 8; k++) fprintf(stderr, " %08X", d[k]);
        fprintf(stderr, "\nA0-7:");
        for (int k = 0; k < 8; k++) fprintf(stderr, " %08X", a[k]);
        fprintf(stderr, "\n");
        const char *dp = getenv("WALKER_DUMP");          /* full 16 MB memory image + custom regs */
        if (dp) { FILE *f = fopen(dp, "wb"); if (f) { fwrite(MEM, 1, 1 << 24, f); fwrite(custom, 2, 256, f); fclose(f); } }
        exit(0);
    }
}

/* Intro skip on a mouse/fire button, as in the WHDLoad version: the WALKER title otherwise waits
 * 60 s (logo loop at $717C waits for its seconds counter at $7A68 to reach 60). Only while that loop
 * runs, i.e. after the menu files are loaded. */
static void intro_skip(void)
{
    const char *m = rt_module_at(0x7000), *f = rt_module_at(G + 0x71E8);
    /* Not a jump of the game's counters (that squeezes the movie that follows the title into a blink, as
     * everything scheduled during the wait falls due at once): the game's clock just runs fast (turbo) until
     * the 60 s title wait is over, so the movie then plays at its own pace. */
    if (m && !strcmp(m, "logo") && logo_since >= 0 && frame_no - logo_since > 100 &&
        !(f && !strcmp(f, "frontend") && RW(0x7A68) >= 0x3C)) {
        turbo = 1;
        if (hw_trace) fprintf(stderr, "turbo on at frame %d\n", frame_no);
    }
}

void platform_events(void)
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) exit(0);
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F12) { save_shot(); continue; }
        if (e.type == SDL_KEYDOWN && !e.key.repeat &&
            (e.key.keysym.scancode == SDL_SCANCODE_F11 || (e.key.keysym.scancode == SDL_SCANCODE_RETURN && (e.key.keysym.mod & KMOD_ALT)))) {
            toggle_fullscreen(); continue;
        }
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F8 && !e.key.repeat && (e.key.keysym.mod & KMOD_SHIFT)) {
            static const char *names[] = { "no effect", "scanlines", "CRT", "CRT curved" };
            crt_effect = (crt_effect + 1) % CRT_MODES;          /* Shift+F8: display effect */
            set_title(names[crt_effect]);
            continue;
        }
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F8 && !e.key.repeat) {
            set_filter((filter_mode + 1) % 3);
            continue;
        }
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F10 && !e.key.repeat) {
            /* F10: memory snapshot for finding variables (diff two of them, e.g. before/after losing a life) */
            static int dumpn;
            char fn[700];
            _mkdir(dump_dir);
            snprintf(fn, sizeof fn, "%s/mem_%02d.bin", dump_dir, ++dumpn);
            FILE *df = fopen(fn, "wb");
            if (df) { fwrite(MEM, 1, 1 << 24, df); fwrite(custom, 2, 256, df); fclose(df); }
            fprintf(stderr, "memory snapshot: %s (frame %d)\n", fn, frame_no);
            continue;
        }
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F4 && (e.key.keysym.mod & KMOD_ALT)) exit(0);
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F9 && !e.key.repeat) {
            cheat = !cheat;
            set_title(NULL);
            continue;
        }
        if (e.type == SDL_KEYDOWN && (e.key.keysym.mod & KMOD_CTRL) &&
            (e.key.keysym.scancode == SDL_SCANCODE_UP || e.key.keysym.scancode == SDL_SCANCODE_DOWN)) {   /* Ctrl+Up / Ctrl+Down: volume */
            int v = audio_volume + (e.key.keysym.scancode == SDL_SCANCODE_UP ? 10 : -10);
            audio_volume = v < 0 ? 0 : v > 100 ? 100 : v;
            char t[48];
            snprintf(t, sizeof t, "Volume %d%%", audio_volume);
            set_title(t);
            ini_save("volume", audio_volume);
            continue;
        }
        /* F6 save, F7 load (one slot, walker.sav next to the exe) */
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F6 && !e.key.repeat) { state_request(1); continue; }
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F7 && !e.key.repeat) { state_request(2); continue; }
        if (e.type == SDL_KEYDOWN && !e.key.repeat) intro_skip();
        if (e.type == SDL_MOUSEBUTTONDOWN || (e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.button == SDL_CONTROLLER_BUTTON_A))
            intro_skip();
        input_event(&e);
    }
    input_frame(frame_no);
    if (cia_fire) intro_skip();      /* scripted presses (tests) */
}

static int load_packed(const char *name, uint16_t key, uint32_t addr)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", data_dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    rnc_info inf;
    if (rnc_header(buf, (size_t)n, &inf)) { fprintf(stderr, "%s: not an RNC file\n", name); exit(2); }
    int e = rnc_unpack(buf, (size_t)n, MEM + addr, 0x1000000 - addr, key);
    if (e) { fprintf(stderr, "%s: unpack error %d\n", name, e); exit(2); }
    free(buf);
    return (int)inf.unpacked;
}

void f_gm_2011F6(void);
static int start_override(uint32_t addr)
{
    /* --start gameover: when gm is about to run the intro (jsr $7000), continue in its main loop
     * at the game-over branch instead */
    if (addr == 0x7000 && !strcmp(start_mode, "gameover")) {
        rt_call_override = NULL;
        A7 += 4;               /* drop the return address pushed for the intro call */
        f_gm_2011D6();
        return 1;
    }
    if (addr == 0x7000 && !strcmp(start_mode, "ends")) {
        rt_call_override = NULL;
        A7 += 4;
        f_gm_2011F6();
        return 1;
    }
    return 0;
}

/* the game itself, on its own stack (state.c) */
static void game_main(void)
{
    rt_call(G);
    fprintf(stderr, "gmanager returned\n");
    exit(0);
}

/* walker.ini (next to the exe, written by the launcher; command-line options override it):
 *   fullscreen=0|1  scale=0|n (window: whole-number scale, 0 = largest that fits)  fs_width/fs_height=0|px
 *   (fullscreen: 0 = the desktop resolution, borderless; else that display mode)  filter=0|1|2
 *   effect=0 none|1 scanlines|2 CRT|3 CRT curved  scanlines=0..100 (scanline darkness, percent)  curve=0..100 (CRT curved)
 *   sound=0|1  speech=0|1  cheat=0|1  volume=0..100  mouse=5..400 (percent)
 *   key_fire / key_lock / key_up / key_down / key_left / key_right = SDL key name (e.g. Space, Left Ctrl, A) */
static int fullscreen, fs_w, fs_h, ini_scale;
static void load_ini(void)
{
    char *bp = SDL_GetBasePath();
    char fn[800], line[200];
    snprintf(fn, sizeof fn, "%swalker.ini", bp ? bp : "");
    if (bp) SDL_free(bp);
    FILE *f = fopen(fn, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        int v = atoi(eq + 1);
        char *str = eq + 1;
        str[strcspn(str, "\r\n")] = 0;
        if (!strcmp(line, "fullscreen")) fullscreen = v != 0;
        else if (!strcmp(line, "scale")) ini_scale = v;
        else if (!strcmp(line, "fs_width")) fs_w = v;
        else if (!strcmp(line, "fs_height")) fs_h = v;
        else if (!strcmp(line, "filter")) filter_mode = ((v % 3) + 3) % 3;
        else if (!strcmp(line, "effect")) crt_effect = v < 0 || v >= CRT_MODES ? 0 : v;
        else if (!strcmp(line, "scanlines")) crt_strength = v < 0 ? 0 : v > 100 ? 100 : v;
        else if (!strcmp(line, "curve")) crt_curve = v < 0 ? 0 : v > 100 ? 100 : v;
        else if (!strcmp(line, "sound")) no_sound = v == 0;
        else if (!strcmp(line, "speech")) no_speech = v == 0;
        else if (!strcmp(line, "cheat")) cheat = v != 0;
        else if (!strcmp(line, "volume")) audio_volume = v < 0 ? 0 : v > 100 ? 100 : v;
        else if (!strcmp(line, "mouse")) mouse_speed = (v < 5 ? 5 : v > 400 ? 400 : v) / 100.0;   /* gunsight sensitivity in percent */
        else if (!strcmp(line, "loadtime")) { extern int gm_load_time; gm_load_time = v < 0 ? 0 : v > 400 ? 400 : v; }
        else if (!strcmp(line, "padright")) { extern int pad_right_pct; pad_right_pct = v < 10 ? 10 : v > 400 ? 400 : v; }
        else if (!strcmp(line, "padleft")) { extern int pad_left_sens; pad_left_sens = v < 10 ? 10 : v > 90 ? 90 : v; }
        else if (!strcmp(line, "deadzone")) { extern int pad_deadzone; pad_deadzone = v < 0 ? 0 : v > 60 ? 60 : v; }
        else if (!strncmp(line, "key_", 4)) input_bind(line + 4, str);
    }
    fclose(f);
}

/* write one key=value into walker.ini (keeps the other lines) */
static void ini_save(const char *key, int val)
{
    char *bp = SDL_GetBasePath();
    char fn[800], lines[64][200];
    int n = 0, found = 0;
    snprintf(fn, sizeof fn, "%swalker.ini", bp ? bp : "");
    if (bp) SDL_free(bp);
    FILE *f = fopen(fn, "r");
    if (f) { while (n < 63 && fgets(lines[n], sizeof lines[n], f)) n++; fclose(f); }
    size_t kl = strlen(key);
    char nl[64];
    snprintf(nl, sizeof nl, "%s=%d\r\n", key, val);
    for (int i = 0; i < n; i++)
        if (!strncmp(lines[i], key, kl) && lines[i][kl] == '=') { snprintf(lines[i], sizeof lines[i], "%s", nl); found = 1; }
    if (!found) {
        if (!n) { snprintf(lines[n++], sizeof lines[0], "[walker]\r\n"); }
        snprintf(lines[n++], sizeof lines[0], "%s", nl);
    }
    f = fopen(fn, "w");
    if (!f) return;
    for (int i = 0; i < n; i++) fputs(lines[i], f);
    fclose(f);
}

static void toggle_fullscreen(void)
{
    if (!win) return;
    Uint32 fl = SDL_GetWindowFlags(win);
    if (fl & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) SDL_SetWindowFullscreen(win, 0);
    else SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP);
}

static int dir_exists(const char *p)
{
    char probe[700];
    snprintf(probe, sizeof probe, "%s/gmanager.ppp", p);
    FILE *f = fopen(probe, "rb");
    if (f) { fclose(f); return 1; }
    return 0;
}

int main(int argc, char **argv)
{
    int scale = 0;             /* 0 = automatic (largest whole-number scale that fits the screen) */
    data_dir[0] = 0;
    load_ini();
    scale = ini_scale;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) snprintf(data_dir, sizeof data_dir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--start") && i + 1 < argc) start_mode = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) exit_after = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot-every") && i + 1 < argc) shot_every = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot-dir") && i + 1 < argc) { snprintf(shot_dir, sizeof shot_dir, "%s", argv[++i]); shot_dir_set = 1; }
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--trace")) hw_trace = 1;
        else if (!strcmp(argv[i], "--trace2")) hw_trace = 2;
        else if (!strcmp(argv[i], "--fast")) fast_clock = 1;
        else if (!strcmp(argv[i], "--cheat")) cheat = 1;
        else if (!strcmp(argv[i], "--filter") && i + 1 < argc) filter_mode = atoi(argv[++i]) % 3;
        else if (!strcmp(argv[i], "--cpu") && i + 1 < argc) { cpu_speed = atof(argv[++i]); if (cpu_speed < 0.1) cpu_speed = 0.1; }
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) wav_path = argv[++i];
        else if (!strcmp(argv[i], "--mute")) no_sound = 1;
        else if (!strcmp(argv[i], "--nospeech")) no_speech = 1;
        else if (!strcmp(argv[i], "--no-gun-priority")) no_gun_priority = 1;
        else if (!strcmp(argv[i], "--headless")) headless = 1;
        else if (!strcmp(argv[i], "--effect") && i + 1 < argc) crt_effect = atoi(argv[++i]) % CRT_MODES;
        else if (!strcmp(argv[i], "--scanlines") && i + 1 < argc) crt_strength = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--curve") && i + 1 < argc) crt_curve = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--fullscreen")) fullscreen = 1;
        else if (!strcmp(argv[i], "--windowed")) fullscreen = 0;
        else if (!strcmp(argv[i], "--fs-mode") && i + 2 < argc) { fs_w = atoi(argv[++i]); fs_h = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--move") && i + 1 < argc) { if (!input_add_move(argv[++i])) return 1; }
        else if (!strcmp(argv[i], "--press") && i + 1 < argc) { if (!input_add_press(argv[++i])) { fprintf(stderr, "bad --press %s\n", argv[i]); return 1; } }
        else if (!strcmp(argv[i], "--mouse-speed") && i + 1 < argc) mouse_speed = atof(argv[++i]);
        else if (!strcmp(argv[i], "--dump-at") && i + 2 < argc) { dump_at = atoi(argv[++i]); dump_path = argv[++i]; }
        else if (!strcmp(argv[i], "--trace-blit")) { extern int blit_trace; blit_trace = 1; }
        else if (!strcmp(argv[i], "--learn") && i + 1 < argc) rt_learn_file = argv[++i];
        else { fprintf(stderr, "usage: walker [--data dir] [--start normal|gameover] [--scale n] [--frames n] "
                               "[--shot-every n --shot-dir dir] [--trace]\n"); return 1; }
    }
    {
        char *bp = SDL_GetBasePath();
        if (!data_dir[0]) snprintf(data_dir, sizeof data_dir, "%sdata", bp ? bp : "");
        snprintf(dump_dir, sizeof dump_dir, "%ssnap", bp ? bp : "");
        if (!shot_dir_set) snprintf(shot_dir, sizeof shot_dir, "%sscreenshots", bp ? bp : "");
        if (!rt_learn_file) {      /* playing normally: unknown code addresses are kept for the next build */
            snprintf(learn_default, sizeof learn_default, "%slearned_entries.txt", bp ? bp : "");
            rt_learn_file = learn_default;
        }
        SDL_free(bp);
    }
    if (!dir_exists(data_dir)) { fprintf(stderr, "game data not found in %s (use --data)\n", data_dir); return 2; }

    if (SDL_Init((headless ? 0 : SDL_INIT_VIDEO) | SDL_INIT_EVENTS | SDL_INIT_TIMER) != 0) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    if (!headless) {        /* --headless: no window at all (tests); frames still render into memory */
        fixed_scale = scale;
        scale = fit_scale(&view_game);     /* one window size for the whole run: sized for the level picture */
        win = SDL_CreateWindow("Walker", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, view_game.w * scale, view_game.h * scale,
                               SDL_WINDOW_RESIZABLE | (getenv("WALKER_HIDDEN") ? SDL_WINDOW_HIDDEN : 0));
        if (fullscreen) {
            if (fs_w > 0 && fs_h > 0) {          /* a real display mode change */
                SDL_DisplayMode want, got;
                SDL_DisplayMode cur; SDL_zero(want); want.w = fs_w; want.h = fs_h;
                if (SDL_GetDesktopDisplayMode(SDL_GetWindowDisplayIndex(win), &cur) == 0) want.refresh_rate = cur.refresh_rate;   /* keep the desktop refresh rate */
                if (SDL_GetClosestDisplayMode(SDL_GetWindowDisplayIndex(win), &want, &got)) {
                    SDL_SetWindowDisplayMode(win, &got);
                    SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN);
                } else SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP);
            } else SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP);
        }
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
        SDL_RenderSetLogicalSize(ren, vis.w, vis.h);
        SDL_RenderSetIntegerScale(ren, SDL_TRUE);   /* whole-number scaling only, letterboxed: no stretching, no blur */
        set_filter(filter_mode);
        input_init(mouse_speed);
        SDL_DisplayMode dm;
        if (SDL_GetCurrentDisplayMode(SDL_GetWindowDisplayIndex(win), &dm) == 0)
            ev("display %dx%d at %d Hz (the game runs at 50 Hz)", dm.w, dm.h, dm.refresh_rate);
        rt_fatal_hook = fatal_box;
    }

    {   /* 68k memory and the game's own stack at fixed addresses, so that saved snapshots fit (state.c) */
        char *bp = SDL_GetBasePath();
        MEM = state_init(bp);
        SDL_free(bp);
    }
    rt_register_unit("gm", rt_tab_gm, rt_tab_gm_n, 1); rt_register_code("gm", rt_code_gm, rt_code_gm_n);
    rt_register_unit("gameover", rt_tab_gameover, rt_tab_gameover_n, 0); rt_register_code("gameover", rt_code_gameover, rt_code_gameover_n);
    rt_register_unit("logo", rt_tab_logo, rt_tab_logo_n, 0); rt_register_code("logo", rt_code_logo, rt_code_logo_n);
    rt_register_unit("frontend", rt_tab_frontend, rt_tab_frontend_n, 0); rt_register_code("frontend", rt_code_frontend, rt_code_frontend_n);
    rt_register_unit("nwalker", rt_tab_nwalker, rt_tab_nwalker_n, 0); rt_register_code("nwalker", rt_code_nwalker, rt_code_nwalker_n);
    rt_register_unit("ends", rt_tab_ends, rt_tab_ends_n, 0); rt_register_code("ends", rt_code_ends, rt_code_ends_n);
    rt_register_unit("speech", rt_tab_speech, rt_tab_speech_n, 0); rt_register_code("speech", rt_code_speech, rt_code_speech_n);
    rt_register_unit("nwlev1", rt_tab_nwlev1, rt_tab_nwlev1_n, 0); rt_register_code("nwlev1", rt_code_nwlev1, rt_code_nwlev1_n);
    rt_register_unit("nwlev2", rt_tab_nwlev2, rt_tab_nwlev2_n, 0); rt_register_code("nwlev2", rt_code_nwlev2, rt_code_nwlev2_n);
    rt_register_unit("nwlev3", rt_tab_nwlev3, rt_tab_nwlev3_n, 0); rt_register_code("nwlev3", rt_code_nwlev3, rt_code_nwlev3_n);
    rt_register_unit("nwlev4", rt_tab_nwlev4, rt_tab_nwlev4_n, 0); rt_register_code("nwlev4", rt_code_nwlev4, rt_code_nwlev4_n);

    /* what the original loader did: gmanager.ppp + .ppd contiguous at G, .ppc at $1000 */
    int n = load_packed("gmanager.ppp", 0x2686, G);
    load_packed("gmanager.ppd", 0x2037, G + n);
    load_packed("gmanager.ppc", 0x21E2, 0x1000);

    audio_init(!headless && !no_sound, wav_path);
    hw_init();
    A7 = 0x7FFF0;                  /* gm starts with movem.w (a7)+,d0-d7 */
    /* The loader passes four check bytes there, derived from the disk's copy-protection key; gm keeps them
     * at gm+$6722..$6725 (d0..d3). After a completed level gm compares the byte its own clean-up leaves in d0
     * ($80) with the second one (d1) and treats a mismatch as game over - so with zeros no level ever led to
     * the next one. The movem pops start at the return address slot pushed below: d0, d1 = its two words. */
    A5 = G;                        /* gm's own base */
    A2 = getenv("WALKER_SPEECH") ? (uint32_t)strtoul(getenv("WALKER_SPEECH"), NULL, 16) : (no_speech ? 0 : 0x100000);   /* speech buffer (0 = none, as the NoSpeech loader) */
    A6 = 0xDFF000;
    rt_set_sr(0x2700);
    rt_call_override = start_override;

    A7 -= 4; WL(A7, 0);
    WW(A7 + 2, 0x0080);            /* d1 = $80 (see above) */
    WW(A7 + 6, 0x0004);            /* d3 = 4: nwalker returns d2 = 1*4 at a level end; gm compares it with d3 */
    state_run_game(game_main);     /* never returns */
    return 0;
}
