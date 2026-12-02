# 공학수학 · 확률통계 밑바닥 완전 강의 (CDF · 꼬리지연 · 스키렌탈 · $e$ · MGF · EWMA · MRL)

> **위치**: `docs/desc/engineering_math_and_statistics_guide.md`  
> **함께 보면 좋은 문서**: [system_architecture_complete_guide.md](./system_architecture_complete_guide.md) (OS·코어·메모리·자료구조 강의)  
> **이 문서의 목표**: 우리 락(`irqware_d`, `irqware_c`, 확장 `irqware_mrl`)과 실험(Exp 0~5) 뒤에 숨어 있는 **모든 공학수학·확률통계 이론**을 **직관(비유) → 엄밀한 수식 유도 → 손계산 예시 → 실제 C++/eBPF 코드 연결** 순서로 빠짐없이 강의하듯 설명합니다.

---

## 목차
- [1강. 왜 '평균'은 거짓말쟁이인가? — PDF · CDF · CCDF(꼬리지연) · P99](#1강-왜-평균은-거짓말쟁이인가--pdf--cdf--ccdf꼬리지연--p99)
- [2강. 스키 렌탈 문제와 자연상수 $e$ — 경쟁비 $2$ vs $\frac{e}{e-1} \approx 1.582$ 완전 유도](#2강-스키-렌탈-문제와-자연상수-e--경쟁비-2-vs-frac-ee-1-approx-1582-완전-유도)
- [3강. 우리 락의 수학 ① — 베이즈 기대 손실 $L(\tau)$ · 위험률 · $O(M \log M)$ 정확해 증명](#3강-우리-락의-수학-①--베이즈-기대-손실-ltau--위험률--om-log-m-정확해-증명)
- [4강. 우리 락의 수학 ② — 복합 포아송 · MGF($e^{tx}$) · 왜 $\mathbb{E}[D^2]$ (2차 모멘트)인가?](#4강-우리-락의-수학-②--복합-포아송--mgfe^tx--왜-mathbbed^2-2차-모멘트인가)
- [5강. 우리 락의 수학 ③ — EWMA 반감기 · 실시간 잔여시간 차감 · MRL(평균잔여수명)](#5강-우리-락의-수학-③--ewma-반감기--실시간-잔여시간-차감--mrl평균잔여수명)
- [6강. 실험·그래프 통계 완전 정복 — Median/IQR · 파레토 프론티어 · Exp 5 확률분포 4종](#6강-실험그래프-통계-완전-정복--medianiqr--파레토-프론티어--exp-5-확률분포-4종)
- [7강. 수식 1장 총정리 치트시트 & 발표 수학 Q&A 방어 6선](#7강-수식-1장-총정리-치트시트--발표-수학-qa-방어-6선)

---

# 1강. 왜 '평균'은 거짓말쟁이인가? — PDF · CDF · CCDF(꼬리지연) · P99

## 1-1. 확률분포를 보는 3가지 안경: PDF, CDF, CCDF

락 보유시간(또는 대기시간)을 확률변수 $W$라고 합시다. 이 $W$가 어떻게 생겼는지 보는 3가지 함수가 있습니다.

1. **PDF (Probability Density Function, 확률밀도함수) $f(w)$**
   - *"딱 $w$µs 근처에 값이 얼마나 빽빽하게 몰려있는가?"* (히스토그램을 매끄럽게 만든 산 모양 곡선).
   - 전체 면적은 항상 $1$: $\int_0^\infty f(w)\,dw = 1$.
2. **CDF (Cumulative Distribution Function, 누적분포함수) $F(\tau)$**
   - 정의:
     $$F(\tau) = \mathbb{P}(W \le \tau) = \int_0^\tau f(w)\,dw$$
   - **우리 락에서의 직관**: **"내가 $\tau$µs까지 스핀하며 버티면, 그 안에 락이 풀려서 획득에 성공할 확률!"**
   - 항상 $0$에서 시작해 오른쪽으로 갈수록 올라가며(단조증가) $1$에 도달합니다.
3. **CCDF (Complementary CDF, 생존함수 / 꼬리 확률) $S(\tau)$**
   - 정의:
     $$S(\tau) = 1 - F(\tau) = \mathbb{P}(W > \tau)$$
   - **우리 락에서의 직관**: **"내가 $\tau$µs까지 스핀했는데도 락이 안 풀려서 결국 실패하고 파킹(잠듦)해야 할 확률!"**
   - **`fig1_mgf_variance.png` 오른쪽 그래프**가 바로 이 $1 - F(x) = \mathbb{P}(\text{Hold} > x)$를 그린 그림입니다!

```text
  PDF f(w)                          CDF F(τ) = P(W ≤ τ)              CCDF 1-F(τ) = P(W > τ) (로그축!)
    ▲                                 ▲                                ▲
    │  ┌─┐ (평소 CS 20µs)         1.0 │          ┌───────────      1.0 │──┐
    │  │ │                            │      ┌───┘                     │  │
    │  │ │          ┌┐ (IRQ 220µs)    │     ╱                     0.01 │  └──────────┐  ◀ P99 (상위 1% 꼬리!)
    └──┴─┴──────────┴┴──▶ w           └────┴────────────────▶ τ        └─────────────┴──▶ x
      20µs        220µs                   20µs       220µs               20µs      220µs
```

---

## 1-2. 왜 평균이 아니라 "꼬리 지연 (Tail Latency, P99)"이 치명적인가?

- **P50 (중앙값, 50th Percentile)**: $F(x) = 0.50$인 지점. 전체 요청의 절반이 이 시간 안에 끝남.
- **P99 (99th Percentile)**: $F(x) = 0.99$, 즉 **꼬리 확률 $1 - F(x) = 0.01$ (상위 1%)** 인 지점.
- **왜 1%짜리 꼬리가 시스템 전체를 무너뜨리는가? (호송 효과, Convoy Effect)**:
  - 평소 CS는 $20\,\mu\text{s}$인데, 100번 중 1번만 CPU 0에 $200\,\mu\text{s}$짜리 SoftIRQ가 터졌다고 해봅시다.
  - **평균 보유시간**: $0.99 \times 20 + 0.01 \times 220 = \mathbf{22\,\mu\text{s}}$ → 평균만 보면 *"고작 2µs 늘었네, 별일 없군!"* 하고 착각합니다!
  - **실제 현장**: 그 1번의 $220\,\mu\text{s}$ 동안 락을 쥔 `L0`가 얼어붙으면, 뒤에서 기다리던 **`L1`, `L2`, `L3` 3개 코어 전체가 동시에 200µs씩 멈춰 서서** 수십만 사이클을 헛스핀으로 불태웁니다!
  - 게다가 **로그 스케일(y축 `log`)** 로 CCDF를 그리면, 평범한 구간(0.5~1.0)이 아니라 **상위 1%(0.01) ~ 0.1%(0.001) 구간의 꼬리가 얼마나 길게 찢어졌는지** 확대경처럼 선명하게 드러납니다 (`scripts/plot_results.py:264-273`).

---

## 1-3. 경험적 CDF ($\hat{F}_M$)와 왜 `wall_hold_ns`를 써야 하는가?

실제 컴퓨터가 돌 때 진짜 이론 분포 $F(w)$는 아무도 모릅니다. 그래서 우리 Control Plane은 `SampleRing`에 최근 모인 $M = 128$개의 실측 표본 $\{w_1, w_2, \dots, w_M\}$으로 **경험적 CDF (Empirical CDF)** 를 만듭니다:

$$\hat{F}_M(\tau) = \frac{1}{M} \sum_{i=1}^{M} \mathbf{1}(w_i \le \tau)$$

> **통계학 핵심 주의점 — 우측 절단 편향 (Right-Censoring Bias) 방지!**  
> 왜 `SampleRing`에 대기자의 `wait_ns`가 아니라 **락 보유자의 `wall_hold_ns`** 를 넣을까요?
> - 만약 대기자 입장에서 *"내가 스핀하다가 $\tau$에서 파킹했어"* 하고 자기 대기시간을 기록하면, 파킹 때문에 기록값이 내 정책 $\tau$에 오염됩니다(내생성, Endogeneity).
> - 반면 **락 보유자가 락을 쥐고 있던 실제 시간 `wall_hold_ns`** 는 대기자 락 정책과 100% 독립적인 순수 외부 환경(CS 길이 + IRQ 침탈 시간)이므로, 편향 없는 깨끗한 분포 $\hat{F}_M$을 얻을 수 있습니다!

---

# 2강. 스키 렌탈 문제와 자연상수 $e$ — 경쟁비 $2$ vs $\frac{e}{e-1} \approx 1.582$ 완전 유도

컴퓨터공학에서 **"스핀할까, 파킹(잠들기)할까?"** 는 유명한 온라인 알고리즘 고전인 **스키 렌탈 문제 (Ski Rental Problem)** 와 수학적으로 **100% 동형(Isomorphic)** 입니다!

## 2-1. 스키 렌탈 문제 ↔ 락 Spin-vs-Park 완벽 1:1 매핑

| 스키 렌탈 문제 | 우리 락 (Spin-then-Park) | 기호 |
| :--- | :--- | :---: |
| 스키를 하루 빌리는 대여료 (`1원/일`) | 1µs 동안 CPU를 태우며 **스핀(Spin)** 하는 비용 | $1$ / µs |
| 스키를 아예 사버리는 구매 비용 (`B원`) | 잠들고 깨어나는 **파킹(Park: `futex_wait` + `futex_wake` + 문맥전환)** 1회 고정 비용 | $C_{\text{park}}$ (우리 VM $\approx 18\,\mu\text{s}$) |
| 내가 올겨울 스키를 총 며칠 탈지 모름 (미지수) | 락 보유자가 앞으로 몇 µs 뒤에 락을 풀어줄지 모름 (미지수) | $W$ |
| *"며칠 빌려 타다가 안 끝나면 사버릴까?"* | *"몇 µs 스핀하다가 안 풀리면 파킹할까?"* | 임계값 $\tau$ |

---

## 2-2. 결정론적(Deterministic) 전략: 왜 "$\tau = C_{\text{park}}$"가 최선이고 경쟁비가 딱 $2$인가?

먼저 **미래를 전부 아는 신(Offline Optimal, OPT)** 이라면 얼마를 낼까요?
- $W \le C_{\text{park}}$이면 그냥 끝까지 빌려 탐(스핀) → 비용 $W$.
- $W > C_{\text{park}}$이면 첫날 바로 사버림(즉시 파킹) → 비용 $C_{\text{park}}$.
- 즉, **신의 최소 비용**:
  $$\mathrm{OPT}(W) = \min(W, C_{\text{park}})$$

이제 미래를 모르는 **온라인 알고리즘(임계값 $\tau$ 고정)** 의 비용을 봅시다:
$$\mathrm{ALG}_\tau(W) = \begin{cases} W & (W \le \tau) \\ \tau + C_{\text{park}} & (W > \tau) \end{cases}$$

**경쟁비(Competitive Ratio)** 는 *"최악의 $W$가 닥쳤을 때, 신(OPT)에 비해 최대 몇 배까지 손해 보는가?"* 입니다:
$$r(\tau) = \sup_{W > 0} \frac{\mathrm{ALG}_\tau(W)}{\mathrm{OPT}(W)}$$

최악의 순간은 **내가 딱 파킹하기로 결심한 바로 다음 찰나($W = \tau + \epsilon$)** 에 락이 풀려버리는 억울한 순간입니다!
- **경우 1 ($\tau \le C_{\text{park}}$)**: $W = \tau + \epsilon$일 때 $\mathrm{OPT} = \tau$, $\mathrm{ALG} = \tau + C_{\text{park}}$ → 비율 $= 1 + \frac{C_{\text{park}}}{\tau}$ (작아지려면 $\tau$를 최대한 키워야 함 → $\tau = C_{\text{park}}$에서 $2$!).
- **경우 2 ($\tau > C_{\text{park}}$)**: $W = \tau + \epsilon$일 때 $\mathrm{OPT} = C_{\text{park}}$, $\mathrm{ALG} = \tau + C_{\text{park}}$ → 비율 $= 1 + \frac{\tau}{C_{\text{park}}}$ (작아지려면 $\tau$를 최대한 줄여야 함 → $\tau = C_{\text{park}}$에서 $2$!).

**결론 (Karlin et al. 1988)**:
> 고정된 숫자 $\tau$를 쓰는 모든 결정론적 전략 중 최선은 **$\tau = C_{\text{park}}$** (파킹 비용만큼 스핀하고 파킹!), 그때의 최악 경쟁비는 정확히 **$2$** 입니다! (아무리 억울해도 신의 2배를 넘지 않음!)

---

## 2-3. 무작위(Randomized) 전략과 자연상수 $e$의 등장! — 왜 $\frac{e}{e-1} \approx 1.582$인가?

*"결정론적으론 2배가 한계라는데, 만약 내가 임계값 $\tau$를 주사위 굴려서 **랜덤**으로 뽑으면 어떨까?"*  
상대방(적, Adversary)이 내 $\tau$를 정확히 예측해서 딱 $\tau + \epsilon$에 락을 풀 수 없게 만드는 겁니다!

여기서 공학수학의 백미인 **자연상수 $e \approx 2.71828$** 가 **미분방정식**을 통해 필연적으로 튀어나옵니다! 한 줄씩 따라가 봅시다.

### [Step 1] 문제 세팅
- 임계값 $\tau$를 구간 $[0, C]$ (편의상 $C = C_{\text{park}}$) 위에서 확률밀도함수 $p(\tau)$ (누적분포 $P(w) = \int_0^w p(\tau)\,d\tau$, $P(0)=0, P(C)=1$)로 뽑습니다.
- 실제 대기시간이 $W \in (0, C]$일 때, 내 **기대 비용**은:
  - 내가 뽑은 $\tau < W$이면: 스핀하다가 파킹 → 비용 $\tau + C$
  - 내가 뽑은 $\tau \ge W$이면: 스핀 중 성공 → 비용 $W$
  $$\mathbb{E}[\mathrm{ALG}(W)] = \int_0^W (\tau + C)\,p(\tau)\,d\tau + W \int_W^C p(\tau)\,d\tau$$
  *(참고: $W > C$일 때는 어떤 $\tau \in [0, C]$를 뽑아도 무조건 파킹하므로 $\mathbb{E}[\mathrm{ALG}(W)] = \mathbb{E}[\tau] + C$로 상수입니다.)*

### [Step 2] 최악의 비율 $r$을 최소화하는 등가 원리 (Indifference Principle)
게임이론(미니맥스 정리)에 의해, 최적이 되려면 적이 어떤 $W \in (0, C]$를 고르더라도 **기대 비용 / OPT(W) 비율이 똑같이 $r$** 이 되도록 만들어야 합니다:
$$\int_0^W (\tau + C)\,p(\tau)\,d\tau + W\bigl(1 - P(W)\bigr) = r \cdot W$$

### [Step 3] 양변을 $W$로 미분 → 1계 선형 상미분방정식(ODE) 탄생!
라이프니츠 미분 법칙($\frac{d}{dW}\int_0^W g(\tau)d\tau = g(W)$)과 곱의 미분법을 적용합니다:
$$(W + C)\,p(W) + \bigl(1 - P(W)\bigr) - W\,p(W) = r$$
$W\,p(W)$와 $-W\,p(W)$가 마법처럼 상쇄됩니다!! 남는 식은:
$$C\,p(W) - P(W) = r - 1$$
$p(W) = P'(W)$이므로 정리하면 교과서에서 보던 **1계 선형 미분방정식**입니다:
$$P'(W) - \frac{1}{C}\,P(W) = \frac{r - 1}{C}$$

### [Step 4] 적분인자 $e^{-W/C}$로 풀기 → 자연상수 $e$ 출현!
양변에 적분인자 $e^{-W/C}$를 곱합니다:
$$\frac{d}{dW}\Bigl(e^{-W/C}\,P(W)\Bigr) = \frac{r - 1}{C}\,e^{-W/C}$$
양변을 $0$부터 $W$까지 적분합니다 ($P(0) = 0$):
$$e^{-W/C}\,P(W) = \Bigl[-(r - 1)\,e^{-\tau/C}\Bigr]_0^W = (r - 1)\bigl(1 - e^{-W/C}\bigr)$$
양변에 $e^{W/C}$를 곱하면 누적분포 $P(W)$ 완성:
$$P(W) = (r - 1)\bigl(e^{W/C} - 1\bigr)$$

### [Step 5] 경계조건 $P(C) = 1$ 대입 → 전설의 공식 $\frac{e}{e-1}$ 완성!
$$P(C) = (r - 1)(e^1 - 1) = 1 \implies r - 1 = \frac{1}{e - 1}$$
$$\therefore \quad r = 1 + \frac{1}{e - 1} = \frac{e}{e - 1} \approx \mathbf{1.5819767\dots}$$
그리고 그때의 최적 확률밀도함수 $p(\tau) = P'(\tau)$는:
$$p(\tau) = \frac{1}{C(e - 1)}\,e^{\tau / C} \qquad (0 \le \tau \le C)$$

> **직관적 해석 (왜 지수함수 $e^{\tau/C}$로 갈수록 커지는가?)**:  
> - $\tau = 0$ 근처(너무 빨리 파킹)는 적게 뽑고, $\tau = C$ 근처로 갈수록 $e^{\tau/C}$ 비율로 더 자주 뽑습니다!
> - **그리고 이것이 우리 연구와 어떻게 연결되는가?**
>   - 스키 렌탈($2$ 또는 $\frac{e}{e-1} \approx 1.582$)은 **"앞으로 락 보유시간 $W$가 어떻게 나올지 전혀 모른다(최악의 적이 공격한다)"** 는 가정 하의 **분포-무지(Distribution-Free) 하한**입니다!
>   - **우리 연구(`irqware`)의 핵심 통찰**: *"실제 OS 커널에서는 우리가 눈을 감고 주사위를 굴릴 필요가 없다! `SampleRing`으로 분포 $\hat{F}(w)$를 알고, eBPF `mmap`으로 CPU 0에 지금 IRQ가 터졌는지 **실시간으로 훔쳐볼 수 있다!**"*
>   - 분포와 실시간 커널 상태를 알면, 경쟁비 $2$나 $1.582$라는 비관적 한계를 깨고 **기대 비용 자체를 최소화하는 베이즈 최적(Bayes-Optimal) $\tau^*$** 로 진입할 수 있습니다!

---

# 3강. 우리 락의 수학 ① — 베이즈 기대 손실 $L(\tau)$ · 위험률 · $O(M \log M)$ 정확해 증명

이제 "분포 $F(w)$를 안다"고 할 때, 어떤 $\tau^*$가 수학적으로 완벽한 최적해인지 유도합니다.

## 3-1. 기대 손실 함수 $L(\tau)$와 미분(위험률 조건)

락 보유시간 $W$의 분포가 $F(w)$일 때, 스핀 예산 $\tau$를 썼을 때의 **기대 대기/손실 비용 $L(\tau)$** 는:
$$L(\tau) = \mathbb{E}[\mathrm{Cost}(W; \tau)] = \underbrace{\int_0^\tau w\,dF(w)}_{\text{스핀 중 획득 성공 시 비용}} + \underbrace{(\tau + C_{\text{park}})\bigl(1 - F(\tau)\bigr)}_{\text{스핀 실패 후 파킹 시 비용}}$$

### [보너스 유도] 미분해서 최솟값 조건 찾기 → 위험률(Hazard Rate) $h(\tau)$!
첫째 항을 부분적분하면($u = w, dv = dF(w)$ 대신 $S(w) = 1 - F(w)$ 활용):
$$\int_0^\tau w\,f(w)\,dw = \Bigl[-w(1 - F(w))\Bigr]_0^\tau + \int_0^\tau (1 - F(w))\,dw = -\tau(1 - F(\tau)) + \int_0^\tau (1 - F(w))\,dw$$
이걸 원래 $L(\tau)$ 식에 대입하면 $\tau(1 - F(\tau))$가 기막히게 소거됩니다!
$$L(\tau) = \int_0^\tau \bigl(1 - F(w)\bigr)\,dw + C_{\text{park}}\bigl(1 - F(\tau)\bigr)$$
이제 $\tau$에 대해 미분해서 $0$으로 놓습니다:
$$L'(\tau) = \bigl(1 - F(\tau)\bigr) - C_{\text{park}}\,f(\tau) = 0$$
$$\iff \underbrace{\frac{f(\tau)}{1 - F(\tau)}}_{\text{위험률 (Hazard Rate) } h(\tau)} = \frac{1}{C_{\text{park}}}$$

> **소름 돋는 물리적 직관 (발표 때 쓰면 교수님 눈 반짝임!)**:
> - **위험률 $h(\tau) = \frac{f(\tau)}{1 - F(\tau)}$** 는 *"지금까지 $\tau$µs 동안 락이 안 풀렸을 때, **바로 다음 1µs 안에 락이 풀릴 조건부 확률률**"* 입니다!
> - 만약 $h(\tau) > \frac{1}{C_{\text{park}}}$이면 $L'(\tau) < 0$ → **조금 더 스핀하는 게 이득!**
> - 만약 $h(\tau) < \frac{1}{C_{\text{park}}}$이면 $L'(\tau) > 0$ → **더 기다릴수록 손해, 당장 파킹!**
> - **왜 지수분포(무기억성)가 아닌 실제 이봉분포(CS + IRQ)에서 우리 락이 빛나는가?**
>   - 지수분포($f(w) = \lambda e^{-\lambda w}$)는 위험률 $h(\tau) = \lambda$가 상수라서, $\tau^* = 0$ 또는 $\tau^* = \infty$ 극단만 나옵니다.
>   - 반면 우리 실험의 `wall_hold`는 **20µs 근처에 봉우리 1개(정상 CS)** + **200µs 근처에 봉우리 1개(IRQ 침탈)** 가 있는 **이봉 분포(Bimodal Distribution)** 입니다!
>   - $\tau \approx 20\,\mu\text{s}$까지는 $h(\tau)$가 엄청 높아서 스핀이 이득이지만, $22\,\mu\text{s}$를 딱 넘는 순간 $h(\tau)$가 $0$ 가까이 뚝 떨어지므로 **정확히 정상 CS 봉우리 끝자락에서 파킹하는 $\tau^*$가 탄생**합니다!

---

## 3-2. 왜 `irqware_c`의 $O(M \log M)$ 알고리즘이 **연속 구간 $[0, \infty)$의 전역 정확해**인가?

실제 코드(`src/control_plane.h:123-164`)는 $M = 128$개 표본 $w_1, \dots, w_M$에 대해 경험적 손실을 최소화합니다:
$$\hat{L}_M(\tau) = \frac{1}{M}\sum_{w_i \le \tau} w_i + (\tau + C_{\text{park}})\bigl(1 - \hat{F}_M(\tau)\bigr)$$
양변에 $M$을 곱해 정수 나눗셈·부동소수점 오차를 완전히 없애면 (`__uint128_t` 사용):
$$M \cdot \hat{L}_M(\tau) = \sum_{i : w_i \le \tau} w_i + (\tau + C_{\text{park}}) \cdot \#\{i : w_i > \tau\}$$

### [정리 증명] 연속 실수 $\tau \in [0, \infty)$ 전체를 뒤질 필요 없이 $\{0, w_{(1)}, \dots, w_{(M)}\}$만 보면 100% 정확하다!
1. 표본을 오름차순 정렬합니다: $0 \le w_{(1)} \le w_{(2)} \le \dots \le w_{(M)}$.
2. 임의의 이웃한 두 점 사이의 반열린 구간 $\tau \in [w_{(k)}, w_{(k+1)})$를 생각해 봅시다.
3. 이 구간 안에서 $\tau$를 조금 키워도, $w_i \le \tau$인 표본의 집합은 **단 1개도 안 바뀝니다!**
   - 즉, $\text{prefix\_sum} = \sum_{i=1}^k w_{(i)}$는 **상수**, 남은 개수 $\text{rem} = M - k$도 **상수**!
4. 따라서 그 구간에서 목적함수 $M \cdot \hat{L}_M(\tau) = \text{prefix\_sum} + (M-k) C_{\text{park}} + (M-k)\,\tau$는 **기울기가 $(M-k) \ge 0$인 단조증가 직선**입니다!
5. 단조증가 직선의 최솟값은 구간 한가운데에 절대 있을 수 없고, **무조건 왼쪽 끝점 $\tau = w_{(k)}$** (또는 $\tau = 0$)에서만 나옵니다! *(중복값 $w_{(k)} = w_{(k+1)}$이 있을 때는 같은 값들을 한꺼번에 `prefix_sum`에 다 더한 뒤 평가해야 함 → 코드 L143-146의 `while (scratch[idx] == tau)` 루프!)*

### [손계산 예시] 숫자 4개로 직접 체감하기!
표본 $M = 4$개가 $w = [18, 20, 22, 220]\,\mu\text{s}$ (정상 3개 + IRQ 폭격 1개), $C_{\text{park}} = 18\,\mu\text{s}$일 때:

| 후보 $\tau$ (µs) | `prefix_sum` ($\le \tau$) | 남은 개수 `rem` ($> \tau$) | $4 \cdot \hat{L}(\tau) = \text{prefix} + (\tau + 18)\cdot \text{rem}$ | 평균 손실 $\hat{L}(\tau)$ |
| :---: | :---: | :---: | :---: | :---: |
| **$0$** (즉시 파킹) | $0$ | $4$ | $0 + (0 + 18) \times 4 = 72$ | $18.0\,\mu\text{s}$ |
| **$18$** | $18$ | $3$ | $18 + (18 + 18) \times 3 = 126$ | $31.5\,\mu\text{s}$ |
| **$20$** | $38$ | $2$ | $38 + (20 + 18) \times 2 = 114$ | $28.5\,\mu\text{s}$ |
| **$22$** | $60$ | $1$ | $60 + (22 + 18) \times 1 = 100$ | $25.0\,\mu\text{s}$ |
| **$220$** (무한 스핀) | $280$ | $0$ | $280 + 0 = 280$ | $70.0\,\mu\text{s}$ |

- 만약 표본이 $w = [5, 5, 6, 220]\,\mu\text{s}$ ($cs = 5\,\mu\text{s}$, 25% IRQ)라면?
  - $\tau = 0$: $4\hat{L} = 72$ ($18.0\,\mu\text{s}$)
  - **$\tau = 6$**: $4\hat{L} = (5+5+6) + (6+18)\times 1 = \mathbf{40}$ (**$10.0\,\mu\text{s}$ 압승!!**)
  - $\tau = 220$: $4\hat{L} = 236$ ($59.0\,\mu\text{s}$)
  → **이산형(`irqware_d`)** 은 격자가 $\{0, 2, 5, 10, 20, 40, 80, 200\}$뿐이라 $6\,\mu\text{s}$를 못 찍고 $5$ 아니면 $10$으로 뭉개지지만, **연속형(`irqware_c`)** 은 정확히 **$6\,\mu\text{s}$** 를 핀포인트로 맞힙니다!

### [코드의 평탄 구간 연장 규칙 (`src/control_plane.h:160-162`)]
```cpp
if (best_rem == 0 && best_tau < cpark_ns) {
    best_tau = cpark_ns;
}
```
- **수학적 이유**: `cs_us = 5µs`, IRQ 0%일 때 128개 표본이 전부 $5.2 \sim 6.2\,\mu\text{s}$입니다. 그러면 $\tau = 6.2\,\mu\text{s}$에서 `rem = 0`이 되어 $\tau \in [6.2, 18]\,\mu\text{s}$ 구간 전체의 기울기가 **정확히 $0$ (완전 평탄!)** 입니다.
- 단일 CS 손실은 $6.2$나 $18$이나 똑같지만, 4스레드가 줄 서면 $2 \times 5.5 = 11\,\mu\text{s}$ 기다릴 일이 흔하므로 $6.2\,\mu\text{s}$에서 자면 오히려 $18\,\mu\text{s}$ 파킹비를 내고 손해를 봅니다.
- 그래서 **"꼬리가 0개(`best_rem == 0`)이고 $C_{\text{park}}$보다 짧을 때만"** 수학적으로 동률인 평탄 구간을 $C_{\text{park}}$까지 안전하게 늘려 헛잠을 방지합니다!

---

# 4강. 우리 락의 수학 ② — 복합 포아송 · MGF($e^{tx}$) · 왜 $\mathbb{E}[D^2]$ (2차 모멘트)인가?

Exp 1 (*"평균 IRQ 점유율은 똑같은데 왜 버스트에서 P99와 분산이 폭발하는가?"*) 의 공학수학 증명입니다!

## 4-1. 락 보유시간의 확률과정 모델 (복합 포아송 과정)

CPU 0에서 `L0`가 락을 쥐고 임계영역(CS)을 도는 순수 CPU 시간을 상수 $c$ (`cs_us`)라 합시다.
- 그 $c$ 시간 동안 CPU 0에 도착하는 SoftIRQ 횟수 $N$은 도착률 $\lambda$ (1µs당 횟수)인 **포아송 분포**를 따릅니다:
  $$N \sim \mathrm{Poisson}(\lambda c), \qquad \mathbb{P}(N = n) = \frac{e^{-\lambda c}(\lambda c)^n}{n!}$$
- $i$번째 SoftIRQ의 지속시간을 $D_i$ (서로 독립이고 같은 분포 $D$를 따름)라 하면, 실제 벽시계 락 보유시간은:
  $$W_{\text{hold}} = c + S, \qquad S = \sum_{i=1}^{N} D_i \quad (\text{Stolen Time = 복합 포아송 합!})$$

---

## 4-2. 적률생성함수(MGF)로 평균과 분산 유도하기 — 자연상수 $e$의 두 번째 등장!

**적률생성함수(MGF, Moment Generating Function)** 는 $M_X(t) = \mathbb{E}[e^{tX}]$로 정의됩니다.  
왜 하필 $e^{tX}$일까요? 지수함수의 **테일러 급수(Taylor Series)** 때문입니다!
$$e^{tX} = 1 + t X + \frac{t^2}{2!} X^2 + \frac{t^3}{3!} X^3 + \dots \implies M_X(t) = 1 + t\,\mathbb{E}[X] + \frac{t^2}{2!}\,\mathbb{E}[X^2] + \frac{t^3}{3!}\,\mathbb{E}[X^3] + \dots$$
즉, **$M_X(t)$를 $k$번 미분해서 $t = 0$을 넣으면 $k$차 모멘트 $\mathbb{E}[X^k]$가 자동으로 튀어나오는 만능 자판기**입니다!

이제 $S = \sum_{i=1}^N D_i$의 MGF를 유도해 봅시다 (조건부 기댓값의 법칙 사용):
$$M_S(t) = \mathbb{E}\bigl[e^{tS}\bigr] = \sum_{n=0}^{\infty} \mathbb{P}(N = n) \cdot \mathbb{E}\!\left[e^{t(D_1 + \dots + D_n)}\right]$$
$D_i$들이 서로 독립이므로 곱으로 쪼개집니다: $\mathbb{E}[e^{t(D_1+\dots+D_n)}] = \bigl(M_D(t)\bigr)^n$.
$$M_S(t) = \sum_{n=0}^{\infty} \frac{e^{-\lambda c}(\lambda c)^n}{n!} \bigl(M_D(t)\bigr)^n = e^{-\lambda c} \underbrace{\sum_{n=0}^{\infty} \frac{\bigl(\lambda c\,M_D(t)\bigr)^n}{n!}}_{= \,\exp(\lambda c\,M_D(t))}$$
$$\therefore \quad M_S(t) = \exp\!\Bigl(\lambda c \bigl(M_D(t) - 1\bigr)\Bigr)$$

여기에 자연로그 $\ln$을 씌운 것이 **누적률 생성함수(CGF, Cumulant Generating Function)** $\Psi_S(t)$입니다 ($e$가 벗겨져 미분이 초간단해짐!):
$$\Psi_S(t) = \ln M_S(t) = \lambda c \bigl(M_D(t) - 1\bigr)$$

CGF의 마법 성질: **$\Psi_S'(0) = \text{평균}$, $\Psi_S''(0) = \text{분산}$, $\Psi_S'''(0) = \text{3차 중심적률(왜도)}$!**
1. **1번 미분 ($t=0$) → 평균 침탈 시간 (평균 IRQ 부하)**:
   $$\mathbb{E}[S] = \Psi_S'(0) = \lambda c \, M_D'(0) = \lambda c \, \mathbb{E}[D]$$
2. **2번 미분 ($t=0$) → 보유시간의 분산 (Exp 1의 핵심 공식!)**:
   $$\mathrm{Var}(W_{\text{hold}}) = \mathrm{Var}(S) = \Psi_S''(0) = \lambda c \, M_D''(0) = \mathbf{\lambda \cdot c \cdot \mathbb{E}[D^2]}$$
   *(주의: $\mathrm{Var}(D)$가 아니라 원점 2차 모멘트 **$\mathbb{E}[D^2] = (\mathbb{E}[D])^2 + \mathrm{Var}(D)$** 입니다!)*

---

## 4-3. Exp 1 숫자 대입 증명 & 왜 RMS($\sqrt{\mathbb{E}[D^2]}$)를 쓰는가?

- **Exp 1 조건 (`scripts/run_sweeps.py`)**: 3가지 조건 모두 **평균 초당 패킷 수(PPS) = 150,000 pps 동일!**
  - `Paced`: $K = 15$, $\text{gap} = 100\,\mu\text{s}$ ($\lambda_0$, $D_0$)
  - `Med`: $K = 60$ (**4배**), $\text{gap} = 400\,\mu\text{s}$ (**1/4배** 빈도)
  - `Heavy`: $K = 240$ (**16배**), $\text{gap} = 1600\,\mu\text{s}$ (**1/16배** 빈도)
- **수식에 넣어보면**:
  - **평균 부하 $\lambda \cdot \mathbb{E}[D]$**:
    - `Med`: $\frac{1}{4}\lambda_0 \times 4 D_0 = \mathbf{1\text{배}}$ (평균 점유율 완전 동일!)
    - `Heavy`: $\frac{1}{16}\lambda_0 \times 16 D_0 = \mathbf{1\text{배}}$ (평균 점유율 완전 동일!)
  - **보유시간 분산 $\lambda \cdot c \cdot \mathbb{E}[D^2]$**:
    - `Med`: $\frac{1}{4}\lambda_0 \cdot c \cdot (4 D_0)^2 = \mathbf{4\text{배 폭발!}}$
    - `Heavy`: $\frac{1}{16}\lambda_0 \cdot c \cdot (16 D_0)^2 = \mathbf{16\text{배 대폭발!}}$

### 왜 코드에서 단순 평균 `mean_D` 대신 `rms_D = sqrt(E[D^2])`를 쓰는가?
코시-슈바르츠(또는 분산 비음수) 부등식에 의해 항상 다음이 성립합니다:
$$\mathrm{RMS}(D) = \sqrt{\mathbb{E}[D^2]} = \sqrt{\bigl(\mathbb{E}[D]\bigr)^2 + \mathrm{Var}(D)} \;\ge\; \mathbb{E}[D]$$
- 만약 10ms 창 안에 `5µs`짜리 소형 IRQ 9개 + `100µs`짜리 대형 버스트 1개가 섞여 들어오면:
  - 단순 평균 $\mathbb{E}[D] = \frac{45 + 100}{10} = \mathbf{14.5\,\mu\text{s}}$ ($< C_{\text{park}} = 18\,\mu\text{s}$ → *"괜찮네, 스핀해!"* 하고 **속아버림!**)
  - **RMS** $\sqrt{\mathbb{E}[D^2]} = \sqrt{\frac{9\times 25 + 10000}{10}} = \mathbf{32.0\,\mu\text{s}}$ ($> C_{\text{park}} = 18\,\mu\text{s}$ → **"위험한 버스트가 섞여있다!" 즉시 탐지!**)

### 커널 eBPF 정수 스케일링 기법 (`bpf/irq_mon.bpf.c:180-181`)
리눅스 eBPF 커널 코드 안에서는 `float`/`double` 연산이 금지되어 있습니다.
```c
exp_u64 d_01us = dur_ns / 100ULL;            // 0.1 us 단위로 변환
st->softirq_sum_sq_us += (d_01us * d_01us) / 100ULL;  // (0.1us)^2 / 100 = 1 us^2 단위!
```
- `dur_ns / 1000`을 바로 제곱하면 `1.9µs`가 `1µs`로 버려져 오차가 크고, `dur_ns`를 그대로 제곱하면 `uint64_t` 오버플로우 위험이 있습니다.
- `0.1µs` 단위로 먼저 제곱한 뒤 100으로 나누면 **오버플로우 0 + 소수 첫째 자리 정밀도 보존**이라는 깔끔한 공학적 트릭이 됩니다!

---

# 5강. 우리 락의 수학 ③ — EWMA 반감기 · 실시간 잔여시간 차감 · MRL(평균잔여수명)

## 5-1. Control Plane의 EWMA 스무딩과 지수 감쇠 ($e$의 세 번째 등장!)

`irqware_c`의 Control Plane(`src/control_plane.h:356-382`)은 10ms마다 측정된 `sample_rms`를 직전 값과 섞는 **지수이동평균(EWMA, Exponentially Weighted Moving Average)** 을 씁니다 ($\alpha = 0.5$):

$$\hat{D}_t = \begin{cases} \alpha\,D_t + (1 - \alpha)\,\hat{D}_{t-1} & (\text{이번 10ms 창에 IRQ 발생}) \\ (1 - \alpha)\,\hat{D}_{t-1} & (\text{이번 10ms 창에 IRQ 0건 — v5 A-1 감쇠!}) \end{cases}$$

이 점화식을 전개해 보면 과거 $k$창 전 값의 가중치는 $(1-\alpha)^k$로 줄어듭니다.  
창 간격이 $\Delta t = 10\,\text{ms}$이고 경과 시간 $t = k \Delta t$라 하면:
$$(1 - \alpha)^k = e^{k \ln(1-\alpha)} = e^{-t / \tau_{\text{decay}}}, \qquad \tau_{\text{decay}} = \frac{\Delta t}{-\ln(1 - \alpha)}$$
- $\alpha = 0.5$일 때:
  - **반감기 (Half-life)**: 정확히 **$10\,\text{ms}$** (1창 지날 때마다 절반!)
  - **시정수 (Time Constant $\tau_{\text{decay}}$)**: $\frac{10\,\text{ms}}{\ln 2} \approx \mathbf{14.43\,\text{ms}}$ (원래 크기의 $1/e \approx 36.8\%$로 줄어드는 시간!)
- **Exp 4 (`Heavy → 0%` 급전환)에서의 수학적 거동**:
  - `200µs` 버스트가 뚝 끊기면: $200 \xrightarrow{10\text{ms}} 100 \xrightarrow{20\text{ms}} 50 \xrightarrow{30\text{ms}} 25 \xrightarrow{40\text{ms}} \mathbf{12.5\,\mu\text{s}}$ ($< C_{\text{park}} = 18\,\mu\text{s}$ 돌파!) → **불과 40ms 만에 파킹 모드에서 고속 스핀 모드로 자동 복귀!**
  - `< 0.5µs`가 되면 `0.0`으로 클램프(약 90ms 만에 완전 0).
  - 반대로 버스트 사이에 우연히 10ms 빈 창이 1개 끼어도 $200 \to 100\,\mu\text{s}$로 유지되므로 널뛰기(Chattering)가 전혀 없습니다!

---

## 5-2. Data Plane의 실시간 잔여 IRQ 시간 차감 (`irqware_c`, `src/control_plane.h:184-227`)

대기자 스레드가 `owner_cpu`에 현재 IRQ가 진행 중(`in_irq_mask != 0`)임을 발견했을 때 수행하는 **실시간 조건부 추정**입니다:

1. **경과 시간 측정**: $e = t_{\text{now}} - t_{\text{start}}$ (단, $e > 5\,\text{ms}$이면 VM 호스트 일시 정지 스파이크로 간주하여 $e = 0$).
2. **잔여 IRQ 시간 추정 (Heavy-Tail 가드 포함)**:
   $$\hat{R}(e) = \begin{cases} \hat{D}_{\text{exp}} - e & (e < \hat{D}_{\text{exp}}) \\ \dfrac{\hat{D}_{\text{exp}}}{2} & (e \ge \hat{D}_{\text{exp}}) \end{cases}$$
   - **왜 $e \ge \hat{D}_{\text{exp}}$일 때 $0$이 아니라 $\hat{D}_{\text{exp}}/2$인가?**:
     예상($30\,\mu\text{s}$)을 이미 넘겨서도 안 끝난 IRQ는 **"금방 끝날 놈"이 아니라 "악성 꼬리(Heavy-Tail) 대형 버스트"** 일 확률이 높습니다! $0$으로 놓으면 *"이제 다 끝났겠지"* 하고 무한 스핀에 빠지므로, $\hat{D}_{\text{exp}}/2$ 안전망을 걸어 계속 경계합니다.
3. **총 잔여 대기시간 추정 및 의사결정**:
   $$\hat{W}_{\text{tot}} = \hat{R}(e) + \frac{\tau_{\text{base}}}{2}$$
   *(IRQ가 끝나더라도 락 보유자가 남은 임계영역의 평균 절반 $\approx \tau_{\text{base}}/2$를 더 돌아야 락이 풀림!)*
   - **Case 1**: $\hat{R}(e) \ge C_{\text{park}}$ 또는 $\hat{W}_{\text{tot}} \ge C_{\text{park}}$ → **`budget = 0` (즉시 파킹!)**
   - **Case 2**: 둘 다 $< C_{\text{park}}$이고 $\hat{R}(e) > \tau_{\text{base}}$ → **`budget = \hat{R}(e)` (짧은 IRQ는 파킹하면 오히려 손해이므로 끝까지 스핀!)**

---

## 5-3. 심화 이론 (Gate 4 확장 `irqware_mrl`): 평균잔여수명 (MRL, Mean Residual Life)

`irqware_c`의 `exp_irq - e`는 *"IRQ가 대충 비슷한 크기 $\hat{D}_{\text{exp}}$일 것이다"* 라고 가정합니다. 하지만 현실처럼 **혼합 분포(예: 5µs 짧은 IRQ 70% + 120µs 대형 버스트 30%)** 가 섞여 들어오면 어떨까요?

신뢰성 공학(Reliability Engineering)의 **평균잔여수명(MRL)** 정의를 씁니다:
$$m_D(e) = \mathbb{E}[D - e \mid D > e] = \frac{\int_e^\infty \bigl(1 - F_D(x)\bigr)\,dx}{1 - F_D(e)}$$

- **직관적 계산 예시 (생존 편향 / DFR: Decreasing Failure Rate)**:
  - $D \in \{5\,\mu\text{s}\,(70\%),\; 120\,\mu\text{s}\,(30\%)\}$일 때:
  - $e = 0\,\mu\text{s}$ (막 시작): $m_D(0) = 0.7 \times 5 + 0.3 \times 120 = 39.5\,\mu\text{s}$.
  - $e = 10\,\mu\text{s}$ (**10µs가 지나도 아직 안 끝남!**): 5µs짜리들은 이미 100% 끝났으므로, 지금 살아남은 놈은 **100% 확률로 120µs짜리 대형 버스트**!
  - 따라서 $m_D(10) = 120 - 10 = \mathbf{110\,\mu\text{s}}$!! (**시간이 지났는데 오히려 남은 예상 시간이 39.5 → 110µs로 폭증!**)
- 바로 이것을 커널 `irq_dur_ring_map`(최근 64개 개별 $D_k$)에서 조건부 표본 평균으로 직접 계산하는 것이 Gate 4(`irqware_mrl`)의 아이디어입니다:
  $$\hat{m}_D(e) = \frac{\sum_{k : D_k > e} (D_k - e)}{\#\{k : D_k > e\}}$$

---

# 6강. 실험·그래프 통계 완전 정복 — Median/IQR · 파레토 프론티어 · Exp 5 확률분포 4종

발표 그래프(`scripts/plot_results.py`)와 Exp 5(`net/udp_burst_sender.c`)에 쓰인 실전 공학통계 개념입니다.

## 6-1. 왜 평균 ± 표준편차 대신 **중앙값(Median) + IQR(사분위 범위)** 를 쓰나?
(`scripts/plot_results.py:79-85`)
- 시스템 지연시간(특히 P99)과 반복 측정치에는 VMware 호스트 스케줄러 지터 등 **오른쪽으로 튄 이상치(Outlier)** 가 섞일 수 있습니다.
- **평균(Mean)과 표준편차(SD)** 는 5번 중 1번만 튀어도 숫자가 통째로 왜곡되지만, **중앙값(Q50)과 사분위수 범위(IQR = Q75 − Q25)** 는 이상치에 휘둘리지 않는 **강건 통계량(Robust Statistics)** 입니다. (시스템 논문 SOSP/OSDI 표준!)

## 6-2. 파레토 프론티어 (Pareto Frontier, 다목적 최적화)
(`scripts/plot_results.py:88-98`)
- 우리 문제는 단일 지표가 아니라 **두 지표의 상충(Trade-off)** 을 동시에 풀어야 합니다:
  - **목표 1 (X축)**: `Lock ops/s` (중요 스레드 처리량 최대화)
  - **목표 2 (Y축)**: `BG ops/s` (안중요 백그라운드 처리량 최대화)
- **지배(Dominance) 정의**: 어떤 락 $A$가 다른 락 $B$보다 **두 축 모두 크거나 같고, 적어도 한 축에서 엄격히 크면** ($x_A \ge x_B, y_A \ge y_B$, 둘 중 하나 $>$) "$A$가 $B$를 지배한다"고 합니다.
- 누구에게도 지배당하지 않는 점들을 이은 바깥쪽 경계선이 **파레토 프론티어(Pareto Frontier)** 입니다.
  - `ttas`: X축(Lock)은 높지만 Y축(BG) = 0.
  - `mutex`: Y축(BG)은 높지만 X축(Lock)이 무너짐.
  - **`irqware`**: X축과 Y축을 동시에 끌어올려 기존 락들을 지배하고 **파레토 프론티어를 오른쪽 위로 밀어냄!**

## 6-3. Exp 5 비주기 랜덤 인벨롭에 쓰인 확률분포 4종 (`net/udp_burst_sender.c:136-195`)

현실 트래픽(Exp 5)을 재현하기 위해 PRNG(`xorshift64*`)에서 4가지 수학적 분포를 직접 생성했습니다:

1. **균등분포 (Uniform, $U(a, b)$)**: 에피소드 폭($50\sim 450\,\text{ms}$), 피크 위치($u_{\text{peak}} \in [0.18, 0.78]$), ±12% 마이크로 지터 생성.
2. **로그-균등분포 (Log-Uniform)**: 에피소드 피크 패킷 수 $K \in [25, 320]$ 생성:
   $$K = K_{\min} \cdot \exp\!\left(U \cdot \ln\frac{K_{\max}}{K_{\min}}\right) \qquad (U \sim \mathrm{Uniform}(0, 1))$$
   - **왜 그냥 Uniform이 아니라 Log-Uniform인가?**: $[25, 320]$에서 그냥 균등하게 뽑으면 70% 이상이 Heavy 구간($> 150$)에 몰려버립니다. Log-Uniform을 쓰면 **Short($25\sim 60$), Boundary($60\sim 150$), Heavy($150\sim 320$)** 세 구간이 **비율(배수) 기준으로 공평하게 1/3씩** 등장합니다!
3. **절단 지수분포 (Truncated Exponential)**: 에피소드 사이의 조용한 휴지기(Quiet Gap) 생성:
   $$Q = a - \mu \ln\!\Bigl(1 - U\bigl(1 - e^{-(b-a)/\mu}\bigr)\Bigr)$$
   - **역변환 샘플링(Inverse Transform Sampling)**: 균등난수 $U$에 누적분포 역함수 $F^{-1}(U)$를 먹여 **포아송 도착의 무기억성(비주기적 불규칙 도착)** 을 흉내 내되, 실험 시간 안에 너무 길게 안 쉬도록 $[a, b]$로 자른 분포!
4. **비대칭 코사인 인벨롭 (Asymmetric Raised-Cosine)**:
   $$E(u) = \begin{cases} \frac{1}{2}\bigl(1 - \cos(\pi u / u_{\text{peak}})\bigr) & (0 \le u \le u_{\text{peak}}) \\ \frac{1}{2}\bigl(1 + \cos(\pi (u - u_{\text{peak}}) / (1 - u_{\text{peak}}))\bigr) & (u_{\text{peak}} < u \le 1) \end{cases}$$
   - Exp 4의 인위적인 사각파(0→ON→0)와 달리 **연속 미분 가능($C^1$)** 하게 부드럽게 솟았다 가라앉는 현실 버스트 파형! (28% 확률로 쌍봉 리플 변조 추가)

## 6-4. 마이크로 캘리브레이션 통계 (`--calibrate-cpark`)
- CPU 0 ↔ CPU 1 사이에서 `futex_wait` / `futex_wake` 핑퐁을 50,000회 측정 → 왕복 1회(RTT)에는 양방향 파킹/기상이 2번 들어가므로 **편도 비용 $C_{\text{park}} = \mathrm{Median}(\mathrm{RTT}) / 2$** (`src/bench.cpp:528-529`, VMware 실측 $\approx 17.84\,\mu\text{s} \rightarrow 18\,\mu\text{s}$).

---

# 7강. 수식 1장 총정리 치트시트 & 발표 수학 Q&A 방어 6선

## 7-1. 핵심 수식 1장 요약표

| 개념 | 핵심 수식 | 우리 시스템에서의 역할 / 코드 위치 |
| :--- | :--- | :--- |
| **CDF / 꼬리확률** | $F(\tau) = \mathbb{P}(W \le \tau),\; S(\tau) = 1 - F(\tau)$ | 스핀 성공 확률 / 파킹 확률 (`fig1` 로그 꼬리) |
| **스키 렌탈 경쟁비** | 결정론: $r = 2$ ($\tau = C_{\text{park}}$)<br>무작위: $r = \frac{e}{e-1} \approx 1.582$ ($p(\tau) \propto e^{\tau/C}$) | 분포를 모를 때의 고전 이론 한계 (우리 락의 동기!) |
| **베이즈 기대 손실** | $L(\tau) = \int_0^\tau w\,dF(w) + (\tau + C_{\text{park}})(1 - F(\tau))$ | 최적 스핀 예산 $\tau^* = \arg\min_\tau L(\tau)$ 정의 |
| **최적 위험률 조건** | $h(\tau^*) = \dfrac{f(\tau^*)}{1 - F(\tau^*)} = \dfrac{1}{C_{\text{park}}}$ | 다음 1µs에 풀릴 확률률이 $1/C_{\text{park}}$ 미만이면 즉시 파킹 |
| **경험적 $O(M\log M)$ 해** | $M\hat{L}(\tau) = \sum_{w_i \le \tau} w_i + (\tau + C_{\text{park}})(M - k)$ | `compute_exact_continuous_tau_ns()` (`control_plane.h:123`) |
| **복합 포아송 MGF** | $M_S(t) = \exp\bigl(\lambda c (M_D(t) - 1)\bigr)$ | CS 중 끼어드는 SoftIRQ 총 침탈시간의 분포 모델 |
| **Exp 1 분산 공식** | $\mathrm{Var}(W_{\text{hold}}) = \lambda \cdot c \cdot \mathbb{E}[D^2]$ | 평균 부하 $\lambda\mathbb{E}[D]$가 같아도 버스트에서 분산·P99 폭증 증명 |
| **RMS 버스트 척도** | $\mathrm{RMS}(D) = \sqrt{\mathbb{E}[D^2]} = \sqrt{\mathbb{E}[D]^2 + \mathrm{Var}(D)}$ | 평균+분산을 동시에 반영 (`irq_mon.bpf.c:181`, `control_plane.h:335`) |
| **EWMA 반감기** | $\hat{D}_t = 0.5 D_t + 0.5 \hat{D}_{t-1}$, $\tau_{\text{decay}} = \frac{10\text{ms}}{\ln 2} \approx 14.4\text{ms}$ | Exp 4 급전환 40~90ms 내 복귀 + 빈 창 널뛰기 방지 |
| **잔여시간 차감** | $\hat{R}(e) = \hat{D}_{\text{exp}} - e$ (초과 시 $\hat{D}_{\text{exp}}/2$) | `get_continuous_spin_budget()` (`control_plane.h:215`) |
| **평균잔여수명(MRL)** | $m_D(e) = \mathbb{E}[D - e \mid D > e]$ | Gate 4 혼합 트래픽 확장 (`irq_dur_ring_map` 64칸) |

---

## 7-2. 발표 시 수학·통계 관련 예상 질문(Q&A) 6선

1. **Q. 왜 스키 렌탈의 무작위 전략($\frac{e}{e-1} \approx 1.582$)을 안 쓰고 CDF 기반 $\tau^*$를 쓰나요?**  
   → 스키 렌탈은 대기시간 분포를 전혀 모를 때 최악의 적을 상정하는 비관적(Minimax) 전략입니다. 우리 시스템은 `SampleRing`으로 최근 128개 보유시간 분포 $\hat{F}$를 알고 eBPF로 현재 IRQ 여부까지 관측할 수 있으므로, 1.582배의 보수적 손해를 감수할 필요 없이 **기대 손실 $L(\tau)$ 자체를 최소화하는 베이즈 최적해**가 압도적으로 유리합니다.
2. **Q. $M = 128$개 정렬하면 연속 최솟값 $\tau^* \in [0, \infty)$을 진짜 100% 정확히 찾나요? 근사 아닌가요?**  
   → 근사가 아니라 **100% 수학적 전역 정확해**입니다. 정렬된 표본 사이 구간 $[w_{(k)}, w_{(k+1)})$에서는 표본 수가 안 바뀌므로 $M\hat{L}(\tau)$가 기울기 $(M-k) \ge 0$인 단조증가 직선입니다. 따라서 최솟값은 반드시 끝점 $\{0, w_{(1)}, \dots, w_{(M)}\}$ 중 하나에만 존재하며, $O(M\log M)$으로 0.377µs 만에 정확히 찾습니다.
3. **Q. Exp 1에서 왜 평균 IRQ 점유율(%)이 똑같은데 P99와 분산이 16배나 뛰나요?**  
   → 복합 포아송 과정의 MGF($\Psi_S(t) = \lambda c(M_D(t)-1)$)를 두 번 미분하면 $\mathrm{Var}(W_{\text{hold}}) = \lambda c\,\mathbb{E}[D^2]$가 됩니다. 버스트 크기 $D$를 $k$배 키우고 빈도 $\lambda$를 $1/k$배 줄이면 평균 부하 $\lambda\mathbb{E}[D]$는 그대로지만, **분산은 $D^2$ 때문에 $k$배로 폭발**합니다. 그래서 단순 평균이 아니라 eBPF에서 `softirq_sum_sq_us`($\mathbb{E}[D^2]$)를 직접 재야 합니다.
4. **Q. `irqware_c`에서 이미 예상시간 `exp_irq`를 넘겨버렸을 때 왜 잔여시간을 `0`이 아니라 `exp_irq / 2`로 잡나요?**  
   → 꼬리가 두꺼운(Heavy-tail) 분포에서는 예상 시간을 이미 넘겨서 살아남은 IRQ일수록 금방 끝나는 게 아니라 초대형 버스트일 확률이 높습니다. `0`으로 두면 섣불리 무한 스핀으로 돌아가므로 `exp_irq / 2`라는 보수적 하한으로 꼬리 리스크를 방어합니다.
5. **Q. 왜 `EWMA` 감쇠 상수로 $\alpha = 0.5$를 쓰고, 0건 창에서도 절반씩 줄이나요?**  
   → $\alpha = 0.5$는 10ms 창 기준 반감기 10ms(시정수 14.4ms)입니다. 0건 창에서 그대로 두면 버스트가 꺼져도 옛날 값에 영구 고착되고, 바로 0으로 리셋하면 버스트 사이 빈 창 1개마다 널뛰기를 합니다. 절반씩 감쇠시키면 빈 창 1개는 버티면서 트래픽이 진짜 끊기면 40~90ms 안에 깔끔히 회복됩니다.
6. **Q. 왜 `SampleRing` 표본으로 대기자 대기시간(`wait_ns`)이 아니라 보유자 보유시간(`wall_hold_ns`)을 쓰나요?**  
   → `wait_ns`는 내가 선택한 스핀/파킹 정책에 의해 스스로 잘리거나 변하는 내생 변수(우측 절단 편향)입니다. 반면 보유자의 `wall_hold_ns`는 락 정책과 무관한 순수 외부 환경(CS + IRQ)을 측정하므로 편향 없는 경험적 CDF $\hat{F}$를 추정할 수 있습니다.
