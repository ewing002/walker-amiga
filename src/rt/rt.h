/* Runtime interface for the recompiled Walker code (included by the generated C in gen/).
 * The 68k register file is plain globals; memory is a flat big-endian 16 MB array.
 * Addresses >= HW_BASE (CIA $BFxxxx, custom chips $DFFxxx) go to native hardware handlers.
 */
#ifndef WALKER_RT_H
#define WALKER_RT_H
/* game state that a save (F6) captures and a load (F7) restores, see state.c: kept together in .data$gst_m */
#define GSTATE __attribute__((section(".data$gst_m")))
#include <stdint.h>

extern uint32_t D0, D1, D2, D3, D4, D5, D6, D7;
extern uint32_t A0, A1, A2, A3, A4, A5, A6, A7;
extern uint32_t USP;
extern uint32_t fX, fN, fZ, fV, fC;     /* condition flags, 0/1 */
extern uint32_t SR_hi;                  /* supervisor byte of SR (T, S, interrupt mask) */
extern uint8_t *MEM;                    /* 16 MB */
extern uint32_t rt_cycles;              /* rough cycle counter for frame pacing */

#define ADDR_MASK 0xFFFFFFu
#ifndef HW_BASE
#define HW_BASE   0xBF0000u
#endif
/* test/debug builds may define RT_ON_WRITE(addr, bytes) to observe every memory write */
#ifdef RT_TEST
void rt_test_log(uint32_t a, int n);
#define RT_ON_WRITE(a, n) rt_test_log((a), (n))
#endif
#ifdef RT_SMC                     /* debug build: report writes into recompiled code */
void rt_smc_check(uint32_t a, int n);
#define RT_ON_WRITE(a, n) rt_smc_check((a), (n))
#endif
#ifndef RT_ON_WRITE
#define RT_ON_WRITE(a, n) ((void)0)
#endif

uint32_t hw_read8(uint32_t a);
uint32_t hw_read16(uint32_t a);
void hw_write8(uint32_t a, uint32_t v);
void hw_write16(uint32_t a, uint32_t v);

static inline uint32_t RB(uint32_t a) { a &= ADDR_MASK; return a >= HW_BASE ? hw_read8(a) : MEM[a]; }
static inline uint32_t RW(uint32_t a)
{
    a &= ADDR_MASK;
    if (a >= HW_BASE) return hw_read16(a);
    return ((uint32_t)MEM[a] << 8) | MEM[a + 1];
}
static inline uint32_t RL(uint32_t a)
{
    a &= ADDR_MASK;
    if (a >= HW_BASE) return (hw_read16(a) << 16) | hw_read16(a + 2);
    return ((uint32_t)MEM[a] << 24) | ((uint32_t)MEM[a + 1] << 16) | ((uint32_t)MEM[a + 2] << 8) | MEM[a + 3];
}
static inline void WB(uint32_t a, uint32_t v)
{
    a &= ADDR_MASK; RT_ON_WRITE(a, 1);
    if (a >= HW_BASE) hw_write8(a, v & 0xFF); else MEM[a] = (uint8_t)v;
}
static inline void WW(uint32_t a, uint32_t v)
{
    a &= ADDR_MASK; RT_ON_WRITE(a, 2);
    if (a >= HW_BASE) { hw_write16(a, v & 0xFFFF); return; }
    MEM[a] = (uint8_t)(v >> 8); MEM[a + 1] = (uint8_t)v;
}
static inline void WL(uint32_t a, uint32_t v)
{
    a &= ADDR_MASK; RT_ON_WRITE(a, 4);
    if (a >= HW_BASE) { hw_write16(a, v >> 16); hw_write16(a + 2, v & 0xFFFF); return; }
    MEM[a] = (uint8_t)(v >> 24); MEM[a + 1] = (uint8_t)(v >> 16); MEM[a + 2] = (uint8_t)(v >> 8); MEM[a + 3] = (uint8_t)v;
}

#define SETB(r, v) ((r) = ((r) & 0xFFFFFF00u) | ((uint32_t)(v) & 0xFFu))
#define SETW(r, v) ((r) = ((r) & 0xFFFF0000u) | ((uint32_t)(v) & 0xFFFFu))

/* subroutine calls keep the 68k stack in step with the native one: the return address is pushed,
 * the callee's rts pops it. CHECK_RET catches code that manipulates its return address. */
#define PUSH_RET(ra)  uint32_t sp_before_ = A7; A7 -= 4; WL(A7, (ra))
#define CHECK_RET(ra) if (A7 != sp_before_) rt_bad_return((ra), sp_before_)

/* safe point: interrupts (VBlank, copper, audio) are delivered here */
extern volatile int rt_irq_pending;
extern uint32_t rt_poll_ctr;
extern uint64_t rt_cyc;     /* 68000 clock cycles spent by the program so far: the time base (see cyc_cost in recomp.py) */
void rt_poll(void);
extern uint32_t rt_pc;      /* 68k address of the last safe point passed (debugging) */
/* safe point: let the hardware side catch up once the program has spent about half a raster line of CPU time */
extern uint64_t rt_poll_at;
#define POLL(pc) do { rt_pc = (pc); if (rt_cyc >= rt_poll_at) rt_poll(); } while (0)

typedef void (*rt_fn)(void);
/* addr: original 68k address; sig: its first 16 code bytes (to recognise copies of the routine made
 * at run time); pcrel: routine uses pc-relative addressing (a copy elsewhere would behave differently) */
typedef struct { uint32_t addr; rt_fn fn; const uint8_t *sig; int pcrel; } rt_func_t;

void rt_call(uint32_t addr);            /* computed call (return address already pushed) */
void rt_jump(uint32_t addr);            /* computed jump (tail call) */
void rt_bad_return(uint32_t ra, uint32_t sp_before);
void rt_dump_state(void);
extern void (*rt_fatal_hook)(const char *msg);
void rt_fallthrough(uint32_t addr);
void rt_illegal(uint32_t pc);
void rt_trap(int n, uint32_t ret);
void rt_rte(void);
void rt_stop(void);
void rt_reset(void);
void rt_chk(uint32_t d, uint32_t bound, uint32_t pc);

uint32_t rt_get_sr(void);
void rt_set_sr(uint32_t v);
void rt_set_ccr(uint32_t v);

uint32_t rt_divu(uint32_t d, uint32_t s);
uint32_t rt_divs(uint32_t d, uint32_t s);
uint32_t rt_asl(uint32_t v, uint32_t n, int sz);
uint32_t rt_asr(uint32_t v, uint32_t n, int sz);
uint32_t rt_lsl(uint32_t v, uint32_t n, int sz);
uint32_t rt_lsr(uint32_t v, uint32_t n, int sz);
uint32_t rt_rol(uint32_t v, uint32_t n, int sz);
uint32_t rt_ror(uint32_t v, uint32_t n, int sz);
uint32_t rt_roxl(uint32_t v, uint32_t n, int sz);
uint32_t rt_roxr(uint32_t v, uint32_t n, int sz);
uint32_t rt_abcd(uint32_t d, uint32_t s);
uint32_t rt_sbcd(uint32_t d, uint32_t s);
uint32_t rt_nbcd(uint32_t d);
void rt_movep_w(uint32_t a, uint32_t d, int sz);
uint32_t rt_movep_r(uint32_t a, uint32_t d, int sz);

/* dispatch tables of the generated units */
void rt_register_unit(const char *name, const rt_func_t *tab, unsigned n, int resident);
void rt_register_code(const char *name, const uint32_t *ranges, unsigned n);
int rt_map_module(const char *name, uint32_t start, uint32_t len);
const char *rt_module_at(uint32_t a);

#endif
