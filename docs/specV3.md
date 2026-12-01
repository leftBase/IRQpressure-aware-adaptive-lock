# SPEC.md — IRQ-Pressure-Aware Adaptive Futex Lock Benchmark (Full v3: Discrete vs. Continuous)

## 0. Mandatory Engineering & Safety Guardrails
1. **Tech Stack**: User-space benchmark/locks in **C++17** (`g++ -O2 -Wall -Wextra -pthread -lbpf`), kernel eBPF in **C** (`clang -O2 -g -target bpf`), UDP generator/sink in **C**, sweep & plotting in **Python 3** (`numpy`, `pandas`, `matplotlib`).
2. **Fail-Fast**: Check return values of ALL syscalls/APIs (`pthread_setaffinity_np`, `pthread_setschedparam`, `clock_gettime`, `getrusage`, `bpf_object__open_file`, `bpf_object__load`, `mmap`, `syscall(SYS_futex)`). On failure, print `perror` + context and `exit(1)`.
3. **VM Freeze Guard**: Call `alarm(duration_sec + 15)` at the start of `main()`. NEVER pin `SCHED_FIFO` threads to CPU 4 or CPU 5.
4. **Zero Runtime Allocation / IO**: Pre-`reserve()` all per-thread sample buffers before workers start. Zero `printf`, `malloc`, `new`, or disk I/O inside measurement loops.
5. **No Guessing Kernel Tracepoint Structs**: Before writing `irq_mon.bpf.c`, inspect local `/sys/kernel/tracing/events/irq/{irq_handler_entry,irq_handler_exit,softirq_entry,softirq_exit}/format` and `/sys/kernel/tracing/events/sched/sched_switch/format` and match exact field offsets.
6. **Correctness Invariant**: Every run MUST assert `shared_counter == sum(lock_worker_ops[0..3])`. Abort on mismatch.

---

## 1. Repository File Layout
```text
irq_lock_exp/
├── SPEC.md
├── Makefile                 # builds irq_mon.bpf.o, bench, udp_burst_sender, udp_sink
├── bpf/
│   ├── shared_structs.h     # 64B-aligned structs shared between eBPF C and user C++
│   └── irq_mon.bpf.c        # hardirq + softirq + sched_switch (FlexGuard + ksoftirqd)
├── src/
│   ├── timing.h             # now_ns(CLOCK_MONOTONIC / CLOCK_THREAD_CPUTIME_ID), calibration
│   ├── pinning.h            # pin_cpu(), set_policy(SCHED_FIFO / SCHED_IDLE / SCHED_OTHER)
│   ├── locks.h              # ttas, backoff, mutex, adaptive, flexguard, ours_discrete, ours_continuous (+ optional mcs)
│   ├── control_plane.h      # SampleRing[4], discrete & exact-continuous CDF solvers, SWMR double buffer
│   └── bench.cpp            # main orchestrator, workers, calibration modes, 4 CSV writers
├── net/
│   ├── setup_veth.sh        # creates netns ns_tx, veth_tx <-> veth_rx, RPS=CPU 0
│   ├── teardown_veth.sh     # cleans up ns_tx and veth cleanly
│   ├── udp_burst_sender.c   # CPU 5 sendmmsg() sender: Paced / Burst / Dynamic Step modes
│   └── udp_sink.c           # CPU 5 UDP receiver sink (drains socket without touching CPU 0..3)
└── scripts/
    ├── run_sweeps.py        # runs Exp 0..4 across all 7 locks (5 reps each) -> results/
    └── plot_results.py      # generates figures, Discrete vs Continuous ablation, MGF/CDF overlays