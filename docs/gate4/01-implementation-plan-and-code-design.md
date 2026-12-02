# 01. Gate 4 (`irqware_p`) 코드 반영 설계 & 실험 계획서

> **전제**: [00-irqware-p-concept-and-math.md](00-irqware-p-concept-and-math.md)에서 정립한 무차원 물리량 **IRQ 부하 $P(t)$** 를 기존 코드베이스에 **커널 eBPF 수정 0줄, 기존 7종 락 하위호환 100% 유지** 상태로 안전하게 반영하기 위한 구현 계획입니다.

---

## 1. 커널 eBPF 레이어 — 수정 0줄 확인 ✅

이미 Gate 3 (SPEC v5 A-3, B-1)에서 커널 eBPF에 필요한 모든 텔레메트리가 64B 캐시라인 분리 상태로 깔려 있습니다:

* **`irq_stats_map` (128B, Hot/Cold 분리)**:
  * Cache Line 0 (Hot): `in_irq_mask`, `cur_softirq_vec`, `hardirq_start_ns`, `softirq_start_ns`
  * Cache Line 1 (Cold): `softirq_total_ns` ($\sum D_k$), `softirq_cnt` ($N$), `softirq_sum_sq_us` ($\sum D_k^2$) → **$D_{\text{eff}} = \frac{\sum D_k^2}{\sum D_k}$ 및 $\Pi_{\text{inst}} = \frac{\lambda \mathbb{E}[D^2]}{C_{\text{park}}}$ 즉시 계산 가능!**
* **`irq_dur_ring_map` (320B, CPU당 64칸 `dur_us[64]`, `BPF_F_MMAPABLE`)**:
  * 이미 `BpfSession::dur_ring_map()`으로 유저 공간 `mmap`까지 완료되어 있음 (`src/bench.cpp:430`)!
  * Control Plane(CPU 4)이 10 ms마다 최근 64개 개별 지속시간을 읽어 **4-bin 경과시간 판정표(`age_budget_p[4]`)** 만 생성하면 Data Plane 0-간섭 유지!

---

## 2. 파일별 정밀 코드 반영 계획

### (1) `src/control_plane.h`
1. **`PolicyMode` 확장**:
   ```cpp
   enum class PolicyMode {
       kNone,
       kDiscrete,
       kContinuous,
       kPressure,   // Gate 4: irqware_p
   };
   ```
2. **`PolicyTable` 확장 (SWMR Double Buffer, 64B 정렬 유지)**:
   ```cpp
   static constexpr size_t kAgeBins = 4;  // [0, 0.25C), [0.25C, 0.5C), [0.5C, 1.0C), [1.0C, inf)

   // Variant P: irqware_p (Pressure-Driven Adaptive Lock)
   uint64_t tau_normal_p[kNumMonitoredCpus];            // 평시 선제 감쇠 예산: tau_0 / (1 + kappa * P)
   uint64_t budget_in_irq_fast_p[kNumMonitoredCpus];    // 0이면 고부하 즉시 파킹(clock_gettime 생략!), UINT64_MAX면 age_budget 조회
   uint64_t age_budget_p[kNumMonitoredCpus][kAgeBins];  // 혼합 분포용 경과시간 구간별 예산 (ns)
   double   pressure_P[kNumMonitoredCpus];              // 진단/로그용 무차원 부하 P(t)
   double   severity_S[kNumMonitoredCpus];              // 진단/로그용 충격 강도 S(t) = D_eff / C_park
   ```
3. **Control Plane `tick()`에 `kPressure` 분기 추가 (CPU 4, 10 ms 주기, 0-malloc)**:
   * `ControlPlane` 생성자에 `const volatile struct irq_dur_ring* dur_rings = nullptr` 인자 추가 (기존 호출부 기본값 호환!).
   * 매 10 ms 창에서 CPU $c \in \{0..3\}$별 계산:
     1. $\tau_0 = \text{compute\_exact\_continuous\_tau\_ns}(\text{scratch}, M, C_{\text{park}})$
     2. `d_soft_ns`, `d_sq_us`로:
        * $\rho = \text{d\_soft\_ns} / 10^7$ (HardIRQ 포함 시 `d_hard_ns + d_soft_ns`)
        * $D_{\text{eff}} = (\text{d\_soft\_ns} > 0) \;?\; (\text{d\_sq\_us} / (\text{d\_soft\_ns} / 1000.0)) \;:\; 0.0$
        * $S_{\text{inst}} = D_{\text{eff}} / C_{\text{park},\mu\text{s}}$
        * $\Pi_{\text{inst}} = \rho \cdot S_{\text{inst}}$
     3. **비대칭 Attack/Release 인벨롭 필터**:
        * $\alpha = (\Pi_{\text{inst}} \ge P_c) \;?\; 0.70 \;:\; 0.35$
        * $P_c \leftarrow \alpha\,\Pi_{\text{inst}} + (1 - \alpha)\,P_c$ (만약 $P_c < 0.005$면 `0.0` 클램프)
        * $S_{\text{env}, c}$도 동일 필터 적용 (`< 0.02` 시 `0.0` 클램프)
     4. **평시 예산 (Zero-IRQ 불변식 & `tau_0 == 0` 불변식 보장)**:
        * `tau_normal_p[c] = (tau_0 == 0) ? 0 : (uint64_t)(tau_0 / (1.0 + kKappa * P_c))`
     5. **IRQ 진행 중 고속/혼합 판정표 계산**:
        * 만약 `tau_normal_p[c] == 0` OR `P_c >= kPCrit` OR `S_env + (tau_normal_p[c] / (2.0 * cpark_ns)) >= 1.0`:
          * `budget_in_irq_fast_p[c] = 0` (**Data Plane에서 `clock_gettime()` 생략하고 0.6 ns 즉시 파킹!**)
        * 그 외 혼합/경계 구간:
          * `dur_rings[c]`의 최근 최대 64개 표본 $d_i$를 스냅샷 읽어 4개 경과시간 기준 $e_b \in \{0,\; 0.25 C_{\text{park}},\; 0.5 C_{\text{park}},\; 1.0 C_{\text{park}}\}$별로 생존 표본($d_i > e_b$)의 평균 잔여시간 $\hat{r}(e_b)$ 계산 → $\hat{r}(e_b) + \frac{\tau_{\text{normal}}}{2} \ge C_{\text{park}}$면 `age_budget_p[c][b] = 0`, 아니면 $\max(\tau_{\text{normal}}, \hat{r}(e_b))$ (단, $C_{\text{park}}$ 미만 유지).
          * `budget_in_irq_fast_p[c] = UINT64_MAX` (Data Plane에 4-bin 표 조회 지시).
4. **Data Plane `get_pressure_spin_budget()` 추가**:
   ```cpp
   inline uint64_t get_pressure_spin_budget(int32_t owner_cpu,
                                            const PolicyDoubleBuffer& policy,
                                            const volatile struct irq_cpu_stats* irq_map) {
       const PolicyTable& tbl = policy.load_active();
       if (owner_cpu < 0 || owner_cpu >= kNumMonitoredCpus) return tbl.tau_normal_p[0];
       const uint64_t base = tbl.tau_normal_p[owner_cpu];
       if (base == 0) return 0;  // CS 자체로 파킹 최적 -> 절대 스핀 금지
       if (irq_map == nullptr) return base;

       const uint32_t mask1 = __atomic_load_n(&irq_map[owner_cpu].in_irq_mask, __ATOMIC_ACQUIRE);
       if (mask1 == 0) return base;  // No IRQ: ~0.5 ns fast-path (시계 호출 0회!)

       const uint64_t fast = tbl.budget_in_irq_fast_p[owner_cpu];
       if (fast != UINT64_MAX) return fast;  // 고부하/고심각도: ~0.6 ns 즉시 파킹 (시계 호출 0회!)

       // 혼합 인벨롭 구간에서만 경과시간 측정 (A-2 이중 확인 + 5ms 스파이크 가드)
       const uint64_t start = (mask1 & IRQ_MASK_SOFTIRQ)
                                  ? irq_map[owner_cpu].softirq_start_ns
                                  : irq_map[owner_cpu].hardirq_start_ns;
       const uint32_t mask2 = __atomic_load_n(&irq_map[owner_cpu].in_irq_mask, __ATOMIC_ACQUIRE);
       if ((mask2 & mask1) == 0) return base;

       const uint64_t now = exp_util::now_mono_ns();
       uint64_t elapsed = (start > 0 && now > start) ? (now - start) : 0;
       if (elapsed > 5000000ULL) elapsed = 0;

       // 4-bin 초고속 분기 (나눗셈 없음!)
       const uint64_t q = tbl.cpark_ns >> 2;  // 0.25 * C_park
       size_t bin = (elapsed < q) ? 0 : (elapsed < (q << 1)) ? 1 : (elapsed < tbl.cpark_ns) ? 2 : 3;
       return tbl.age_budget_p[owner_cpu][bin];
   }
   ```
   * **주목할 점**: 나눗셈 0회, `malloc` 0회, 고부하 시 `clock_gettime` 0회(`0.6 ns`), 혼합 구간에서만 1회(`18 ns`)!
5. **CSV 4 (`ctrl_trace.csv`) 호환성**:
   * 기존 헤더 유지 + `irqware_p` 실행 시 `tau_base_us`에 `tau_normal_p[0]`, `in_irq_budget_or_exp_us`에 `pressure_P[0]` (또는 신규 컬럼 `pressure_P,severity_S` 추가 — 기존 컬럼 뒤에 추가하면 모든 구버전 스크립트 100% 호환!).

### (2) `src/locks.h`
* **8번째 락 `IrqwarePressureLock` (`irqware_p`)** 추가 — `IrqwareContinuousLock`과 동일한 3-state Futex + `saw_waiters` + 8스핀 재평가 프레임워크 공유, `get_pressure_spin_budget`만 주입.

### (3) `src/bench.cpp`
* `is_valid_lock()`에 `"irqware_p"` 추가, `main()` 디스패치 추가, `ControlPlane`에 `bpf.dur_ring_map()` 전달.
* `--bench-overhead`에 `irqware_p` (No IRQ / High-P Fast Path / Mixed-P Age-Bin Path / Control Plane 64-ring solver µs) 측정 추가!
* 선택 옵션 `--pressure_kappa <double>` (기본 `2.0`), `--pressure_pcrit <double>` (기본 `0.25`) 추가해 추후 민감도(Sensitivity) 스윕도 코드 재컴파일 없이 CLI로 가능하게 설계!

### (4) `net/udp_burst_sender.c` + `scripts/run_sweeps.py` + `scripts/plot_results.py`
* **`--preset gate4` (Try 04 전용, ~15분)**:
  1. **Exp 0**: `irqware_d` vs `irqware_c` vs `irqware_p` 3-way 오버헤드 비교
  2. **Exp 2 핵심 (`cs=12µs`, `none / short / boundary / heavy / fifo99`)**: 0-IRQ 오버헤드 `< 3%` + Mode A/B 검증
  3. **Exp 4 (`12s` 동적 스텝)**: `D` (이진 절벽) vs `C` (단순 EWMA) vs **`P` (무차원 부하 $P(t)$ Attack/Release 추종)** 3자 시계열 대조
  4. **Exp 5 랜덤 인벨롭 (`envmixed`, `envmicro`, `envstorm` + 신규 `envbimodal`!)**:
     * **`envbimodal` (혼합 분포 킬러 테스트)**: *"5 µs짜리 짧은 잔파도 75% + 50 µs짜리 대형 버스트 25%"* 가 랜덤하게 섞여 들어오는 시나리오! → 단순 평균에 속는 `D`/`C` 대비 **`irqware_p`의 압도적 우위**를 증명!
* **신규 그래프**:
  * `fig9_irqware_p_dynamics.png`: $P(t)$ 부하 곡선 + $S(t)$ 충격강도 + $\tau_{\text{normal}}(t)$ 선제 감쇠 + `D` vs `C` vs `P` 3자 비교!

---

## 3. 사전 버그 방지 체크리스트 (Try 01~03 교훈 100% 계승)

* [ ] **CPU 4 캘리브레이션** 유지 + `verify_gate2.sh` Check #6 통과 확인
* [ ] **`budget == 0` 불변식**: `tau_normal_p == 0`이면 어떤 IRQ/경과시간에서도 절대 스핀으로 돌아가지 않음
* [ ] **`P == 0` 불변식**: Zero-IRQ에서 `tau_normal_p == tau_0` → `cs=3, 8, 12, 16 µs` 오버헤드 `< 3%` 유지
* [ ] **`cpark_ns` 전파**: `init_defaults`와 `run_bench_overhead`에 실제 `--cpark_us` 전달
* [ ] **0-malloc / 0-IO / `-Wall -Wextra` 경고 0개**: 64-slot `dur_ring` 복사는 스택 고정 배열 `uint32_t dur_buf[IRQ_DUR_RING_SIZE]` 사용
* [ ] **`ksoftirqd == 0`**: `envbimodal`도 `k_max <= 350`으로 순수 Inline SoftIRQ 유지

---

## 4. 구현 실행 순서 (승인 후 진행)

1. **Step 4-1**: `src/control_plane.h`, `src/locks.h`, `src/bench.cpp`에 `irqware_p` + `dur_ring_map` 연동 + 3-way `--bench-overhead` 구현
2. **Step 4-2**: `scripts/run_sweeps.py`에 `irqware_p` + `--preset gate4` + `envbimodal` 시나리오 추가, `scripts/plot_results.py`에 `irqware_p` 색상/마커 + `fig9_irqware_p_dynamics.png` 추가
3. **Step 4-3**: WSL2 재빌드 → VM 주입 → `verify_gate2.sh` + `--preset quick` 1분 검증
4. **Step 4-4**: Try 04 (`--preset gate4`, ~15분) 실행 → `docs/try/04-gate4-irqware-p/` 아카이브 & 최종 D vs C vs P 분석!
