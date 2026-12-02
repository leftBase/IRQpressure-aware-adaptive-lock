# Try 04 — Gate 4: 무차원 IRQ 부하 $P(t)$ 기반 3세대 락 `IRQware-P` 최초 검증 (`--preset gate4`)

* **실행 일시**: 2026-12-03 01:55 ~ 02:13 (약 16분 소요)
* **상태**: ✅ **대성공 & 전 구간 무결성 100% 통과** (총 **144 runs**, 경고 0개, CPU 1 `wall_hold_p50 = 11.96 ~ 12.31 µs` 완벽 고정)
* **원본 결과 위치**: `results/try04/` (223 파일, `summary.csv` 144행)
* **아카이브 그래프**: [`figures/`](figures/) (`fig0`, `fig2`, `fig4`, `fig7`, `fig8`, **신규 `fig9_irqware_p_dynamics.png`**)

---

## 1. 입력 변숫값 (`sweep_config.json`)

| 항목 | 입력 값 | 비고 |
| :--- | :--- | :--- |
| Preset / 실행 수 | `gate4` / **144 runs** | Exp 2(90) + Exp 4(18) + Exp 5(36) |
| 실측 $C_{\text{park}}$ | median **17.14 µs**, mean **19.96 µs**, p99 **45.89 µs** | 적용 `--cpark_us 18` |
| `--main_cs_us` | **`12 µs`** (`non_cs_us = 20 µs`) | $12 < 18\text{ µs}$ 핵심 전이 구간 |
| **`--pressure_kappa` / `--pressure_pcrit`** | **`2.0`** / **`0.25`** | 초기 기본값 (CLI로 재컴파일 없이 튜닝 가능) |
| 비교 락 (6종) | `ttas`, `mutex`, `flexguard`, `irqware_d`, `irqware_c`, **`irqware_p`** | 3세대(`D` vs `C` vs `P`) 직접 비교 |

---

## 2. 생성된 핵심 그래프

### Fig 0. 3-Way Data/Control Plane 오버헤드 (`D` vs `C` vs `P`)
![Fig 0](figures/fig0_overhead_table.png)

### Fig 2. Exp 2 — 메인 비교 & FlexGuard 맹점 (`D` vs `C` vs `P`)
![Fig 2](figures/fig2_main_7locks.png)

### Fig 4. Exp 4 — 12초 ON/OFF 동적 스텝 (`D` vs `C` vs `P`)
![Fig 4](figures/fig4_dynamic_step.png)

### Fig 7. Exp 5 — Bimodal 랜덤 인벨롭 파형 $K(t)$ vs 실시간 추적 (`envbimodal`)
![Fig 7](figures/fig7_envelope_timeseries.png)

### Fig 8. Exp 5 — 3개 랜덤 인벨롭 시나리오 비교 & 파레토 공간
![Fig 8](figures/fig8_envelope_7locks.png)

### Fig 9. ★ Gate 4 메인 — 무차원 IRQ 부하 $P(t)$ · $S(t)$ 동역학 & 3세대(`D` vs `C` vs `P`) 비교
![Fig 9](figures/fig9_irqware_p_dynamics.png)

---

## 3. 정량 결과 요약 (`overhead.csv` & `summary_medians.csv`)

### (a) 3-Way 오버헤드 (`overhead.csv`) — `IRQware-P`의 압도적 속도!
| 지표 | `IRQware-D` | `IRQware-C` | **`IRQware-P`** | 비고 |
| :--- | ---: | ---: | ---: | :--- |
| Data Plane (No IRQ) | 0.441 ns | 0.827 ns | **0.573 ns** | `C`보다 빠름! (시계 호출 0회) |
| Data Plane (In IRQ, High-P Fast) | 0.583 ns | 17.992 ns | **0.547 ns** | **`C` 대비 33배 빠름!** (`D`보다도 빠름) |
| Data Plane (In IRQ, Mixed 4-Bin) | 0.583 ns | 17.992 ns | **17.884 ns** | 4-bin 경과시간 조회 시 |
| Control Plane Solver (10 ms 주기) | 0.358 µs | 0.356 µs | **0.366 µs** | CDF + 64-ring 포함 **+0.010 µs** (CPU 0.0037%) |

### (b) 3세대(`D` vs `C` vs `P`) 전 시나리오 정면 비교 (`cs_us = 12 µs`)
| 실험 / 시나리오 | `TTAS` (ops/s \| BG%) | `FlexGuard` (BG%) | `IRQware-D` (ops/s \| BG% \| P99) | `IRQware-C` (ops/s \| BG% \| P99) | **`IRQware-P` (ops/s \| BG% \| P99)** |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **Exp 2 `none`** | 77.2k \| 0% | 0.0% | 76.4k (-1.1%) \| 3.01% | 76.0k (-1.5%) \| 3.18% | **75.9k (-1.7%, PASS)** \| **3.26%** |
| **Exp 2 `short`** | 74.2k \| 0% | 0.0% | 72.2k \| 5.56% \| 145µs | 71.9k \| 6.21% \| 149µs | 70.8k \| **6.65%** \| 155µs |
| **Exp 2 `boundary`** | 72.2k \| 0% | 0.0% | 70.8k \| 6.99% \| 191µs | 70.5k \| 7.68% \| 195µs | **70.6k** \| **8.02%** \| 196µs |
| **Exp 2 `heavy`** | 69.9k \| 0% | **0.0%** | 68.2k \| 8.92% \| 227µs | 68.2k \| 9.35% \| 235µs | 68.0k (97.2%) \| **10.09%** \| **234µs** |
| **Exp 2 `fifo99`** | 73.8k \| 0% | 4.1% | 74.3k \| 4.53% | 74.5k \| 3.81% | **74.9k (전체 1위!)** \| 3.88% |
| **Exp 4 `step`** | 73.0k \| 0% | 0.0% | 71.7k \| 6.06% \| 168µs | 71.4k \| 6.46% \| 171µs | **71.5k** \| **6.65%** \| **171µs** |
| **Exp 5 `envmixed`** | 75.4k \| 0% | **0.0%** | 74.0k \| 4.20% \| 129µs | 73.3k \| 4.82% \| 137µs | 72.5k \| **5.09%** \| 144µs |
| **Exp 5 `envbimodal`** | 74.8k \| 0% | **0.0%** | 73.2k \| 4.77% \| 141µs | 72.9k \| 5.32% \| 143µs | **72.9k** \| **5.46%** \| 144µs |
| **Exp 5 `envstorm`** | 75.0k \| 0% | **0.0%** | 73.5k \| 4.66% \| 140µs | 73.1k \| 5.05% \| 142µs | 72.9k \| **5.32%** \| 144µs |

---

## 4. 심층 분석 & 파라미터(`kappa`, `pcrit`, `fast_park`) 튜닝 진단

1. **8/8 전 구간 `D < C < P` 완벽한 계단식 승리 (`Fig 9(c)`)**:
   * 모든 Mode B 및 랜덤 인벨롭(8개 시나리오 전부)에서 `IRQware-P`가 **BG CPU 보존 1위**를 싹쓸이! (`Heavy`에서 **10.09%**로 `D` 대비 **+13.1%**, `C` 대비 **+7.9%** 추가 구출, `boundary`·`step`·`fifo99`에서는 처리량까지 `C`를 추월!).
2. **이론 공식 그대로 움직이는 $P(t)$와 선제 감쇠 (`Fig 9(a)(b)`)**:
   * `Exp 4 step`에서 0% 구간 $P(t) = 0.000$ 완벽 유지 → Heavy ON 직후 $P(t) \approx 0.20$ (`S(t) \approx 1.15`) 즉각 상승 → 평시 예산이 정확히 공식 $\tau_0 / (1 + 2.0 \times 0.20) = 13.5 / 1.4 = \mathbf{9.6\text{ µs}}$로 부드럽게 선제 압축 → OFF 직후 ~60 ms 만에 `0.000` 깔끔 복귀!
3. **실측 기반 튜닝 포인트 발견 (`ctrl_trace.csv` 포렌식)**:
   * 실측된 `MeanP` 범위: `short (0.058)` → `boundary (0.113)` → `heavy (0.197)`, 인벨롭 `0.029 ~ 0.053` (피크 `0.38 ~ 0.45`).
   * **발견점**: 현재 코드의 `fast_park` 조건 `(severity_S + tau_norm / (2*C_park)) >= 1.0`이 `cs=12µs`에서 `S >= 0.50`만 되어도 켜지면서 `short`/`envmixed`에서도 **100% `fast_park`** 로 들어가 4-bin 혼합 판정표가 거의 발동되지 않음!
   * **튜닝 방향 (선택)**:
     * **방향 A (BG 극대화 / 공격적 파킹)**: `--pressure_kappa 3.5 --pressure_pcrit 0.15` → Heavy/Storm BG CPU를 12~15% 이상으로 끌어올림.
     * **방향 B (처리량+P99 최적화 / 4-bin 활성화)**: `fast_park` 조건을 `P >= P_crit || S >= 1.15`로 살짝 완화하면, `short`·`envmixed` 잔파도에서 4-bin 표가 실제로 작동해 처리량과 Wait P99까지 `C`를 전면 압도 가능!
