/* M1 placeholder for the native hardware layer (display, blitter, audio, input, interrupts).
 * Lets the generated code compile and link; replaced by the real native implementation in M2. */
#include "rt.h"
#include <stdio.h>
#include <stdlib.h>

volatile int rt_irq_pending;
uint32_t rt_poll_ctr;
uint64_t rt_poll_at;

uint32_t hw_read8(uint32_t a) { (void)a; return 0; }
uint32_t hw_read16(uint32_t a) { (void)a; return 0; }
void hw_write8(uint32_t a, uint32_t v) { (void)a; (void)v; }
void hw_write16(uint32_t a, uint32_t v) { (void)a; (void)v; }

void rt_poll(void) { rt_irq_pending = 0; }
void rt_trap(int n, uint32_t ret) { fprintf(stderr, "rt: trap %d (ret $%06X)\n", n, ret); exit(7); }
void rt_rte(void) { rt_set_sr(RW(A7)); A7 += 6; }
void rt_stop(void) { }
void rt_reset(void) { }
