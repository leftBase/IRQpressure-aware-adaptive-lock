# SPEC.md — IRQ-Pressure-Aware Adaptive Futex Lock Benchmark (Full v4)

## 0. Mandatory Engineering & Safety Guardrails
1. **Tech Stack**: User-space benchmark/locks in **C++17** (`g++ -O2 -Wall -Wextra -pthread -lbpf`), kernel eBPF in **C** (`clang -O2 -g -target bpf`), UDP generator/sink in **C**, sweep & plotting in **Python 3** (`numpy`, `pandas`, `matplotlib`).
2. **Fail-Fast**: Check return values of ALL syscalls/APIs (`pthread_setaffinity_np`, `pthread_setschedparam`, `clock_gettime`, `getrusage`, `bpf_object__open_file`, `bpf_object__load`, `mmap`, `syscall(SYS_futex)`). On failure, print `perror` + context and `exit(1)`. Never silently ignore errors.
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
│   ├── control_plane.h      # SampleRing[4] (128 slots, 1/1), discrete & exact-continuous CDF solvers, SWMR double buffer
│   └── bench.cpp            # main orchestrator, warmup+measure phase, calibration modes, 4 CSV writers
├── net/
│   ├── setup_veth.sh        # creates netns ns_tx, veth_tx <-> veth_rx, RPS=CPU 0
│   ├── teardown_veth.sh     # cleans up ns_tx and veth cleanly
│   ├── udp_burst_sender.c   # CPU 5 sendmmsg() sender: Paced / Burst / Dynamic Step modes
│   └── udp_sink.c           # CPU 5 UDP receiver sink (drains socket without touching CPU 0..3)
└── scripts/
    ├── run_sweeps.py        # --preset <quick|standard|full>, --only-lock, --only-exp -> results/
    └── plot_results.py      # generates 6 publication figures & summary tables -> figures/
```

---

## 2. 6-Core Pinning & Priority Layout (Ubuntu 24.04 VM, 6 vCPUs: CPU 0..5)
| CPU | Threads / Processes | Scheduling Policy | Purpose |
| :--- | :--- | :--- | :--- |
| **CPU 0** | `Lock Worker 0 (L0)` + Interference Target | `SCHED_FIFO` prio `10` | Target core hit by `SCHED_FIFO 99` (Mode A) or inline `NET_RX_SOFTIRQ` (Mode B) |
| **CPU 1** | `L1` + `Background Worker 1 (B1)` | `L1`: `SCHED_FIFO 10` / `B1`: `SCHED_IDLE 0` | `B1` never preempts `L1`; runs ONLY when `L1` parks via `futex_wait()` |
| **CPU 2** | `L2` + `Background Worker 2 (B2)` | `L2`: `SCHED_FIFO 10` / `B2`: `SCHED_IDLE 0` | Same as CPU 1 |
| **CPU 3** | `L3` + `Background Worker 3 (B3)` | `L3`: `SCHED_FIFO 10` / `B3`: `SCHED_IDLE 0` | Same as CPU 1 |
| **CPU 4** | `Main Thread` (sleeps during run) + `Control Plane` | `SCHED_OTHER` prio `0` | 10 ms periodic eBPF delta + CDF $\tau^*$ (discrete or continuous) + SWMR flip (zero interference on CPU 0..3) |
| **CPU 5** | `udp_burst_sender` (in `ns_tx`) + `udp_sink` | `SCHED_OTHER` prio `0` | Isolated packet generation & draining |

---

## 3. Workloads, Warmup & Exact Calibration (CRITICAL)
1. **CPU Loop Calibration (NO Wall-Clock Loops inside CS!)**:
   * **CRITICAL BUG PREVENTION**: NEVER implement `do_critical_work(cs_us)` using `while (now_ns(CLOCK_MONOTONIC) - start < cs_ns)`. If an IRQ interrupts CS, a wall-clock loop exits prematurely and destroys `cpu_hold_ns`.
   * At startup (single-threaded on CPU 0), calibrate `iters_per_us` by timing a fixed number of deterministic xorshift/array-touch iterations with `CLOCK_THREAD_CPUTIME_ID`.
   * Inside CS: increment `shared_counter`, then execute exact fixed loop `iters = (uint64_t)(iters_per_us * cs_us)` touching a 256-byte shared array (with compiler barrier `asm volatile("" : "+r"(acc) :: "memory")`).
   * Inside Non-CS: execute fixed loop for `non_cs_us` on a thread-local variable.
2. **Two-Phase Run (`--warmup_ms` + `--duration`)**:
   * Default `--warmup_ms 500`, default `--duration 5` (Exp 4 uses `--duration 12`).
   * During warmup, workers execute normally (filling `SampleRing` and settling eBPF/scheduler state), but latency vectors, `bg_ops`, `getrusage`, and eBPF start snapshots are captured/reset strictly at the warmup-to-measure transition (`atomic<int> phase`: `0=warmup`, `1=measure`, `2=stop`).
   * Keep `shared_counter` and `total_worker_ops` across the entire run (warmup + measure) for the correctness assert, while reporting throughput strictly from `measure_ops / duration_sec`.
3. **Lock Worker Iteration (`L0..L3`)**:
   * Record `t_wait_start = now_ns(CLOCK_MONOTONIC)` -> `lock.lock(my_cpu)` -> `t_wall_start = now_ns(CLOCK_MONOTONIC)`, `t_cpu_start = now_ns(CLOCK_THREAD_CPUTIME_ID)` -> CS -> `t_wall_end`, `t_cpu_end` -> `lock.unlock()`.
   * Compute `lock_wait_ns`, `wall_hold_ns`, `cpu_hold_ns`, `stolen_ns = max(0, wall_hold_ns - cpu_hold_ns)`.
   * Push `wall_hold_ns` into per-CPU lock-free **`SampleRing rings[my_cpu]` on EVERY iteration (`1/1` sampling, `128` slots, `buf[idx & 127]`, `write_idx` store-release)**. This ensures the ring completely refreshes in $13\text{--}43\,\text{ms}$, matching the $10\,\text{ms}$ Control Plane period even at `cs_us = 80`.
   * When `phase == 1`, append timing record into pre-reserved local `std::vector` (cap/reservoir-sample at 2M entries per thread to bound RAM).
   * Snapshot `getrusage(RUSAGE_THREAD, &ru)` and `now_ns(CLOCK_THREAD_CPUTIME_ID)` at `phase == 1` entry and exit to report exact Lock Worker CPU utilization %, voluntary context switches (`ru_nvcsw` = parks), and involuntary context switches (`ru_nivcsw` = preemptions).
4. **Background Worker (`B1..B3`)**:
   * Operates strictly on a **4 KB thread-local array** (fits inside 48 KB L1d cache -> zero L3 cache pollution).
   * 1 op = 500 xorshift/accumulate steps ($\approx 0.5\text{--}1\,\mu\text{s}$), incrementing local `bg_ops` during `phase == 1`.
   * Measure `bg_ops / sec` and `CLOCK_THREAD_CPUTIME_ID` share (%) over the measurement window.
5. **Dedicated Micro-Calibration Modes in `bench`**:
   * `--calibrate-cpark`: 2-thread ping-pong `futex_wait`/`futex_wake` benchmark (pinned to CPU 0 & CPU 1) over 50,000 rounds -> prints measured median & mean $C_{\mathrm{park}}$ in $\mu\text{s}$.
   * `--bench-overhead`: Measures exact ns latency of BOTH **`ours_discrete`** fast-path lookup (`owner_cpu` + `in_irq_mask` + SWMR load) and **`ours_continuous`** fast-path lookup (`owner_cpu` + `in_irq_mask` + `now_ns()` elapsed residual deduction + SWMR load) over 10M iterations, plus 10K iterations of discrete (8-grid) vs. continuous ($O(M \log M)$, $M = 128$) Control Plane CDF solver time (in $\mu\text{s}$).

---

## 4. Interference Sources
* **Mode A (`fifo99` — Phase 1 Calibration & FlexGuard Verification)**:
  * Dedicated thread pinned to CPU 0 with `SCHED_FIFO` prio `99`.
  * Loops `clock_nanosleep(period_us - burst_us)` -> calibrated `busy_wait(burst_us)`.
  * Triggers real `sched_switch` on CPU 0 -> verifies `stolen_ns`, $C_{\mathrm{park}}$ break-even, and proves `FlexGuard-emulated` works properly under scheduler preemption.
* **Mode B (`veth` — Phase 2 Main Experiment, Inline `NET_RX_SOFTIRQ`)**:
  * `setup_veth.sh`: `ip netns add ns_tx`, `veth_tx` (`10.10.0.1/24` in `ns_tx`) <-> `veth_rx` (`10.10.0.2/24` in root ns), `echo 1 > /sys/class/net/veth_rx/queues/rx-0/rps_cpus`, disable GRO/LRO on `veth_rx` if needed for predictable per-packet SoftIRQ work.
  * `udp_burst_sender.c` (CPU 5, inside `ns_tx`): uses `sendmmsg()` sending 64-byte UDP packets with `--burst_pkts K`, `--gap_us G`, and optional `--step_sec 3` (toggles 0% <-> Heavy Burst every 3s for Exp 4 dynamic adaptation).
  * `udp_sink.c` (CPU 5, root ns): drains incoming UDP packets on `10.10.0.2:9000`.
  * **Gate check**: Confirm via `irq_stats_map[0]` that `softirq_ns` surges while `ksoftirqd_switch_cnt` stays near 0.
* *(Optional Fallback — Mode C `hrtimer` LKM)*: Only build a 30-line `hrtimer` Hard IRQ kernel module if Mode B `veth` burst duration $D$ exhibits too much jitter for clean MGF $\mathbb{E}[D^2]$ curve fitting.

---

## 5. eBPF Kernel Monitor (`bpf/irq_mon.bpf.c`)
* **Map Requirement**: Use `BPF_MAP_TYPE_ARRAY` (`max_entries = 16`) with `BPF_F_MMAPABLE` (NEVER `PERCPU_ARRAY`, which rejects `BPF_F_MMAPABLE`). Align value struct to 64 bytes (`__attribute__((aligned(64)))`).
* **Map 1 (`irq_stats_map`)**: Per-CPU fields:
  * `uint32_t in_irq_mask` (bit 0 = Hard IRQ active, bit 1 = SoftIRQ active -> instant flag `in_irq_mask != 0`)
  * `uint32_t _pad`
  * `uint64_t hardirq_start_ns`, `hardirq_total_ns`, `hardirq_cnt`
  * `uint64_t softirq_start_ns`, `softirq_total_ns`, `softirq_cnt`, `softirq_sum_sq_us`, `softirq_max_ns`
  * `uint64_t sched_switch_cnt`, `ksoftirqd_switch_cnt` (incremented if `next_comm` starts with `"ksoftirqd"`)
  * Hooks: `irq/irq_handler_entry`, `irq/irq_handler_exit`, `irq/softirq_entry`, `irq/softirq_exit`, `sched/sched_switch`.
  * **Timestamp guarantee**: Both `hardirq_start_ns` and `softirq_start_ns` use `bpf_ktime_get_ns()` (same clock source as user-space `CLOCK_MONOTONIC`) so `ours_continuous` can compute exact elapsed IRQ time `now_ns(CLOCK_MONOTONIC) - start_ns`.
* **Map 2 (`fg_state_map`) — Faithful SOSP '25 `FlexGuard-emulated`**:
  * Struct: `struct { uint32_t tid; uint32_t in_cs; uint32_t is_preempted; } workers[4]; int32_t num_preempted_cs;`
  * User workers register their exact kernel thread ID via `syscall(SYS_gettid)` (NEVER `getpid()`) and toggle `in_cs` around CS.
  * Hook `sched/sched_switch` ONLY:
    * If `prev_pid == workers[i].tid && workers[i].in_cs == 1 && workers[i].is_preempted == 0`: set `is_preempted = 1`, `__sync_fetch_and_add(&num_preempted_cs, 1)`.
    * If `next_pid == workers[i].tid && workers[i].is_preempted == 1`: set `is_preempted = 0`, `__sync_fetch_and_sub(&num_preempted_cs, 1)`.
    * Strictly blind to Hard IRQ and inline SoftIRQ.

---

## 6. Control Plane (CPU 4) & Data Plane: Discrete vs. Continuous Comparison
Both `ours_discrete` and `ours_continuous` share the **exact same** eBPF map, per-CPU `SampleRing rings[4]` (128 slots, 1/1 Owner's `wall_hold_ns`, NEVER Waiter's `lock_wait_ns`), 10 ms Control Plane loop, Lock-free SWMR Double Buffer (`PolicyTable tables[2]`, `atomic<uint32_t> active_idx`), and 3-state (`0=unlocked, 1=locked, 2=contended`) `futex` Spin-then-Park core (preserving `saw_waiters` across the spin loop).

### Shared Control Plane Telemetry (computed every `10 ms` on CPU 4)
* Read deltas (`curr - prev`) from `irq_stats_map[0..3]`:
  * `irq_pressure = (delta_hard_ns + delta_soft_ns) / 10e6`
  * `mean_D_us = (delta_soft_cnt > 0) ? (delta_soft_ns / 1000.0 / delta_soft_cnt) : 0.0`
  * `E_D2_us2 = (delta_soft_cnt > 0) ? ((double)delta_sq_us / delta_soft_cnt) : 0.0`
  * `rms_D_us = sqrt(E_D2_us2)` (burst scale reflecting 2nd moment $\sqrt{\mathbb{E}[D^2]}$)
* Copy up to 128 recent `wall_hold_ns` samples from `rings[c]` into a pre-reserved scratch vector.

### Variant A: `ours_discrete` (Discrete Grid CDF + Binary IRQ Switch)
* **Control Plane (`compute_discrete_tau_ns`)**:
  1. Evaluate empirical spin-block loss ONLY over the fixed 8-point discrete grid $\tau \in \{0, 2, 5, 10, 20, 40, 80, 200\}\,\mu\text{s}$:
     $$\hat{L}(\tau) = \frac{1}{M}\sum_{w_i \le \tau} w_i + (\tau + C_{\mathrm{park}})\bigl(1 - \hat{F}(\tau)\bigr)$$
     Pick $\tau_{\text{disc}}^* = \arg\min_{\tau \in \text{grid}} \hat{L}(\tau)$.
  2. Binary burst classifier: `burst_regime = (mean_D_us >= cpark_us) || (rms_D_us >= cpark_us)`.
  3. Write into inactive SWMR slot:
     * `budget_normal_disc[c] = tau_disc_ns`
     * `budget_in_irq_disc[c] = burst_regime ? 0 : tau_disc_ns`
* **Data Plane (`get_discrete_spin_budget`, ~10–20 ns, NO `now_ns()` call)**:
  * Waiter loads `oc = owner_cpu.load(relaxed)` and `tbl = &tables[active_idx.load(acquire)]`.
  * If `oc >= 0 && kernel_map[oc].in_irq_mask != 0`: return `tbl->budget_in_irq_disc[oc]`.
  * Else: return `tbl->budget_normal_disc[oc]`.

### Variant B: `ours_continuous` (Exact Continuous CDF + Elapsed-Time Residual IRQ Deduction)
* **Control Plane (`compute_exact_continuous_tau_ns`)**:
  1. Sort up to $M = 128$ samples $w_{(1)} \le w_{(2)} \le \dots \le w_{(M)}$ in $O(M \log M)$.
  2. Find the **exact global continuous minimizer** $\tau_{\text{cont}}^* \in [0, \infty)$ by evaluating $\tau \in \{0, w_{(1)}, \dots, w_{(M)}\}$ in one linear scan using exact integer arithmetic (`M * L_hat(tau) = prefix_sum + (tau + c_park_ns) * (M - k)`), properly grouping duplicate sample values before checking minimum.
  3. Compute continuous expected IRQ burst scale (with light EWMA smoothing across 10 ms windows, e.g., $\alpha = 0.5$, resetting swiftly when `irq_pressure < 0.005` for 2 consecutive windows):
     `expected_irq_ns[c] = (uint64_t)(ewma_rms_D_us * 1000.0)` (fallback to `ewma_mean_D_us * 1000.0` if `delta_soft_cnt == 0` while Hard IRQ is active).
  4. Write into inactive SWMR slot:
     * `tau_base_cont[c] = tau_cont_ns`
     * `expected_irq_ns[c] = expected_irq_ns`
* **Data Plane (`get_continuous_spin_budget`, ~25–45 ns, includes 1 vDSO `now_ns()` call ONLY when `in_irq_mask != 0`)**:
  * Waiter loads `oc = owner_cpu.load(relaxed)` and `tbl = &tables[active_idx.load(acquire)]`.
  * Start with `budget = tbl->tau_base_cont[oc]`.
  * Read `mask = kernel_map[oc].in_irq_mask`.
  * If `oc >= 0 && mask != 0`:
    * Pick active start timestamp: `start = (mask & 2) ? kernel_map[oc].softirq_start_ns : kernel_map[oc].hardirq_start_ns`.
    * Compute continuous elapsed IRQ time: `now = now_ns(CLOCK_MONOTONIC)`, `elapsed = (start > 0 && now > start) ? (now - start) : 0`.
    * Compute continuous residual expected IRQ delay:
      `exp_irq = tbl->expected_irq_ns[oc]`
      `rem_irq = (exp_irq > elapsed) ? (exp_irq - elapsed) : (exp_irq / 2)` (heavy-tail guard when an IRQ already outlasts `exp_irq`).
    * Smoothly deduct from spin budget:
      `budget = (budget > rem_irq) ? (budget - rem_irq) : 0`.
  * Return `budget`.

* **SWMR Publish**: Flip `active_idx.store(next_idx, memory_order_release)` and record `ctrl_compute_ns` (measured via `CLOCK_MONOTONIC` around the active policy update).

---

## 7. Lock Implementations (Common Interface)
**Required 7 Locks**:
1. `ttas`: 3-state futex lock with `budget = UINT64_MAX` (pure spin).
2. `backoff`: TTAS with exponential `__builtin_ia32_pause()` backoff.
3. `mutex`: Standard `pthread_mutex_t`.
4. `adaptive`: `pthread_mutex_t` initialized with `PTHREAD_MUTEX_ADAPTIVE_NP`.
5. `flexguard`: `budget = (fg_map->num_preempted_cs == 0) ? UINT64_MAX : 0` (driven strictly by `sched_switch` eBPF).
6. `ours_discrete`: Discrete 8-grid CDF + binary `in_irq_mask` switch (`Variant A`).
7. `ours_continuous`: Exact continuous CDF $\tau^*$ + elapsed-time residual IRQ deduction (`Variant B`).
*(Optional 8th after all sweeps pass: `mcs` queue spinlock.)*

---

## 8. CLI & 4 Output CSV Files
* CLI:
  ```text
  sudo ./bench --lock <ttas|backoff|mutex|adaptive|flexguard|ours_discrete|ours_continuous> \
    --cs_us <int> --non_cs_us <int> --warmup_ms <int:default 500> --duration <sec:default 5> \
    --cpark_us <int> --mode <none|fifo99|veth> [--fifo_period_us <int> --fifo_burst_us <int>] \
    --out_dir <dir> --tag <run_id>
  ```
* **CSV 1 (`summary.csv`)**: `tag,lock,mode,cs_us,burst_param,total_lock_ops_s,total_bg_ops_s,avg_bg_cpu_pct,avg_lock_cpu_pct,p50_wait_ns,p99_wait_ns,cpu0_wall_p99_ns,cpu0_cpu_p99_ns,cpu0_stolen_mean_ns,cpu0_softirq_ns,cpu0_softirq_cnt,cpu0_E_D2_us2,cpu0_sched_switch_cnt,cpu0_ksoftirqd_cnt,ctrl_mean_us`.
* **CSV 2 (`per_core.csv`)**: One row per core (`0..3`): `tag,lock,core,lock_ops_s,bg_ops_s,lock_cpu_pct,bg_cpu_pct,vol_csw,invol_csw,wait_p50_ns,wait_p99_ns,wall_hold_p50_ns,wall_hold_p99_ns,cpu_hold_p50_ns,cpu_hold_p99_ns,stolen_mean_ns,stolen_p99_ns`.
* **CSV 3 (`samples.csv`)**: Subsampled raw events (up to 50,000 rows/run): `timestamp_ns,core,lock_wait_ns,wall_hold_ns,cpu_hold_ns,stolen_ns` (for empirical CDF plots & MGF variance fitting).
* **CSV 4 (`ctrl_trace.csv`)**: Control Plane 10 ms time-series: `time_ms,lock,cpu0_irq_pressure,cpu0_mean_D_us,cpu0_E_D2_us2,tau_base_us,in_irq_budget_or_exp_us,burst_regime,ctrl_compute_ns`.

---

## 9. Experimental Sweep Matrix & Presets (`scripts/run_sweeps.py`)
### Execution Presets & Partial Re-runs
* `--preset quick` (~2 min, dev/tuning): `duration=2s`, `reps=1`, Exp 0 + Exp 2 subset (`0%` vs `Heavy Burst`, 4 locks: `ttas`, `flexguard`, `ours_discrete`, `ours_continuous`).
* `--preset standard` (~27 min, fast full figure set): `duration=5s`, `warmup_ms=500`, `reps=3`, deduplicated Exp 2/3, full 7 locks on Exp 2, core 5 locks (`ttas`, `mutex`, `flexguard`, `ours_discrete`, `ours_continuous`) on Exp 3 & Exp 4.
* `--preset full` (~55 min, final publication set): `duration=5s`, `warmup_ms=500`, `reps=5`, same deduplicated matrix -> computes median & IQR error bars.
* Partial re-run flags: `--only-lock <name>` and `--only-exp <0|1|2|3|4>` (overwrites only matching rows in `results/` without wiping other locks/experiments).

### Experiments (Exp 0..4)
* **Exp 0 (Calibration & Overhead Ablation)**:
  * Run `--calibrate-cpark` (auto-feeds measured `cpark_us` into Exp 1..4).
  * Run `--bench-overhead` -> directly compares Data Plane lookup ns (`ours_discrete` vs `ours_continuous`) and Control Plane CDF solver $\mu\text{s}$ (`discrete 8-grid` vs `continuous O(M log M)`).
* **Exp 1 (MGF Proof — Same Average Load, Paced vs Burst)**:
  * Fix average PPS ($\approx 20\%$ CPU 0 SoftIRQ load), vary `K = 1` (Paced), `K = 20` (Med), `K = 100` (Heavy Burst) across `ttas` & `ours_continuous` -> verify `Var(wall_hold)` scales with $\lambda c\,\mathbb{E}[D^2]$ and P99 explodes under Burst.
* **Exp 2 (Main Head-to-Head — All 7 Locks across Load & Boundary, `cs_us = 20`)**:
  * Sweep 4 Mode B (`veth`) conditions: `0%` (No IRQ), `Short` ($D < C_{\mathrm{park}}$), **`Boundary`** ($D \approx C_{\mathrm{park}}$ — key differentiator between `ours_discrete` binary cliff vs `ours_continuous` smooth decay), and `Heavy Burst` ($D \gg C_{\mathrm{park}}$) + 1 Mode A (`fifo99`) sanity point.
* **Exp 3 (2D Break-even Heatmap & Anti-Example / No Golden Rule)**:
  * Grid of `cs_us in {5, 20, 80}` x `burst in {None, Short, Boundary, Heavy}` across core 5 locks (`ttas`, `mutex`, `flexguard`, `ours_discrete`, `ours_continuous`).
  * **Deduplication**: Reuse the `cs_us = 20` row directly from Exp 2 (only run `cs_us = 5` and `cs_us = 80`, i.e., 8 new grid cells).
* **Exp 4 (Dynamic Step Online Adaptation)**:
  * 12-second run (`warmup_ms=500`, `duration=12`) toggling `0%` (0–3s) -> `Heavy Burst` (3–6s) -> `0%` (6–9s) -> `Heavy Burst` (9–12s) across core 5 locks -> overlay `ctrl_trace.csv` (`ours_discrete` vs `ours_continuous` $\tau^*$ trajectories) with `samples.csv`.

### Required Plots (`scripts/plot_results.py` -> `figures/`)
1. `fig0_overhead_table.png` (+ `.csv`): $C_{\mathrm{park}}$, Data Plane ns, Control Plane $\mu\text{s}$ comparison.
2. `fig1_mgf_variance.png`: Paced vs Med vs Heavy Burst at equal avg load — theoretical $\lambda c\,\mathbb{E}[D^2]$ vs empirical `Var(wall_hold)` & empirical CDF tail.
3. `fig2_main_7locks.png`: 7-lock comparison (Lock ops/s, BG ops/s, Wait P99, vol_csw) + Mode A vs Mode B `FlexGuard` blind-spot contrast.
4. `fig3_heatmap_2d.png`: `cs_us` x `burst` 2D winner heatmap & zero-IRQ overhead check ($< 3\%$).
5. `fig4_dynamic_step.png`: 12s ON/OFF step time-series (`time_ms` vs $\tau^*$ & throughput recovery).
6. `fig5_discrete_vs_continuous.png`: Dedicated Ablation chart zooming into `Boundary` ($D \approx C_{\mathrm{park}}$) and `cs_us = 5, 20, 80` comparing `ours_discrete` vs `ours_continuous` (throughput, P99, `vol_csw`, lookup overhead).

---

## 10. Phased Implementation Gates (Do NOT Skip Gates)
* **Gate 1 (Phase 1)**: Build `Makefile`, `timing.h`, `pinning.h`, `locks.h` (`ttas`, `mutex`, `adaptive`), `bench.cpp` (`--calibrate-cpark`, `warmup_ms`, `Mode A fifo99`, CSV 1–3).
  * **Pass**: `shared_counter` assert passes; `cpu_hold_ns` stays constant at `cs_us` while `wall_hold_ns` expands by `burst_us`; `ttas` starves `B1..B3` while `mutex` recovers `B1..B3` (and degrades 0-IRQ lock P99).
* **Gate 2 (Phase 2)**: Build `setup_veth.sh`, `udp_burst_sender.c`, `udp_sink.c`, `irq_mon.bpf.c`, `control_plane.h`, `backoff`, `flexguard`, `ours_discrete`, `ours_continuous`, `--bench-overhead`, CSV 4.
  * **Pass**:
    1. Under `Mode A`, `flexguard` detects preemption (`num_preempted_cs > 0`) and parks.
    2. Under `Mode B` (`veth`), `cpu0_ksoftirqd_cnt` stays near 0, `flexguard` stays blind (`num_preempted_cs == 0`, behaves like `ttas`), while both `ours_discrete` and `ours_continuous` detect SoftIRQ, preserve `B1..B3` throughput, and keep zero-IRQ overhead $< 3\%$.
    3. Both `ours_discrete` and `ours_continuous` pass `shared_counter` integrity assert with 0 race/deadlock, and `--bench-overhead` logs exact ns/$\mu\text{s}$ cost difference between them.
* **Gate 3 (Phase 3)**: Build & run `run_sweeps.py` (`--preset quick` first, then `standard` or `full`) and `plot_results.py` to generate all 6 figures in `figures/`.