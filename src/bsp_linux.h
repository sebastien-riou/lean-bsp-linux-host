/* linux-host internals shared between main.c and the primitives; not part of the contract. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void bsp_init(int argc, char *argv[]);
void bsp_start_tick(void);                       /* linux-host's counterpart of __enable_irq() */
void lean_bsp_default_app_tick(uint32_t tick_ms);
void bsp_cycles_init(void);                      /* chooses the cycle counter (bsp_cycles.c) */
bool bsp_cycles_count_core_cycles(void);         /* rdpmc or tsc, rather than ns */
