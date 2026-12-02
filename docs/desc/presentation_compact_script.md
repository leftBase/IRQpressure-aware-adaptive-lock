# 발표 실전압축 패키지 — 핵심 수식 · 30초 완결 대본 · 4장 그래프 가이드

> **목적**: 시간 없을 때 **전문가처럼 논리 빈틈없이 슥 읽고 넘어가기 위한 실전압축본**입니다.  
> **관련 코드 수정 완료**: `scripts/plot_results.py`가 기본 실행 시 기존 11장 대신 **딱 4장의 핵심 그래프**만 출력하도록 압축했고, `scripts/run_sweeps.py`에 최소 실행 프리셋 `--preset slides`를 추가했습니다.  
> **4장 그래프 A/B 비교 뷰어**: [slides_ab_comparison.md](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/docs/desc/slides_ab_comparison.md) (`figures_slides_try04` vs 최신 패치 `figures_slides` 나란히 보기)

---

# PART 1. 우리 락 (`irqware_d / c / p`) 설명 패키지

## 1-1. 슬라이드에 딱 박아놓을 핵심 수식 (3개만!)

> **표기 미세 교정 팁**: 경험적 CDF 안에는 확률 $\mathbb{P}(w_i \le \tau)$ 대신 **지시함수 $\mathbf{1}(w_i \le \tau)$** (조건 참이면 1, 거짓이면 0)로 쓰면 교수님·전공자가 봐도 100% 엄밀합니다.

### ① 10 ms 주기 경험적 CDF (`SampleRing` 최근 $M=128$개 `wall_hold_ns` 표본)
$$\hat{F}_M(\tau) = \frac{1}{M}\sum_{i=1}^{M} \mathbf{1}(w_i \le \tau)$$

### ② 스핀-파킹 기대 손실 함수 & 최적 스핀 예산 $\tau^*$
$$L(\tau) = \mathbb{E}[\mathrm{Cost}(W;\tau)] = \underbrace{\int_0^\tau w\,dF(w)}_{\text{스핀 중 획득 성공 시 비용}} + \underbrace{(\tau + C_{\text{park}})\bigl(1 - F(\tau)\bigr)}_{\text{스핀 실패 후 파킹 시 비용}}, \qquad \tau^* = \arg\min_{\tau} \hat{L}_M(\tau)$$

### ③ `irqware_p`용 무차원 IRQ 부하 $P(t)$ & 선제 예산 감쇠
$$\Pi(t) = \rho(t)\cdot\frac{D_{\text{eff}}(t)}{C_{\text{park}}} = \frac{\lambda(t)\,\mathbb{E}[D^2](t)}{C_{\text{park}}}, \qquad P(t) = \mathrm{EWMA}_{\alpha_{\uparrow}=0.70,\,\alpha_{\downarrow}=0.35}\!\bigl(\Pi(t)\bigr), \qquad \tau_{\text{normal}}^{(p)} = \frac{\tau^*}{1 + \kappa\,P(t)}$$

---

## 1-2. 슬라이드에 넣을 `irqware_*` 3종 한눈에 비교표

| 네이밍 | 스핀 예산(`spin budget`) 결정 방식 | 핵심 특징 (한 줄 요약) |
| :--- | :--- | :--- |
| **`irqware_d`** *(Discrete)* | 8개 고정 후보 상수 격자($\{0,2,5,10,20,40,80,200\}\,\mu\text{s}$) 중 최소 손실 선택 + IRQ 중 이진 스위치 | 구현이 가장 단순하고 시계 호출이 없어 초고속(`~0.5 ns`)이나 경계에서 양자화 채터링 발생 |
| **`irqware_c`** *(Continuous)* | 128개 연속 표본을 정렬해 경험적 CDF의 전역 정확해 $\tau^*$를 $O(M\log M)$으로 계산 + 현재 IRQ 경과시간 실시간 차감 | 격자 오차를 제거하고 경계 구간을 부드럽게 추적하나, IRQ 진입 시마다 시계 조회 비용(`~18 ns`) 발생 |
| **`irqware_p`** *(Pressure)* | 2차 모멘트 기반 무차원 물리량 **IRQ 부하 $P(t)$** 로 평시 예산을 선제 감쇠 + 고부하 시계 0회 즉시 파킹 + 혼합 구간 4-bin 잔여시간 표 | `D`의 속도(`0.55 ns`)와 `C`의 정밀도를 결합해, 폭풍 한복판에서도 선제 대응하며 주요 SoftIRQ 경합 구간($cs \lesssim C_{\text{park}}$)에서 최고 효율 달성 |

---

## 1-3. 그대로 읽고 넘어가는 실전 대사 (완결된 논리, 35초 컷)

> **[도입 — 공통 원리 2문장]**  
> "저희가 제안하는 락 `irqware`는 Control Plane이 10ms마다 최근 128개의 락 보유시간 표본으로 경험적 누적분포함수 $\hat{F}_M(\tau)$를 구성하고, 스핀 성공 비용과 파킹 실패 비용의 합인 기대 손실 $L(\tau)$를 최소화하는 최적 스핀 예산 $\tau^*$를 실시간으로 갱신합니다. 이때 대기자 스레드는 Lock-free SWMR 이중 버퍼와 eBPF `mmap` 공유 메모리를 통해 시스템 콜 없이 커널의 인라인 SoftIRQ 상태를 즉시 읽어, 불필요한 헛스핀을 멈추고 백그라운드 작업에 CPU를 양보합니다."
>
> **[3종 진화 — 핵심 차이 2문장]**  
> "스핀 예산을 산출하는 방식에 따라 `d`, `c`, `p` 세 단계로 고도화했습니다. 고정된 8개 이산 후보에서 예산을 고르는 `irqware_d`에서 출발해, 연속 경험적 CDF 전역 최적해와 IRQ 경과시간 차감을 적용한 `irqware_c`, 그리고 최종적으로 평균 점유율이 아닌 2차 모멘트 $\mathbb{E}[D^2]$ 기반 순시 부하 $\Pi(t)$를 비대칭 EWMA로 평활화한 무차원 물리량 'IRQ 부하 $P(t)$'로 선제 감쇠와 초고속 파킹을 결합한 `irqware_p`로 완성했습니다."

*(※ 예상 Q&A 1문장 방어 2개)*
- **"$C_{\text{park}}$가 뭐냐"**: "스레드가 `futex`로 잠들고 깨어나는 1회 문맥전환 비용이며, 실험 시작 전 5만 회 핑퐁 캘리브레이션으로 실측한 18µs를 사용했습니다."
- **"약점/한계 구간은 없냐"**: "Try 05 적대적 실험에서 확인했듯 임계구간이 $C_{\text{park}}$보다 극도로 짧은 경우($cs = 2\,\mu\text{s} \ll 18\,\mu\text{s}$)에는 1회 오파킹 비용이 커져 Wait P99가 증가하며, 본 기법의 주 적용 영역은 $cs \lesssim C_{\text{park}}$이면서 인라인 SoftIRQ가 $C_{\text{park}}$에 필적하는 구간입니다."

---

# PART 2. 실험 설계 및 실행 – 벤치마크 구조 & 4장 그래프 압축 가이드

## 2-1. 벤치마크 구조와 실행 흐름 — 3문장 완결 대사

> "벤치마크는 CPU 0~3의 락 워커(`SCHED_FIFO 10`)와 저우선순위 백그라운드 워커(`SCHED_IDLE 0`)가 돌아가는 Data Plane, CPU 4에서 10ms마다 정책을 갱신하고 실험 종료 후 결과를 집계하는 Control Plane, 그리고 CPU 5에 격리된 `veth` UDP 패킷 생성기·수신 싱크로 구성되어 간섭원 이외의 노이즈를 완벽히 통제했습니다. 모든 실행은 캘리브레이션과 워밍업으로 캐시와 `SampleRing`을 안정화한 뒤 본 측정 구간에서 락 처리량, 백그라운드 CPU 보존율, 꼬리 지연(P99)을 동시 수집하며, 종료 시 `shared_counter` 무결성을 전수 검증합니다. 검증은 먼저 **함수발생기 없이 일정한 버스트를 인가하는 통제 환경**에서 인라인 SoftIRQ의 맹점을 입증하고, 이어서 **비주기적 랜덤 인벨롭 함수발생기를 붙인 실전 모조 환경**에서도 동일한 우위가 유지되는지 확인하는 2단계로 설계했습니다."

---

## 2-2. 산출물 최소화 코드 수정 내역 & 실행법

기존 `scripts/plot_results.py`는 한 번 돌리면 그래프 **11장(`fig0`~`fig10`) + CSV 3개**를 쏟아내 발표 준비 시 부담이 컸습니다. 아래와 같이 최소 산출물 모드로 수정했습니다.

1. **[scripts/plot_results.py](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/scripts/plot_results.py)**:
   - 기본 실행(`--mode slides`) 시 **딱 4장의 핵심 PNG만 생성** (불필요한 부가 CSV·중복 그래프 0개).
   - `--in_dir`에 폴더 1개(`results/try04`) 또는 여러 개(`results/try02 results/try03`)를 넘기면 통제 환경(Exp 2/4)과 실전 모조 환경(Exp 5)을 자동으로 합쳐 한눈에 비교합니다.
   - *(기존 11장 전체가 필요하면 `--mode full` 옵션으로 언제든 복원 가능)*
2. **[scripts/run_sweeps.py](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/scripts/run_sweeps.py)**:
   - 발표용 4장 그래프에 꼭 필요한 데이터(Exp 0 + 통제 Exp 2 + 스텝 Exp 4 + 실전 인벨롭 Exp 5, 6개 핵심 락)만 약 12분 안에 수집하는 **`--preset slides`** (기본값, `--out_dir results/slides`) 추가.

### Ubuntu VM에서 바로 4장 뽑는 명령어 (1줄!)
```bash
# [권장] 이미 results/try04 데이터가 있을 때 — irqware_d/c/p 전부 포함, 3초 만에 4장 생성!
python3 scripts/plot_results.py --in_dir results/try04 --fig_dir figures_slides

# (참고) Gate 3 시절 try02(통제) + try03(인벨롭)만 합칠 때 (※ irqware_p 미포함)
python3 scripts/plot_results.py --in_dir results/try02 results/try03 --fig_dir figures_slides_gate3

# (선택) 최신 코드(eBPF depth·owner_cpu·fast_park 수정 포함) 동기화/재빌드 후 처음부터 새로 돌릴 때 (~12분)
# make clean && make gate2
sudo python3 scripts/run_sweeps.py --preset slides --cpark_us 18 --out_dir results/slides
python3 scripts/plot_results.py --in_dir results/slides --fig_dir figures_slides
```

---

## 2-3. 최종 4장 그래프 구성 & 슬라이드별 2문장 대사

| 출력 파일 (딱 4장!) | 보여주는 내용 | 그대로 읽는 발표 대사 (각 2문장) |
| :--- | :--- | :--- |
| **`fig1_controlled.png`**<br>*(통제 환경 — 함수발생기 X)* | Exp 2 고정 버스트(`None`, `Short`, `Boundary`, `Heavy`) + `Mode A(FIFO99)`:<br>• (a) 락 처리량<br>• (b) BG CPU 보존 + FlexGuard 맹점<br>• (c) Wait P99 | "먼저 함수발생기 없는 통제 환경 결과입니다. 스케줄러 선점인 `FIFO99`에서는 정상 작동하던 `FlexGuard`가, `sched_switch`가 없는 인라인 SoftIRQ 구간에서는 `TTAS`와 똑같이 BG CPU 보존율 **0%**로 무력화되는 반면, 저희 `irqware`는 무부하 오버헤드 1.7% 이내를 유지하면서 Heavy 구간에서 TTAS 처리량의 **97.2%**를 지키고 BG CPU를 최대 **10.1%**까지 구출했습니다." |
| **`fig2_envelope.png`**<br>*(실전 모조 환경 — 함수발생기 O)* | Exp 5 비주기 랜덤 인벨롭(`Mixed`, `Bimodal`, `Storm`):<br>• (a) 랜덤 파형 $K(t)$ vs 커널 SoftIRQ 밀리초 추적<br>• (b) 락 처리량<br>• (c) BG CPU 보존 | "다음으로 너비·높이·빈도가 무작위로 변하는 인벨롭 함수발생기를 붙여 실전 네트워크 트래픽을 모사했습니다. 동일 시드 공정 비교에서도 `FlexGuard`는 전 시나리오 BG 0%에 머문 반면, `irqware`는 랜덤 파형을 밀리초 단위로 추적하며 처리량 **96~98%**를 유지하고, 모든 시나리오에서 **`D < C < P` 순으로 계단식 BG 보존 우위**를 달성했습니다." |
| **`fig3_controlled_vs_envelope_pareto.png`**<br>*(통제 vs 실전 1:1 종합 비교)* | 좌 **(a) 통제 환경 파레토** vs 우 **(b) 실전 모조 환경 파레토**<br>*(X: 상대 처리량 %, Y: BG CPU %)* | "통제 환경과 실전 모조 환경을 같은 파레토 평면에 나란히 놓은 핵심 요약입니다. `TTAS`와 `FlexGuard`는 바닥(BG 0%)에, `Mutex`는 왼쪽(처리량 반토막)에 갇히는 반면, `irqware-d/c/p`는 두 환경 모두에서 **우상단 파레토 프론티어의 최적 무릎(Knee)**을 일관되게 장악했습니다." |
| **`fig4_overhead_and_adaptation.png`**<br>*(초경량 오버헤드 & 동적 적응성)* | 좌 **(a) Data Plane 조회(`ns`) + Control Plane(`µs`)**<br>우 **(b) ON/OFF 동적 부하 시 $P(t)$ 및 예산 실시간 적응** | "마지막으로 시스템 오버헤드와 온라인 적응성을 검증했습니다. eBPF `mmap`과 64B Hot/Cold 분리 덕분에 `irqware_p`는 고부하에서도 시계 호출 없이 **0.55 ns** 만에 판단을 마치고 Control Plane은 10ms당 **0.36 µs**(CPU 0.004%)만 소모하며, 부하 급변 시 40~60ms 이내에 스핀 예산을 부드럽게 압축·복귀시킵니다." |
