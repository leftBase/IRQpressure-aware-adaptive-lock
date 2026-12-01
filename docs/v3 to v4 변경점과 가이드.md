# v3 → v4 변경점 총정리 & 바이브 코딩 완료 후 실전 가이드

## 1. `SPEC.md` v3 → v4 변경점 총정리

기존 v3의 핵심 설계(6코어 배치, `SCHED_FIFO 10` vs `SCHED_IDLE 0`, 고정 반복 CS 캘리브레이션, `BPF_MAP_TYPE_ARRAY` + `mmap`, `FlexGuard` `gettid()`, `ours_discrete` vs `ours_continuous` 7종 락, 4종 CSV, 3단계 Gate)는 **100% 그대로 유지**하면서, 반응성 병목과 스윕 소요 시간을 잡기 위해 아래 5가지를 수정했습니다.

| 변경 항목 | v3 (이전) | v4 (최종) | 바꾼 이유 |
| :--- | :--- | :--- | :--- |
| **`SampleRing` 기록 주기·크기** | `1/16` 샘플링, `256`칸 | **`1/1` (매 반복 기록), `128`칸** (`idx & 127`) | `cs_us = 80`에서 v3는 링 교체에 `1.4초` 걸려 10ms Control Plane이 헛돌았음. v4는 $13\text{--}43\,\text{ms}$ 만에 완전 교체되어 반응성 10배 개선 + 정렬 시간 절반($\approx 2\,\mu\text{s}$). |
| **측정 구간 & 워밍업** | `10초` (워밍업 미분리) | **`0.5초 워밍업(--warmup_ms 500)` + `5초 측정(--duration 5)`** | 초반 스레드 핀닝·링 버퍼 채우기 노이즈 제거. `5초`만 돌려도 5만~25만 샘플이 쌓여 P99·분산이 완전히 수렴. |
| **스윕 프리셋 & 부분 재실행** | 단일 풀스윕 (~96–120분) | **`--preset quick`(2분) / `standard`(27분) / `full`(55분)** + **`--only-lock`, `--only-exp`** | 개발·디버깅 땐 2분, 최종 그래프 뽑을 땐 27분(여유 시 55분) 딱 1회만 실행. 락 1개만 고쳤을 때 전체 재실행 방지. |
| **Exp 2 / Exp 3 중복 제거** | Exp 3에서 `cs_us=20` 행 재실행 | **Exp 2(`cs_us=20`) 데이터를 Exp 3 히트맵 행으로 그대로 재사용** | 중복 실험 100여 회 제거(시간 30% 절약). |
| **Exp 3·4 대상 락 정리 & 그래프 6종 명시** | Exp 3·4도 7락 전체 실행, 출력 파일명 미지정 | Exp 2는 **전 7락**, Exp 3·4는 **핵심 5락**(`ttas`, `mutex`, `flexguard`, `ours_discrete`, `ours_continuous`) + **`fig0`~`fig5` 파일명 고정** | 시간 단축하면서도 전 실험에서 이산 vs 연속 비교 유지 + `plot_results.py` 출력물 누락 방지. |

---

## 2. 바이브 코딩 끝나면 내가 직접 할 일 (순서별 체크리스트)

바이브 코딩으로 Gate 1 → Gate 2 → Gate 3 코드가 다 빌드되었다고 끝이 아닙니다. AI 코더는 "컴파일되고 CSV가 나왔다"만 보고 통과라고 말하기 때문에, **아래 5단계로 본인이 직접 검증하고 최종 데이터를 1회 수집**해야 합니다.

### Step 1. AI의 "조용한 가짜 성공" 5대 불량 점검 (5분)
`python3 scripts/run_sweeps.py --preset quick` (2분 컷) 실행 직후, 출력된 `summary.csv`와 `per_core.csv`를 열어 아래 5개 숫자가 물리적으로 말이 되는지 확인합니다.

1. **CS 캘리브레이션 정상 여부**: `Mode B (Heavy Burst)`일 때도 `cpu0_cpu_p99_ns`는 설정한 `cs_us`(예: $20{,}000\,\text{ns}$) 근처에 가만히 있고, **`cpu0_wall_p99_ns`만 크게 부풀었는지** 확인.
   * *불량 신호*: `cpu0_cpu_p99_ns`가 `cs_us`보다 훨씬 작게 나오면 CS 루프를 벽시계로 잘못 짠 것 → 즉시 수정 지시.
2. **`ksoftirqd/0` 미발동 확인**: `Mode B`에서 `cpu0_softirq_ns`는 크게 치솟는데 **`cpu0_ksoftirqd_cnt`가 0(또는 초당 1~2회 이하)인지** 확인.
   * *불량 신호*: `cpu0_ksoftirqd_cnt`가 수백 번 찍히면 패킷을 너무 세게 쏜 것 → `udp_burst_sender`의 `gap_us`를 살짝 늘리거나 `burst_pkts`를 낮춤.
3. **`FlexGuard` 반전 확인 (가장 중요)**:
   * `Mode A (fifo99)`에서는 `flexguard`의 `vol_csw`가 크고 `total_bg_ops_s`가 높음(정상 감지).
   * `Mode B (veth)`에서는 `flexguard`의 `vol_csw`가 `0`에 가깝고 `total_bg_ops_s`가 `ttas`처럼 바닥을 침(사각지대 실증).
4. **버스트 강도 3단계가 진짜 `$C_{\mathrm{park}}$`를 가로지르는지 확인**:
   * Exp 0에서 나온 `$C_{\mathrm{park}}$` (예: $15\,\mu\text{s}$) 기준으로, `Mode B`의 `Short` 조건은 `mean_D_us`와 `rms_D_us`가 `$< 10\,\mu\text{s}$`, `Boundary`는 `$\approx 15\,\mu\text{s}$`, `Heavy`는 `$> 60\,\mu\text{s}$`에 걸치도록 `K`와 `gap_us`가 맞았는지 확인.
   * 만약 세 조건이 전부 `$C_{\mathrm{park}}$` 한쪽에만 몰려 있으면 이산 vs 연속 차이가 안 보이므로, `run_sweeps.py`의 `K`/`gap_us` 숫자만 한 번 조정하고 `--preset quick`으로 2분 재확인.
5. **무부하(`0%`) 오버헤드 확인**: `0%` 조건에서 `ours_discrete`와 `ours_continuous`의 `total_lock_ops_s`가 `ttas` 대비 **$3\%$ 이내 손실**인지 확인.

### Step 2. 최종 데이터 1회 일괄 수집 (27분 또는 55분)
위 5개가 전부 통과되면, **실험 오염을 막기 위해 Windows 호스트에서 게임·브라우저·영상·백신 검사를 전부 끄고** Ubuntu 터미널에서 최종 스윕을 딱 1번 돌립니다.

```bash
# 추천 (약 27분 소요, 3회 반복 — 발표용 그래프 전부 확보)
sudo python3 scripts/run_sweeps.py --preset standard

# 시간 여유가 있을 때 (약 55분 소요, 5회 반복 — 중앙값/IQR 에러바 더 탄탄)
sudo python3 scripts/run_sweeps.py --preset full
```

*(만약 결과를 보고 `ours_continuous` 로직만 살짝 고쳤다면, 전체를 다시 돌리지 말고 아래처럼 그 락 1개만 4분 만에 덮어씁니다.)*
```bash
sudo python3 scripts/run_sweeps.py --preset standard --only-lock ours_continuous
```

### Step 3. 그래프 일괄 생성 및 눈으로 검수 (2분)
```bash
python3 scripts/plot_results.py --in_dir results --out_dir figures
```
생성된 `figures/fig0~fig5` 6장을 열어 축 라벨, 단위($\mu\text{s}$, $\text{ns}$, $\text{ops/s}$), 범례 겹침, 에러바 이상 여부를 눈으로 검수합니다.

### Step 4. 네트워크 정리 및 호스트 원복
* 실험이 끝나면 `sudo bash net/teardown_veth.sh`로 `ns_tx`와 `veth`를 깔끔하게 제거합니다.
* 발표가 완전히 끝난 뒤 Windows에서 `bcdedit /set hypervisorlaunchtype auto`와 메모리 무결성(HVCI)을 원복합니다.

---

## 3. 다 끝나고 나면 내가 실제로 얻고 볼 수 있는 것들

### ① 원시 데이터 파일 (`results/`)
실험이 끝나면 각 조건별로 4종 CSV가 자동 정리됩니다.
* **`summary.csv`**: 전 조건·전 락의 핵심 요약표 (발표 슬라이드 수치 인용용).
* **`per_core.csv`**: 코어 0(피해 코어) vs 코어 1~3(Waiter + Background 코어) 분리 통계 (`vol_csw`, `invol_csw`, 코어별 CPU 점유율).
* **`samples.csv`**: 개별 락 획득의 `lock_wait_ns`, `wall_hold_ns`, `cpu_hold_ns`, `stolen_ns` 원시 샘플 (분포 꼬리·분산 검증용).
* **`ctrl_trace.csv`**: 10ms마다 CPU 4 Control Plane이 계산한 `irq_pressure`, `mean_D_us`, `E_D2_us2`, `tau_base_us`, `ctrl_compute_ns` 시계열.

### ② 6장의 발표용 그래프 (`figures/`) — 정상일 때 보여야 하는 그림

| 파일명 | 그래프 내용 | 연구가 성공했을 때 눈으로 보이는 패턴 |
| :--- | :--- | :--- |
| **`fig0_overhead_table`** | `$C_{\mathrm{park}}$`, Data Plane 조회(ns), Control Plane 계산($\mu\text{s}$) | `$C_{\mathrm{park}} \approx 10\text{--}25\,\mu\text{s}$`. `ours_discrete` 조회 $10\text{--}20\,\text{ns}$ vs `ours_continuous` $25\text{--}45\,\text{ns}$ (둘 다 CS 대비 $0.2\%$ 미만). Control Plane 계산 $2\text{--}5\,\mu\text{s}$ (10ms의 $0.05\%$). |
| **`fig1_mgf_variance.png`** | **Exp 1 (MGF 검증)**: 동일 평균 부하에서 `Paced`($K=1$) vs `Med`($K=20$) vs `Burst`($K=100$) | 평균 SoftIRQ 점유율은 똑같은데, $K$가 커질수록 실측 `Var(wall_hold)`가 이론선 $\lambda c\,\mathbb{E}[D^2]$를 따라 급등하고 경험적 CDF 오른쪽 꼬리가 길게 찢어짐. |
| **`fig2_main_7locks.png`** | **Exp 2 (메인 7락 대결)**: `Lock ops/s`, `BG ops/s`, `Wait P99`, `vol_csw` | ① **0% 무부하**: `Ours ≈ TTAS` (고성능), `mutex`만 P99/처리량 열세.<br>② **Mode A(`fifo99`)**: `FlexGuard` 정상 작동(Park).<br>③ **Mode B(`veth Heavy Burst`)**: `FlexGuard`가 `TTAS`와 똑같이 무너지며 `BG ops/s` 바닥. 반면 `Ours`는 `BG ops/s`와 CPU 효율을 `mutex`급으로 방어하면서 Lock 처리량 유지. |
| **`fig3_heatmap_2d.png`** | **Exp 3 (2D 히트맵)**: `cs_us(5, 20, 80)` $\times$ `burst(None..Heavy)` | 왼쪽 아래(`cs=5, None/Short`)에선 Spin 계열 우세(No Golden Rule 반례), 오른쪽 위로 갈수록 `Ours`가 압승하는 대각선 손익분기 경계가 선명하게 드러남. |
| **`fig4_dynamic_step.png`** | **Exp 4 (동적 적응)**: 12초(3초 ON/OFF) 시계열 | 3초·9초에 Burst가 켜지는 순간 $10\text{--}40\,\text{ms}$ 안에 Control Plane의 $\tau^*$가 뚝 떨어지며 `BG ops/s`가 즉시 회복되고, 6초에 꺼지면 다시 $\tau^*$가 복귀해 스핀 고성능으로 복원. |
| **`fig5_discrete_vs_continuous.png`** | **Ablation (이산 vs 연속)**: `Boundary`($D \approx C_{\mathrm{park}}$) 집중 확대 | `ours_discrete`는 $C_{\mathrm{park}}$ 경계에서 이진 절벽 때문에 불필요한 `vol_csw`(Park 남발) 또는 지연 튐이 생기는 반면, `ours_continuous`는 경과 시간 차감과 연속 $\tau^*$로 더 매끄러운 처리량/P99 균형을 달성(반면 조회 비용은 수십 ns 미세 증가라는 정직한 트레이드오프 확인). |

### ③ 이 데이터로 5분 발표에서 답할 수 있는 4가지 질문
1. *"SOTA(`FlexGuard`, SOSP '25)가 왜 무너지는가?"* → `fig2`의 Mode A vs Mode B 대조 + `cpu0_ksoftirqd_cnt ≈ 0` 숫자로 증명.
2. *"왜 단순 평균 부하가 아니라 분산·CDF를 봐야 하는가?"* → `fig1`의 동일 평균 부하 `Paced` vs `Burst` 분산 폭증으로 증명.
3. *"제안 기법의 오버헤드와 한계는 무엇인가?"* → `fig0`(수십 ns 조회) + `fig3`(0% 무부하 $< 3\%$ 오버헤드, 초단기 CS 반례)로 투명하게 제시.
4. *"이산 격자/스위치 대신 연속 CDF + 경과시간 차감을 쓴 실질적 이득은 무엇인가?"* → `fig5`의 `Boundary` 구간 Ablation 결과로 정량 비교.