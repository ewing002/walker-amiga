/* Save and load (F6 / F7): one snapshot of the running game, kept next to walker.exe (walker.sav).
 *
 * The game runs as recompiled C, so "where the 68k program is" lives partly in the host: in the chain of
 * C calls (each recompiled routine is a C function) on the native stack. A snapshot therefore holds
 *   - the 68k side: memory (16 MB), registers, and the hardware state (custom chips, CIAs, copper,
 *     sprites, audio channels, framebuffer): every variable tagged GSTATE, kept together in one
 *     linker section (.data$gst_a .. .data$gst_z, sorted by ld),
 *   - the native stack of the game, taken at a safe point inside rt_poll.
 * To make that stack valid again in a later run, everything it can refer to sits at the same address
 * every time: the exe is linked without ASLR (fixed image base), and the game's stack and its 68k memory
 * are reserved at fixed addresses here. The game runs on that stack, not on the main thread's own.
 * A snapshot therefore only fits the exact walker.exe that wrote it (checked through the link time stamp).
 *
 * Save: at the next safe point (start of rt_poll) the game's stack is written out as it is; the game
 * goes on. Load: the game's stack is abandoned (jump back to main on the original stack), the image is
 * copied in, and execution jumps into the saved rt_poll call, which returns into the game where it was.
 */
#include "rt/rt.h"
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

char gst_begin[1] __attribute__((section(".data$gst_a"))) = { 0 };
char gst_end[1] __attribute__((section(".data$gst_z"))) = { 0 };

#define MEM_ADDR   ((void *)0x500000000ULL)
#define MEM_SIZE   (1u << 24)
#define STACK_ADDR ((char *)0x600000000ULL)
#define STACK_SIZE (16u << 20)
#define STACK_TOP  (STACK_ADDR + STACK_SIZE - 256)
#define PAGE 4096u

static int usable;                 /* fixed addresses obtained and the exe at its preferred base */
static volatile int request;       /* 1 = save, 2 = load (set by the F6/F7 handlers) */
static void *host_jb[5];           /* main(), on the main thread's stack: where a load starts */
static void *game_jb[5];           /* inside the saved rt_poll call */
static void *host_stack_base, *host_stack_limit;
static char path[800];
static char message[160];

void state_after_load(void);       /* main.c: re-sync clock, audio, window */

static uint32_t exe_stamp(void)
{
    const uint8_t *b = (const uint8_t *)GetModuleHandleW(NULL);
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew);
    return nt->FileHeader.TimeDateStamp ^ nt->OptionalHeader.SizeOfImage;
}

static void teb_stack(void *base, void *limit)
{
    NT_TIB *t = (NT_TIB *)NtCurrentTeb();
    t->StackBase = base;
    t->StackLimit = limit;
}

/* returns the 68k memory (fixed address when possible) */
uint8_t *state_init(const char *base_dir)
{
    snprintf(path, sizeof path, "%swalker.sav", base_dir ? base_dir : "");
    void *mem = VirtualAlloc(MEM_ADDR, MEM_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    void *stk = VirtualAlloc(STACK_ADDR, STACK_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    usable = mem == MEM_ADDR && stk == STACK_ADDR && GetModuleHandleW(NULL) == (HMODULE)0x140000000ULL;
    if (!usable) fprintf(stderr, "state: fixed addresses not available, save/load disabled\n");
    if (mem) return mem;
    return calloc(1, MEM_SIZE);
}

/* run fn on the game stack (never returns) */
void state_run_game(void (*fn)(void))
{
    NT_TIB *t = (NT_TIB *)NtCurrentTeb();
    host_stack_base = t->StackBase;
    host_stack_limit = t->StackLimit;
    if (!usable) { fn(); exit(0); }
    if (__builtin_setjmp(host_jb)) {
        /* back on the main stack after a load request: bring in the snapshot and continue in it */
        extern int state_load_now(void);
        if (!state_load_now()) {
            /* the snapshot could not be read: nothing was changed before the check, but the game's stack
             * is gone - so loads are refused before getting here (see state_service) */
            exit(9);
        }
    }
    teb_stack(STACK_ADDR + STACK_SIZE, STACK_ADDR);
    char *top = STACK_TOP;
    __asm__ volatile("mov %0, %%rsp\n\t"
                     "sub $32, %%rsp\n\t"
                     "call *%1\n\t"
                     "ud2" : : "r"(top), "r"(fn) : "memory");
    __builtin_unreachable();
}

void state_request(int what) { if (usable) request = what; else snprintf(message, sizeof message, "Save/load not available"); }

/* text for the window title after a save/load attempt (cleared when read) */
const char *state_message(void)
{
    if (!message[0]) return NULL;
    static char m[160];
    snprintf(m, sizeof m, "%s", message);
    message[0] = 0;
    return m;
}

static int file_ok(FILE *f, long *stack_len)
{
    uint32_t hdr[6];
    if (fread(hdr, sizeof hdr, 1, f) != 1) return 0;
    if (hdr[0] != 0x57534156u || hdr[1] != 1 || hdr[2] != exe_stamp() || hdr[3] != (uint32_t)(gst_end - gst_begin))
        return 0;
    *stack_len = (long)hdr[4];
    return 1;
}

static __attribute__((noinline)) void save_here(void)
{
    if (__builtin_setjmp(game_jb) == 0) {
        char *sp;
        __asm__ volatile("mov %%rsp, %0" : "=r"(sp));
        sp -= 512;                                  /* margin below this frame */
        FILE *f = fopen(path, "wb");
        if (!f) { snprintf(message, sizeof message, "Save FAILED (cannot write %s)", path); return; }
        uint32_t hdr[6] = { 0x57534156u, 1, exe_stamp(), (uint32_t)(gst_end - gst_begin),
                            (uint32_t)(STACK_ADDR + STACK_SIZE - sp), 0 };
        fwrite(hdr, sizeof hdr, 1, f);
        fwrite(gst_begin, 1, (size_t)(gst_end - gst_begin), f);
        fwrite(game_jb, sizeof game_jb, 1, f);
        uint64_t spv = (uint64_t)(uintptr_t)sp;
        fwrite(&spv, sizeof spv, 1, f);
        fwrite(sp, 1, (size_t)(STACK_ADDR + STACK_SIZE - sp), f);
        /* 68k memory: only the pages that are not all zero */
        static const uint8_t zero[PAGE];
        for (uint32_t p = 0; p < MEM_SIZE / PAGE; p++) {
            if (!memcmp(MEM + p * PAGE, zero, PAGE)) continue;
            fwrite(&p, sizeof p, 1, f);
            fwrite(MEM + p * PAGE, 1, PAGE, f);
        }
        uint32_t endmark = 0xFFFFFFFFu;
        fwrite(&endmark, sizeof endmark, 1, f);
        int bad = ferror(f);
        if (fclose(f) || bad) snprintf(message, sizeof message, "Save FAILED (write error)");
        else snprintf(message, sizeof message, "Saved");
        return;
    }
    /* a load lands here, on the restored stack */
    state_after_load();
    snprintf(message, sizeof message, "Loaded");
}

/* on the main stack: read the snapshot into place, then jump into it */
int state_load_now(void)
{
    FILE *f = fopen(path, "rb");
    long stack_len;
    if (!f || !file_ok(f, &stack_len)) { if (f) fclose(f); return 0; }
    uint64_t spv;
    if (fread(gst_begin, 1, (size_t)(gst_end - gst_begin), f) != (size_t)(gst_end - gst_begin) ||
        fread(game_jb, sizeof game_jb, 1, f) != 1 || fread(&spv, sizeof spv, 1, f) != 1) { fclose(f); return 0; }
    char *sp = (char *)(uintptr_t)spv;
    if (sp < STACK_ADDR || sp + stack_len != STACK_ADDR + STACK_SIZE) { fclose(f); return 0; }
    if (fread(sp, 1, (size_t)stack_len, f) != (size_t)stack_len) { fclose(f); return 0; }
    memset(MEM, 0, MEM_SIZE);
    for (;;) {
        uint32_t p;
        if (fread(&p, sizeof p, 1, f) != 1 || p == 0xFFFFFFFFu || p >= MEM_SIZE / PAGE) break;
        if (fread(MEM + p * PAGE, 1, PAGE, f) != PAGE) break;
    }
    fclose(f);
    teb_stack(STACK_ADDR + STACK_SIZE, STACK_ADDR);
    __builtin_longjmp(game_jb, 1);
}

/* called at the start of rt_poll (not re-entered): carry out a pending save/load */
void state_service(void)
{
    int r = request;
    if (!r) return;
    request = 0;
    if (r == 1) { save_here(); return; }
    /* check the file before abandoning the running game */
    FILE *f = fopen(path, "rb");
    long len;
    int ok = f && file_ok(f, &len);
    if (f) fclose(f);
    if (!ok) {
        snprintf(message, sizeof message, f ? "Load: the save is from another walker.exe build" : "Load: no save yet (F6 saves)");
        return;
    }
    teb_stack(host_stack_base, host_stack_limit);
    __builtin_longjmp(host_jb, 1);
}
