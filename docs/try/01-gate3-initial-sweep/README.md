# Try 01 — Gate 3 최초 풀 스윕 (`standard`, 248 runs)

* **실행 일시**: 2026-12-02 22:06 (약 25분 소요)
* **원본 결과 위치**: `results/gate3/` (341 파일, `summary.csv` 248행)
* **아카이브 그래프**: [`figures/`](figures/) (`fig0` ~ `fig5`, `summary_medians.csv`)
* **성격**: 파이프라인 완주 검증 + 시스템 물리 특성 및 치명적 실험 함정 5종을 발굴한 **진단 기준선(Baseline Diagnostic Sweep)**

---

## 1. 적용된 락 휴리스틱 요약 (Try 01 시점 코드 기준)

| 락 | Control Plane (CPU 4, 10 ms 주기) | Data Plane (Waiter 스핀 예산 결정) |
| :--- | :--- | :--- |
| **`ttas` / `backoff`** | 없음 | 무한 스핀 (`UINT64_MAX`) / 지수 `pause()` 백오프 |
| **`mutex` / `adaptive`** | 없음 | 표준 `pthread_mutex_t` / `PTHREAD_MUTEX_ADAPTIVE_NP` |
| **`flexguard`** | 없음 (eBPF `sched_switch` 추적) | `fg_map->num_preempted_cs == 0 ? ∞ : 0` (**Inline SoftIRQ 맹점**) |
| **`irqware_d`** (Discrete) | 최근 128개 `wall_hold_ns`에 대해 고정 8점 격자 `{0, 2, 5, 10, 20, 40, 80, 200}µs`에서 경험적 CDF 손실 $\hat{L}(\tau)$ 최소화 + 이진 버스트 분류 `mean_D >= C_park \|\| rms_D >= C_park` | `in_irq_mask != 0`이면 `burst_regime ? 0 : tau_disc`, 아니면 `tau_disc` (**시계 호출 0회**) |
| **`irqware_c`** (Continuous) | $O(M \log M)$ 정확 연속 CDF 최소화(`best_rem==0` 시 `C_park`까지 flat-plateau 확장) + 10 ms EWMA($\alpha=0.5$, 빈 창 감쇠 A-1)로 `expected_irq_ns` 추정 | `in_irq_mask != 0` 시 `elapsed` 측정 후 `rem_irq = exp_irq - elapsed` 계산.<br>⚠️ **Try 01 버그**: `rem_irq >= C_park`면 `0`, 아니면 `if (rem_irq > budget) budget = rem_irq` → `tau_base=0`일 때도 짧은 IRQ에서 스핀을 켜버리는 역전 버그 포함 |

---

## 2. 입력한 변숫값 (`sweep_config.json`)

| 항목 | 입력 값 | 비고 |
| :--- | :--- | :--- |
| Preset / Duration / Reps | `standard` / `5 s` (`warmup 500 ms`) / `3 reps` (Exp 4: `12 s, 1 rep`) | 총 248 runs |
| 실측 $C_{\text{park}}$ (`--calibrate-cpark`) | median **17.813 µs**, mean **20.261 µs**, p99 **46.349 µs** | 적용 `--cpark_us 18` |
| 메인 `cs_us` / `non_cs_us` | **`20 µs`** / `20 µs` | ⚠️ `20 µs > C_park (18 µs)` |
| Exp 3 `cs_us` 그리드 | `{5, 20, 80}` µs (3단계) | `20 µs`는 Exp 2와 중복 제거 |
| Mode B 버스트 (`K:gap_us`) | `none`, `short (25:300)`, `boundary (150:600)`, `heavy (300:1200)` | 4단계 |
| Mode A (`fifo99`) | `period=1000 µs`, `burst=200 µs` (20% CPU 0 선점) | Exp 2 FlexGuard 대조군 |
| Exp 1 MGF (`K:gap_us`, 목표 150k pps) | `paced (15:100)`, `med (60:400)`, `heavy (240:1600)` | ⚠️ timer slack으로 실효 SoftIRQ% 불일치 (2.7% / 4.4% / 10.5%) |

---

## 3. 생성된 그래프 6종

### Fig 0. 오버헤드 & $C_{\text{park}}$ 캘리브레이션
![Fig 0](figures/fig0_overhead_table.png)

### Fig 1. Exp 1 — MGF 2차 모멘트 & 꼬리 분포 폭발
![Fig 1](figures/fig1_mgf_variance.png)

### Fig 2. Exp 2 — 7종 락 비교 & FlexGuard 맹점 (Mode A vs Mode B)
![Fig 2](figures/fig2_main_7locks.png)

### Fig 3. Exp 3 — `3×4` 2D 승자 히트맵 & Zero-IRQ 오버헤드
![Fig 3](figures/fig3_heatmap_2d.png)

### Fig 4. Exp 4 — 12초 ON/OFF 동적 스텝 반응성
![Fig 4](figures/fig4_dynamic_step.png)

### Fig 5. `IRQware-D` vs `IRQware-C` Ablation
![Fig 5](figures/fig5_discrete_vs_continuous.png)

---

## 4. 핵심 정량 요약 (`figures/summary_medians.csv`)

### (a) 오버헤드 (`overhead.csv`)
| 항목 | `IRQware-D` | `IRQware-C` | 평가 |
| :--- | ---: | ---: | :--- |
| Data Plane (No IRQ) | **0.369 ns** | **0.581 ns** | 1 ns 미만 (사실상 0) |
| Data Plane (In IRQ) | **0.584 ns** | **17.625 ns** | vDSO `clock_gettime` 1회 수준 |
| Control Plane CDF Solver (10 ms 주기) | **0.311 µs** | **0.357 µs** | CPU 4 점유율 **0.0036%** |

### (b) Exp 2 핵심 비교 (`cs_us = 20`, 3회 중앙값)
| 조건 | `TTAS` (ops/s \| BG%) | `FlexGuard` (ops/s \| BG%) | `Mutex` (ops/s \| BG%) | `IRQware-D` (ops/s \| BG%) | `IRQware-C` (ops/s \| BG%) |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `none` | 47.5k \| 0.0% | 47.6k \| 0.0% | 24.9k \| 57.2% | 24.8k \| 57.1% | 24.8k \| 57.1% |
| `short` | 50.5k \| 0.0% | 50.5k \| 0.0% | 25.2k \| 57.2% | 25.2k \| 57.1% | 25.3k \| 57.1% |
| `boundary` | 58.1k \| 0.0% | 58.1k \| 0.0% | 27.0k \| 59.3% | 55.5k \| 12.7% | 54.0k \| 14.7% |
| `heavy` | 64.3k \| 0.0% | 65.0k \| 0.0% | 28.0k \| 60.8% | 59.7k \| 15.0% | 56.4k \| 18.3% |
| `fifo99` (Mode A) | 45.8k \| 0.0% | 45.3k \| **4.5%** | 24.8k \| 58.0% | 24.7k \| **58.0%** | 24.7k \| **58.0%** |

---

## 5. 심층 분석 & 발견된 버그/교훈 (→ Try 02 수정 대상)

### ✅ 확실히 증명된 성과
1. **FlexGuard 맹점 킬러 입증 (`Fig 2(d)`)**: Mode A(`fifo99`)에선 4.5%라도 동작하던 FlexGuard가 Mode B(`veth Heavy`, Inline SoftIRQ)에선 **BG CPU 0.0%**로 완전 무력화됨. 반면 `IRQware-D/C`는 **15.0% / 18.3%** 구출.
2. **초저오버헤드 입증 (`Fig 0`, `Fig 3(b) cs=5µs`)**: Data Plane 0.37~0.58 ns, Control Plane 0.36 µs, `cs=5µs` Zero-IRQ 오버헤드 **0.49%** (< 3% 통과).
3. **D vs C 트레이드오프 포착 (`Fig 5`)**: `IRQware-C`가 `IRQware-D` 대비 BG CPU **+2.0~3.3%p** 더 보존하고 Wait P50을 단축(`13.6 → 11.6 µs`).

### 🚨 Raw CSV 포렌식 & 코드 전수 감사로 발굴한 함정·버그·모순 7종 (→ Try 02 전면 수정)

| # | 위치 | 발견된 버그 / 모순 / 빈틈 | Try 02 수정 내용 |
| :---: | :--- | :--- | :--- |
| **1** | `src/bench.cpp` (`main`) | **CPU 0 캘리브레이션 오염 누락**: 커밋 `147e2edb`와 문서엔 "CPU 4 반영"이라 적었으나 실제 코드(`pin_and_set_policy(0, ...)`)가 누락됨. `veth` SoftIRQ가 `CLOCK_THREAD_CPUTIME_ID`에 합산돼 Heavy에서 실제 CS가 33% 축소(`19.85 → 17.98 → 15.06 → 13.29 µs`) → TTAS가 오히려 빨라지고(`47.5k → 64.3k`), `IRQware`는 `None(19.9>18)` 파킹 → `Heavy(13.3<18)` 스핀으로 정반대 역전됨 | `kMainCpu`(**CPU 4**) 핀닝 후 캘리브레이션 + `--iters_per_us` 옵션 추가 + CPU 1 드리프트 경고 (`>20%`) + `verify_gate2.sh` Check #6 자동 가드 |
| **2** | `src/control_plane.h` (`L191-227`) | **`irqware_c` 치명적 역전 버그**: `cs > C_park`라 이미 `tau_base = 0`(즉시 파킹 최적)인 상태에서 짧은 IRQ(`rem_irq < 18µs`)가 오면 `rem_irq > budget(0)`이 참이 되어 **오히려 스핀을 켜버림!** 또한 `rem_irq + 잔여 CS` 합이 `C_park`를 넘는데도 `rem_irq` 단독만 비교해 Boundary 감도 둔화 | ① `if (budget == 0) return 0;` 즉시 반환<br>② `rem_irq >= cpark_ns \|\| rem_irq + budget/2 >= cpark_ns`면 `budget = 0` 파킹<br>③ 합계조차 `< C_park`인 진짜 짧은 IRQ만 `budget = rem_irq` 스핀 유지 |
| **3** | `net/udp_burst_sender.c` | **Exp 1 평균 부하 불일치 (`2.7% vs 4.4% vs 10.5%`)**: Linux 기본 50 µs timer slack 때문에 `Paced (gap=100µs)`의 실제 주기가 ~180 µs로 늘어져 목표 150k pps의 절반밖에 못 보냄 | `prctl(PR_SET_TIMERSLACK, 1)` 설정 + 전용 CPU 5에서 마지막 `80 µs`는 정밀 `pause` spin-wait로 정확한 PPS 유지 |
| **4** | `scripts/run_sweeps.py` | **메인 `cs_us = 20 µs > C_park = 18 µs` 경계 역전**: 0% IRQ에서도 이미 파킹 구간이라 Fig 3(b) 오버헤드가 47.8%로 오해되고, Fig 4 동적 스텝에서 `tau_base`가 내내 0에 붙음 | 메인 `cs_us` 기본값을 **`12 µs`** (`< C_park 18 µs`)로 이동해 `0% IRQ = Spin (<3%)` → `Heavy IRQ = Park` 전환 정조준 |
| **5** | `src/bench.cpp` (`run_benchmark`, `run_bench_overhead`) | `policy.init_defaults(...)` 호출 시 2번째 인자 `cpark_ns` 누락 (`--cpark_us`를 바꿔도 초기 10 ms 및 `--bench-overhead`에 `18000 ns` 하드코딩) | `run_benchmark`와 `run_bench_overhead` 모두 실제 `cpark_ns` 명시 전달 |
| **6** | `scripts/plot_results.py` | **Fig 4(b) Y축 혼용 모순**: `IRQware-D`의 "스핀 예산(0)"과 `IRQware-C`의 "예상 IRQ 길이(18µs)"를 같은 축에 겹쳐 그려 오해 유발 | 좌축 = Spin Budget (`tau_base`, `D in-IRQ budget`), 우축 = `IRQware-C EWMA exp_D` + `C_park` 기준선으로 명확 분리 |
| **7** | 해석 함정 (커널 어카운팅) | Mode B(`veth`)에서 `CLOCK_THREAD_CPUTIME_ID`가 Inline SoftIRQ 시간까지 피선점 스레드에 과금 → `stolen_mean_ns ≈ 0.06 µs` (`cpu_hold_p99 ≈ wall_hold_p99`)로 찍힘 | "선점 0"이 아닌 Linux 커널 어카운팅 특성임을 명시 (진짜 선점 증거 = `wall_hold_p99` 팽창 + eBPF `cpu0_softirq_ns`) |

---

## 6. Try 01 교훈 기반 Try 02 확장 설계 (`cs_us × burst` 밀집 파레토 & `fig6`)

Try 01의 `3×4 (12셀)` 그리드로는 Spin→Park 상전이 경계와 파레토 프론티어 곡선이 거칠어, **Try 02**에서는 아래처럼 확장 반영합니다:

* **`scripts/run_sweeps.py` 대폭 확장**:
  * **`cs_us` 6단계** (`--cs_grid 3,8,12,16,25,60`): $C_{\text{park}} = 18\text{ µs}$ 아래쪽(`3, 8, 12, 16`)과 위쪽(`25, 60`) 전이 구간을 촘촘히 커버
  * **Mode B 버스트 7단계**: `none`, `light (10:400)`, `short (25:300)`, `med (75:450)`, `boundary (150:600)`, `heavy (300:1200)`, `extreme (450:1400)`
  * **`6 × 7 = 42개 레짐 셀` (210+ 파레토 포인트)** 을 `--preset standard` 약 **28분** (또는 Exp 3 파레토 전용 `--preset pareto` 약 **19분**) 안에 완주하도록 최적화
* **`scripts/plot_results.py` 업그레이드 (`fig0` ~ `fig6` 7종)**:
  * **신규 `fig6_pareto_frontier.png` + `pareto_points.csv`**:
    * `(a)` 전체 IRQ 레짐 상대 처리량 vs BG CPU 글로벌 파레토 프론티어
    * `(b)` 메인 `cs_us` 처리량 vs Tail Wait P99 파레토 프론티어
    * `(c)` 버스트 강도(`none → extreme`) 증가에 따른 락별 궤적 화살표
    * `(d)` `cs_us` 길이(`3 → 60 µs`) 증가에 따른 Spin→Park 상전이 궤적
  * `fig3_heatmap_2d.png`도 동적 `6×7` 그리드 + $C_{\text{park}}$ 경계 점선을 자동 표시하도록 개선
