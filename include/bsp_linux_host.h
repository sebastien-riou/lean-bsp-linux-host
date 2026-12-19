/* bsp_linux_host.h - what linux-host says of its cycle counter, beyond the lean-bsp contract.
 *
 * Not part of the contract: only linux-host has this header, so an application includes it only where
 * `__has_include("bsp_linux_host.h")` finds it. bsp_cycle_count(), bsp_cycle_count64() and
 * bsp_cpu_freq_hz() (the counter's rate, measured at startup) read the counter chosen at startup,
 * LEAN_BSP_CYCLES=auto|rdpmc|tsc|ns (README.md). */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* "rdpmc" (core cycles from perf), "tsc+addchain" (the TSC times the measured core cycles per TSC tick) or
 * "ns" (nanoseconds of CLOCK_MONOTONIC) */
const char *bsp_linux_host_cycle_method(void);

/* why the methods before the chosen one were refused, "; " between them; "" when none was */
const char *bsp_linux_host_cycle_refusals(void);

/* core cycles per TSC tick, times 10^6, measured now (about 40 million cycles); 0 unless the method is
 * "tsc+addchain". The counter keeps the ratio measured at startup: one measured later tells whether the core
 * clock has moved since. */
uint32_t bsp_linux_host_cycles_per_tsc_ppm(void);

#ifdef __cplusplus
}
#endif
