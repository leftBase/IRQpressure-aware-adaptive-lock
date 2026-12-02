# 00. `IRQware-P` — 새로운 물리량 "IRQ 부하(Pressure, $P$)"의 직관적 개념과 수학적 정립

> **문서 목표**: 어려운 신뢰성 공학 용어(평균잔여수명 MRL 등)를 억지로 빌려 쓰지 않고, **누구나 직관적으로 이해할 수 있는 물리량 "IRQ 부하 $P(t)$"** 를 제1원리(First Principles)부터 차원 분석·확률론·동역학으로 완결성 있게 정의하고, 왜 **`IRQware-P`** 가 기존의 `IRQware-D` / `IRQware-C`를 넘어서는 3세대 적응형 락인지 증명합니다.

---

## 1. 인간적 직관: "부하(Pressure)"란 도대체 무엇인가?

### 1-1. 고속도로 톨게이트 비유 (평균 점유율의 함정)
1시간(60분) 동안 고속도로가 총 **6분(10%)** 막힌다고 가정해 봅시다. 두 가지 전혀 다른 상황이 있습니다.

* **상황 A — 잔잔한 신호등 (Paced)**: 1분마다 딱 **6초씩** 막혔다 풀립니다.
  * 톨게이트에 멈춘 차(락 대기자) 입장에서, 시동을 끄고 차에서 내려 휴게소에 갔다 다시 시동을 거는 비용($C_{\text{park}} = 18\text{초}$)을 치르느니 **그냥 6초 기다리는(Spin) 게 무조건 빠릅니다.**
* **상황 B — 대형 트럭 사고 (Heavy Burst)**: 10분마다 한 번씩 **60초 동안** 도로가 완전히 막힙니다.
  * 시동을 켠 채 60초를 기다리면 기름(CPU)만 태웁니다. **즉시 시동을 끄고 다른 일(Background Worker)을 하러 가는(Park) 게 압도적으로 이득입니다.**

**핵심 깨달음**: 두 상황 모두 *"전체 시간 중 막힌 비율(점유율 $\rho$)"* 은 똑같이 **10%** 입니다. 실제로 우리 **Try 02 Exp 1**에서도 `Paced`가 평균 SoftIRQ 점유율 **11.6%**로 `Heavy`(**10.6%**)보다 오히려 높았는데도, 락 보유시간 꼬리(P99)와 분산은 **`Heavy`가 거의 2배(103 µs vs 57 µs, 307 vs 161 µs²)** 나 폭발했습니다!

즉, **"평균 점유율 $\rho$"는 진짜 부하가 아닙니다.**

---

### 1-2. 물리학의 "압력(Pressure)"과의 1:1 동형
물리학에서 기체가 벽면에 가하는 **압력(부하) $P$** 는 단순히 "벽에 분자가 닿아 있는 시간"이 아니라:

$$\text{물리적 압력} \;=\; (\text{단위 시간당 충돌 빈도}) \times (\text{1회 충돌이 가하는 충격량})$$

입니다. 깃털이 초당 100번 닿는 것보다, 쇠구슬이 초당 5번 때리는 쪽이 압력이 훨씬 큽니다.

락 대기자(Waiter)가 CPU 0의 락 홀더를 바라볼 때 느끼는 **IRQ 부하(Pressure)** 도 완전히 똑같습니다:
1. **얼마나 자주 맞나?** (시간적 밀도 / 빈도)
2. **한 번 맞으면 $C_{\text{park}}$ 대비 얼마나 아프게 맞나?** (충격 강도)
3. **지금 파도가 치고 올라오는 중인가, 빠지는 중인가?** (인벨롭 관성)

이 세 가지를 하나의 **깔끔한 무차원(단위가 없는) 물리량 $P(t)$** 로 묶어낸 것이 바로 **`IRQware-P`** 의 출발점입니다.

---

### 1-3. 왜 `IRQware-D`와 `IRQware-C`만으로는 아직 부족한가?
Try 02·Try 03에서 확인한 기존 두 락의 구조적 빈틈은 딱 3가지입니다:

1. **`IRQware-D`의 빈틈**: 고정 8점 격자 `{0, 2, 5, 10, 20, 40, 80, 200} µs`가 $C_{\text{park}}$와 무관한 임의의 숫자라 경계에서 **양자화 스냅**과 **0↔20 µs 이진 채터링**(Try 03 `Fig 7(b)`)을 일으킵니다.
2. **`IRQware-C`의 빈틈 ① (반응형 전용 — 선제 방어 부재)**: `IRQware-C`는 오직 **`in_irq_mask != 0`인 그 순간에만** 반응합니다. 폭풍 인벨롭 한복판(SoftIRQ 20%)이라도 우연히 IRQ가 잠깐 쉰 5 µs 사이에 대기자가 진입하면 "지금 폭풍 속"이라는 사실을 모르고 평소와 똑같은 예산으로 스핀하다가 다음 파도에 직격당합니다.
3. **`IRQware-C`의 빈틈 ② (단일 대표값의 희석 & 18 ns 시계 비용)**: Try 03 `envmixed`처럼 *"4패킷짜리 잔파도(5 µs)가 80% + 300패킷짜리 대형파도(45 µs)가 20%"* 섞이면 단순 평균이나 RMS가 어중간하게 희석됩니다. 또한 `in_irq_mask != 0`일 때마다 `clock_gettime()`(18 ns)을 호출해야 합니다.

**`IRQware-P`는 이 세 가지 빈틈을 "IRQ 부하 $P(t)$"라는 단일 물리량으로 한 번에 해결합니다.**

---

## 2. 수학적 정립: 무차원 IRQ 부하 $P(t)$의 제1원리 유도

이제 직관을 빈틈없는 수학으로 세웁니다. 모든 변수는 우리가 이미 eBPF `irq_stats_map`과 `irq_dur_ring_map`에서 **추가 커널 오버헤드 0으로 실시간 수집 중인 실측값**으로만 구성합니다.

### 2-1. 기본 관측량 (10 ms Control Plane 창 $\Delta T = 10\text{ ms}$)
CPU $c$에서 최근 $\Delta T$ 동안 발생한 SoftIRQ(및 HardIRQ) 사건들을 $k = 1, \dots, N$이라 하고, 각 사건의 지속시간을 $D_k > 0$ (µs)라 합니다.

* **발생률 (Arrival Rate)**: $\lambda = \dfrac{N}{\Delta T} \quad [\mu\text{s}^{-1}]$
* **1차 모멘트 (평균 지속시간)**: $\mathbb{E}[D] = \dfrac{1}{N}\sum_{k=1}^{N} D_k \quad [\mu\text{s}]$
* **2차 모멘트 (제곱 평균)**: $\mathbb{E}[D^2] = \dfrac{1}{N}\sum_{k=1}^{N} D_k^2 \quad [\mu\text{s}^2]$
* **점유율 (Duty Cycle / Utilization)**:
  $$\rho = \frac{\sum_{k=1}^{N} D_k}{\Delta T} = \lambda\,\mathbb{E}[D] \in [0, 1] \quad [\text{무차원}]$$

---

### 2-2. 핵심 개념 ①: "실제 걸려드는 파도의 크기" $D_{\text{eff}}$ (길이-가중 평균)

> **버스 정류장 직관 (Inspection Paradox)**:
> 5분짜리 짧은 배차와 55분짜리 긴 배차가 번갈아 오는 버스 노선이 있습니다. 평균 배차는 30분이지만, 내가 랜덤한 시각에 정류장에 도착했을 때 **55분짜리 긴 구간 안에 걸릴 확률은 $\frac{55}{60} = 91.7\%$** 나 됩니다! 긴 구간이 시간 축을 훨씬 넓게 차지하기 때문입니다.

락 대기자가 랜덤한 시점에 CPU $c$를 봤는데 하필 IRQ가 진행 중이라면, 내가 걸려든 그 IRQ가 길이 $D_k$일 확률은 $D_k$에 비례합니다:

$$\mathbb{P}(\text{내가 걸린 IRQ가 사건 } k \mid \text{IRQ 진행 중}) = \frac{D_k}{\sum_{j=1}^{N} D_j}$$

따라서 **대기자가 실제로 마주치게 되는 IRQ의 기대 크기(유효 지속시간, Size-Biased Mean)** 는:

$$D_{\text{eff}} \;\triangleq\; \sum_{k=1}^{N} D_k \cdot \frac{D_k}{\sum_{j=1}^{N} D_j} \;=\; \frac{\sum_{k=1}^{N} D_k^2}{\sum_{k=1}^{N} D_k} \;=\; \frac{\mathbb{E}[D^2]}{\mathbb{E}[D]} \quad [\mu\text{s}]$$

#### $D_{\text{eff}}$의 놀라운 성질 3가지
1. **분산 반영 항등식**: $\mathbb{E}[D^2] = \mathbb{E}[D]^2 + \mathrm{Var}(D)$이므로,
   $$D_{\text{eff}} = \mathbb{E}[D] + \frac{\mathrm{Var}(D)}{\mathbb{E}[D]} = \mathbb{E}[D]\left(1 + \mathrm{CV}_D^2\right)$$
   여기서 $\mathrm{CV}_D = \frac{\sigma_D}{\mathbb{E}[D]}$는 변동계수입니다.
   * 모든 IRQ가 균일(Paced, $\mathrm{CV}_D = 0$)이면 $D_{\text{eff}} = \mathbb{E}[D]$.
   * 짧고 긴 IRQ가 섞일수록($\mathrm{CV}_D > 0$) $D_{\text{eff}}$가 **자동으로 대형 파도 쪽을 가리킵니다!**
2. **혼합 분포 수치 예시**: `5 µs` 잔파도 80% + `50 µs` 대형파도 20% 혼합 시 ($C_{\text{park}} = 18\text{ µs}$):
   * 단순 평균 $\mathbb{E}[D] = 0.8(5) + 0.2(50) = \mathbf{14.0\text{ µs}}$ ($< 18\text{ µs}$ → 위험을 과소평가!)
   * RMS $\sqrt{\mathbb{E}[D^2]} = \sqrt{520} = \mathbf{22.8\text{ µs}}$ (중간 수준)
   * 유효 크기 $D_{\text{eff}} = \dfrac{520}{14} = \mathbf{37.1\text{ µs}}$ (**실제 걸린 시간의 71%가 50 µs 대형파도라는 물리적 진실을 정확히 반영!**)
3. **커널 비용 0**: eBPF `irq_stats_map`에 이미 기록 중인 `softirq_sum_sq_us`($\sum D_k^2$)와 `softirq_total_ns`($\sum D_k$)의 **나눗셈 딱 1번**으로 구해집니다!

---

### 2-3. 핵심 개념 ②: 무차원 충격 강도 $S(t)$ 와 순시 IRQ 부하 $\Pi(t)$

이제 $D_{\text{eff}}$를 이 머신의 고유 물리 상수인 **파킹 비용 $C_{\text{park}}$** 로 나누어 **무차원 충격 강도(Dimensionless Severity)** 를 정의합니다:

$$S(t) \;\triangleq\; \frac{D_{\text{eff}}(t)}{C_{\text{park}}} \;=\; \frac{\mathbb{E}[D^2](t)}{\mathbb{E}[D](t) \cdot C_{\text{park}}} \quad [\text{무차원}]$$

* $S < 1$: 걸려도 파킹보다 짧은 무해한 잔파도 영역
* $S = 1$: 정확히 손익분기점 ($D_{\text{eff}} = C_{\text{park}}$)
* $S > 1$: 걸리면 파킹이 확실히 이득인 치명적 버스트 영역

이제 **점유율 $\rho(t)$** (걸릴 확률)와 **충격 강도 $S(t)$** (걸렸을 때의 아픔)를 곱해 **순시 IRQ 부하(Instantaneous IRQ Pressure)** 를 정의합니다:

$$\boxed{\;\Pi_{\text{inst}}(t) \;\triangleq\; \rho(t) \cdot S(t) \;=\; \bigl(\lambda(t)\,\mathbb{E}[D](t)\bigr) \cdot \frac{\mathbb{E}[D^2](t)}{\mathbb{E}[D](t)\,C_{\text{park}}} \;=\; \frac{\lambda(t)\,\mathbb{E}[D^2](t)}{C_{\text{park}}}\;}$$

#### ★ 수학적 통일성 (왜 이 식이 우연이 아닌 근본 법칙인가?)
1. **$\mathbb{E}[D]$가 정확히 약분되며 MGF 분산 정리가 튀어나옵니다!**
   * Exp 1의 복합 푸아송(Compound Poisson) MGF 정리에서 임계영역 길이 $c$에 대한 락 보유시간 분산은:
     $$\mathrm{Var}(W_{\text{hold}}) = c \cdot \lambda\,\mathbb{E}[D^2]$$
   * 따라서 $\Pi_{\text{inst}}(t)$는 정확히 **"임계영역 1 µs당 발생하는 보유시간 분산을 $C_{\text{park}}$로 무차원화한 값"** 입니다:
     $$\Pi_{\text{inst}}(t) = \frac{\mathrm{Var}(W_{\text{hold}})}{c \cdot C_{\text{park}}}$$
   * **단위(차원) 검증**: $\dfrac{[\mu\text{s}^{-1}] \cdot [\mu\text{s}^2]}{[\mu\text{s}]} = \mathbf{1}$ (완벽한 무차원 물리량! 베어메탈 $C_{\text{park}}=4\text{ µs}$든 VM $C_{\text{park}}=18\text{ µs}$든 물리적 스케일이 자동 정규화됨!).
2. **경계 조건 완벽 충족**:
   * Zero-IRQ ($\lambda = 0$): $\Pi_{\text{inst}} = 0$
   * Paced vs Heavy (같은 $\rho$): $\Pi_{\text{inst}}$는 $D_{\text{eff}}$에 비례해 Heavy에서 폭발!
   * 폭풍(높은 $\rho$ + 높은 $S$): 두 효과가 곱해져 $\Pi_{\text{inst}}$가 가파르게 상승!

---

### 2-4. 핵심 개념 ③: 비대칭 인벨롭 부하 상태량 $P(t)$ (Envelope Pressure Follower)

현실의 인벨롭(Try 03 `Fig 7(a)`)은 10 ms 단위로 들쭉날쭉하며, **갑자기 치솟고(Attack) 완만하게 빠지며(Release), 중간에 쌍봉 골짜기(Dip)** 도 가집니다. 순시값 $\Pi_{\text{inst}}(t)$를 그대로 쓰면 10 ms마다 떨리므로, 물리계의 **비대칭 RC 포락선 추종기(Asymmetric Attack-Release Envelope Follower)** 로 상태량 **$P(t)$** 를 정의합니다:

$$\boxed{\;P(t) = \begin{cases} \alpha_{\text{up}}\,\Pi_{\text{inst}}(t) + (1 - \alpha_{\text{up}})\,P(t - \Delta t), & \Pi_{\text{inst}}(t) \ge P(t - \Delta t) \\ \alpha_{\text{down}}\,\Pi_{\text{inst}}(t) + (1 - \alpha_{\text{down}})\,P(t - \Delta t), & \Pi_{\text{inst}}(t) < P(t - \Delta t) \end{cases}\;}$$

* **파라미터 근거** ($\Delta T = 10\text{ ms}$):
  * **상승 계수 $\alpha_{\text{up}} = 0.70$ (빠른 포착)**: 인벨롭이 시작되면 1틱(10 ms) 만에 70%, 2틱(20 ms) 만에 **91%** 도달 → 폭풍 시작 직후 즉시 방어!
  * **하강 계수 $\alpha_{\text{down}} = 0.35$ (안정적 유지 & 깔끔한 복귀)**:
    * 쌍봉 인벨롭 사이의 짧은 10~20 ms 골짜기에서는 $P$가 0으로 뚝 떨어지지 않고 완충 유지 (`0.65×`씩 감쇠).
    * 진짜 평온 구간이 오면 6~7틱(**60~70 ms**) 만에 95% 이상 감쇠하여 `< 0.01` 클램프로 **완전 0 복귀** (Try 02의 stale lock-in 0%!).
* **보조 상태량 — 평활 충격 강도 $S_{\text{env}}(t)$**: 동일한 비대칭 필터로 $S(t)$도 추적합니다 ($N=0$이면 $S_{\text{env}} \leftarrow (1-\alpha_{\text{down}})S_{\text{env}}$).

---

### 2-5. 핵심 개념 ④: 부하 $P(t)$를 락 스핀 예산으로 변환하는 2단계 제어 법칙

이제 정의한 물리량 **$P_c(t)$ (코어 $c$의 인벨롭 부하)** 와 **$S_c(t)$ (충격 강도)** 를 락의 스핀 예산에 연결합니다.

#### (A) 평시 예산 (`in_irq_mask == 0`) — 부하 기반 선제적 연속 감쇠 (Proactive Pressure Attenuation)
먼저 최근 128개 `wall_hold` 표본으로 `IRQware-C`와 동일한 정확 연속 CDF 최솟값 $\tau_0(c)$를 구합니다. 그다음 **현재 부하 $P_c(t)$에 따라 스핀 예산을 연속적으로 압축**합니다:

$$\boxed{\;\tau_{\text{normal}}(c) = \frac{\tau_0(c)}{1 + \kappa \cdot P_c(t)}\;}$$

* **불변성 검증 1 (Zero-IRQ 무손실)**: IRQ가 없으면 $P_c(t) = 0 \implies \tau_{\text{normal}}(c) = \tau_0(c)$. 즉 **0% IRQ 오버헤드는 `IRQware-C`와 동일하게 `< 1~2%` 보장!**
* **불변성 검증 2 (`cs > C_park` 일관성)**: CS 자체로 파킹이 최적이라 $\tau_0(c) = 0$이면, 어떤 부하에서도 $\tau_{\text{normal}}(c) = 0$ (역전 버그 원천 불가!).
* **선제적 폭풍 방어**: 폭풍 인벨롭 한복판($P_c = 0.4$, $\kappa = 2.5$라면 $1 + \kappa P = 2.0$)에서는 `in_irq_mask == 0`인 잠깐의 틈에도 예산이 $\tau_0 / 2$로 미리 조여져 있어, 다음 파도에 말려드는 공회전을 선제적으로 차단합니다!
* **Data Plane 비용**: `in_irq_mask == 0`일 때 테이블에서 `tau_normal[oc]` 1회 읽기만 하므로 **~0.4 ns (시계 호출 0회!)**.

#### (B) IRQ 진행 중 예산 (`in_irq_mask != 0`) — 부하-심각도 즉각 판정 + 경과시간 위험도(Age-Tiered) 보정
홀더 코어에서 `in_irq_mask != 0`이 켜진 순간, 대기자는 2단계로 판단합니다:

1. **즉각 파킹 조건 (Fast-Path 0.6 ns, 시계 호출 0회!)**:
   * 만약 현재 코어의 평시 예산 자체가 0이거나($\tau_0 = 0$),
   * 충격 강도 + 잔여 CS 비율이 손익분기점을 넘었거나($S_c(t) + \dfrac{\tau_{\text{normal}}(c)}{2\,C_{\text{park}}} \ge 1$),
   * 누적 인벨롭 부하가 임계치를 넘었다면($P_c(t) \ge P_{\text{crit}}$, 예: $P_{\text{crit}} = 0.25$):
   $$\tau_{\text{in-irq}}(c) = 0 \quad \text{(시계 호출 없이 0.6 ns 만에 즉시 파킹!)}$$

2. **혼합 인벨롭 구간 (잔파도와 대형파도가 섞여 $S_c$가 애매할 때)**:
   * 이미 커널 eBPF에 mmap되어 있는 `irq_dur_ring_map`의 최근 64개 개별 지속시간 $\{d_1, \dots, d_{64}\}$를 Control Plane(CPU 4, 10 ms마다)이 훑어, **직관적인 4구간 "경과시간별 파킹 판정표" (`age_budget[4]`)** 를 미리 계산해 둡니다!
   * 구간: `bin 0: [0, 0.25 C_park)`, `bin 1: [0.25, 0.5 C_park)`, `bin 2: [0.5, 1.0 C_park)`, `bin 3: [1.0 C_park, ∞)`
   * 각 구간 시작 경과시간 $e_b$에 대해, 최근 64개 중 **$e_b$보다 오래 살아남은 파도들($d_i > e_b$)** 의 평균 남은 시간:
     $$\hat{r}(e_b) = \text{mean}\{ d_i - e_b \mid d_i > e_b \}$$
     이 **남은 시간 $\hat{r}(e_b) + \frac{\tau_{\text{normal}}}{2} \ge C_{\text{park}}$** 이면 해당 구간 예산을 **`0`(즉시 파킹)** 으로, 아니면 잔여 스핀 예산으로 미리 테이블에 써둡니다!
   * **인간적 직관**: *"이 IRQ가 5 µs짜리 잔파도면 5 µs 안에 끝났겠지. 근데 벌써 8 µs째 안 끝나고 버티고 있네? 최근 64개 기록을 보니 8 µs 넘긴 놈들은 죄다 50 µs짜리 대형파도였어 → **지금 당장 파킹!**"*
   * 어려운 수학 용어 없이 **4칸짜리 표 조회 1번**으로 혼합 분포의 생존 편향까지 완벽히 해결합니다!

---

## 3. 3세대 진화 한눈에 비교 (`IRQware-D` → `IRQware-C` → `IRQware-P`)

| 항목 | `IRQware-D` (1세대: 이산) | `IRQware-C` (2세대: 연속) | **`IRQware-P` (3세대: 부하-기반)** |
| :--- | :--- | :--- | :--- |
| **핵심 물리량** | `mean_D`, `rms_D` (0/1 이진 판정) | `expected_irq_ns` (단일 EWMA) | **무차원 IRQ 부하 $P(t) = \text{EWMA}\!\left(\frac{\lambda \mathbb{E}[D^2]}{C_{\text{park}}}\right)$** + 충격강도 $S(t)$ |
| **평시(`in_irq=0`) 대응** | 정적 8점 격자 $\tau_{\text{disc}}$ (고정) | 정적 연속 CDF $\tau_{\text{cont}}$ (고정) | **부하 연동 선제 감쇠** $\tau_0 / (1 + \kappa P(t))$ |
| **인벨롭 동역학** | 이진 절벽 채터링 (`0 ↔ 20µs`) | 대칭 EWMA ($\alpha = 0.5$) | **비대칭 Attack/Release** ($\alpha_{\text{up}}=0.70$, $\alpha_{\text{down}}=0.35$) |
| **혼합 분포(잔파도+대형파도)** | 평균에 희석 | RMS에 부분 희석 | **$D_{\text{eff}} = \mathbb{E}[D^2]/\mathbb{E}[D]$ + `irq_dur_ring` 4-bin 경과시간 표** |
| **Data Plane 비용 (No IRQ)** | ~0.37 ns | ~0.59 ns | **~0.5 ns** (시계 호출 0회) |
| **Data Plane 비용 (In IRQ)** | ~0.58 ns | ~18.0 ns (항상 시계 호출) | **고부하 시 ~0.6 ns (시계 생략!)** / 혼합 시 ~18 ns |
| **커널 eBPF 수정** | — | — | **0줄** (기존 `irq_stats_map` + `irq_dur_ring_map` 그대로 사용!) |

---

## 4. 4가지 상황 손계산 검증 ($C_{\text{park}} = 18\text{ µs}$, $cs = 12\text{ µs}$, $\kappa = 2.0$, $P_{\text{crit}} = 0.25$)

| 시나리오 | $\rho$ | $\mathbb{E}[D]$ | $D_{\text{eff}} = \frac{\mathbb{E}[D^2]}{\mathbb{E}[D]}$ | 충격강도 $S = \frac{D_{\text{eff}}}{18}$ | 순시 부하 $\Pi = \rho S$ | **`IRQware-P` 동작** |
| :--- | :---: | :---: | :---: | :---: | :---: | :--- |
| **① Zero-IRQ** | 0% | 0 µs | 0 µs | **0.00** | **0.000** | $\tau_{\text{normal}} = \tau_0 \approx 18\text{ µs}$ (풀스핀, 오버헤드 < 1.5%) |
| **② Paced (잔파도 10%)** | 10% | 6 µs | 6 µs | **0.33** | **0.033** | $\tau_{\text{normal}} = 18 / 1.07 = 16.9\text{ µs}$, IRQ 중에도 $S=0.33 < 1$ → 스핀 유지! |
| **③ Heavy (대형 10%)** | 10% | 30 µs | 36 µs | **2.00** | **0.200** | $\tau_{\text{normal}} = 18 / 1.4 = 12.9\text{ µs}$, IRQ 중 $S=2.0 \ge 1$ → **0.6 ns 즉시 파킹!** |
| **④ 혼합 (5µs 80% + 50µs 20%, $\rho=14\%$)** | 14% | 14 µs | **37.1 µs** | **2.06** | **0.289** | $P > P_{\text{crit}}$ & $S=2.06 \ge 1$ → **단순 평균(14µs)에 속지 않고 즉각 파킹 + 4-bin 표로 5µs 잔파도 통과 & >6µs 생존 시 즉시 파킹!** |
