# 01. [Gate 3 해설서] Exp 1 이론 · `irqware_c` 내부 해부 · CLI 완전 매뉴얼 · v4→v5 변경점 · 확장 로드맵

> **이 문서 하나면 끝!**  
> 어려운 확률 수식이나 커널 용어를 최대한 **사람 말 + 일상 비유**로 풀어 썼습니다.  
> 발표 준비, 코드 복기, CLI 옵션 찾기, 그리고 Gate 3 이후 어디까지 확장할지 결정할 때 이 문서를 꺼내 보시면 됩니다.

---

## 목차
1. [Exp 1 (MGF 분산 증명) — 무슨 이론이고, VMware에 맞춰 뭘 어떻게 고쳤나?](#1-exp-1-mgf-분산-증명--무슨-이론이고-vmware에-맞춰-뭘-어떻게-고쳤나)
2. [`irqware_c` 내부 계산 & 방어 장치 완전 해부 (10단계 스토리)](#2-irqware_c-내부-계산--방어-장치-완전-해부-10단계-스토리)
3. [전체 프로그램 CLI 주입 변수 완전 매뉴얼](#3-전체-프로그램-cli-주입-변수-완전-매뉴얼)
4. [v4 vs v5 차이점 총정리 (실제로 뭐가 바뀌었는가?)](#4-v4-vs-v5-차이점-총정리-실제로-뭐가-바뀌었는가)
5. [Gate 3이 끝인가? — 전체 로드맵 & 확장 가능성 (Gate 4 → 5 → 6)](#5-gate-3이-끝인가--전체-로드맵--확장-가능성-gate-4--5--6)

---

# 1. Exp 1 (MGF 분산 증명) — 무슨 이론이고, VMware에 맞춰 뭘 어떻게 고쳤나?

### 1-1. 수식 빼고 일상 비유로 30초 이해하기
> **비유: 편의점 알바생(= 락 잡은 스레드 `L0`)과 택배(= SoftIRQ)**  
> 알바생이 손님 1명 계산하는 데(= 임계영역 `CS`) 원래 **20초** 걸립니다.  
> 그런데 하루 동안 총 **150상자**의 택배가 배달됩니다(평균 택배 부하는 똑같이 150상자!).
>
> * **케이스 A (`Paced`, 찔끔찔끔)**: 10분마다 택배 **15상자**씩 10번 옴 → 계산하다 걸려도 1~2초만 멈칫하고 금방 끝남.
> * **케이스 B (`Heavy Burst`, 한방 폭격)**: 2시간 반마다 **240상자짜리 대형 컨테이너**가 한 방에 쏟아짐 → 하필 손님 계산 도중에 컨테이너가 들이닥치면, 알바생은 계산기 붙잡고(**락을 쥔 채로!**) **200초 동안 꼼짝없이 갇혀버림!**
> * 뒤에 줄 선 손님들(`L1..L3`)은 **"평균 택배량은 똑같은데 왜 내 대기시간(P99)이 10배로 폭발했지?!"** 하며 난리가 납니다.

### 1-2. 이게 바로 "MGF / 2차 모멘트 $\mathbb{E}[D^2]$" 이론입니다!
기존 모니터링 도구들은 보통 **"CPU 0의 평균 IRQ 점유율 = 15%"** 만 봅니다.  
하지만 확률과정론(복합 포아송 과정의 적률생성함수 MGF)으로 계산해 보면, 락 보유시간(`wall_hold`)의 **분산(흔들림·꼬리 폭발 정도)** 은 평균 부하 $\lambda \mathbb{E}[D]$가 아니라 **2차 모멘트(제곱의 평균) $\mathbb{E}[D^2]$** 에 비례합니다:

$$\mathrm{Var}(\text{wall\_hold}) \approx \lambda \cdot c \cdot \mathbb{E}[D^2]$$

* $\lambda$: 1µs당 SoftIRQ가 몇 번 터지는지 (**빈도**)
* $c$: 임계영역 길이 (`cs_us = 20µs`)
* $D$: SoftIRQ 1번 터졌을 때 걸리는 길이 → **제곱의 평균 $\mathbb{E}[D^2]$**!

**왜 버스트가 치명적인가?** (숫자 1줄 계산!)
* 패킷을 **4배 더 크게 뭉쳐서** 보내고(`D`가 4배), 대신 **4배 덜 자주** 보내면(`λ`가 1/4배):
  * 평균 부하 $\lambda \cdot \mathbb{E}[D] = \frac{1}{4} \times 4 = \mathbf{1배}$ (**평균 CPU 점유율은 완전 똑같음!**)
  * 분산 $\lambda \cdot c \cdot \mathbb{E}[D^2] = \frac{1}{4} \times 4^2 = \mathbf{4배}$ (**분산과 P99 꼬리가 4배 폭발!**)
* 즉 Exp 1은 **"평균 IRQ 점유율(%)만 보면 속는다! 그래서 우리 락(`irqware`)은 eBPF에서 `softirq_sum_sq_us`($\mathbb{E}[D^2]$)까지 직접 재서 판단한다!"** 라는 논문의 핵심 동기를 실측으로 증명하는 실험입니다.

### 1-3. 그런데 왜 Exp 1의 패킷 파라미터를 VMware에 맞게 수정했나요?
* **원래 이론 문서의 값**: `K=1` (Paced), `K=20` (Med), `K=100` (Heavy)로 평균 PPS를 맞추려 함.
* **VMware 실전 함정**: 평균 150,000 pps를 맞추려면 `K=1`일 때 `gap_us = 6µs`마다 `clock_nanosleep`으로 잠들었다 깨야 합니다. 그런데 **VMware 가상머신에서 `clock_nanosleep`은 최소 ~50µs보다 짧게 못 잡니다!** `6µs`를 달라고 해도 커널이 `50µs`씩 자버리므로 `Paced`의 평균 부하가 1/8로 무너져서 **"동일 평균 부하"** 조건 자체가 깨집니다!
* **우리가 수정한 실전 값 ([scripts/run_sweeps.py](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/scripts/run_sweeps.py#L290-L292))**:
  * **세 조건 모두 `gap_us >= 100µs`** (VMware 타이머가 정확히 동작하는 안전 구간!)이면서,
  * **세 조건 모두 `K / gap_us = 0.15` (정확히 동일한 150,000 pps!)** 가 되도록 비율을 칼같이 맞췄습니다:

| Exp 1 조건 | 버스트 크기 `K` | 간격 `gap_us` | 평균 전송률 (`K / gap_us`) | 기대 효과 |
| :--- | ---: | ---: | ---: | :--- |
| **`paced`** | `15 pkts` | `100 µs` | **150,000 pps** | SoftIRQ가 잦고 짧음 → 분산·P99 작음 |
| **`med`** | `60 pkts` (4배) | `400 µs` (4배) | **150,000 pps** (동일!) | 버스트 4배 → $\mathbb{E}[D^2]$·분산 중간 |
| **`heavy`** | `240 pkts` (16배) | `1600 µs` (16배) | **150,000 pps** (동일!) | 버스트 16배 → 평균 부하는 같은데 분산·P99 대폭발! |

---

# 2. `irqware_c` 내부 계산 & 방어 장치 완전 해부 (10단계 스토리)

"뭔가 `rem_irq`, `elapsed > 5ms`, `best_rem == 0`, `ewma *= 0.5` 같은 걸 덕지덕지 기워 붙인 것 같다"고 느끼실 수 있지만, **각 장치는 실제 커널·멀티스레드 환경에서 터지는 버그 1개씩을 정확히 막는 필수 부품**입니다!  
시간 순서대로 따라가면 한눈에 다 연결됩니다.

### [A] Control Plane (CPU 4에서 10ms마다 백그라운드로 정책을 새로 굽는 과정)
*(코드: [src/control_plane.h](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/src/control_plane.h#L123-L164), [L270-L410](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/src/control_plane.h#L270-L410))*

1. **① 최근 128개 보유시간 수집 & $O(M \log M)$ 정확 CDF 최소점 (`tau_base`)**
   * 각 코어의 락 워커가 매번 CS를 끝낼 때마다 `SampleRing`(128칸)에 `wall_hold_ns`를 기록합니다.
   * Control Plane이 이 128개를 정렬(`std::sort`)한 뒤, "몇 µs까지 스핀하다가 잠들어야 기대 대기비용 $\hat{L}(\tau)$가 최소인가?"의 정확한 최솟값 $\tau_{\text{cont}}^*$를 찾습니다.
2. **② 평탄 구간 연장 (`if (best_rem == 0 && best_tau < cpark_ns) best_tau = cpark_ns;`)**
   * **왜 필요?**: `cs_us = 5µs`, IRQ 0%일 때 128개 샘플이 전부 `5.2~6.2µs`입니다. 그러면 CDF 솔버가 `tau = 6.2µs`를 찍습니다(`6.2µs`나 `18µs`나 단일 CS 손실은 똑같이 `5.2µs`인데 제일 작은 값을 고르기 때문).
   * 문제는 4스레드가 동시에 경합하면 `2 × 5.2 = 10.4µs` 기다릴 일이 흔한데, `6.2µs`에서 잠들어버리면 `18µs`짜리 futex 비용을 내며 손해를 봅니다!
   * 그래서 **"128개 중 꼬리(`> best_tau`)가 단 1개도 없고(`best_rem == 0`), 전부 $C_{\text{park}}$보다 짧을 때만"** 손실이 똑같은 평탄 구간을 `cpark_ns`까지 여유 있게 늘려 헛잠을 막습니다. *(반면 `cs_us = 80µs`는 `best_tau = 0, best_rem = 128`이므로 연장 안 되고 정상적으로 즉시 파킹합니다!)*
3. **③ v5 A-1 EWMA 스무딩 + 0건 창 반감기 감쇠 (`ewma *= 0.5`)**
   * 이번 10ms 창에서 측정된 SoftIRQ 2차 모멘트 크기 `rms_D_us = sqrt(E[D^2])`를 직전 기억과 절반씩 섞습니다(`0.5 * new + 0.5 * old`).
   * **왜 0건 창에서 `*= 0.5`를 하는가?**:
     * Exp 4처럼 `Heavy Burst → 0%`로 트래픽이 뚝 끊겼을 때, 0건 창을 그냥 건너뛰면 `expected_irq_ns`가 옛날 값(`200µs`)에 **영원히 고착**됩니다!
     * 반대로 0건 창이 1번 떴다고 바로 `0`으로 깎아버리면, 드문 버스트 사이사이 빈 10ms 창마다 값이 `200 → 0 → 200`으로 널뜁니다!
     * `*= 0.5` 반감기 감쇠(`< 0.5µs`이면 `0` 고정)를 쓰면, 빈 창 1개는 부드럽게 버티고, 버스트가 진짜 꺼지면 50~90ms 안에 깔끔히 `0`으로 내려옵니다.
4. **④ SWMR 더블 버퍼 발행 (`tables_[0]` ↔ `tables_[1]`)**
   * 새 정책(`tau_base_cont`, `expected_irq_ns`, `cpark_ns`)을 쉬고 있는 슬롯에 다 쓴 뒤 `active_idx`만 원자적으로 뒤집어(`release`), 대기자 스레드가 락 없이 즉시 새 정책을 보게 합니다.

---

### [B] Data Plane (락 대기자가 스핀하다가 매 8스핀마다 호출하는 초고속 판단)
*(코드: [src/control_plane.h](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/src/control_plane.h#L180-L217), [src/locks.h](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/src/locks.h#L77-L140))*

5. **⑤ v5 A-3 64B Hot/Cold 캐시라인 분리**
   * 대기자 스레드는 `irq_stats_map[owner_cpu]`의 **앞 64바이트(캐시라인 0: `in_irq_mask`, `cur_softirq_vec`, `hardirq_start_ns`, `softirq_start_ns`)** 만 읽습니다. 뒤 64바이트(Control Plane용 누적 카운터)를 밟지 않아 캐시 오염·False Sharing이 없습니다.
6. **⑥ v5 A-2 `in_irq_mask` `__ATOMIC_ACQUIRE` 이중 확인 (Race 방어)**
   * 대기자 스레드가 `mask1 != 0`을 보고 `softirq_start_ns`를 읽으려는 **바로 그 1나노초 찰나에**, CPU 0 커널의 `softirq_exit`가 끝나면서 `in_irq_mask`를 0으로 내리고 `softirq_start_ns`를 0으로 지울 수 있습니다!
   * 그래서 `start_ns`를 읽은 직후 `mask2`를 한 번 더 읽어서 `(mask2 & mask1) == 0`이면 *"아, 방금 IRQ 끝났네! 잠들 필요 없이 바로 스핀하자!"* 하고 안전하게 빠져나옵니다.
7. **⑦ v5 A-2 `elapsed > 5 ms` 가드 (VM 호스트 멈춤 방어)**
   * VMware 호스트(Windows)가 잠깐 10ms 정도 vCPU를 멈췄다 재개하면 `now - start`가 비정상적으로 크게 튈 수 있습니다. `5 ms (5,000,000 ns)`를 넘으면 비정상 스파이크로 간주하고 `elapsed = 0`으로 안전 처리합니다.
8. **⑧ 잔여 IRQ 시간 계산 & Heavy-tail 가드 (`rem_irq`)**
   ```cpp
   rem_irq = (exp_irq > elapsed) ? (exp_irq - elapsed) : (exp_irq / 2);
   ```
   * 보통은 `예상 길이 - 이미 지난 시간`이 앞으로 남은 시간(`rem_irq`)입니다.
   * **왜 초과 시 `0`이 아니라 `exp_irq / 2`인가?**: 예상(`30µs`)보다 이미 더 길게 끌고 있는(`elapsed = 35µs`) IRQ는 **악성 꼬리(heavy-tail) 버스트**일 확률이 높습니다. 이걸 `0`으로 놓으면 *"이제 다 끝났겠지"* 하고 무한 스핀에 빠지므로, `exp_irq / 2`로 안전망을 두어 계속 경계하게 합니다.
9. **⑨ `rem_irq >= cpark_ns` 즉시 파킹 vs `rem_irq < cpark_ns` 스핀 유지**
   ```cpp
   if (rem_irq >= tbl.cpark_ns) {
       budget = 0;                 // 남은 IRQ만으로도 파킹 비용 초과 -> 즉시 잠듦!
   } else if (rem_irq > budget) {
       budget = rem_irq;           // 남은 IRQ가 파킹보다 짧음 -> 헛잠 자지 말고 끝까지 스핀!
   }
   ```
   * **Run 1 → Run 2의 1등 공신!** 이전의 `tau_base - rem_irq`는 `D = 12µs < C_park = 18µs`인 짧은 IRQ에서도 `budget = 0`으로 깎여 불필요하게 잠들었지만, 이 조건 덕분에 **짧은 IRQ에서는 TTAS 원판처럼 스핀하고, 파킹이 진짜 이득인 긴 IRQ에서만 즉시 파킹**합니다.
10. **⑩ 3-state Futex (`0=해제, 1=잠김, 2=대기자있음`) + `saw_waiters` + 8스핀 재평가**
    * 스핀하다가 8번 돌 때마다(`(++spin_iter & 7) == 0`) 위 예산을 재조회합니다 → **스핀 도중에 갑자기 SoftIRQ가 터져도 수십~수백 ns 안에 즉시 감지해 파킹**합니다!
    * `saw_waiters` 플래그를 끝까지 유지해 `unlock()` 시 `futex_wake`가 누락되는 **Lost Wakeup(영원한 데드락)** 을 원천 차단합니다.

---

# 3. 전체 프로그램 CLI 주입 변수 완전 매뉴얼

### 3-1. `./bench` (메인 벤치마크 오케스트레이터 — [src/bench.cpp](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/src/bench.cpp#L117-L238))

| 옵션 | 타입 / 기본값 | 설명 |
| :--- | :--- | :--- |
| `--lock <name>` | `ttas` | 락 알고리즘 선택: `ttas`, `backoff`, `mutex`, `adaptive`, `flexguard`, `irqware_d`, `irqware_c` |
| `--cs_us <int>` | `20` | 임계영역(CS) CPU 작업 시간 (µs). CPU 4 고정 캘리브레이션으로 반복 횟수 환산 |
| `--non_cs_us <int>` | `20` | 락 바깥(Non-CS) 로컬 작업 시간 (µs). 짧을수록 락 경합이 세짐 |
| `--warmup_ms <int>` | `500` | 본 측정 전 워밍업 시간 (ms). `SampleRing`과 eBPF/스케줄러를 예열 (CSV 집계 제외) |
| `--duration <sec>` | `5` | 본 측정 시간 (초). Exp 4 동적 스텝은 `12` 사용 |
| `--cpark_us <int>` | `18` | `irqware_d`/`irqware_c`의 파킹 손익분기 비용 $C_{\text{park}}$ (µs). `--calibrate-cpark` 실측값 입력 |
| `--mode <mode>` | `none` | 간섭 모드: `none` (무부하), `fifo99` (Mode A 스케줄러 선점), `veth` (Mode B 인라인 SoftIRQ) |
| `--fifo_period_us <int>` | `1000` | Mode A(`fifo99`) 선점 주기 (µs). `1000`이면 1ms마다 발생 |
| `--fifo_burst_us <int>` | `200` | Mode A(`fifo99`) 1회 선점 지속 시간 (µs). `0 <= burst < period` 필수 |
| `--burst_param <int>` | `-1` (자동) | Mode B(`veth`)에서 `summary.csv`의 `burst_param` 열에 기록할 패킷 수 `K` 메모 값 |
| `--bpf_obj <path>` | `bpf/irq_mon.bpf.o` | 컴파일된 eBPF 오브젝트 파일 경로 |
| `--out_dir <dir>` | `results` | 4종 CSV (`summary.csv`, `per_core.csv`, `*_samples.csv`, `*_ctrl_trace.csv`) 저장 폴더 |
| `--tag <run_id>` | `gate2_run` | 실행 식별 태그 (CSV 행 구분 및 파일명 접두어) |
| `--calibrate-cpark` | 플래그 | 단독 모드: CPU 0↔1 `futex` 5만 회 핑퐁으로 $C_{\text{park}}$ (median/mean/p99) 실측 후 종료 |
| `--bench-overhead` | 플래그 | 단독 모드: `irqware_d` vs `irqware_c` Data Plane(1천만 회, ns) & Control Plane(1만 회, µs) 실측 → `overhead.csv` |
| `--help` / `-h` | 플래그 | 도움말 출력 |

### 3-2. `./net/udp_burst_sender` (Mode B 패킷 생성기 — [net/udp_burst_sender.c](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/net/udp_burst_sender.c#L73-L144))
*(항상 `sudo ip netns exec ns_tx ./net/udp_burst_sender ...`로 실행)*

| 옵션 | 기본값 | 설명 |
| :--- | :--- | :--- |
| `--dst <ip>` | `10.10.0.2` | 수신측 `veth_rx` IP |
| `--port <int>` | `9000` | 수신측 UDP 포트 |
| `--burst_pkts <int>` | `50` | 1회 `sendmmsg()` 호출로 몰아 쏘는 패킷 수 `K` (최대 1024). 클수록 SoftIRQ 1회 길이 $D$ 증가 |
| `--gap_us <int>` | `1000` | 버스트 간격 `G` (µs). `K / G`가 평균 초당 패킷 수(PPS)를 결정 |
| `--pkt_bytes <int>` | `64` | UDP 패킷 1개 페이로드 크기 (바이트, 최대 1472) |
| `--cpu <int>` | `5` | 생성기 고정 코어 (반드시 `5` — CPU 0..4 간섭 금지!) |
| `--warmup_ms <int>` | `0` | `--step_sec` 사용 시 초기 OFF 대기 시간 (ms) |
| `--step_sec <int>` | `0` (항상 ON) | Exp 4용 동적 ON/OFF 토글 주기 (초). `3`이면 `0~3s OFF → 3~6s ON → 6~9s OFF → 9~12s ON` |
| `--duration <sec>` | `0` (무한) | 지정 초 후 자동 종료 (`0`이면 `SIGTERM`/`SIGINT`까지 계속 전송) |
| `--quiet` | 꺼짐 | 종료 시 통계 출력 생략 |

### 3-3. `./net/udp_sink` (Mode B 패킷 수신 드레인 — [net/udp_sink.c](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/net/udp_sink.c#L58-L78))

| 옵션 | 기본값 | 설명 |
| :--- | :--- | :--- |
| `--ip <ip>` | `10.10.0.2` | 바인드할 `veth_rx` IP |
| `--port <int>` | `9000` | 수신 포트 |
| `--cpu <int>` | `5` | 드레인 고정 코어 (`5` 고정 — CPU 0..3에 유저 프로세스 간섭 금지!) |
| `--quiet` | 꺼짐 | 종료 시 드레인 패킷 수 출력 생략 |

### 3-4. `scripts/run_sweeps.py` (Gate 3 자동 스윕 — [scripts/run_sweeps.py](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/scripts/run_sweeps.py#L280-L300))

| 옵션 | 기본값 | 설명 |
| :--- | :--- | :--- |
| `--preset <p>` | `quick` | `quick` (~2분, 시운전) / `standard` (~25분, 발표용 3회 반복) / `full` (~45분, 논문용 5회 반복) |
| `--only-exp <0..4>` | 전체 | 특정 실험 번호 1개만 부분 실행 (기존 다른 Exp 데이터 유지!) |
| `--only-lock <name>` | 전체 | 특정 락 1개만 부분 재실행 (기존 다른 락 데이터 유지!) |
| `--cpark_us <int>` | Exp 0 자동 | $C_{\text{park}}$ (µs) 수동 지정 (예: `18`) |
| `--out_dir <dir>` | `results/gate3` | 스윕 결과 CSV & `sweep_config.json` 저장 폴더 |
| `--short K:GAP` | `25:300` | Exp 2/3 `Short` 버스트 프로파일 ($D < C_{\text{park}}$) |
| `--boundary K:GAP` | `150:600` | Exp 2/3 `Boundary` 버스트 프로파일 ($D \approx C_{\text{park}}$) |
| `--heavy K:GAP` | `300:1200` | Exp 2/3/4 `Heavy` 버스트 프로파일 ($D \gg C_{\text{park}}$) |
| `--exp1-paced/med/heavy` | `15:100` / `60:400` / `240:1600` | Exp 1 MGF 동일 평균 부하(150k pps) 3단계 프로파일 |
| `--dry-run` | 꺼짐 | 실제 실행 없이 예정된 작업 목록과 예상 소요 시간만 출력 |

### 3-5. `scripts/plot_results.py` (Gate 3 그래프 생성기 — [scripts/plot_results.py](file:///C:/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock/scripts/plot_results.py#L406-L410))

| 옵션 | 기본값 | 설명 |
| :--- | :--- | :--- |
| `--in_dir <dir>` | `results/gate3` | `run_sweeps.py`가 생성한 CSV 폴더 |
| `--fig_dir <dir>` | `figures` | `fig0`~`fig5` PNG 및 `summary_medians.csv` 출력 폴더 |

---

# 4. v4 vs v5 차이점 총정리 (실제로 뭐가 바뀌었는가?)

| 구분 | 항목 | v4 (기존) | v5 (현재 코드 반영 상태) | 구현 상태 |
| :--- | :--- | :--- | :--- | :---: |
| **네이밍** | 제안 락 이름 | `ours_discrete`, `ours_continuous` | **`irqware_d`, `irqware_c`** (Gate 4: `irqware_mrl`) | ✅ 반영 |
| **패치 A-1** | `irqware_c` EWMA 빈 창 감쇠 | `irq_pressure < 0.005` 2연속 시 0 리셋 (미세 노이즈 시 고착 위험) | `d_soft_cnt == 0`이면 **`ewma *= 0.5`** (`< 0.5µs` 시 0 고정) → Exp 4 전환 깔끔! | ✅ 반영 |
| **패치 A-2** | Data Plane 레이스 & 스파이크 | 단순 `volatile` 읽기, `elapsed` 상한 없음 | **`__ATOMIC_ACQUIRE` 이중 확인** + **`elapsed > 5 ms` 가드** + `rem_irq < cpark` 보호 | ✅ 반영 |
| **패치 A-3** | `irq_cpu_stats` 메모리 배치 | 128B에 Hot/Cold 필드가 섞여 있음, `vec` 미기록 | **캐시라인 0(Hot 64B: mask, `cur_softirq_vec`, start_ns) / 캐시라인 1(Cold 64B: 누적 통계)** 완전 분리 (`offsetof == 64` 검증) | ✅ 반영 |
| **실전 패치** | 캘리브레이션 & Linux 7.0 | CPU 0 캘리브레이션 (`veth` 시 42% 오염), `fair_server` 미처리 | **조용한 CPU 4 캘리브레이션** + `verify_gate2.sh`/`run_sweeps.py`에서 **`fair_server` `cpu0..3` 자동 해제** | ✅ 반영 |
| **확장 B-1** | `irq_dur_ring_map` (eBPF) | 없음 (스칼라 합/제곱합만 기록) | CPU당 64칸 `dur_us[64]` 별도 링버퍼 맵(320B, `BPF_F_MMAPABLE`) + `BpfSession` mmap 완료 (0 ns 간섭!) | ✅ 반영 |
| **확장 B-2** | Gate 4 (`irqware_mrl` + 인벨롭) | 없음 | 전략 3(`irqware_mrl`: 경험적 MRL) + `udp_burst_sender --envelope` + **Exp 5** | ⏳ Gate 4 대기 |

---

# 5. Gate 3이 끝인가? — 전체 로드맵 & 확장 가능성 (Gate 4 → 5 → 6)

### 결론: **발표·보고서 핵심 완성선은 Gate 3까지!**
* **Gate 1 (완료 ✅)**: 락 기본 엔진 + $C_{\text{park}}$ 실측 + Mode A(`fifo99`) 선점 팽창 검증.
* **Gate 2 (완료 ✅)**: eBPF + Mode B(`veth` 인라인 SoftIRQ) + FlexGuard 맹점 증명 + `irqware_d`/`irqware_c` 구현 및 14/14 통과.
* **Gate 3 (구현 완료 — 실행 대기)**: v5(A군+B-1) 패치 반영 + Exp 0~4 전체 스윕 + **6종 논문 그래프(`fig0`~`fig5`) 완성**. → **여기까지만 돌려도 완성도 높은 발표/논문 본편 데이터가 100% 확보됩니다!**

### 하지만 여기서 더 뻗어 나갈 수 있는 확장 로드맵 (여유 시간에 선택 투입!)

이미 커널 eBPF에 **B-1(`irq_dur_ring_map`)** 과 **A-3(`cur_softirq_vec`)** 확장 슬롯을 심어두었기 때문에, 원하실 때 아래 게이트들을 기존 코드를 깨지 않고 레고 블록처럼 얹을 수 있습니다:

* **🚀 Gate 4 (v5 B-2 — 인벨롭/혼합 트래픽 & 3번째 락 `irqware_mrl`)** *(커널 eBPF 재작성 0줄!)*
  * **동기**: 지금 `irqware_c`는 단일 대표값(`expected_irq_ns`)만 쓰기 때문에, 현실처럼 *"5µs짜리 짧은 IRQ 70% + 120µs짜리 대형 버스트 30%"* 가 섞여 들어오면 평균/RMS가 어중간해집니다.
  * **구현 내용**:
    1. `irq_dur_ring_map`(이미 mmap 완료!)의 최근 64개 개별 $D_k$ 표본으로 **경험적 평균잔여수명(Empirical MRL)** $\hat{m}_D(e) = \mathbb{E}[D - e \mid D > e]$ 테이블을 Control Plane에서 계산하는 **`irqware_mrl`** 추가!
       *(예: 경과시간 $e = 10\,\mu\text{s}$를 넘겨 살아남은 IRQ는 5µs짜리 짧은 IRQ가 아니라 120µs짜리 대형 버스트임이 확실해지므로, $e$가 커질수록 오히려 남은 예상 시간이 늘어나는 "생존 편향"을 정확히 잡아냄!)*
    2. `udp_burst_sender.c`에 비주기적 진폭 변조 인벨롭 / 혼합 버스트 모드(`--envelope`) 추가.
    3. **Exp 5** & `fig6_mrl_envelope.png`: 혼합/인벨롭 트래픽에서 `irqware_d`·`irqware_c` 대비 **`irqware_mrl`** 의 우위 입증!

* **🔬 Gate 5 (실전 공정성 · IRQ 타입 필터링 · 멀티큐 확장 — 심화 연구)**
  * **① Wake 후 새치기(Barging) 억제 락 (`irqware_fair` / `mcs`)**: Gate 2에서 확인한 `wait p99` 상승(잠든 스레드가 깬 직후 스핀 스레드에게 락을 뺏기는 현상)을 막기 위해 제한적 핸드오프(bounded handoff)를 넣어 `wait p99`까지 `ttas`에 근접시키는 실험.
  * **② `cur_softirq_vec` 기반 선택적 감지**: 이미 캐시라인 0에 기록 중인 `cur_softirq_vec`를 활용해, 1~5µs짜리 배경 `TIMER_SOFTIRQ (vec=1)`는 무시하고 네트워크 `NET_RX (vec=3)` / 블록 I/O `BLOCK (vec=4)`에만 반응하도록 최적화.
  * **③ 멀티큐(RSS) / 실제 자료구조 적용**: CPU 0 단독 타겟 → CPU 0·1 동시 SoftIRQ 부하, 또는 합성 루프 대신 실제 concurrent hash table / ring queue 임계영역에 `irqware` 적용.

* **⚡ Gate 6 (선택 — 베어메탈 / Mode C `hrtimer` 초정밀 검증)**
  * VMware 가상화 지터($C_{\text{park}} = 18\,\mu\text{s}$)를 걷어낸 **베어메탈 리눅스**($C_{\text{park}} \approx 4\text{--}6\,\mu\text{s}$) 재현, 또는 정밀 `hrtimer` Hard IRQ 커널 모듈(Mode C)로 이론 MGF 곡선을 오차 1% 이내로 피팅.
