# Sweep 실험 아카이브 (`docs/try/`)

매 스윕(Try) 실행 결과를 **번호별 폴더**로 영구 보관하여, 이후 스윕이 `figures/`를 덮어쓰더라도 과거 휴리스틱·입력 변수·그래프·분석을 한눈에 비교 추적할 수 있게 관리합니다.

## 회차별 인덱스

| 회차 | 폴더 | 일시 | 프리셋 / 실행 수 | 주요 변경점 (휴리스틱 & 파라미터) | 핵심 결과 / 상태 |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **Try 01** | [01-gate3-initial-sweep/](01-gate3-initial-sweep/README.md) | 2026-12-02 22:06 | `standard` (248 runs) | Gate 3 v5 A군·B-1 최초 풀 스윕 (`cs=20`, `3×4` 그리드) | ✅ 파이프라인·오버헤드·FlexGuard 맹점 증명 / 🚨 **CPU 0 캘리브레이션 오염·`cs=20>C_park`·`irqware_c` 버그 발견** |
| **Try 02** | [02-clean-cal-dense-pareto/](02-clean-cal-dense-pareto/README.md) | 2026-12-02 23:45 | `standard` (350 runs, 28분) | CPU 4 캘리브레이션 수정 + `irqware_c` 역전 버그 수정 + `udp_burst_sender` timer slack 수정 + `main_cs=12µs` + **`6×7` 밀집 파레토 그리드 (`fig6`)** | ✅ **캘리브레이션 드리프트 0.3% 이내 / Zero-IRQ < 3% 전 구간 통과 / 파레토 최적 80.6% / Exp 4 50 ms EWMA 복귀 입증** |
| **Try 03** | [03-random-envelope-exp5/](03-random-envelope-exp5/README.md) | 2026-12-03 01:00 | `envelope` (63 runs, 12분) | 비주기적 랜덤 인벨롭 함수발생기 (`udp_burst_sender --envelope`, 너비·높이·빈도·비대칭 파형 확률화, 동일 시드 공정 비교) + **Exp 5 (`fig7`, `fig8`)** | ✅ **`ksoftirqd=0` 완벽 유지 / 처리량 97.2~98.8% 보존 + BG 4.5~5.1% 구출(FlexGuard 0%) / Wait P99 -56% (vs Mutex)** |
| **Try 04** | [04-gate4-irqware-p/](04-gate4-irqware-p/README.md) | 2026-12-03 02:13 | `gate4` (144 runs, 16분) | **Gate 4 3세대 락 `irqware_p`** (무차원 부하 $P(t)$ 선제 감쇠 + 고부하 0-clock 즉시 파킹 + `irq_dur_ring` 4-bin) + **`envbimodal`** + **`fig9`** | ✅ **8/8 전 시나리오 `D < C < P` BG 보존 1위 / High-P 0.55 ns (`C` 대비 33배 빠름) / Zero-IRQ -1.7% 통과 / `P(t)`·선제 감쇠 완벽 실증** |
| **Try 05** | [05-adversarial-redteam/](05-adversarial-redteam/README.md) | 2026-12-03 03:05 | `adversarial` (48 runs, 6분) | **적대적 레드팀 고문 4종** (`advrss` 전 코어 RSS 16-flow / `advlag` 3~7ms 위상지연 / `advtiny` 5µs 거짓양성 / `advcs2` 초단기 2µs) + **`fig10`** | ✅ **`advrss`(97.9%, JFI 0.997)·`advlag`(98.5%) 완벽 방어 / ⚠️ `advtiny`(-4.3% 과민)·`advcs2`(P99 2.96×) 물리적 한계 경계 정직하게 규명** |

## 새 회차(Try N) 아카이빙 규칙

1. 스윕 실행 시 `--out_dir results/tryNN` / `--fig_dir figures_tryNN` 사용
2. 회수 후 `docs/try/NN-<short-slug>/figures/`에 그래프·`summary_medians.csv`·`pareto_points.csv` 복사
3. `docs/try/NN-<short-slug>/README.md`에 **① 휴리스틱 설명, ② 입력 변숫값, ③ 그래프 임베딩, ④ 정량 요약 & 분석, ⑤ 다음 Try 개선점** 기록
