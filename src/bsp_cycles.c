/* linux-host's cycle counter: bsp_cycle_count, bsp_cycle_count64 and bsp_cpu_freq_hz, and bsp_linux_host.h.
 *
 * bsp_init picks one of three counters, LEAN_BSP_CYCLES=auto|rdpmc|tsc|ns (auto by default: the first that
 * works, in that order; a method named explicitly that does not work stops the program):
 *  - rdpmc: the CPU's core cycles, from perf (PERF_COUNT_HW_CPU_CYCLES on this thread, user mode only), read
 *    without a system call through perf's mmap page and the rdpmc instruction. Needs perf_event_open
 *    (kernel.perf_event_paranoid) and user-space rdpmc (/sys/bus/event_source/devices/cpu/rdpmc).
 *  - tsc ("tsc+addchain"): the invariant time-stamp counter times the core cycles per TSC tick, measured at
 *    init with a chain of dependent adds, one cycle each. Core cycles while the clock stays where it was then.
 *  - ns: nanoseconds of CLOCK_MONOTONIC, a 1 GHz count, wherever the other two are missing or refused.
 * bsp_cpu_freq_hz() is the chosen counter's rate: exactly 1 GHz for ns, else measured at init against
 * CLOCK_MONOTONIC. */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/perf_event.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "bsp_api.h"
#include "bsp_linux.h"
#include "bsp_linux_host.h"
#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#include <x86intrin.h>
#define HAVE_RDPMC_TSC 1
#else
#define HAVE_RDPMC_TSC 0
#endif

enum method { NS, RDPMC, TSC };
static enum method method = NS;
static char refusals[512];
static uint64_t rate_hz = 1000000000u;

static uint64_t ns_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static void refused(const char *fmt, const char *arg) {
    size_t used = strlen(refusals);
    if (used) used += (size_t)snprintf(refusals + used, sizeof refusals - used, "; ");
    if (used < sizeof refusals) snprintf(refusals + used, sizeof refusals - used, fmt, arg);
}

#if HAVE_RDPMC_TSC
static struct perf_event_mmap_page *perf_page;
static uint64_t tsc_base;
static double tsc_ratio; /* core cycles per TSC tick, measured at init */

static uint64_t tsc(void) {
    unsigned aux;
    _mm_lfence();
    uint64_t t = __rdtscp(&aux);
    _mm_lfence();
    return t;
}

/* perf's documented user-space read (linux/perf_event.h): the page's seqlock, then the hardware counter,
 * sign-extended from its width, plus the kernel's offset */
static uint64_t rdpmc_cycles(void) {
    const volatile struct perf_event_mmap_page *pc = perf_page;
    uint32_t seq;
    uint64_t count;
    do {
        seq = pc->lock;
        __asm__ volatile("" ::: "memory");
        const uint32_t idx = pc->index;
        count = (uint64_t)pc->offset;
        if (pc->cap_user_rdpmc && idx) {
            const unsigned width = pc->pmc_width;
            uint64_t pmc = __rdpmc((int)idx - 1);
            pmc <<= 64 - width;
            count += (uint64_t)((int64_t)pmc >> (64 - width));
        }
        __asm__ volatile("" ::: "memory");
    } while (pc->lock != seq);
    return count;
}

static bool try_rdpmc(void) {
    struct perf_event_attr attr;
    memset(&attr, 0, sizeof attr);
    attr.type = PERF_TYPE_HARDWARE;
    attr.size = sizeof attr;
    attr.config = PERF_COUNT_HW_CPU_CYCLES;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    const int fd = (int)syscall(SYS_perf_event_open, &attr, 0, -1, -1, PERF_FLAG_FD_CLOEXEC);
    if (fd < 0) {
        refused("rdpmc: perf_event_open: %s (kernel.perf_event_paranoid?)", strerror(errno));
        return false;
    }
    void *page = mmap(NULL, (size_t)sysconf(_SC_PAGESIZE), PROT_READ, MAP_SHARED, fd, 0);
    if (page == MAP_FAILED) {
        refused("rdpmc: mmap: %s", strerror(errno));
        close(fd);
        return false;
    }
    perf_page = page;
    if (!perf_page->cap_user_rdpmc || !perf_page->index) {
        refused("rdpmc: %s", "no user-space rdpmc (/sys/bus/event_source/devices/cpu/rdpmc is 0?)");
        munmap(page, (size_t)sysconf(_SC_PAGESIZE));
        close(fd);
        perf_page = NULL;
        return false;
    }
    return true; /* the descriptor stays open for the life of the process: it keeps the event counting */
}

static bool invariant_tsc(void) {
    unsigned a, b, c, d;
    if (!__get_cpuid(0x80000007u, &a, &b, &c, &d) || !(d & (1u << 8))) {
        refused("tsc: %s", "not invariant (CPUID 0x80000007 EDX bit 8)");
        return false;
    }
    return true;
}

__attribute__((noinline)) static void add_chain(long n) {
    long x = 0;
    for (long i = 0; i < n; i++) __asm__ volatile(".rept 960\n\tadd %0, %0\n\t.endr" : "+r"(x));
}

/* core cycles per TSC tick: the fastest of 21 timings of 960 * 2000 dependent adds, one cycle each */
static double addchain_ratio(void) {
    uint64_t best = UINT64_MAX;
    add_chain(2000);
    for (int r = 0; r < 21; r++) {
        const uint64_t t0 = tsc();
        add_chain(2000);
        const uint64_t t1 = tsc();
        if (t1 - t0 < best) best = t1 - t0;
    }
    return 960.0 * 2000 / (double)best;
}
#endif

uint64_t bsp_cycle_count64(void) {
#if HAVE_RDPMC_TSC
    if (method == RDPMC) return rdpmc_cycles();
    /* from the TSC at init, so that the double keeps every cycle for 2^53 of them (20 days at 5 GHz) */
    if (method == TSC) return (uint64_t)((double)(tsc() - tsc_base) * tsc_ratio);
#endif
    return ns_now();
}

uint32_t bsp_cycle_count(void) { return (uint32_t)bsp_cycle_count64(); }

uint64_t bsp_cpu_freq_hz(void) { return rate_hz; }

/* the counter's rate, over 20 ms of busy wait (after 10 ms to let the clock settle), against CLOCK_MONOTONIC */
static uint64_t measure_rate(void) {
    const uint64_t warm = ns_now();
    while (ns_now() - warm < 10000000u) {
    }
    const uint64_t n0 = ns_now(), c0 = bsp_cycle_count64();
    while (ns_now() - n0 < 20000000u) {
    }
    const uint64_t c1 = bsp_cycle_count64(), n1 = ns_now();
    return (uint64_t)((double)(c1 - c0) * 1e9 / (double)(n1 - n0) + 0.5);
}

/* rdpmc and tsc count core cycles: rdpmc only while the main thread runs in user mode, so a sleep would not
 * count, and tsc at the clock of startup, which a sleep lets drop */
bool bsp_cycles_count_core_cycles(void) { return method != NS; }

void bsp_cycles_init(void) {
    const char *want = getenv("LEAN_BSP_CYCLES");
    if (!want || !*want) want = "auto";
    const bool any = strcmp(want, "auto") == 0;
    if (!any && strcmp(want, "rdpmc") && strcmp(want, "tsc") && strcmp(want, "ns")) {
        fprintf(stderr, "linux-host: LEAN_BSP_CYCLES=%s: expected auto, rdpmc, tsc or ns\n", want);
        exit(EXIT_FAILURE);
    }
#if HAVE_RDPMC_TSC
    if ((any || strcmp(want, "rdpmc") == 0) && try_rdpmc()) {
        method = RDPMC;
    } else if ((any || strcmp(want, "tsc") == 0) && invariant_tsc()) {
        tsc_ratio = addchain_ratio();
        tsc_base = tsc();
        method = TSC;
    }
#else
    if (strcmp(want, "ns")) refused("rdpmc, tsc: %s", "not on this CPU");
#endif
    if (!any && strcmp(want, "ns") && method == NS) {
        fprintf(stderr, "linux-host: LEAN_BSP_CYCLES=%s is not available here: %s\n", want, refusals);
        exit(EXIT_FAILURE);
    }
    if (method != NS) rate_hz = measure_rate();
}

const char *bsp_linux_host_cycle_method(void) { return method == RDPMC ? "rdpmc" : method == TSC ? "tsc+addchain" : "ns"; }

const char *bsp_linux_host_cycle_refusals(void) { return refusals; }

uint32_t bsp_linux_host_cycles_per_tsc_ppm(void) {
#if HAVE_RDPMC_TSC
    if (method == TSC) return (uint32_t)(addchain_ratio() * 1e6 + 0.5);
#endif
    return 0;
}
