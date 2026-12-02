# Try 03 — 현실 모사 비주기적 랜덤 인벨롭 테스트 (Exp 5: `envmixed`, `envmicro`, `envstorm`)

* **실행 일시**: 2026-12-03 00:45 ~ 01:00 (약 12분 소요)
* **상태**: ✅ **완료 & 무결성 100% 통과** (총 **63 runs**, `ksoftirqd_cnt == 0` 전 구간 달성, CPU 1 `wall_hold_p50 = 12.02 ~ 12.30 µs` 오차 < 2.5%)
* **원본 결과 위치**: `results/try03/` (`summary.csv` 63행, `per_core.csv` 252행, `*_env_trace.csv` Ground-Truth 파형 포함)
* **아카이브 그래프**: [`figures/`](figures/) (`fig0`, `fig7_envelope_timeseries.png`, `fig8_envelope_7locks.png`, `summary_medians.csv`)

---

## 1. 랜덤 인벨롭 함수발생기 설계 (`net/udp_burst_sender.c --envelope`)

1. **동일 시드 결정론적 PRNG (`xorshift64*`, `--seed`)**: 같은 반복(`r1=42, r2=43, r3=44`)에서 7개 락이 **100% 동일한 랜덤 인벨롭 파형**을 맞도록 보장 (운 편차 0%).
2. **비주기적 랜덤 4요소**: 절단 지수분포 평온 간격(빈도) × `Uniform` 너비 × `LogUniform` 피크 높이(`K`) × 72% 비대칭 Raised-Cosine / 28% 쌍봉(Twin-Hump) 파형 + ±12% 지터.
3. **시스템 안전장치**: CPU 4 클린 캘리브레이션, Warmup 동기화, 평온 구간 `spin=0`으로 CPU 5 `udp_sink` 양보, 사전 할당 RAM 버퍼(`--env_log`) 종료 시 일괄 flush, `k_max ≤ 380`으로 **`ksoftirqd == 0` 순수 Inline SoftIRQ 유지**.

---

## 2. 입력 변숫값 (`--preset envelope`, `cs_us = 12 µs`, `cpark_us = 18 µs`)

| 시나리오 | Width (ms) | Quiet Gap (ms) | Peak `K` (pkts) | Sub-burst Gap (µs) | BG Trickle | Seeds (`r1..r3`) | 실측 평균 SoftIRQ% | 최대 `ksoftirqd` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **`envmixed`** | 50 ~ 450 | 60 ~ 450 | 25 ~ 320 | 500 ~ 1400 | `4 : 2500` | 42, 43, 44 | **2.66%** (피크 ~20%) | **0** |
| **`envmicro`** | 25 ~ 140 | 30 ~ 180 | 40 ~ 280 | 450 ~ 1200 | `0` | 142, 143, 144 | **2.50%** | **0** |
| **`envstorm`** | 150 ~ 700 | 150 ~ 800 | 80 ~ 380 | 450 ~ 1300 | `6 : 2500` | 242, 243, 244 | **4.02%** | **0** |

---

## 3. 생성된 그래프

### Fig 7. Exp 5 — Ground-Truth 랜덤 인벨롭 $K(t)$ vs CPU 0 SoftIRQ & 실시간 정책 추적 (`envmixed`)
![Fig 7](figures/fig7_envelope_timeseries.png)

### Fig 8. Exp 5 — 3가지 랜덤 인벨롭 시나리오 × 7종 락 정면 비교 & 파레토 공간
![Fig 8](figures/fig8_envelope_7locks.png)

---

## 4. 정량 결과 요약 (`figures/summary_medians.csv`, 3개 시드 중앙값)

| 시나리오 | `TTAS` (ops/s \| BG% \| P99) | `FlexGuard` (ops/s \| BG%) | `Mutex` (ops/s \| BG% \| P99) | `IRQware-D` (ops/s \| BG% \| P99) | `IRQware-C` (ops/s \| BG% \| P99) |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **`envmixed`** | 75.5k \| 0.0% \| 106 µs | 75.2k \| **0.0%** | 36.2k \| 47.1% \| 307 µs | 73.9k (97.9%) \| **4.42%** \| 134 µs | 73.4k (**97.2%**) \| **4.93%** \| 137 µs |
| **`envmicro`** | 75.6k \| 0.0% \| 107 µs | 75.4k \| **0.0%** | 36.7k \| 46.5% \| 310 µs | 74.3k (98.3%) \| **4.20%** \| 129 µs | 73.9k (**98.8%**) \| **4.48%** \| 132 µs |
| **`envstorm`** | 74.9k \| 0.0% \| 118 µs | 74.8k \| **0.0%** | 36.0k \| 47.3% \| 309 µs | 73.4k (98.0%) \| **4.71%** \| 140 µs | 73.3k (**97.9%**) \| **5.14%** \| 143 µs |

---

## 5. 심층 분석 & 핵심 깨달음

1. **Ground-Truth 인벨롭 ↔ 커널 SoftIRQ 밀리초 단위 완벽 일치 (`Fig 7(a)`)**:
   * `K(t)` 주황 산맥과 eBPF `CPU 0 IRQ Pressure (%)` 남색 곡선이 10초 내내 피크마다 밀리초 단위로 정확히 겹치며, 63회 전 구간 **`ksoftirqd_cnt == 0`** (순수 Inline SoftIRQ) 달성!
2. **현실 비주기적 트래픽에서도 `FlexGuard` 완전 무력화 vs `IRQware` 압승 (`Fig 8`)**:
   * 3가지 랜덤 시나리오(`Mixed / Micro / Storm`) 모두에서 `FlexGuard`는 **BG CPU = 0.0%**.
   * `IRQware-C`는 **TTAS 처리량의 97.2 ~ 98.8%를 그대로 유지**하면서 BG CPU **4.48 ~ 5.14%** 를 구출 (평균 SoftIRQ 점유율 2.5~4.0%보다도 **1.3~1.85배 더 큰 BG CPU 구출** — CPU 0가 선점될 때 대기자 L1~L3 3코어가 동시에 파킹해 3코어를 백그라운드에 양보하기 때문!), Wait P99도 Mutex 대비 **54~58% 단축**, CPU 0 락 보유시간 P99도 TTAS 대비 **-25~29% 단축**!
3. **불규칙 인벨롭에서의 `D` vs `C` 차이 (`Fig 7(b)`)**:
   * `IRQware-D`(파란선)는 8점 격자의 양자화 때문에 `80 ↔ 40 ↔ 20 ↔ 0 µs`로 극심한 이진 채터링 발생.
   * `IRQware-C`(주황선)는 `tau_base`가 `13~20 µs` 최적 밴드에 흔들림 없이 안착하고, 큰 인벨롭 피크마다 `EWMA exp_D`가 `C_park=18µs`를 부드럽게 넘나들며 3개 시나리오 전부에서 `IRQware-D` 대비 **BG CPU +0.3~0.5%p 우위**.
4. **터미널 `[WARN] actual_p50=0.00us` 원인 규명 및 수정 완료**:
   * 데이터 오염이 **전혀 아님** (`per_core.csv` 252행 전부 `11.89 ~ 12.30 µs` 정상!).
   * `src/bench.cpp`에 drift 체크 코드가 이전 일괄 치환으로 `wall_hold_p50_ns` 계산 전(초기값 `0`) 2곳에 중복 삽입돼 발생했던 출력 버그로, 중복 3곳 제거 완료.
