# IRQ 압력 인지 적응형 Futex 락 벤치마크 명세서 (v1 한국어 번역본)

> 원문: [gemini-code-1796065966085.md](./gemini-code-1796065966085.md)  
> 참고: 확장·완전판(v2)은 [spec.md](./spec.md)를 참조하세요.

---

## 0. 전역 코딩 및 안전 규칙 (필수)

1. **언어**: 유저 공간 벤치마크 및 락 구현은 **C++17 (`g++ -O2 -Wall -Wextra -pthread`)**, 커널 eBPF 모니터는 `libbpf`를 사용하는 **C (`clang -O2 -g -target bpf`)**로 작성한다.
2. **Fail-Fast (즉시 실패 처리)**: 모든 시스템 콜/API(`pthread_setaffinity_np`, `pthread_setschedparam`, `bpf_object__open_file`, `bpf_object__load`, `mmap`, `syscall(SYS_futex)`)의 반환값을 검사한다. 실패 시 `perror`/errno를 출력하고 `exit(1)`로 종료하며, 오류를 절대 조용히 무시하지 않는다.
3. **VM 프리징 방지**: `SCHED_FIFO` 스레드가 VM을 영구 정지시키지 못하도록 `main()` 시작 시 `alarm(duration_sec + 10)`을 호출한다.
4. **실행 중 동적 할당 및 I/O 금지**: 측정을 시작하기 전에 스레드별 지연시간 벡터를 모두 `reserve()`로 사전 할당한다. 벤치마크 루프 내부에서는 `printf`, `malloc`, 파일 I/O를 일절 수행하지 않으며, 모든 워커 스레드가 `join()`된 뒤에만 CSV를 기록한다.
5. **트레이스포인트 레이아웃 추측 금지**: `.bpf.c`를 작성하기 전에 로컬 환경의 `/sys/kernel/tracing/events/irq/softirq_entry/format`, `softirq_exit/format`, `sched/sched_switch/format`을 직접 확인하고 구조체 오프셋을 정확히 일치시킨다.
6. **무결성 검증 (`Integrity Assert`)**: 매 실행마다 `shared_counter == sum(lock_worker_ops[0..3])`를 검증하고 불일치 시 즉시 중단한다.

---

## 1. 테스트베드 및 6-코어 핀닝 배치 (Ubuntu 24.04, 6 vCPU: CPU 0..5)

- **CPU 0**: `Lock Worker 0 (L0)` (`SCHED_FIFO`, 우선순위 `10`) — IRQ/SoftIRQ 주입 대상 코어.
- **CPU 1**: `Lock Worker 1 (L1)` (`SCHED_FIFO`, 우선순위 `10`) + `Background Worker 1 (B1)` (`SCHED_IDLE`, 우선순위 `0`).
- **CPU 2**: `Lock Worker 2 (L2)` (`SCHED_FIFO`, 우선순위 `10`) + `Background Worker 2 (B2)` (`SCHED_IDLE`, 우선순위 `0`).
- **CPU 3**: `Lock Worker 3 (L3)` (`SCHED_FIFO`, 우선순위 `10`) + `Background Worker 3 (B3)` (`SCHED_IDLE`, 우선순위 `0`).
- **CPU 4**: `Main Thread` (실행 중 `--duration` 초 동안 대기) + `Control Plane Thread` (`SCHED_OTHER`, 우선순위 `0`, `10 ms`마다 기상).
- **CPU 5**: 외부 간섭 생성기 (`netns` 내부 `veth` UDP 버스트 송신기, CPU 0..3과 격리).

*`SCHED_FIFO 10` vs `SCHED_IDLE 0`을 사용하는 이유*: `B1..B3`가 `L1..L3`를 절대 선점하지 않도록 보장한다(스핀 중 CPU 1..3의 `sched_switch` = 0). `B1..B3`는 오직 `L1..L3`가 `futex_wait()`로 자발적으로 블로킹(park)된 마이크로초 동안에만 실행된다.

---

## 2. 워크로드 설계

- **Lock Workers (`L0..L3`)**:
  1. `t_wait_start = now_ns(CLOCK_MONOTONIC)`
  2. `lock.lock(my_cpu)`
  3. `t_wall_start = now_ns(CLOCK_MONOTONIC)`, `t_cpu_start = now_ns(CLOCK_THREAD_CPUTIME_ID)`
  4. **임계 영역 (Critical Section, CS)**: `shared_counter`를 증가시키고, 작은 공유 배열에 접근하며 `--cs_us`(기본값 `5, 20, 80` µs)로 캘리브레이션된 결정적 CPU 연산 루프를 수행한다.
  5. `t_wall_end = now_ns(CLOCK_MONOTONIC)`, `t_cpu_end = now_ns(CLOCK_THREAD_CPUTIME_ID)`
  6. `lock.unlock()`
  7. `lock_wait_ns`, `wall_hold_ns`, `cpu_hold_ns`, `stolen_ns = max(0, wall_hold_ns - cpu_hold_ns)`를 사전 할당된 로컬 벡터에 기록한다.
  8. 16번째 반복마다(`(iter & 15) == 0`) CPU별 lock-free `SampleRing rings[my_cpu]`(256슬롯 원형 버퍼, `write_idx` store-release)에 `wall_hold_ns`를 기록한다.
  9. **비임계 영역 (Non-CS)**: `--non_cs_us`(기본값 `20` µs)로 캘리브레이션된 로컬 연산 루프를 수행한다.

- **Background Workers (`B1..B3`)**:
  - **4 KB 스레드 로컬 배열**에서 순수 연산 루프를 수행한다(48 KB L1d 캐시 내에 완전히 들어가 L3 캐시 오염 0).
  - 1 op = xorshift/누적 연산 500회 반복(약 0.5–1 µs). `bg_ops` 카운터를 증가시킨다.
  - 총 `bg_ops / sec`와 경과된 총 `CLOCK_THREAD_CPUTIME_ID`(실효 CPU 점유율 %)를 측정한다.

---

## 3. 간섭원 (2가지 모드)

- **Mode A (Phase 1 캘리브레이션 및 FlexGuard 정상 동작 점검)**:
  - **CPU 0**에 `SCHED_FIFO`, 우선순위 `99`로 고정된 전용 간섭 스레드.
  - 반복 루프: `nanosleep(period_us - burst_us)` -> `busy_wait(burst_us)`.
  - CPU 0에서 실제 `sched_switch`를 유발 -> `Stolen Hold Time`, $C_{\text{park}}$ 손익분기점을 검증하고 `FlexGuard-emulated`가 스케줄러 선점을 정상적으로 감지하는지 확인한다.

- **Mode B (Phase 2 본 실험 — 실제 인라인 `NET_RX_SOFTIRQ`)**:
  - Linux `ip netns`(`ns_tx`) + `veth` 페어(`ns_tx`의 `veth_tx` <-> 루트 네임스페이스의 `veth_rx`).
  - `veth_rx` SoftIRQ를 CPU 0에 엄격히 고정: `echo 1 > /sys/class/net/veth_rx/queues/rx-0/rps_cpus`.
  - `ns_tx` 내부 **CPU 5**에서 `sendmmsg()`를 사용하는 경량 C UDP 송신기를 실행해 64바이트 패킷을 설정 가능한 `(burst_pkts K, gap_us)`로 전송한다. 이를 통해 동일한 평균 PPS에서 **Paced**($K=1$)와 **Burst**($K=50, 100, \dots$)를 모두 지원한다.
  - **CPU 5**에서 수신 싱크를 실행(또는 CPU 5의 UDP 소켓으로 드롭)해 `NET_RX_SOFTIRQ`가 CPU 0에서 실행되도록 한다.
  - **검증 제약**: CPU 0에서 인라인 SoftIRQ 버스트가 실행되는 동안 `ksoftirqd/0`의 `sched_switch` 횟수가 0에 가깝게 유지되는지 eBPF로 검증한다.

---

## 4. eBPF 모니터 (`irq_mon.bpf.c`) 및 맵

- **중요**: `BPF_MAP_TYPE_PERCPU_ARRAY`에 `BPF_F_MMAPABLE`을 사용하지 말 것(커널이 거부함). `BPF_MAP_TYPE_ARRAY`(`max_entries = 16`)에 `BPF_F_MMAPABLE`을 사용하고, `cpu = bpf_get_smp_processor_id()`로 인덱싱하며, False Sharing을 방지하기 위해 각 값 구조체를 **64바이트 정렬(`__attribute__((aligned(64)))`)**한다.
- **Map 1: `irq_stats_map`** (`BPF_MAP_TYPE_ARRAY`, `BPF_F_MMAPABLE`, 16개 엔트리):
  - CPU별 필드: `uint32_t in_softirq`, `uint32_t _pad`, `uint64_t start_ns`, `uint64_t total_ns`, `uint64_t count`, `uint64_t sum_sq_us`, `uint64_t max_ns`, `uint64_t sched_switch_cnt`.
  - 훅: `tracepoint/irq/softirq_entry`(`in_softirq = 1`, `start_ns = bpf_ktime_get_ns()` 설정), `tracepoint/irq/softirq_exit`(`in_softirq = 0` 설정, `total_ns`, `count`, `sum_sq_us`, `max_ns` 누적).
- **Map 2: `fg_state_map`** (`BPF_MAP_TYPE_ARRAY`, `BPF_F_MMAPABLE`, 충실한 `FlexGuard-emulated` 대조군용):
  - 4개 락 워커의 Linux 스레드 ID(`getpid()`가 아니라 `syscall(SYS_gettid)`), 워커별 `in_cs` 플래그, 전역 `num_preempted_cs`를 저장한다.
  - 훅: `tracepoint/sched/sched_switch`는 `irq_stats_map[cpu].sched_switch_cnt`를 증가시키고, 오직 `prev_pid` / `next_pid`를 `fg_state_map`(`in_cs == 1`)과 대조해 `num_preempted_cs`를 증감한다(SOSP '25 FlexGuard §4와 동일하게 인라인 SoftIRQ에는 맹목적임).

---

## 5. Control Plane (CPU 4) 및 2단계 Data Plane (`Ours`)

- **Control Plane (CPU 4, `10 ms`마다 기상)**:
  1. `irq_stats_map[0..3]`에서 변화량(`curr - prev`)을 읽어 CPU별 `irq_pressure = delta_ns / window_ns`, `mean_D_us`, `E_D2_us2 = delta_sq_us / delta_cnt`를 계산한다.
  2. 각 CPU `c`의 `rings[c]`에서 최근 최대 256개의 `wall_hold_ns` 샘플을 읽는다($C_{\text{park}}$ 우측 절단 편향을 피하기 위해 Waiter의 `lock_wait_ns`는 절대 사용하지 않는다).
  3. 후보 예산 $\tau \in \{0, 2, 5, 10, 20, 40, 80, 200\}\,\mu\text{s}$에 대해 경험적 스핀-블록 손실을 평가하고:
     $$\hat{L}(\tau) = \frac{1}{M}\sum_{w_i \le \tau} w_i + (\tau + C_{\text{park}})\bigl(1 - \hat{F}(\tau)\bigr)$$
     $\tau^* = \arg\min_\tau \hat{L}(\tau)$를 선택한다.
  4. **Lock-free SWMR 이중 버퍼**(`PolicyTable tables[2]`, `atomic<uint32_t> active_idx`)의 비활성 슬롯에 기록한다:
     - `budget_normal[c] = tau_star_ns`
     - `budget_in_irq[c] = (burst_regime ? 0 : tau_star_ns)` (여기서 `burst_regime`은 `mean_D_us > cpark_us` 또는 `sqrt(E_D2_us2) > cpark_us`일 때 참).
  5. `memory_order_release`로 `active_idx`를 전환한다. 주기당 Control Plane 계산 시간을 측정·기록한다.

- **Data Plane (`Ours` 락 빠른 경로, < 50 ns)**:
  - Waiter는 `oc = owner_cpu.load(relaxed)`, `tbl = &tables[active_idx.load(acquire)]`를 읽는다.
  - `oc >= 0 && kernel_map[oc].in_softirq == 1`이면: `budget = tbl->budget_in_irq[oc]` (즉시 플래그).
  - 그렇지 않으면: `budget = tbl->budget_normal[oc]` (레짐 CDF).
  - `budget`으로 3-상태(`0=unlocked`, `1=locked`, `2=contended`) `futex` Spin-then-Park 락을 실행한다(lost wakeup 방지를 위해 스핀 루프 동안 `saw_waiters` 플래그를 유지).

---

## 6. 비교할 락 구현체 (공통 인터페이스)

**필수 (Phase 1 -> Phase 2)**:
1. `ttas`: 커스텀 TTAS 스핀락 (`budget = UINT64_MAX`인 `IrqAwareFutexLock`).
2. `backoff`: 지수적 pause 백오프를 적용한 TTAS.
3. `mutex`: 표준 `pthread_mutex_t`.
4. `adaptive`: `PTHREAD_MUTEX_ADAPTIVE_NP`를 적용한 `pthread_mutex_t`.
5. `flexguard`: `FlexGuard-emulated` (`budget = (num_preempted_cs == 0) ? UINT64_MAX : 0`, 오직 `sched_switch` eBPF로만 구동).
6. `ours`: 2단계 IRQ 인지 CDF Spin-then-Park (`IrqAwareFutexLock` + `in_softirq` + SWMR CDF 테이블).

**선택 (필수 6종이 모든 스윕을 통과한 뒤에만 구현)**:
7. `mcs`: 큐 기반 MCS 스핀락.

---

## 7. CLI 인터페이스 및 CSV 출력

- **CLI**: `sudo ./bench --lock <name> --cs_us <int> --non_cs_us <int> --duration <sec> --cpark_us <int> --mode <none|fifo99|veth> --out <csv_path>`
- **요약 CSV 컬럼**: `lock,mode,cs_us,burst_param,total_lock_ops_s,total_bg_ops_s,bg_cpu_pct,p50_wait_ns,p99_wait_ns,cpu0_wall_hold_p99_ns,cpu0_cpu_hold_p99_ns,cpu0_stolen_mean_ns,cpu0_softirq_ns,cpu0_softirq_cnt,cpu0_sched_switch_cnt,ctrl_plane_us`.

---

## 8. 단계별 실행 게이트 (각 게이트마다 멈추고 검증)

- **Phase 1 Gate**: 벤치마크 하네스 + `ttas`, `mutex`, `adaptive` + `Mode A (SCHED_FIFO 99)` 구현.
  - **통과 기준**: `shared_counter` 단언(assert) 통과; `burst_us` 증가에 따라 CPU 0 `stolen_ns` 증가; `ttas`는 `B1..B3`를 기아 상태(starve)로 만드는 반면 `mutex`는 `B1..B3` 처리량을 회복함(단, `burst=0`에서는 락 P99 지연이 악화됨).
- **Phase 2 Gate**: `veth` + RPS + UDP 버스트 생성기(`Mode B`) + `irq_mon.bpf.c` + `flexguard` + `ours` + Control Plane 추가.
  - **통과 기준**: `Mode A`에서 `flexguard`가 선점을 감지(`num_preempted_cs > 0`)하고 park함. `Mode B`(인라인 SoftIRQ)에서는 `cpu0_sched_switch_cnt`가 0에 가깝게 유지되고 `flexguard`는 선점을 감지하지 못해(`ttas`처럼 동작) 실패하는 반면, `ours`는 SoftIRQ를 감지하여 0-IRQ 성능 저하 없이(`< 3%` 오버헤드) `B1..B3` 처리량을 보존함.
