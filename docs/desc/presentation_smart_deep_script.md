# 발표 실전 심화 대본 (`irqware_p` 핵심 해부 + 통제 vs 인벨롭 비교 · 수식 · 최소 코드)

> **위치**: `docs/desc/presentation_smart_deep_script.md`  
> **용도**: 앞선 초압축본([presentation_compact_script.md](./presentation_compact_script.md))보다 **한 단계만 더 깊이 있게**, 발표자 본인이 원리를 완벽히 이해한 상태에서 **"제대로 수리 모델링하고 검증했다"는 인상**을 주도록 구성한 발표 대본 + 슬라이드용 핵심 식 + 최소 발췌 코드입니다.

---

# PART 1. 우리 락 설계 (`irqware_d → c → p`, 특히 `p` 완전 이해)

## 1-1. 슬라이드에 박아놓을 핵심 수식 세트

### [공통 기반] 10 ms 주기 경험적 CDF & 기대 손실 최소화
CPU 4의 Control Plane은 10 ms마다 `SampleRing`의 최근 $M=128$개 락 보유시간(`wall_hold_ns`) $\{w_1, \dots, w_M\}$으로 경험적 CDF를 만들고, 스핀-파킹 기대 손실 $L(\tau)$를 최소화하는 기준 예산 $\tau^*$를 구합니다.

$$\hat{F}_M(\tau) = \frac{1}{M}\sum_{i=1}^{M}\mathbf{1}(w_i \le \tau)$$

$$L(\tau) = \mathbb{E}[\mathrm{Cost}(W;\tau)] = \underbrace{\int_0^\tau w\,dF(w)}_{\text{스핀 중 획득 성공 시 비용}} + \underbrace{(\tau + C_{\text{park}})\bigl(1 - F(\tau)\bigr)}_{\text{스핀 실패 후 파킹 시 비용}}, \qquad \tau^* = \arg\min_{\tau}\,\hat{L}_M(\tau)$$

### [`irqware_p` 핵심 식] 무차원 물리량 "IRQ 부하 $P(t)$" & 2단계 제어 법칙

1. **유효 파도 크기(길이-가중 평균)** — 랜덤 시점에 IRQ에 걸렸을 때 실제로 마주치는 기대 크기:
   $$D_{\text{eff}}(t) = \frac{\sum D_k^2}{\sum D_k} = \frac{\mathbb{E}[D^2]}{\mathbb{E}[D]}$$
2. **무차원 충격 강도 $S(t)$ & 순시 IRQ 부하 $\Pi_{\text{inst}}(t)$** — $\mathbb{E}[D]$가 약분되며 2차 모멘트 분산 공식과 하나로 통일:
   $$S(t) = \frac{D_{\text{eff}}(t)}{C_{\text{park}}}, \qquad \Pi_{\text{inst}}(t) = \rho(t)\cdot S(t) = \bigl(\lambda\,\mathbb{E}[D]\bigr)\cdot\frac{\mathbb{E}[D^2]}{\mathbb{E}[D]\,C_{\text{park}}} = \frac{\lambda(t)\,\mathbb{E}[D^2](t)}{C_{\text{park}}}$$
3. **비대칭 포락선 추종기 (Attack/Release Follower)** — 폭풍 시작은 빠르게($\alpha_{\uparrow}=0.70$), 종료는 안정적으로($\alpha_{\downarrow}=0.35$):
   $$P(t) = \alpha\, \Pi_{\text{inst}}(t) + (1 - \alpha)\, P(t - \Delta t), \qquad \alpha = \begin{cases} 0.70 & (\Pi_{\text{inst}} \ge P:\;\text{Attack}) \\ 0.35 & (\Pi_{\text{inst}} < P:\;\text{Release}) \end{cases}$$
4. **2단계 스핀 예산 제어**:
   - **평시 (`in_irq == 0`) 선제 감쇠**: $\;\tau_{\text{normal}}^{(p)} = \dfrac{\tau^*}{1 + \kappa\,P(t)}$ $\;(\kappa = 2.0,\; P=0 \Rightarrow \tau_{\text{normal}}^{(p)} = \tau^*)$
   - **IRQ 중 (`in_irq != 0`) 이중 경로**:
     - 고부하/고강도 ($P \ge P_{\text{crit}}$ 또는 $S + \frac{\tau_{\text{normal}}}{2 C_{\text{park}}} \ge 1$) $\implies$ **시계 호출 0회, `0.55 ns` 즉시 파킹 (`budget = 0`)**
     - 혼합 구간 $\implies$ eBPF `irq_dur_ring_map`(64칸)에서 미리 구한 **4-bin 경과시간 표** `age_budget[bin]` 조회

---

## 1-2. 나도 100% 이해하는 `irqware_p` 핵심 논리 (왜 `d`, `c`에서 `p`로 진화했나?)

- **`d` (Discrete)의 한계**: 8개 고정 격자($\{0, 2, 5, 10, 20, 40, 80, 200\}\,\mu\text{s}$)와 이진 버스트 스위치만 쓰다 보니, 경계 구간에서 예산이 `0 ↔ 20µs`로 덜컥거리는 **양자화 채터링**이 생깁니다.
- **`c` (Continuous)의 한계**: 128개 표본을 정렬해 연속 정확해 $\tau^*$를 찾고 경과시간을 차감해 채터링은 없앴지만, **빈틈이 2개** 남았습니다.
  1. **반응형 전용**: `in_irq == 0`인 찰나에는 폭풍 한복판이라도 평소 예산 그대로 스핀하다가 다음 파도에 직격당합니다.
  2. **단일 대표값 희석 + 시계 비용**: 5µs 잔파도 80% + 50µs 대형파도 20%가 섞이면 단순 평균은 14µs($< C_{\text{park}}=18\mu\text{s}$)로 속아버리고, IRQ 중에는 매번 `clock_gettime()`(**18 ns**)을 호출해야 합니다.
- **`p` (Pressure)가 이걸 한 방에 푸는 방법**:
  1. **물리학의 압력(= 빈도 × 충격량)** 을 그대로 차용해 $\Pi = \rho \cdot S = \frac{\lambda \mathbb{E}[D^2]}{C_{\text{park}}}$라는 **무차원 물리량**을 정의했습니다. 덕분에 평균 점유율 $\rho$가 똑같아도 버스트가 클수록($\mathbb{E}[D^2]$ 폭발) $P(t)$가 수직 상승하고, $C_{\text{park}}$로 나눴기 때문에 머신이 바뀌어도 자동 정규화됩니다.
  2. **평시 선제 감쇠**: $P(t)$가 높아지면 `in_irq == 0`일 때도 $\tau^*/(1+\kappa P)$로 미리 예산을 조여 둡니다 (`P=0`이면 정확히 $\tau^*$라 무부하 오버헤드 0!).
  3. **고부하 0-clock 즉시 파킹 + 혼합 4-bin 표**: 폭풍($P \ge 0.25$ 또는 $S$ 초과)이면 시계 안 보고 **0.55 ns**(`C` 대비 **33배 빠름!**) 만에 즉시 파킹하고, 잔파도·대형파도가 섞인 애매한 구간에서만 64칸 `irq_dur_ring_map`의 4-bin 표로 *"이미 $e$만큼 지났는데도 안 끝났다면 남은 평균 시간이 얼마인가?"* 를 판단합니다.

---

## 1-3. 슬라이드/발표 참고용 최소 핵심 코드 (`src/control_plane.h`)

### ① Control Plane (CPU 4, 10 ms마다 `P(t)` 계산 & 선제 감쇠 — 12줄 핵심)
```cpp
// src/control_plane.h (L533-582 핵심 발췌)
double d_eff_us = (double)d_sq_us / (d_soft_ns / 1000.0);    // D_eff = sum(D^2) / sum(D)
double S_inst   = d_eff_us / cpark_us_;                      // 무차원 충격 강도 S = D_eff / C_park
double Pi_inst  = irq_pressure * S_inst;                     // 순시 부하 Pi = rho * S = (lambda * E[D^2]) / C_park

double a_p = (Pi_inst >= pressure_P_[c]) ? 0.70 : 0.35;      // 비대칭 Attack(0.70) / Release(0.35)
pressure_P_[c] = a_p * Pi_inst + (1.0 - a_p) * pressure_P_[c];

// 1) 평시 선제 감쇠 (P=0이면 tau_cont 그대로 유지 -> Zero-IRQ 손실 0)
uint64_t tau_norm = tau_cont / (1.0 + pressure_kappa_ * pressure_P_[c]);

// 2) 고부하/고강도면 fast_park=0 (Data Plane 시계 호출 0회!), 혼합 구간만 4-bin 표 작성
bool fast_park = (tau_norm == 0) || (pressure_P_[c] >= pressure_pcrit_)
                 || ((severity_S_[c] + tau_norm / (2.0 * cpark_ns_)) >= 1.0);
```

### ② Data Plane (CPU 0~3 대기자, 락 경합 시 — 9줄 핵심)
```cpp
// src/control_plane.h (L310-336 핵심 발췌)
uint32_t mask1 = __atomic_load_n(&irq_map[oc].in_irq_mask, __ATOMIC_ACQUIRE);
if (mask1 == 0u) return tbl.tau_normal_p[oc];                // 평시: 선제 감쇠 예산 (~0.57 ns, 0-clock)
if (tbl.budget_in_irq_fast_p[oc] != UINT64_MAX)
    return tbl.budget_in_irq_fast_p[oc];                     // 고부하/고강도: 즉시 0 (~0.55 ns, 0-clock!)

// 혼합 구간일 때만 1회 vDSO 시계 조회 -> 4-bin 경과시간 표 참조 (~17.9 ns)
uint64_t elapsed = now_mono_ns() - start_ns;
size_t bin = (elapsed < q) ? 0 : (elapsed < 2*q) ? 1 : (elapsed < cpark) ? 2 : 3;
return tbl.age_budget_p[oc][bin];
```

---

## 1-4. PART 1 그대로 읽는 발표 대본 (약 60초, 논리 완결형)

> "저희가 설계한 `irqware` 락의 핵심은 **10ms 주기의 Control Plane이 최근 128개의 락 보유시간 표본으로 경험적 누적분포함수 $\hat{F}_M(\tau)$를 만들고, 스핀 성공 비용과 파킹 실패 비용의 합인 기대 손실 $L(\tau)$를 최소화하는 최적 스핀 예산 $\tau^*$를 산출하는 것**입니다. 대기자 스레드는 Lock-free SWMR 이중 버퍼와 eBPF `mmap` 공유 메모리를 통해 시스템 콜 없이 락 보유 코어의 인라인 SoftIRQ 상태를 즉시 확인하고 스핀과 파킹을 전환합니다.
>
> 이때 스핀 예산을 결정하는 방식에 따라 `d`, `c`, `p` 세 세대로 발전시켰습니다. 먼저 **`irqware_d`** 는 고정된 8개 이산 격자에서 최소 손실 후보를 고르고 이진 스위치로 전환해 매우 빠르지만 경계에서 양자화 채터링이 발생합니다. 이를 보완한 **`irqware_c`** 는 128개 연속 표본을 정렬해 $O(M\log M)$으로 전역 정확해 $\tau^*$를 구하고, IRQ 진행 중에는 현재 경과시간을 실시간 차감합니다.
>
> 다만 `c`는 IRQ가 실제로 켜진 순간에만 반응하고, 짧은 파도와 긴 파도가 섞이면 단일 대표값이 희석되며 매번 18나노초의 시계 조회가 필요하다는 한계가 남았습니다. 그래서 최종 모델인 **`irqware_p`** 에서는 물리학의 압력 개념을 차용해, **점유율 $\rho$와 길이-가중 충격 강도 $S = D_{\text{eff}}/C_{\text{park}}$를 곱한 무차원 물리량 'IRQ 부하 $\Pi = \frac{\lambda\mathbb{E}[D^2]}{C_{\text{park}}}$'** 를 정의했습니다. 평균 점유율이 같아도 2차 모멘트 $\mathbb{E}[D^2]$가 큰 버스트일수록 $P(t)$가 크게 반응하며, 비대칭 Attack-Release 추종기로 폭풍을 10~20ms 안에 포착해 **평시 예산까지 $\frac{\tau^*}{1+\kappa P(t)}$로 선제 감쇠**합니다. 또한 고부하에서는 시계 호출을 아예 생략해 **0.55나노초 만에 즉시 파킹**하고, 잔파도와 대형파도가 섞인 혼합 구간에서만 64칸 eBPF duration ring 기반의 4-bin 경과시간 표를 참조해 정밀도와 속도를 동시에 확보했습니다."

---

# PART 2. 실험 설계 및 실행 — 통제 환경 vs 인벨롭 실전 모조 환경 비교

## 2-1. 왜 두 가지 환경(통제 vs 인벨롭)을 나란히 검증했는가? (한눈에 비교표)

| 비교 항목 | ① 통제 환경 (함수발생기 X — Exp 2, Exp 4) | ② 실전 모조 환경 (함수발생기 O — Exp 5) |
| :--- | :--- | :--- |
| **목적** | **단일 물리 변수 분리 검증** (버스트 크기 $D$ vs $C_{\text{park}}$ 경계, `Mode A FIFO99` vs `Mode B Inline SoftIRQ` 맹점 대조, ON/OFF 스텝 반응속도) | **비정상·비주기 현실 트래픽 내성 검증** (일정한 주기에 과적합되지 않았는지, 잔파도+대형파도 혼합 분포에서도 `P(t)`가 살아남는지 검증) |
| **패킷 송신 방식** | 고정 버스트 크기 $K$와 고정 간격 $G$ (`--burst_pkts K --gap_us G`, Exp 4만 3초 ON/OFF) | **확률적 랜덤 인벨롭 함수발생기** (`--envelope --seed S`): 너비·높이·휴지기·파형 모양을 모두 확률분포에서 추출 |
| **세부 시나리오** | `None`(0%), `Short`($D < C_{\text{park}}$), `Boundary`($D \approx C_{\text{park}}$), `Heavy`($D > C_{\text{park}}$), `FIFO99`(Mode A) | `Mixed`(50~450ms), **`Bimodal`(75% 잔파도 + 25% 대형파도)**, `Storm`(150~700ms 대형 폭풍) |
| **공정성 보장** | CPU 4 클린 캘리브레이션 + `ksoftirqd_cnt == 0` 검증 | **동일 시드 결정론적 PRNG(`xorshift64*`)** → 6개 락이 **100% 동일한 랜덤 파형**을 맞고 대결! |
| **대응 그래프** | **`fig1_controlled.png`**, **`fig4_overhead_and_adaptation.png`** | **`fig2_envelope.png`**, **`fig3_controlled_vs_envelope_pareto.png`** (통제 vs 실전 1:1 대조) |

---

## 2-2. 인벨롭 함수발생기(실전 모조 환경)에 박아놓을 핵심 수식 & 최소 코드

### 슬라이드 수식 (딱 3줄 — "현실 트래픽을 3개 확률분포로 모사했다")
1. **비주기 도착 간격 (절단 지수분포, 역변환 샘플링)**: $\;Q = q_{\min} - \mu \ln\!\bigl(1 - U(1 - e^{-(q_{\max}-q_{\min})/\mu})\bigr)$
2. **피크 버스트 크기 (로그-균등분포 — Short/Boundary/Heavy 균형 샘플링)**: $\;K_{\text{peak}} = K_{\min}\exp\!\bigl(U\ln(K_{\max}/K_{\min})\bigr)$
3. **비대칭 코사인 포락선 파형 ($u \in [0, 1]$)**:
   $$E(u) = \begin{cases} \frac{1}{2}\bigl(1 - \cos(\pi u / u_{\text{peak}})\bigr) & (u \le u_{\text{peak}}) \\ \frac{1}{2}\bigl(1 + \cos(\pi (u - u_{\text{peak}})/(1 - u_{\text{peak}}))\bigr) & (u > u_{\text{peak}}) \end{cases}$$

### 최소 핵심 코드 (`net/udp_burst_sender.c` — 통제 vs 인벨롭 분기 12줄)
```c
// net/udp_burst_sender.c (L176-195, L551-595 핵심 발췌)
// [통제 환경]: 고정 (K, gap_us)로 sendmmsg(fd, msgs, burst_pkts, 0) 일정 주기 발사

// [실전 모조 환경 --envelope]: 동일 시드 PRNG로 에피소드마다 폭·높이·간격·파형 확률 생성
if (!in_env && now >= env_start_ns) {
    double width_ms = rng_uniform(&rng, env_width_min_ms, env_width_max_ms);      // 폭: Uniform
    env_peak_k      = rng_log_uniform(&rng, env_k_min, env_k_max);                // 피크 K: Log-Uniform
    env_u_peak      = rng_uniform(&rng, 0.18, 0.78);                              // 비대칭 피크 위치
    env_shape       = (rng_u01(&rng) < 0.28) ? 1 : 0;                             // 72% 단봉 / 28% 쌍봉
}
double amp = eval_envelope(u, env_u_peak, env_shape);                             // Raised-Cosine E(u)
int k_to_send = llround(bg_k + (env_peak_k - 4.0) * amp * jitter);                // ±12% 지터 적용
send_k_packets(fd, msgs, k_to_send, &total_pkts);                                 // CPU 5 -> RPS CPU 0
```

---

## 2-3. PART 2 그대로 읽는 발표 대본 (통제 vs 인벨롭 비교, 4장 그래프 흐름)

> **[벤치마크 2단계 설계 소개 — 20초]**  
> "벤치마크는 CPU 0~3의 Data Plane, CPU 4의 10ms Control Plane, CPU 5의 `veth` 송수신 프로세스로 역할을 엄격히 격리해 외부 노이즈를 차단했습니다. 평가는 먼저 **함수발생기 없이 일정한 버스트를 주는 통제 환경**에서 인라인 SoftIRQ의 맹점과 손익분기점을 정밀 검증한 뒤, 이어서 **절단 지수분포 휴지기와 로그-균등 피크, 비대칭 코사인 파형을 결합한 랜덤 인벨롭 함수발생기**를 붙여 불규칙한 실전 트래픽에서도 동일한 우위가 유지되는지 2단계로 검증했습니다. 이때 동일 시드 PRNG를 사용해 모든 락이 정확히 같은 랜덤 파형을 맞도록 공정성을 확보했습니다."
>
> **[Fig 1 (`fig1_controlled.png`) — 통제 환경, 20초]**  
> "먼저 함수발생기가 없는 통제 환경 결과입니다. 스케줄러 선점인 Mode A(`FIFO99`)에서는 정상적으로 파킹하던 `FlexGuard`가, `sched_switch`가 발생하지 않는 Mode B 인라인 SoftIRQ 구간에서는 `TTAS`와 똑같이 BG CPU 보존율 **0%**로 완전히 무력화됩니다. 반면 저희 `irqware`는 무부하 오버헤드를 **1.7% 이내**로 지키면서도, Heavy 버스트에서 TTAS 처리량의 **97.2%**를 유지한 채 BG CPU를 최대 **10.1%**까지 구출했습니다."
>
> **[Fig 2 (`fig2_envelope.png`) — 인벨롭 실전 모조 환경, 20초]**  
> "다음은 랜덤 인벨롭 함수발생기를 붙인 실전 모조 환경입니다. 상단 그래프를 보시면 생성기가 쏘는 불규칙한 패킷 파형 $K(t)$를 커널 SoftIRQ가 밀리초 단위로 그대로 따라가면서도 `ksoftirqd` 스필오버는 0회를 유지합니다. 이런 비주기·혼합 트래픽에서도 `FlexGuard`는 전 시나리오 BG 0%에 그친 반면, 저희 락은 처리량 97~98%를 지키면서 모든 시나리오에서 **`D < C < P` 순으로 계단식 BG 보존 우위**를 보였습니다."
>
> **[Fig 3 (`fig3_controlled_vs_envelope_pareto.png`) — 통제 vs 실전 1:1 종합 비교, 15초]**  
> "통제 환경과 실전 모조 환경을 같은 파레토 공간에 나란히 비교한 결과입니다. `TTAS`와 `FlexGuard`는 백그라운드가 0%인 바닥에, `Mutex`는 처리량이 반토막 난 왼쪽에 갇히는 반면, `irqware-d/c/p` 특히 **`irqware_p`는 통제 환경과 실전 환경 모두에서 우상단 파레토 프론티어의 최적 무릎을 일관되게 장악**했습니다."
>
> **[Fig 4 (`fig4_overhead_and_adaptation.png`) — 오버헤드 & 동적 적응성 마무리, 15초]**  
> "마지막으로 시스템 오버헤드와 동적 적응성입니다. 64바이트 Hot/Cold 캐시라인 분리와 고부하 시계 생략 덕분에 `irqware_p`의 Data Plane 조회 비용은 **0.55나노초**로 `c` 대비 33배 빨라졌고, Control Plane은 10ms당 **0.36마이크로초**로 CPU 점유율이 0.004% 미만입니다. 부하가 급변하는 ON/OFF 스텝에서도 비대칭 포락선 추종기 $P(t)$가 40~60ms 안에 예산을 부드럽게 압축하고 복귀시켜, 초경량·실시간 적응성을 모두 입증했습니다."
