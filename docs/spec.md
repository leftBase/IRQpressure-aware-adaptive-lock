# SPEC.md — IRQ-Pressure-Aware Adaptive Futex Lock Benchmark (Full v2)

> **문서 관계 안내**: 이 문서는 기존 v1 스펙([gemini-code-1796065966085.md](./gemini-code-1796065966085.md))에서 누락되거나 뭉뚱그려졌던 7가지 핵심 항목을 보완한 **완전판(v2 확장판)**입니다.

---

## v1 대비 보완된 7가지 핵심 항목

1. **임계 영역(CS) 루프 캘리브레이션 방식 보완 (가장 치명적인 구현 함정 방지)**
   - `do_critical_work(cs_us)`를 `while (now_ns(CLOCK_MONOTONIC) - start < cs_us * 1000)`처럼 wall-clock 기준으로 구현하면, CPU 0이 SoftIRQ를 $200\,\mu\text{s}$ 맞고 복귀했을 때 "이미 $20\,\mu\text{s}$가 지났다"고 판단해 CS 작업을 수행하지 않고 즉시 탈출해 버립니다. 이 경우 `cpu_hold_ns`가 0에 가깝게 깨지고 실제 워크로드 모사가 실패합니다.
   - 반드시 시작 시점에 `CLOCK_THREAD_CPUTIME_ID`로 "순수 CPU 연산 루프 몇 회 = $1\,\mu\text{s}$"인지 캘리브레이션한 뒤 고정 반복 횟수(`for (i = 0; i < iters; ++i)`)로 실행해야, IRQ를 맞아도 `cpu_hold_ns`는 $20\,\mu\text{s}$로 유지되고 `wall_hold_ns`만 $220\,\mu\text{s}$로 정확히 팽창합니다.

2. **코어별 CSV, 원시 분포(CDF/MGF) CSV, Control Plane 시계열 CSV 추가**
   - v1 스펙에는 전체 합계 `summary.csv` 1종만 정의되어 있었습니다.
   - v2에서는 코어별(0~3) 분리 수치(`per_core.csv`), MGF 분산·CDF 그래프용 서브샘플 원시 데이터(`samples.csv`), 동적 부하 급변 시 $\tau^*$가 몇 ms 만에 바뀌는지 보여주는 Control Plane 10 ms 로그(`ctrl_trace.csv`)까지 총 4종 CSV를 출력합니다.

3. **Waiter CPU 낭비량과 문맥 전환 횟수(`getrusage`) 추가**
   - Lock Worker(`L0..L3`)의 스핀 낭비 CPU 점유율과 실제 Park 횟수(자발적 문맥 전환 `ru_nvcsw`)·선점 횟수(비자발적 문맥 전환 `ru_nivcsw`)를 스레드 시작·종료 시 `getrusage(RUSAGE_THREAD)`로 측정하는 항목을 추가했습니다.

4. **$C_{\mathrm{park}}$ 실측 모드 & Data Plane Decision Overhead 측정 추가**
   - `--cpark_us` 값을 감으로 넣지 않고, 실제 VMware 환경의 `futex_wait -> futex_wake` 왕복 비용을 실측하는 `--calibrate-cpark` 모드를 추가했습니다.
   - CITADEL Table IV처럼 `Ours`의 조회 비용(`owner_cpu` + `in_irq_mask` + SWMR)이 수십 ns 수준임을 증명하는 `--bench-overhead` 모드를 추가했습니다.

5. **eBPF의 `irq_handler_entry/exit` 추가 + FlexGuard 카운터 언더플로우 방어**
   - v1 eBPF 스펙에 `softirq`만 있고 `irq_handler_entry/exit`(Hard IRQ) 훅이 빠져 있던 점을 보완해, 비트마스크(`in_irq_mask`: bit 0 = Hard IRQ, bit 1 = SoftIRQ)로 통합하여 추후 `hrtimer`나 실제 NIC으로 확장해도 코드 수정이 없도록 했습니다.
   - `FlexGuard-emulated`의 `sched_switch` eBPF에서 각 슬롯에 `is_preempted` 플래그를 두어 실험 시작 직후 `next_pid`가 먼저 찍히더라도 `num_preempted_cs`가 음수(언더플로우)로 뻗지 않도록 방어합니다.

6. **4개 변인 축 스윕 자동화(`run_sweeps.py`) 및 그래프·MGF 피팅 스크립트(`plot_results.py`) 추가**
   - 축 1(평균 부하), 축 2(동일 PPS에서 Paced vs Burst — MGF $\mathbb{E}[D^2]$ 검증), 축 3(CS 길이 × Burst 2D 손익분기점 히트맵), 축 4(3초 주기 ON/OFF 동적 적응), 5회 반복 중앙값/IQR 집계, `setup_veth.sh`/`teardown_veth.sh` 구성을 모두 명시했습니다.

7. **옵션 안전망(`hrtimer` 커널 모듈 fallback) & `ksoftirqd/0` 판별 추가**
   - `veth` UDP 버스트에서 `ksoftirqd/0`가 깨어났는지 eBPF `sched_switch`에서 `next_comm`으로 직접 카운트하는 로직과, `veth` 버스트 분산이 너무 클 때만 사용하는 `hrtimer` fallback 조건을 명시했습니다.

---

## 0. Mandatory Engineering & Safety Guardrails

1. **Tech Stack**: User-space benchmark/locks in **C++17** (`g++ -O2 -Wall -Wextra -pthread -lbpf`), kernel eBPF in **C** (`clang -O2 -g -target bpf`), UDP generator/sink in **C**, sweep & plotting in **Python 3** (`numpy`, `pandas`, `matplotlib`).
   - *(Note for Gate 1: `bench` does not yet link `-lbpf` until Gate 2 adds `irq_mon.bpf.c`.)*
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
│   ├── locks.h              # ttas, backoff, mutex, adaptive, flexguard, ours (+ optional mcs)
│   ├── control_plane.h      # SampleRing[4], 10ms eBPF delta + empirical CDF + SWMR double buffer
│   └── bench.cpp            # main orchestrator, workers, calibration modes, 4 CSV writers
├── net/
│   ├── setup_veth.sh        # creates netns ns_tx, veth_tx <-> veth_rx, RPS=CPU 0
│   ├── teardown_veth.sh     # cleans up ns_tx and veth cleanly
│   ├── udp_burst_sender.c   # CPU 5 sendmmsg() sender: Paced / Burst / Dynamic Step modes
│   └── udp_sink.c           # CPU 5 UDP receiver sink (drains socket without touching CPU 0..3)
└── scripts/
    ├── run_sweeps.py        # runs Exp 1..5 (5 repetitions each) -> results/
    └── plot_results.py      # generates figures + MGF variance & empirical CDF overlays
```

---

## 2. 6-Core Pinning & Priority Layout (Ubuntu 24.04 VM, 6 vCPUs: CPU 0..5)

| CPU | Threads / Processes | Scheduling Policy | Purpose |
| :--- | :--- | :--- | :--- |
| **CPU 0** | Lock Worker 0 (`L0`) + Interference Target | `SCHED_FIFO` prio `10` | Target core hit by `SCHED_FIFO` 99 (Mode A) or inline `NET_RX_SOFTIRQ` (Mode B) |
| **CPU 1** | `L1` + Background Worker 1 (`B1`) | `L1`: `SCHED_FIFO` 10 / `B1`: `SCHED_IDLE` 0 | `B1` never preempts `L1`; runs ONLY when `L1` parks via `futex_wait()` |
| **CPU 2** | `L2` + Background Worker 2 (`B2`) | `L2`: `SCHED_FIFO` 10 / `B2`: `SCHED_IDLE` 0 | Same as CPU 1 |
| **CPU 3** | `L3` + Background Worker 3 (`B3`) | `L3`: `SCHED_FIFO` 10 / `B3`: `SCHED_IDLE` 0 | Same as CPU 1 |
| **CPU 4** | Main Thread (sleeps during run) + Control Plane | `SCHED_OTHER` prio `0` | 10 ms periodic eBPF delta + CDF $\tau^*$ + SWMR flip (zero interference on CPU 0..3) |
| **CPU 5** | `udp_burst_sender` (in `ns_tx`) + `udp_sink` | `SCHED_OTHER` prio `0` | Isolated packet generation & draining |

---

## 3. Workloads & Exact Calibration (CRITICAL)

### 3.1 CPU Loop Calibration (NO Wall-Clock Loops inside CS!)
- **CRITICAL BUG PREVENTION**: NEVER implement `do_critical_work(cs_us)` using `while (now_ns(CLOCK_MONOTONIC) - start < cs_ns)`. If an IRQ interrupts CS, a wall-clock loop exits prematurely and destroys `cpu_hold_ns`.
- At startup (single-threaded on CPU 0), calibrate `iters_per_us` by timing a fixed number of deterministic xorshift/array-touch iterations with `CLOCK_THREAD_CPUTIME_ID`.
- **Inside CS**: increment `shared_counter`, then execute exact fixed loop `iters = (uint64_t)(iters_per_us * cs_us)` touching a 256-byte shared array (with compiler barrier `asm volatile("" : "+r"(acc) :: "memory")`).
- **Inside Non-CS**: execute fixed loop for `non_cs_us` on a thread-local variable.

### 3.2 Lock Worker Iteration (`L0..L3`)
1. Record `t_wait_start = now_ns(CLOCK_MONOTONIC)` -> `lock.lock(my_cpu)` -> `t_wall_start = now_ns(CLOCK_MONOTONIC)`, `t_cpu_start = now_ns(CLOCK_THREAD_CPUTIME_ID)` -> CS -> `t_wall_end`, `t_cpu_end` -> `lock.unlock()`.
2. Compute `lock_wait_ns`, `wall_hold_ns`, `cpu_hold_ns`, `stolen_ns = max(0, wall_hold_ns - cpu_hold_ns)`.
3. Store into pre-reserved local `std::vector` (or subsampled at `1/16` if iterations exceed 2M to cap RAM).
4. Push `wall_hold_ns` into per-CPU `SampleRing rings[my_cpu]` every 16th iteration (`(iter & 15) == 0`, 256 slots, `write_idx` store-release).
5. At thread start and end, call `getrusage(RUSAGE_THREAD, &ru)` and `now_ns(CLOCK_THREAD_CPUTIME_ID)` to measure each Lock Worker's exact CPU utilization %, voluntary context switches (`ru_nvcsw` = parks), and involuntary context switches (`ru_nivcsw` = preemptions).

### 3.3 Background Worker (`B1..B3`)
- Operates strictly on a **4 KB thread-local array** (fits inside 48 KB L1d cache -> zero L3 cache pollution).
- 1 op = 500 xorshift/accumulate steps (~0.5–1 µs), incrementing local `bg_ops`.
- Measure total `bg_ops / sec` and `CLOCK_THREAD_CPUTIME_ID` share (%) over the run.

### 3.4 Dedicated Micro-Calibration Modes in `bench`
- `--calibrate-cpark`: 2-thread ping-pong `futex_wait`/`futex_wake` benchmark (pinned to CPU 0 & CPU 1) over 50,000 rounds -> prints measured median & mean $C_{\mathrm{park}}$ in µs.
- `--bench-overhead`: Measures exact ns latency of `Ours` fast-path policy lookup (`owner_cpu` + `in_irq` + SWMR table load) over 10M iterations (to prove decision overhead $\ll$ CS, CITADEL Table IV style).

---

## 4. Interference Sources

- **Mode A (`fifo99` — Phase 1 Calibration & FlexGuard Verification)**:
  - Dedicated thread pinned to **CPU 0** with `SCHED_FIFO` prio `99`.
  - Loops `clock_nanosleep(period_us - burst_us)` -> calibrated `busy_wait(burst_us)`.
  - Triggers real `sched_switch` on CPU 0 -> verifies `stolen_ns`, $C_{\mathrm{park}}$ break-even, and proves `FlexGuard-emulated` works properly under scheduler preemption.

- **Mode B (`veth` — Phase 2 Main Experiment, Inline `NET_RX_SOFTIRQ`)**:
  - `setup_veth.sh`: `ip netns add ns_tx`, `veth_tx` (`10.10.0.1/24` in `ns_tx`) <-> `veth_rx` (`10.10.0.2/24` in root ns), `echo 1 > /sys/class/net/veth_rx/queues/rx-0/rps_cpus`, disable GRO/LRO on `veth_rx` if needed for predictable per-packet SoftIRQ work.
  - `udp_burst_sender.c` (CPU 5, inside `ns_tx`): uses `sendmmsg()` sending 64-byte UDP packets with `--burst_pkts K`, `--gap_us G`, and optional `--step_sec 3` (toggles 0% <-> Heavy Burst every 3s for Axis 4 dynamic adaptation).
  - `udp_sink.c` (CPU 5, root ns): drains incoming UDP packets on `10.10.0.2:9000`.
  - **Gate check**: Confirm via `irq_stats_map[0]` that `softirq_ns` surges while `ksoftirqd_switch_cnt` stays near 0.

- **(Optional Fallback — Mode C `hrtimer` LKM)**:
  - Only build a 30-line `hrtimer` Hard IRQ kernel module if Mode B `veth` burst duration $D$ exhibits too much jitter for clean MGF $\mathbb{E}[D^2]$ curve fitting.

---

## 5. eBPF Kernel Monitor (`bpf/irq_mon.bpf.c`)

- **Map Requirement**: Use `BPF_MAP_TYPE_ARRAY` (`max_entries = 16`) with `BPF_F_MMAPABLE` (NEVER `PERCPU_ARRAY`, which rejects `BPF_F_MMAPABLE`). Align value struct to 64 bytes (`__attribute__((aligned(64)))`).
- **Map 1 (`irq_stats_map`)**: Per-CPU fields:
  - `uint32_t in_irq_mask` (bit 0 = Hard IRQ active, bit 1 = SoftIRQ active -> instant flag `in_irq_mask != 0`)
  - `uint64_t hardirq_start_ns, hardirq_total_ns, hardirq_cnt`
  - `uint64_t softirq_start_ns, softirq_total_ns, softirq_cnt, softirq_sum_sq_us, softirq_max_ns`
  - `uint64_t sched_switch_cnt, ksoftirqd_switch_cnt` (incremented if `next_comm` starts with `"ksoftirqd"`)
  - **Hooks**: `irq/irq_handler_entry`, `irq/irq_handler_exit`, `irq/softirq_entry`, `irq/softirq_exit`, `sched/sched_switch`.
- **Map 2 (`fg_state_map`) — Faithful SOSP '25 `FlexGuard-emulated`**:
  - Struct: `struct { uint32_t tid; uint32_t in_cs; uint32_t is_preempted; } workers[4]; int32_t num_preempted_cs;`
  - User workers register their exact kernel thread ID via `syscall(SYS_gettid)` (NEVER `getpid()`) and toggle `in_cs` around CS.
  - **Hook `sched/sched_switch` ONLY**:
    - If `prev_pid == workers[i].tid && workers[i].in_cs == 1 && workers[i].is_preempted == 0`: set `is_preempted = 1`, `__sync_fetch_and_add(&num_preempted_cs, 1)`.
    - If `next_pid == workers[i].tid && workers[i].is_preempted == 1`: set `is_preempted = 0`, `__sync_fetch_and_sub(&num_preempted_cs, 1)`.
  - Strictly blind to Hard IRQ and inline SoftIRQ.

---

## 6. Control Plane (CPU 4) & 2-Stage Data Plane (`Ours`)

### 6.1 Control Plane (CPU 4, wakes every `10 ms`)
1. Compute 10 ms deltas (`curr - prev`) from `irq_stats_map[0..3]`: `irq_pressure = (delta_hard_ns + delta_soft_ns) / 10e6`, `mean_D_us`, `E_D2_us2 = delta_sq_us / delta_cnt`.
2. Read up to 256 recent `wall_hold_ns` samples from `rings[c]` (using Owner's `wall_hold_ns`, NEVER Waiter's `lock_wait_ns`, avoiding $C_{\mathrm{park}}$ right-censoring bias).
3. Over candidate budgets $\tau \in \{0, 2, 5, 10, 20, 40, 80, 200\}\,\mu\text{s}$, minimize empirical spin-block loss:
   $$\hat{L}(\tau) = \frac{1}{M}\sum_{w_i \le \tau} w_i + (\tau + C_{\mathrm{park}})\bigl(1 - \hat{F}(\tau)\bigr)$$
   to get $\tau^*$.
4. Write inactive buffer of **Lock-free SWMR Double Buffer** (`PolicyTable tables[2]`, `atomic<uint32_t> active_idx`):
   - `budget_normal[c] = tau_star_ns`
   - `burst_regime = (mean_D_us >= cpark_us) || (sqrt(E_D2_us2) >= cpark_us)`
   - `budget_in_irq[c] = burst_regime ? 0 : tau_star_ns`
5. Publish via `active_idx.store(next_idx, memory_order_release)`. Log `(time_ms, cpu0_irq_pressure, mean_D_us, E_D2_us2, tau_star_us, burst_regime, ctrl_compute_ns)` to local trace vector.

### 6.2 Data Plane (`Ours`, < 50 ns lookup)
- Waiter loads `oc = owner_cpu.load(relaxed)` and `tbl = &tables[active_idx.load(acquire)]`.
- If `oc >= 0 && kernel_map[oc].in_irq_mask != 0`: `budget = tbl->budget_in_irq[oc]` (Instant Flag).
- Else: `budget = tbl->budget_normal[oc]` (Regime CDF).
- Execute 3-state (`0=unlocked`, `1=locked`, `2=contended`) `futex` Spin-then-Park lock preserving `saw_waiters` across the spin loop.

---

## 7. Lock Implementations (Common Interface)

**Required 6 Locks**:
1. `ttas`: 3-state futex lock with `budget = UINT64_MAX` (pure spin).
2. `backoff`: TTAS with exponential `__builtin_ia32_pause()` backoff.
3. `mutex`: Standard `pthread_mutex_t`.
4. `adaptive`: `pthread_mutex_t` initialized with `PTHREAD_MUTEX_ADAPTIVE_NP`.
5. `flexguard`: `budget = (fg_map->num_preempted_cs == 0) ? UINT64_MAX : 0` (driven strictly by `sched_switch` eBPF).
6. `ours`: 2-stage IRQ-Aware CDF Spin-then-Park (`in_irq_mask` + SWMR CDF table).

*(Optional 7th after all sweeps pass: `mcs` queue spinlock.)*

---

## 8. CLI & 4 Output CSV Files

- **CLI**:
  ```bash
  sudo ./bench --lock <name> --cs_us <int> --non_cs_us <int> --duration <sec> \
      --cpark_us <int> --mode <none|fifo99|veth> \
      [--fifo_period_us <int> --fifo_burst_us <int>] \
      --out_dir <dir> --tag <run_id>
  ```
- **CSV 1 (`summary.csv`)**:
  `tag,lock,mode,cs_us,burst_param,total_lock_ops_s,total_bg_ops_s,avg_bg_cpu_pct,avg_lock_cpu_pct,p50_wait_ns,p99_wait_ns,cpu0_wall_p99_ns,cpu0_cpu_p99_ns,cpu0_stolen_mean_ns,cpu0_softirq_ns,cpu0_softirq_cnt,cpu0_E_D2_us2,cpu0_sched_switch_cnt,cpu0_ksoftirqd_cnt,ctrl_mean_us`
- **CSV 2 (`per_core.csv`)** (One row per core `0..3`):
  `tag,lock,core,lock_ops_s,bg_ops_s,lock_cpu_pct,bg_cpu_pct,vol_csw,invol_csw,wait_p50_ns,wait_p99_ns,wall_hold_p50_ns,wall_hold_p99_ns,cpu_hold_p50_ns,cpu_hold_p99_ns,stolen_mean_ns,stolen_p99_ns`
- **CSV 3 (`samples.csv`)** (Subsampled raw events, up to 50,000 rows/run, for empirical CDF plots & MGF variance fitting):
  `timestamp_ns,core,lock_wait_ns,wall_hold_ns,cpu_hold_ns,stolen_ns`
- **CSV 4 (`ctrl_trace.csv`)** (Control Plane 10 ms time-series):
  `time_ms,cpu0_irq_pressure,cpu0_mean_D_us,cpu0_E_D2_us2,tau_star_us,burst_regime,ctrl_compute_ns`

---

## 9. Experimental Sweep Matrix (`scripts/run_sweeps.py`, 5 reps/point -> median & IQR)

- **Exp 0 (Calibration)**: Run `--calibrate-cpark` (sets `cpark_us`) and `--bench-overhead` (records Data Plane lookup ns).
- **Exp 1 (MGF Proof — Same Average Load, Paced vs Burst)**: Fix average PPS (e.g., ~20% CPU 0 SoftIRQ load), vary $K = 1$ (Paced), $K = 20$ (Med), $K = 100$ (Heavy Burst) -> verify $\mathrm{Var}(\text{wall\_hold})$ scales with $\mathbb{E}[D^2]$ and P99 explodes under Burst.
- **Exp 2 (Main Head-to-Head — 6 Locks across Load)**: Sweep 0% (no IRQ), Low, Med, High Burst under Mode B (`veth`) + 1 sanity point under Mode A (`fifo99`) -> plot `total_lock_ops_s`, `total_bg_ops_s`, `p99_wait_ns`, `vol_csw`, and `FlexGuard` blind-spot contrast.
- **Exp 3 (2D Break-even Heatmap & Anti-Example / No Golden Rule)**: Grid of `cs_us` in `{5, 20, 80}` × `burst` in `{None, Short, Med, Heavy}` -> highlight where Spin wins (0% / ultra-short) vs where Park/Ours wins, and confirm `< 3%` overhead at 0% IRQ.
- **Exp 4 (Dynamic Step Online Adaptation)**: 12-second run toggling 0% (0–3s) -> Heavy Burst (3–6s) -> 0% (6–9s) -> Heavy Burst (9–12s) -> overlay `ctrl_trace.csv` ($\tau^*$ switching) with `samples.csv` (throughput/latency recovery).

---

## 10. Phased Implementation Gates (Do NOT Skip Gates)

- **Gate 1 (Phase 1)**: Build `Makefile`, `timing.h`, `pinning.h`, `locks.h` (`ttas`, `mutex`, `adaptive`), `bench.cpp` (`--calibrate-cpark`, Mode A `fifo99`, CSV 1–3).
  - **Pass**: `shared_counter` assert passes; `cpu_hold_ns` stays constant at `cs_us` while `wall_hold_ns` expands by `burst_us`; `ttas` starves `B1..B3` while `mutex` recovers `B1..B3` (and degrades 0-IRQ lock P99).
- **Gate 2 (Phase 2)**: Build `setup_veth.sh`, `udp_burst_sender.c`, `udp_sink.c`, `irq_mon.bpf.c`, `control_plane.h`, `backoff`, `flexguard`, `ours`, CSV 4.
  - **Pass**: Under Mode A, `flexguard` detects preemption (`num_preempted_cs > 0`) and parks. Under Mode B (`veth`), `cpu0_ksoftirqd_cnt` stays near 0, `flexguard` stays blind (`num_preempted_cs == 0`, behaves like `ttas`), while `ours` detects SoftIRQ and preserves `B1..B3` throughput with `< 3%` zero-IRQ overhead.
- **Gate 3 (Phase 3)**: Build & run `run_sweeps.py` and `plot_results.py` to produce final publication figures for the 5-minute talk.
