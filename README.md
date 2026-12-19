# lean-bsp-linux-host

The [lean-bsp](https://github.com/sebastien-riou/lean-bsp) BSP that builds an application as a native Linux
process, so every lean-bsp application builds, runs and debugs on a developer's machine with no hardware attached.
It targets whatever machine it runs on: its single target, `native`, uses the host's default compiler.

````
lbsp build-load-run --bsp linux-host
````

`gcc` by default; set `CC` and `CFLAGS` (default `-Og -g`) to change the compiler or its flags.
The executable lands in the build directory, `<app>/build/linux-host/native/<app name>`, ready for `gdb`.

## How the contract maps to Linux

| Primitive | On linux-host |
|---|---|
| UART 0 (and `printf`) | The process's stdin/stdout. With `lbsp run --detach`, a pseudo-terminal instead, reported as `com_device` for a host-side tool to open, and reachable as `<build directory>/uart0`, a link a tool can be given before the run starts. At exit the process then keeps the pseudo-terminal open until the tool closes it, or for `LEAN_BSP_UART0_LINGER` seconds (60 by default, -1 for no limit) if no tool does, so that the tool reads all of the output. Only port 0 exists. |
| Cycle counter, CPU frequency | The CPU's core cycles where it can, else nanoseconds of `CLOCK_MONOTONIC` (below). `bsp_cycle_count64()` is the same counter at 64 bits (contract 1.8), and `bsp_cpu_freq_hz()` its rate, a `uint64_t` since contract 1.9, measured at startup. |
| Delay | A busy wait on the cycle counter while it counts core cycles, as on a board; `nanosleep` while it counts nanoseconds. |
| Heap usage | lean-bsp's heap counter (contract 1.4), `src/bsp_heap.c`, with the application and the BSP linked with `--wrap=malloc,calloc,realloc,free`: the bytes their own code requests are counted, not the C library's internal allocations. It follows up to 4096 live blocks (`LEAN_BSP_HEAP_MAX_BLOCKS`), and has no lock: threads that allocate while the count matters make it wrong. |
| Application's compiler flags (contract 1.7) | `cflags` from the application (`app.toml`), on its own sources only, after the BSP's (`CFLAGS`, by default `-Og -g`, and the warnings), so that they win |
| Cache clear | Nothing to do. |
| LEDs, buttons | None (`n_leds` and `n_buttons` are 0). |
| CPUs it runs on | Any, unless `LEAN_BSP_CPUS` names some (`2`, `0-3`, `2,14`): `lbsp run` then pins the process there (`sched_setaffinity`), for measurements on a machine whose cores differ or that runs other work. |
| Reset | Re-executes the program; a `--detach` run keeps its pseudo-terminal across the reset. |
| `app_tick` | Called every millisecond from a thread, started only when the application defines `app_tick`. |
| `app_on_fault` | Called on `SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE` (`APP_FAULT_HARD`) and `SIGABRT` (`APP_FAULT_ASSERT`), before the default action. The `pc` argument is 0. |
| `app_on_exit` | Default: `exit(code)`, so `lbsp run` reports `app_main`'s return value as `exit_code`. |

## The cycle counter

`bsp_init` chooses the counter from `LEAN_BSP_CYCLES`, `auto` by default, which takes the first of these that works:

| `LEAN_BSP_CYCLES` | Counts | Needs |
|---|---|---|
| `rdpmc` | Core cycles of the application's main thread in user mode, from perf (`PERF_COUNT_HW_CPU_CYCLES`), read without a system call with the `rdpmc` instruction | `kernel.perf_event_paranoid` at 2 or less (or the capability `CAP_PERFMON`), and `/sys/bus/event_source/devices/cpu/rdpmc` not 0 |
| `tsc` | The time-stamp counter times the core cycles per TSC tick, measured at startup with a chain of dependent adds, one cycle each | An invariant TSC (CPUID 0x80000007, EDX bit 8) |
| `ns` | Nanoseconds of `CLOCK_MONOTONIC`, at 1 GHz | Nothing |

`rdpmc` and the TSC are x86 instructions: on another CPU the counter counts nanoseconds. A method named
explicitly that does not work here stops the program with the reason. What each counts:

- `rdpmc` counts only the main thread's own cycles in user mode: not the kernel's, not while the thread is
  preempted or asleep, and not another thread's (it reads nothing meaningful from `app_tick`'s thread).
- `tsc` counts time at the core clock of startup: right while that clock holds, which pinning the process
  (`LEAN_BSP_CPUS`) on a core with nothing else to run helps. It also counts the time the kernel takes from
  the application (interrupts, preemption), about one reading in 20,000 on an idle core.
  `bsp_linux_host_cycles_per_tsc_ppm()` measures the ratio again, to tell whether the clock moved.
- `ns` is wall time.

Both core-cycle methods read 1,920,000 dependent adds as 1,920,000 cycles within 0.02 % (Ryzen AI 9 HX 370).
`bsp_cpu_freq_hz()` is the counter's rate, measured over 20 ms at startup against `CLOCK_MONOTONIC` (exactly
1 GHz for `ns`), so cycles / frequency is seconds while the clock holds. Choosing a core-cycle method adds about
40 ms to startup.

`include/bsp_linux_host.h`, outside the contract, says which counter was chosen and why the ones before it were
refused, and measures the cycles per TSC tick. An application includes it only where
`__has_include("bsp_linux_host.h")` finds it. The self-test builds a small program with the counter alone and
runs it where `LEAN_BSP_CPUS` says, with `LEAN_BSP_CYCLES` as set. It prints the method, the refusals, the rate,
the ratio at the start and the end, and what the add chain reads, then one JSON line:

````
LEAN_BSP_CPUS=2 python3 bsp_cli.py cycles
````

## Layout

- `bsp.toml`: the manifest lean-bsp reads.
- `bsp_cli.py`: the entry point answering `capabilities`, `build`, `load` and `run`.
- `include/bsp_api.h`: this BSP's copy of the contract header, identical to lean-bsp's canonical one.
- `include/bsp_linux_host.h`: what the cycle counter is, beyond the contract.
- `src/`: `main.c` (the glue and the weak default hooks), `bsp_linux.c` (primitives), `bsp_cycles.c` (the cycle counter), `bsp_heap.c` (the heap counter, a byte-identical copy of lean-bsp's).
- `tools/cycles_check.c`: the cycle counter's self-test, `bsp_cli.py cycles`.
