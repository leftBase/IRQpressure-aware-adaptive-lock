# 발표용 4장 그래프 A/B 비교 및 핵심 분석 (`try04` vs 최신 패치 `slides`)

> **두 세트 차이 한 줄 요약**  
> - **Set A (`figures_slides_try04`, Try 04 / `reps=3`)**: Gate 4 최초 측정본. `fast_park`가 공격적으로 동작해 **BG 보존 극대화(Heavy 10.1%, Exp 5 전 3종 `D < C < P`)**에 유리합니다.  
> - **Set B (`figures_slides`, 최신 코드 / `reps=2`)**: eBPF 중첩 IRQ depth + `owner_cpu < 0` 방어 + `fast_park` 4-bin 완화 패치 반영본. 단발/혼합 IRQ 과잉 파킹이 사라져 **`irqware_p` 처리량(Heavy 97.2%, Mixed 97.6%, None -1.5%)과 파레토 결집도**가 눈에 띄게 개선되었습니다.

---

## 핵심 수치 한눈에 비교

| 지표 | Set A (`results/try04`, `reps=3`) | Set B (`results/slides`, 최신 코드, `reps=2`) | 핵심 변화 (패치 효과) |
| :--- | :---: | :---: | :--- |
| **무부하(`None`) 오버헤드** | `P` -1.70% / `C` -1.55% / `D` -1.07% | **`P` -1.50%** / `D` -1.07% / `C` -2.16% | `P` 무부하 오버헤드 소폭 개선 |
| **Short (`D < C_park`) `P` 처리량 / P99** | 95.42% / 155.5 µs | **96.16% / 149.2 µs** | 4-bin 활성화로 과잉 파킹·지연 해소 |
| **Heavy (`D > C_park`) `P` 처리량 / BG** | 97.21% / **10.09%** | **97.22%** (3종 1위) / 9.20% (`C` 9.58%) | 처리량 1위 유지, BG는 0.9%p 완화 |
| **Exp 5 `Mixed` `P` 처리량 / BG** | 96.14% / 5.09% (`D<C<P`) | **97.56%** (3종 1위) / 4.80% | **`P` 처리량 +1.42%p 급반등** |
| **Exp 5 `Bimodal` `P` 처리량 / BG** | 97.44% / **5.46%** (`D<C<P`) | **97.90%** / **5.41%** (`D<C<P`) | 처리량 +0.46%p, 계단 우위 유지 |
| **Exp 5 `Storm` `P` 처리량 / BG** | 97.23% / **5.32%** (`D<C<P`) | **97.65%** / **5.19%** (`D<C<P`) | 처리량 +0.42%p, 계단 우위 유지 |
| **Data Plane (High-P) / Control Plane** | 0.55 ns / 0.37 µs | 0.58 ns / 0.37 µs (`<0.004%` CPU) | 오차 범위 내 동일 |

---

## Fig 1. 통제 환경 (`fig1_controlled.png`)

### Set A — `figures_slides_try04` (Try 04, `reps=3`)
![Fig 1 Set A](../../figures_slides_try04/fig1_controlled.png)

### Set B — `figures_slides` (최신 코드, `reps=2`)
![Fig 1 Set B](../../figures_slides/fig1_controlled.png)

- **핵심 분석**: 두 세트 모두 Mode A(`FIFO99`)에서 정상 동작하던 `FlexGuard`가 Mode B 인라인 SoftIRQ 전 구간에서 `BG = 0%`로 무력화되는 맹점을 동일하게 입증합니다. Set B에서는 `Short` 구간의 `IRQware-P` 처리량 저하와 P99 오차막대(`155.5 → 149.2 µs`)가 깔끔하게 정리되었고, `Heavy`에서는 Set A가 `D < C < P` BG 계단(`8.9 < 9.4 < 10.1%`)이 더 또렷합니다.

---

## Fig 2. 실전 모조 랜덤 인벨롭 (`fig2_envelope.png`)

### Set A — `figures_slides_try04` (Try 04, 10 s)
![Fig 2 Set A](../../figures_slides_try04/fig2_envelope.png)

### Set B — `figures_slides` (최신 코드, 8 s)
![Fig 2 Set B](../../figures_slides/fig2_envelope.png)

- **핵심 분석**: (a) 패널에서 랜덤 인벨롭 파형 $K(t)$와 커널 SoftIRQ 점유율의 밀리초 단위 추적이 두 세트 모두 정확히 일치합니다. Set A는 3개 시나리오 모두에서 `D < C < P` BG 보존 계단이 완벽히 성립하고, Set B는 `Mixed` 구간에서 `IRQware-P`가 4-bin 분기로 **처리량 97.56%(3종 1위)**를 되찾으며 `TTAS`와 거의 동일한 막대 높이를 기록합니다.

---

## Fig 3. 통제 vs 실전 파레토 비교 (`fig3_controlled_vs_envelope_pareto.png`)

### Set A — `figures_slides_try04` (Try 04)
![Fig 3 Set A](../../figures_slides_try04/fig3_controlled_vs_envelope_pareto.png)

### Set B — `figures_slides` (최신 코드)
![Fig 3 Set B](../../figures_slides/fig3_controlled_vs_envelope_pareto.png)

- **핵심 분석**: **4-bin 완화 패치의 효과가 가장 극명하게 보이는 그래프**입니다. Set A에서는 `IRQware-P`(초록 `+`) 1개 점이 왼쪽(`Short 95.4%`, `Mixed 96.1%`)으로 살짝 떨어져 있었으나, Set B에서는 해당 점이 우상단 파레토 무릎(Knee, `96.2~97.9%`) 안쪽으로 단단히 결집했습니다.

---

## Fig 4. 초경량 오버헤드 & 동적 적응성 (`fig4_overhead_and_adaptation.png`)

### Set A — `figures_slides_try04` (Try 04)
![Fig 4 Set A](../../figures_slides_try04/fig4_overhead_and_adaptation.png)

### Set B — `figures_slides` (최신 코드)
![Fig 4 Set B](../../figures_slides/fig4_overhead_and_adaptation.png)

- **핵심 분석**: 두 세트 모두 (a) `IRQware-P` 고부하 조회 **`0.55~0.58 ns`** (`C` 대비 ~31× 고속), Control Plane **`0.37 µs`** (`<0.004%` CPU)로 사실상 동일하며, (b) `Heavy Burst ON` 구간에서 `D`(20 µs) · `C`(14 µs) 대비 **`P`만 $P(t)$ 상승에 연동해 `~9.5 µs`로 선제 압축**하는 동적 특성이 완벽하게 재현됩니다.

---

## 발표용 최종 선택 가이드

- **대본(`presentation_compact_script.md`)을 손대지 않고 가장 깔끔한 `D < C < P` 스토리로 가려면 → `Set A (figures_slides_try04)`**
  - `reps=3`으로 분산이 가장 작고, Exp 2 Heavy(`10.1%`)와 Exp 5 전 3종에서 `D < C < P` 계단 우위가 예외 없이 성립합니다.
- **최신 코드(eBPF 중첩 방어 + 4-bin 완화)와 1:1 정합 + `P` 처리량 우위/파레토 결집도를 강조하려면 → `Set B (figures_slides)`**
  - 이 경우 대본에서 숫자 4곳만 변경하면 완벽 일치합니다: `1.7% → 1.5%`, `Heavy BG 10.1% → 9.2~9.6%`, `Exp 5 처리량 96~98% → 97~98%`, `0.55 ns / 0.36 µs → 0.58 ns / 0.37 µs` (`Mixed`는 `P` 처리량 1위 강조).
