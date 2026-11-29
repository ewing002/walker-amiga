/* Native implementation of the Amiga-side services the game code talks to:
 * display (copper list + bitplanes), blitter operations, interrupts and the frame clock. */
#ifndef WALKER_HW_H
#define WALKER_HW_H
#include <stdint.h>

/* custom chip register file, indexed by (offset >> 1); offsets as in the hardware manual */
extern uint16_t custom[256];
#define CR(off) custom[(off) >> 1]

enum {
    R_DMACONR = 0x002, R_VPOSR = 0x004, R_VHPOSR = 0x006, R_JOY0DAT = 0x00A, R_JOY1DAT = 0x00C,
    R_ADKCONR = 0x010, R_POTGOR = 0x016, R_INTENAR = 0x01C, R_INTREQR = 0x01E,
    R_BLTCON0 = 0x040, R_BLTCON1 = 0x042, R_BLTAFWM = 0x044, R_BLTALWM = 0x046,
    R_BLTCPTH = 0x048, R_BLTBPTH = 0x04C, R_BLTAPTH = 0x050, R_BLTDPTH = 0x054, R_BLTSIZE = 0x058,
    R_BLTCMOD = 0x060, R_BLTBMOD = 0x062, R_BLTAMOD = 0x064, R_BLTDMOD = 0x066,
    R_BLTCDAT = 0x070, R_BLTBDAT = 0x072, R_BLTADAT = 0x074,
    R_COP1LCH = 0x080, R_COP2LCH = 0x084, R_COPJMP1 = 0x088, R_COPJMP2 = 0x08A,
    R_DIWSTRT = 0x08E, R_DIWSTOP = 0x090, R_DDFSTRT = 0x092, R_DDFSTOP = 0x094,
    R_DMACON = 0x096, R_INTENA = 0x09A, R_INTREQ = 0x09C, R_ADKCON = 0x09E,
    R_BPL1PTH = 0x0E0, R_BPLCON0 = 0x100, R_BPLCON1 = 0x102, R_BPLCON2 = 0x104,
    R_BPL1MOD = 0x108, R_BPL2MOD = 0x10A, R_SPR0PTH = 0x120, R_SPR0POS = 0x140, R_COLOR00 = 0x180,
};

/* interrupt request bits */
enum { INT_TBE = 0, INT_DSKBLK = 1, INT_SOFT = 2, INT_PORTS = 3, INT_COPER = 4, INT_VERTB = 5, INT_BLIT = 6,
       INT_AUD0 = 7, INT_EXTER = 13, INT_INTEN = 14 };

extern uint16_t dmacon, intena, intreq;

/* display */
#define FB_W 352
#define FB_H 288
#define FB_X0 0x71          /* hpos (lores pixels, as in DIWSTRT) of framebuffer column 0 */
#define FB_Y0 0x1A          /* beam line of framebuffer row 0 */
#define PAL_LINES 313
extern uint32_t framebuffer[FB_H][FB_W];
void display_frame_start(void);
void display_line(int line);         /* run copper up to this line and render it */
void copper_jump(int which);
void sprite_reg_write(int reg, uint16_t v);

/* blitter */
void blitter_start(void);

/* audio (audio.c): native Paula */
void audio_init(int open_device, const char *wav_path);
void audio_dmacon(uint16_t old, uint16_t now);
void audio_run(double now);
extern int audio_mute;
extern int audio_volume;

/* platform (main.c) */
void platform_present(void);
void platform_events(void);
double platform_time(void);          /* seconds, monotonic */
void platform_sync(void);            /* real-time pacing: sleep while the cycle clock is ahead of the wall clock */

/* interrupts / clock */
void hw_request_irq(int bit);
void hw_deliver_irqs(void);

/* save/load (state.c) */
uint8_t *state_init(const char *base_dir);
void state_run_game(void (*fn)(void));
void state_request(int what);
void state_service(void);
const char *state_message(void);
void audio_after_load(void);
void hw_after_load(void);
void hw_init(void);
extern int hw_line;                  /* current beam line */
extern int hw_trace;

#endif
