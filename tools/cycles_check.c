/* The cycle counter's self-test, built and run by `bsp_cli.py cycles` with src/bsp_cycles.c: which counter
 * LEAN_BSP_CYCLES (auto by default) chose and why it refused the ones before, its rate, the core cycles per TSC
 * tick at startup and now (tsc+addchain only), and what a known workload reads. Its last line is one JSON
 * object, like the entry point's verbs. */
#include <inttypes.h>
#include <stdio.h>
#include "bsp_api.h"
#include "bsp_linux.h"
#include "bsp_linux_host.h"

#if defined(__x86_64__) || defined(__i386__)
/* 960 * 2000 dependent adds: 1,920,000 core cycles */
__attribute__((noinline)) static void add_chain(long n) {
    long x = 0;
    for (long i = 0; i < n; i++) __asm__ volatile(".rept 960\n\tadd %0, %0\n\t.endr" : "+r"(x));
}
#define WORKLOAD 1920000u
#endif

int main(void) {
    bsp_cycles_init();
    const uint32_t ppm_start = bsp_linux_host_cycles_per_tsc_ppm();
    const char *method = bsp_linux_host_cycle_method(), *why = bsp_linux_host_cycle_refusals();
    printf("method: %s\n", method);
    if (*why) printf("refused: %s\n", why);
    printf("rate: %" PRIu64 " Hz\n", bsp_cpu_freq_hz());
    uint64_t best = 0;
#ifdef WORKLOAD
    best = UINT64_MAX;
    for (int r = 0; r < 11; r++) {
        const uint64_t c0 = bsp_cycle_count64();
        add_chain(2000);
        const uint64_t c1 = bsp_cycle_count64();
        if (c1 - c0 < best) best = c1 - c0;
    }
    printf("%u dependent adds read: %" PRIu64 " counts (fastest of 11)\n", WORKLOAD, best);
#endif
    const uint32_t ppm_end = bsp_linux_host_cycles_per_tsc_ppm();
    if (ppm_start)
        printf("core cycles per TSC tick: %.6f at the start, %.6f now\n", ppm_start / 1e6, ppm_end / 1e6);
    printf("{\"status\": \"ok\", \"method\": \"%s\", \"refused\": \"", method);
    for (const char *c = why; *c; c++) printf(*c == '"' || *c == '\\' ? "\\%c" : "%c", *c);
    printf("\", \"rate_hz\": %" PRIu64 ", \"cycles_per_tsc_ppm\": [%" PRIu32 ", %" PRIu32 "], \"workload_counts\": %" PRIu64
           "}\n", bsp_cpu_freq_hz(), ppm_start, ppm_end, best);
    return 0;
}
