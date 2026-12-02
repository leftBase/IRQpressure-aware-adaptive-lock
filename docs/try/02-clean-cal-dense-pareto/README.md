# Try 02 — CPU 4 클린 캘리브레이션 + `irqware_c` 버그 수정 + `6×7` 밀집 파레토 스윕

* **상태**: ⏳ **재빌드 및 실행 대기** (코드 패치 완료)
* **원본 결과 예정 위치**: `results/try02/`
* **아카이브 그래프 예정 위치**: [`figures/`](figures/) (`fig0` ~ `fig6`, `summary_medians.csv`, `pareto_points.csv`)

---

## 1. Try 01 → Try 02 변경점 (버그 수정 + 휴리스틱 개선)

1. **`src/bench.cpp` — CPU 4 클린 캘리브레이션 + 드리프트 가드**:
   * `pin_and_set_policy(0, ...)` → **`pin_and_set_policy(kMainCpu, ...)` (CPU 4)** 로 수정해 `veth` SoftIRQ 오염(33% CS 축소) 원천 차단.
   * `policy.init_defaults(..., cpark_ns)`에 실제 `--cpark_us` 전달.
   * 측정 후 IRQ-free CPU 1의 `wall_hold_p50`이 목표 `cs_us` 대비 ±20% 초과 시 `[WARN]` 자동 출력 (+ `verify_gate2.sh` Check #6 자동 검증).
2. **`src/control_plane.h` — `irqware_c` 잔여 예산 로직 버그 수정**:
   * `if (budget == 0) return 0;` 추가 → CS 자체로 파킹 최적인 구간(`cs > C_park`)에서 IRQ 발생 시 스핀을 켜버리던 모순 제거.
   * `est_total_wait = rem_irq + (budget / 2) >= cpark_ns` 조건 추가 → 남은 IRQ + 평균 잔여 CS 합이 $C_{\text{park}}$를 넘으면 즉시 파킹하여 Boundary 감도 향상.
3. **`net/udp_burst_sender.c` — 정밀 페이싱 (`PR_SET_TIMERSLACK=1` + 80 µs hybrid spin)**:
   * Exp 1 (`Paced 15:100` vs `Med 60:400` vs `Heavy 240:1600`)의 실제 송신 주기를 정확히 150k pps로 일치시켜 "동일 평균 SoftIRQ%에서 2차 모멘트만 폭발"을 엄밀하게 검증.
4. **`scripts/run_sweeps.py` & `plot_results.py` — `main_cs_us = 12 µs` + `6×7` 밀집 파레토 (`fig6`)**:
   * 메인 `cs_us`를 `20 µs` → **`12 µs`** ($< C_{\text{park}} = 18\text{ µs}$)로 이동해 `0% IRQ = Spin (<3% 오버헤드)` → `Heavy IRQ = Park (BG CPU 구출)` 동적 전환을 정조준.
   * Exp 3 그리드를 `3×4 (12셀)` → **`6×7 (42셀)`** 로 확장하고, 전용 파레토 프론티어 그래프 **`fig6_pareto_frontier.png`** + **`pareto_points.csv`** 추가!
   * Fig 4(b)에서 `Spin Budget(좌축)`과 `IRQware-C EWMA exp_D(우축)`를 분리해 시각적 오해 해소.

---

## 2. 입력 변숫값 (Try 02 예정)

| 항목 | 입력 값 | 비고 |
| :--- | :--- | :--- |
| Preset | `--preset standard` (~28분) 또는 `--preset pareto` (~19분) | `quick`은 ~2.5분 |
| `--cpark_us` | `18` (Exp 0 실측 ~17.8 µs) | 자동/수동 일치 |
| `--main_cs_us` | **`12 µs`** (`non_cs_us = 20 µs`) | $12 < C_{\text{park}}(18)$ 스핀-파킹 전이 구간 |
| `--cs_grid` (6단계) | **`3, 8, 12, 16, 25, 60`** µs | $C_{\text{park}}=18\text{ µs}$ 양측 밀집 샘플링 |
| Mode B 버스트 (7단계) | `none`, `light (10:400)`, `short (25:300)`, `med (75:450)`, `boundary (150:600)`, `heavy (300:1200)`, `extreme (450:1400)` | 6×7 = **42개 레짐 셀** (210+ 파레토 포인트) |
| Exp 1 MGF (150k pps) | `paced (15:100)`, `med (60:400)`, `heavy (240:1600)` @ `cs=12µs` | 타이머 슬랙 1 ns 정밀 페이싱 |

---

## 3. 생성 그래프 (Try 02 완료 후 `figures/`에 자동 표시)

* `figures/fig0_overhead_table.png`
* `figures/fig1_mgf_variance.png`
* `figures/fig2_main_7locks.png`
* `figures/fig3_heatmap_2d.png` (`6×7` 히트맵 + $C_{\text{park}}$ 경계선)
* `figures/fig4_dynamic_step.png` (`cs=12µs` Spin→Park→Spin 계단 전환)
* `figures/fig5_discrete_vs_continuous.png`
* `figures/fig6_pareto_frontier.png` (**신규 4-패널 파레토 프론티어 & 궤적 분석**)

---

## 4. Try 02 완료 후 분석 기록란

*(Try 02 스윕 완료 및 `figures/` 복사 후 채워 넣기)*
* [ ] CPU 1 `wall_hold_p50`이 `none ~ extreme` 전 구간에서 `12.0 ± 1.0 µs`로 일정한가? (캘리브레이션 오염 0% 확인)
* [ ] Exp 1 `Paced / Med / Heavy`의 실제 `SoftIRQ%`가 거의 동일한가?
* [ ] Fig 3(b) `cs = 3, 8, 12, 16 µs` Zero-IRQ 오버헤드가 모두 `< 3.0%`인가?
* [ ] Fig 4 `cs = 12 µs` 동적 스텝에서 `tau_base > 0` → Heavy ON 파킹 → OFF 부드러운 복귀가 선명하게 찍혔는가?
* [ ] Fig 6 파레토 프론티어에서 `IRQware-D/C`가 `TTAS/FlexGuard(BG=0%)`와 `Mutex(저처리량)` 사이의 최적 무릎(knee)을 장악했는가?
