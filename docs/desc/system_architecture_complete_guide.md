# 실험 시스템 구조 밑바닥 완전 강의 (발표자료 제작 · 개념 정복 · Q&A 대비)

> **대상 슬라이드**: [스크린샷 2026-12-03 015929.png](./스크린샷%202026-12-03%20015929.png) (슬라이드 p.8 — *2. 실험 설계 - 실험 시스템 구조*)  
> **이 문서의 목표**: 요약본이 아니라 **운영체제(OS)·컴퓨터구조 밑바닥부터 강의하듯** 하나도 안 헷갈리게 설명합니다.
> - *"프로세스 vs 스레드 vs 커널 인터럽트 컨텍스트(스레드 아님!)"* 를 100% 명쾌하게 구분하고,
> - *"`udp_sink`가 뭐하는 놈인지, 왜 CPU 5에 따로 있는지"* 를 납득하고,
> - *"`mmap`, `SWMR`, `SampleRing`이 도대체 RAM에 있는지 캐시에 있는지 커널에 있는지"* 를 물리적 구조로 이해하고,
> - *"모든 자료구조를 누가 호출해서 언제 갱신하고 어떨 때 누가 갖다 쓰는지"* 까지 빠짐없이 연결합니다.

---

## 목차
- [0강. 먼저 슬라이드(p.8) 표에서 꼭 고쳐야 할 4가지](#0강-먼저-슬라이드p8-표에서-꼭-고쳐야-할-4가지)
- [1강. OS 밑바닥 개념 — 프로세스 vs 스레드 vs 커널 컨텍스트(비가시)](#1강-os-밑바닥-개념--프로세스-vs-스레드-vs-커널-컨텍스트비가시)
- [2강. 6개 CPU 코어 완전 입주자 지도 (중요 / 안중요 / 비가시)](#2강-6개-cpu-코어-완전-입주자-지도-중요--안중요--비가시)
- [3강. 메모리·캐시·mmap·SWMR 밑바닥 강의 — RAM에 있나, 캐시에 있나?](#3강-메모리캐시mmapswmr-밑바닥-강의--ram에-있나-캐시에-있나)
- [4강. 프로젝트의 모든 자료구조 완전 도감 (빠짐없이 전수 정리)](#4강-프로젝트의-모든-자료구조-완전-도감-빠짐없이-전수-정리)
- [5강. 누가 호출하고 / 언제 갱신하고 / 어떨 때 갖다 쓰나? (4대 루프 & 시퀀스)](#5강-누가-호출하고--언제-갱신하고--어떨-때-갖다-쓰나-4대-루프--시퀀스)
- [6강. 발표 Q&A 방어 치트시트 (교수님·청중 예상 질문 8선)](#6강-발표-qa-방어-치트시트-교수님청중-예상-질문-8선)

---

# 0강. 먼저 슬라이드(p.8) 표에서 꼭 고쳐야 할 4가지

현재 발표 슬라이드([스크린샷 2026-12-03 015929.png](./스크린샷%202026-12-03%20015929.png)) 오른쪽 표를 실제 코드와 대조하면 딱 4군데를 바로잡아야 정확합니다.

| 위치 | 현재 슬라이드 표기 | 실제 코드 진실 | 어떻게 고치면 좋은가? |
| :---: | :--- | :--- | :--- |
| **CPU 0** | `L0`, **`B0?`** | **`B0`는 아예 존재하지 않습니다!** (`kNumBgWorkers = 3`, `B1~B3`는 CPU 1~3에만 생성, `src/bench.cpp:66, 743`) | `B0?` 삭제 → `L0` + `(비가시 인라인 SoftIRQ 수신 / Mode A 시 FIFO99 간섭)` |
| **CPU 4** | `main` | Control Plane은 별도 스레드가 아니라 **`main` 스레드 본인이 10ms마다 깨어나 직접 실행** (`src/bench.cpp:980-1023`) | `main (Control Plane 겸임)`이라고 적어두면 청중이 *"Control Plane 스레드 따로 있나?"* 안 헷갈림 |
| **CPU 5** | `IRQ 송신기` | CPU 5에는 **별도 프로세스 2개**가 같이 돕니다: 발사대 **`udp_burst_sender` (`ns_tx`)** + 하수구 **`udp_sink` (`root ns`)** | `udp_burst_sender (ns_tx)` + `udp_sink (root ns)` 둘 다 표기 |
| **전체** | 유저 스레드만 표기 | CPU 0에는 스레드가 아닌 **커널 인터럽트 컨텍스트(Hard IRQ IPI + Inline `NET_RX_SOFTIRQ` + eBPF 5개 훅)** 가 끼어듦 | CPU 0 비고에 **"인라인 SoftIRQ (비가시 선점, `ksoftirqd ≈ 0`)"** 명시 |

---

# 1강. OS 밑바닥 개념 — 프로세스 vs 스레드 vs 커널 컨텍스트(비가시)

발표 준비할 때 제일 헷갈리는 게 **"얘는 스레드인가? 프로세스인가? 아니면 스레드도 아닌 건가?"** 입니다. 이 3가지만 확실히 선을 그으면 전체 시스템이 투명하게 보입니다.

## 1-1. 세 종류의 실행 단위를 구분하는 절대 기준

리눅스 운영체제에는 CPU 위에서 코드를 실행할 수 있는 주체가 크게 **3층**으로 나뉩니다.

| 구분 | 리눅스 커널이 보는 정체 | 메모리 공간 | 스케줄러(`sched_switch`)에 보이나? | 비유 |
| :--- | :--- | :--- | :---: | :--- |
| **1. 프로세스 (Process)** | 실행 중인 **독립 프로그램 1개** (최소 1개 이상의 스레드 포함) | **각자 독립된** 가상 메모리 공간 (남의 변수 못 읽음) | **보임** (그 안의 스레드들이 `task_struct` 소유) | 서로 다른 가게(편의점 A, 카페 B) |
| **2. 스레드 (Thread)** | 프로세스 안에서 일하는 **일꾼 1명**. 커널이 **`task_struct`(주민등록증)** 와 고유 **`TID`** 를 발급해 줌 | **같은 프로세스 안 스레드끼리 메모리(전역/힙/스택 참조)를 공유** | **보임!** 일꾼을 바꿀 때마다 커널이 `sched_switch` 출근부에 도장을 찍음 | 편의점 A 안에서 일하는 알바생들 (`L0~L3`, `B1~B3`, `main`) |
| **3. 커널 인터럽트 컨텍스트 (Hard IRQ / Inline SoftIRQ / eBPF 훅)** | **스레드가 아님!** `task_struct`(주민등록증)도 없고 `TID`도 없음. 하드웨어 신호나 커널 이벤트가 **현재 돌던 스레드를 강제로 잠시 얼려놓고 그 CPU를 빌려 실행하는 커널 함수** | 커널 메모리 영역 실행 | **안 보임! (`sched_switch` = 0회!)** 스케줄러를 아예 안 거치기 때문 | 교대 근무도 안 했는데 알바생 몸에 갑자기 **택배 폭탄 분류 업무가 빙의**해서 200µs 동안 몸을 뺏어 씀 |

---

## 1-2. 우리 실험에 등장하는 모든 실행 주체 판별표 ("얘는 스레드인가 아닌가?")

실제로 실험을 돌리면 리눅스 안에 실행되는 **프로그램(프로세스)** 은 딱 **3개**입니다 (자동화 스크립트 `run_sweeps.py` 제외).

1. **프로세스 ①: `./bench` (메인 벤치마크 프로그램 — 스레드 8개, Mode A면 9개)**
   - 이 **1개 프로세스 안에 있는 스레드들**은 전부 같은 메모리를 공유합니다:
     - `main` 스레드 (CPU 4) — **스레드 O** (Control Plane 겸임)
     - `L0, L1, L2, L3` (CPU 0~3) — **스레드 O** (`std::thread` 4개, 락 워커)
     - `B1, B2, B3` (CPU 1~3) — **스레드 O** (`std::thread` 3개, 백그라운드 워커)
     - *(Mode A `--mode fifo99`일 때만)* `fifo_thread` (CPU 0) — **스레드 O** (`std::thread` 1개)
2. **프로세스 ②: `./net/udp_burst_sender` (패킷 발사기 — 독립 프로세스, 스레드 1개, CPU 5)**
   - `bench` 안의 스레드가 아니라, **`ip netns exec ns_tx ./net/udp_burst_sender`** 로 따로 띄운 **별도 OS 프로세스**!
   - 왜 굳이 별도 프로세스로 띄웠나? **`ns_tx`라는 별도 네트워크 네임스페이스(가상 네트워크 방)** 안에 들어가 있어야 `veth_tx` → `veth_rx`로 진짜 네트워크 경계를 넘어 패킷을 쏠 수 있기 때문입니다!
3. **프로세스 ③: `./net/udp_sink` (패킷 하수구 — 독립 프로세스, 스레드 1개, CPU 5)**
   - 역시 `bench` 안의 스레드가 아니라, **`root` 네임스페이스에서 따로 띄운 별도 OS 프로세스**! (`scripts/run_sweeps.py:155-159`)
4. **스레드가 아닌 것들 (커널 컨텍스트 — CPU 0 등에서 끼어듦)**:
   - **Hard IRQ (IPI 포함)**: 스레드 X
   - **Inline `NET_RX_SOFTIRQ` (`__do_softirq` → `net_rx_action`)**: 스레드 X
   - **eBPF Tracepoint 5개 (`bpf/irq_mon.bpf.c`)**: 스레드 X
5. **(예외 감시 대상) `ksoftirqd/0`**:
   - 이건 리눅스 커널이 미리 만들어 둔 **진짜 커널 스레드(`task_struct` 있음!)** 입니다.
   - 평소엔 자고 있다가, 인라인 SoftIRQ가 너무 오래(2ms 또는 루프 10회 초과) 걸려 감당이 안 될 때만 깨어납니다.
   - **중요**: 만약 `ksoftirqd/0`가 깨어나면 `L0 → ksoftirqd/0`로 진짜 **`sched_switch`가 발생(= 가시 선점)** 해버립니다! 그러면 `FlexGuard`도 이걸 잡아버리므로, 우리 실험은 `ksoftirqd_switch_cnt ≈ 0`이 유지되는 선에서 버스트를 쏴서 **순수한 비가시(인라인) SoftIRQ**를 유지합니다!

---

## 1-3. `udp_sink`(싱크)는 도대체 뭐하는 놈이고 왜 꼭 있어야 하나?

> **한 줄 요약**: `udp_burst_sender`가 **수도꼭지(물 폭탄 발사대)** 라면, `udp_sink`는 **하수구(물 빼주는 배수구)** 입니다!

조금 더 정확히 리눅스 네트워크 스택 안에서 무슨 일이 일어나는지 따라가 봅시다:

1. `udp_burst_sender`가 CPU 5(`ns_tx`)에서 `10.10.0.2:9000`으로 초당 15만~30만 개의 UDP 패킷을 쏟아냅니다.
2. 이 패킷들은 `veth_tx` → `veth_rx`를 거쳐 CPU 0의 커널 `NET_RX_SOFTIRQ`(`net_rx_action()`)에 의해 처리됩니다. **(← 우리가 원하는 CPU 0 간섭 발생!)**
3. `net_rx_action()`이 UDP 패킷 처리를 끝내면, 마지막으로 **목적지 포트(`10.10.0.2:9000`)의 소켓 수신 버퍼(`sk_receive_queue`)** 에 패킷을 집어넣습니다.
4. **만약 `udp_sink`가 없다면 무슨 일이 벌어질까?**
   - **경우 A (9000번 포트를 연 프로세스가 아예 없음)**: 커널이 패킷마다 *"9000번 포트 안 열려있네?"* 하고 ICMP Port Unreachable 에러 패킷을 역으로 쏘거나 중간에 폐기해버려 정상적인 UDP 수신 경로와 달라집니다.
   - **경우 B (포트는 열었는데 아무도 안 퍼냄)**: 소켓 수신 버퍼(`SO_RCVBUF = 8MB`)가 1초도 안 돼서 꽉 차버립니다. 그러면 커널이 *"버퍼 꽉 찼네, 드롭!"* 하면서 패킷을 앞단에서 버려버려 부하 패턴이 망가집니다.
5. **그래서 `udp_sink`가 하는 일 (`net/udp_sink.c:148-159`)**:
   - `10.10.0.2:9000` UDP 소켓을 열어두고, 무한 루프로 **`recvmmsg(fd, msgs, 64, ...)`** 를 호출해서 도착한 패킷을 64개씩 한꺼번에 퍼내어 그냥 버립니다(드레인, drain).
6. **왜 하필 `udp_sink`도 CPU 5에 고정(`--cpu 5`)해 뒀는가?**
   - 만약 `udp_sink`가 CPU 0~3에서 실행되면, 유저 프로세스인 `udp_sink`가 CPU 0~3의 `L0~L3`나 `B1~B3`와 CPU를 나눠 쓰며 **실험을 오염**시킵니다!
   - 그래서 **발사대(`udp_burst_sender`)와 하수구(`udp_sink`)라는 두 유저 프로세스를 전부 CPU 5에 가둬버리고**, 오직 중간의 커널 수신 처리(**`NET_RX_SOFTIRQ`**)만 RPS(`rps_cpus = 1`) 설정으로 **CPU 0에 핀포인트로 꽂는 것**입니다!

---

## 1-4. "커널 컨텍스트 끼어들기 (비가시 선점)" 완벽 이해하기

이 부분이 논문/발표의 **가장 핵심적인 기술 포인트**입니다. **"가시 선점(Mode A)"** 과 **"비가시 선점(Mode B)"** 을 CPU 내부 시선으로 비교해 봅시다.

### ① 가시 선점 (Mode A: `fifo_thread`가 `L0`를 밀어낼 때)
1. CPU 0에서 `L0` (`SCHED_FIFO 10`, `TID=1001`)가 락을 쥐고 CS를 실행 중.
2. `fifo_thread` (`SCHED_FIFO 99`, `TID=1009`)의 타이머가 울려 깨어남.
3. 리눅스 **스케줄러(`__schedule()`)** 가 개입함:
   - *"어? 우선순위 99가 왔네! `L0`(10) 넌 잠시 런큐(대기열)로 빠져!"*
   - CPU 0의 현재 작업(`current`)을 `L0` → `fifo_thread`로 **공식 교체**.
   - 이때 커널의 **`tracepoint/sched/sched_switch`** 가 빵! 터짐 (`prev_pid = 1001`, `next_pid = 1009`).
4. 결과: `sched_switch`만 감시하는 **`FlexGuard`가 즉시 알아챔** (`fg->num_preempted_cs = 1`).

### ② 비가시 선점 (Mode B: `veth` 패킷이 CPU 0에 `NET_RX_SOFTIRQ`를 꽂을 때) — 7단계 완전 해부!
1. **[CPU 5, 유저 → 커널]** `udp_burst_sender`가 `sendmmsg(K개 패킷)` 호출 → `veth_tx` 드라이버(`veth_xmit()`)가 패킷(`skb`)을 반대편 `veth_rx`로 넘김.
2. **[CPU 5, 커널 RPS 라우팅]** `veth_rx`의 수신 경로(`enqueue_to_backlog()`)가 `/sys/class/net/veth_rx/queues/rx-0/rps_cpus` 값을 읽음 → 값이 `1` (`0b0001` = **CPU 0**)임!
   - 그래서 패킷들을 **CPU 0의 커널 백로그 큐(`softnet_data.input_pkt_queue`)** 에 밀어 넣고, CPU 0에게 **"야 CPU 0, 네 큐에 택배 쌓였어! 당장 처리해!"** 하고 **IPI (Inter-Processor Interrupt, 프로세서 간 하드웨어 인터럽트)** 전기 신호를 쏩니다!
3. **[CPU 0, Hard IRQ 강제 납치!]** 그때 CPU 0에서는 `L0`가 **락을 쥔 채로 CS를 실행 중**이었음!
   - IPI 신호가 CPU 0 하드웨어(APIC)에 도착하는 순간, **스케줄러를 거치지 않고** CPU 하드웨어가 `L0`의 실행을 **그 자리에서 즉시 얼려버림(Freeze)**!
   - `L0`의 레지스터 상태만 스택에 잠깐 저장하고, **`current` 스레드는 여전히 `L0`인 상태로** CPU의 명령어 포인터(RIP)가 커널의 IPI Hard IRQ 핸들러로 점프!
   - IPI 핸들러는 CPU 0에 **`NET_RX_SOFTIRQ` 처리 예약 플래그(bit 3)** 를 켜둠 (`__raise_softirq_irqoff`).
4. **[CPU 0, Hard IRQ 종료 직전 `irq_exit()` → 인라인 SoftIRQ 실행!]**
   - Hard IRQ 핸들러가 끝나고 `L0`로 돌아가기 직전, 커널 함수 `irq_exit()`가 *"어? 방금 `NET_RX_SOFTIRQ` 예약돼 있네? 지금 이 자리에서 바로 처리하고 가자!"* 하고 **인라인(inline)으로 `__do_softirq()` → `net_rx_action()` → `process_backlog()`** 를 바로 호출!
   - 여기서 **eBPF 훅 `handle_softirq_entry`** 가 **함수 호출처럼 인라인으로 즉시 실행**되어, `irq_stats_map[0]`에 `in_irq_mask |= 2`, `softirq_start_ns = now`를 적음!
5. **[CPU 0, 200µs 동안 `L0`는 산 채로 얼어있음!]**
   - `net_rx_action()`이 K개(예: 150~300개)의 UDP 패킷을 IP/UDP 계층 통과시켜 `10.10.0.2:9000` 소켓 수신 큐로 배달하고 CPU 5의 `udp_sink`를 깨움.
   - 이 수십~수백 µs 동안 **`__schedule()`은 0번 호출, `sched_switch`도 0번!**
   - `L0` 입장에서는:
     - **벽시계(`CLOCK_MONOTONIC`)** 는 200µs 흘렀음 → `wall_hold_ns`가 20µs → 220µs로 **11배 팽창!**
     - **자기 CPU 시간(`CLOCK_THREAD_CPUTIME_ID`)** 은 커널이 인터럽트 시간을 `L0`에 청구하지 않으므로 **20µs 그대로 고정!** → `stolen_ns = wall_hold_ns - cpu_hold_ns ≈ 200µs`!
   - **`FlexGuard` 입장에서는**: `sched_switch`가 한 번도 안 터졌으므로 **`num_preempted_cs == 0`** → *"CPU 0 아주 평화롭네? 다들 무한 스핀해!"* 하고 대참사 발생!
6. **[CPU 0, SoftIRQ 종료 → `L0` 해동]**
   - 패킷 처리를 다 끝내면 **eBPF 훅 `handle_softirq_exit`** 가 실행되어 `in_irq_mask` 비트를 끄고(`&= ~2`), `softirq_total_ns`와 `softirq_sum_sq_us`($\sum D^2$)를 누적.
   - 이제서야 아까 저장해 뒀던 `L0`의 레지스터를 복원해 `L0`가 중단됐던 CS 코드 다음 줄부터 마저 실행!
7. **[CPU 5, 하수구 비우기]**
   - 방금 5단계에서 깨어난 `udp_sink`(CPU 5)가 `recvmmsg()`로 소켓 큐의 패킷들을 조용히 퍼내서 비움. (CPU 0~3에 일절 안 들름!)

> **eBPF 5개 훅도 똑같이 정리!**  
> `bpf/irq_mon.bpf.c`의 5개 함수(`handle_irq_entry/exit`, `handle_softirq_entry/exit`, `handle_sched_switch`)는 **절대 따로 돌아가는 스레드가 아닙니다.**  
> 커널 코드에 미리 뚫려있는 5개의 갈고리(Tracepoint)에 **콜백 함수처럼 붙어있다가**, 해당 이벤트가 발생하는 바로 그 CPU에서 **커널 실행 흐름 중에 10~30나노초 잠깐 실행되고 즉시 리턴**하는 초경량 코드 조각입니다.

---

# 2강. 6개 CPU 코어 완전 입주자 지도 (중요 / 안중요 / 비가시)

이제 위 개념을 바탕으로 **CPU 0 ~ CPU 5에 누가 살고 있는지** 완벽하게 정리합니다.

## 2-1. 6-Core 전체 입주자 표 (발표자료 정답판)

| 코어 | 분류 | 입주자 이름 | 정체 (프로세스 / 스레드 / 비스레드) | 스케줄링 정책 (우선순위 서열) | 역할 & 핵심 특징 |
| :---: | :---: | :--- | :--- | :--- | :--- |
| **CPU 0** | **중요** | **`L0`** | `bench` 스레드 (`std::thread`) | `SCHED_FIFO` **prio 10** (RT) | Data Plane 락 워커 0. IRQ를 직접 맞는 **타겟(피해) 코어** |
| **CPU 0** | **중요** *(Mode A만)* | **`fifo_thread`** | `bench` 스레드 (`std::thread`) | `SCHED_FIFO` **prio 99** (최강 RT) | `--mode fifo99` 시에만 생성. `L0`를 강제 선점(**가시 `sched_switch` 유발**) |
| **CPU 0** | **비가시** | **Hard IRQ(IPI) + Inline `NET_RX_SOFTIRQ`** | **스레드 아님** (커널 인터럽트 컨텍스트) | **우선순위 초월** (FIFO 10도 강제 중단) | Mode B 주 간섭원. `sched_switch` 없이 `L0`를 멈춰 세움 |
| **CPU 0** | **비가시** | **eBPF Tracepoint 5개** | **스레드 아님** (커널 JIT 콜백) | 커널 이벤트 인라인 실행 | `irq_stats_map[0]`, `fg_state_map`, `irq_dur_ring_map[0]` 즉시 갱신 |
| **CPU 0** | *(감시)* | **`ksoftirqd/0`** | 커널 스레드 (`task_struct` O) | `SCHED_OTHER` | 스필오버 감시 대상 (**실험 중 0회 유지 검증**) |
| **CPU 0** | *(없음!)* | ~~`B0`~~ | — | — | **없음!** (아래 2-2 참조) |
| **CPU 1** | **중요** | **`L1`** | `bench` 스레드 (`std::thread`) | `SCHED_FIFO` **prio 10** (RT) | Data Plane 락 워커 1. 경합 시 스핀 vs 파킹 결정 |
| **CPU 1** | **안중요** | **`B1`** | `bench` 스레드 (`std::thread`) | `SCHED_IDLE` **prio 0** (최하위) | `L1`이 `futex_wait()`로 **잠들었을 때만 실행** (4KB L1d 연산) |
| **CPU 2** | **중요** | **`L2`** | `bench` 스레드 (`std::thread`) | `SCHED_FIFO` **prio 10** (RT) | Data Plane 락 워커 2 (`L1`과 동일) |
| **CPU 2** | **안중요** | **`B2`** | `bench` 스레드 (`std::thread`) | `SCHED_IDLE` **prio 0** (최하위) | 배경 워커 2 (`B1`과 동일) |
| **CPU 3** | **중요** | **`L3`** | `bench` 스레드 (`std::thread`) | `SCHED_FIFO` **prio 10** (RT) | Data Plane 락 워커 3 (`L1`과 동일) |
| **CPU 3** | **안중요** | **`B3`** | `bench` 스레드 (`std::thread`) | `SCHED_IDLE` **prio 0** (최하위) | 배경 워커 3 (`B1`과 동일) |
| **CPU 4** | **안중요** *(통제)* | **`main`** *(Control Plane 겸임)* | `bench` 메인 스레드 | `SCHED_OTHER` **prio 0** *(FIFO 금지)* | 캘리브레이션, eBPF 로드/mmap, **10ms 주기 `ControlPlane::tick()`**, 종료 후 CSV 4종 기록 |
| **CPU 5** | **안중요** *(외부)* | **`udp_burst_sender`** | **별도 프로세스** (`ns_tx` netns) | `SCHED_OTHER` **prio 0** *(FIFO 금지)* | `veth_tx`로 UDP 패킷 버스트 송신 (`sendmmsg`) |
| **CPU 5** | **안중요** *(외부)* | **`udp_sink`** | **별도 프로세스** (`root` netns) | `SCHED_OTHER` **prio 0** *(FIFO 금지)* | `veth_rx`(`10.10.0.2:9000`)에서 UDP 패킷 드레인 (`recvmmsg`) |

## 2-2. 왜 CPU 0에는 `B0`가 없고 CPU 1~3에만 `B1~B3`가 있는가?
- CPU 0은 `L0`가 락을 쥐고 IRQ 폭격을 맞는 **피해자 코어**입니다.
- 우리가 평가하고 싶은 시스템의 가치는 **"락 보유자(`L0`)가 IRQ에 갇혀 못 움직일 때, 나머지 3개 코어(CPU 1~3)의 대기자(`L1~L3`)들이 무식하게 스핀하며 CPU를 태우지 않고 제때 잠들어서, 같은 코어에 대기 중인 저우선순위 작업(`B1~B3`)을 얼마나 많이 처리해 주는가(`bg_ops/s`, `avg_bg_cpu_pct`)?"** 입니다.
- 만약 `L1~L3`가 `SCHED_FIFO 10`으로 헛스핀을 돌면 우선순위 절대 서열 때문에 `SCHED_IDLE 0`인 `B1~B3`는 단 1사이클도 못 돌고 **100% 굶어 죽습니다(Starvation)**. 반대로 `L1~L3`가 `futex_wait()`로 잠드는 순간 리눅스 스케줄러가 즉시 `B1~B3`를 깨워 실행합니다!

## 2-3. 스케줄링 서열 & 안전장치 2가지
우선순위 절대 서열 (위에서 아래로 갈수록 약함):
> **커널 인터럽트 (Hard IRQ / Inline SoftIRQ)** $\gg$ **`SCHED_FIFO 99` (`fifo_thread`)** $>$ **`SCHED_FIFO 10` (`L0~L3`)** $>$ **`SCHED_OTHER 0` (`main`, `udp_*`)** $\gg$ **`SCHED_IDLE 0` (`B1~B3`)**

- **VM Freeze Guard (`src/pinning.h:63-72`, `src/bench.cpp:1397`)**:
  - CPU 4·5에 `SCHED_FIFO`를 걸면 SSH나 OS 관리 프로세스까지 굶어 VM이 영구 먹통이 되므로 코드에서 즉시 차단(`exit(1)`).
  - `main()` 시작 시 `alarm(duration + warmup + 15)`를 걸어 혹시 락 데드락이 나도 강제 종료.
- **Linux 6.12+/7.0 `fair_server` 해제 (`scripts/run_sweeps.py:97-119`)**:
  - 최신 리눅스 커널은 `SCHED_FIFO`가 코어를 100% 독점하는 걸 막으려고 5%씩 강제로 뺏는 `fair_server` 기능이 켜져 있습니다. `run_sweeps.py`가 실험 전 CPU 0~3의 `fair_server/runtime`을 `0`으로, `sched_rt_runtime_us`를 `-1`로 꺼두어 `L0~L3` 측정 오염을 막습니다 (CPU 4~5는 안전을 위해 그대로 둠).

---

# 3강. 메모리·캐시·`mmap`·`SWMR` 밑바닥 강의 — RAM에 있나, 캐시에 있나?

*"`mmap`은 캐시에 있는 건가 메모리에 있는 건가? `SWMR`은? `SampleRing`은?"* — 이 질문에 대한 완벽한 해답입니다.

## 3-1. 대원칙 ①: "본적지(진짜 집)"는 전부 메인 메모리(RAM)이고, 캐시는 "CPU 옆 책상"이다!

많은 사람들이 *"이 변수는 캐시에 저장되고, 저 변수는 RAM에 저장된다"* 고 오해하는데, 사실은 이렇게 작동합니다:

```text
  [ CPU 0 ]          [ CPU 1 ]          [ CPU 2 ]          [ CPU 3 ]          [ CPU 4 ]
  L1d (48KB)         L1d (48KB)         L1d (48KB)         L1d (48KB)         L1d (48KB)
  L2  (개인)          L2  (개인)          L2  (개인)          L2  (개인)          L2  (개인)
      \                  \                  |                  /                  /
       ================= [ 공용 L3 캐시 (LLC) — 캐시 일관성(MESI) 관리 ] =================
                                            |
                         [ 물리 메인 메모리 (RAM / DRAM) — 모든 데이터의 본적지 ]
```

1. 커널 데이터든, `mmap`이든, `SWMR`이든, 스택 변수든, 힙 벡터든 **모든 데이터의 물리적 본적지는 100% 메인 메모리(RAM)** 입니다.
2. **캐시(L1/L2/L3)** 는 프로그래머가 `malloc_in_cache()` 같은 걸로 따로 할당하는 공간이 **아닙니다!**
3. 어떤 CPU 코어가 RAM의 특정 주소를 읽거나 쓰면, **CPU 하드웨어가 자동으로 그 주변 64바이트 덩어리(Cache Line)를 자기 옆 책상(L1 → L2 → L3 캐시)으로 복사해 올려두고** 작업합니다.
4. 따라서 **"이 구조체는 L1d 캐시에 상주한다"** 라는 말의 진짜 뜻은:
   > *"본적지는 RAM이지만, 크기가 작고(예: `bg_buf` 4KB < L1d 48KB) 남의 코어가 건드리지 않아서, 한 번 올라온 뒤로는 RAM까지 내려갈 필요 없이 계속 자기 코어 L1d 책상에서 100% 히트하며 돈다!"* 라는 뜻입니다!

---

## 3-2. 대원칙 ②: 커널 메모리 vs 유저 메모리 vs `mmap` 공유 메모리의 물리적 정체

물리 RAM은 그냥 똑같은 거대한 아파트(4KB짜리 방 = 페이지 프레임들의 모임) 1채입니다. 누가 어느 방에 들어갈 수 있는지는 **페이지 테이블(열쇠 꾸러미)** 이 결정합니다.

- **일반 유저 메모리 (스택/힙)**: `bench` 프로세스의 열쇠 꾸러미에만 등록된 RAM 방. (커널은 전체 다 볼 수 있지만, 유저는 자기 방만 접근 가능)
- **일반 커널 메모리**: 커널 열쇠 꾸러미에만 등록된 RAM 방. 유저 코드가 직접 읽으려 하면 즉시 `Segmentation Fault`로 죽음! 그래서 원래 유저가 커널 통계를 보려면 **`bpf()` 같은 시스템 콜**을 호출해 커널 모드로 진입했다가 데이터를 복사해 와야 함(수백 ns ~ 수 µs 낭비).
- **우리 프로젝트의 `mmap` (`BPF_F_MMAPABLE` + `MAP_SHARED`)의 정체**:
  ```text
  [커널 eBPF 코드]  ──(커널 가상주소)──┐
                                      ▼
                            [ 똑같은 물리 RAM 방 1개 (4KB) ]  ← 복사 0번! (Zero-Copy!)
                                      ▲
  [유저 bench 코드] ──(유저 가상주소)──┘  (mmap이 유저 페이지 테이블에 똑같은 물리 방을 연결!)
  ```
  - **복사본을 2개 만든 게 아니라, 똑같은 물리 RAM 방 1개에 문(가상주소)을 2개 뚫어놓은 것!**
  - 그래서 **CPU 0의 커널 eBPF 훅**이 `irq_stats_map[0].in_irq_mask = 2`를 쓰면:
    - 일단 CPU 0의 L1 캐시에 써짐(Modified 상태).
    - 10나노초 뒤 **CPU 1의 유저 스레드 `L1`** 이 일반 C 포인터로 `irq_map[0].in_irq_mask`를 읽음 (**시스템 콜 0회!**).
    - 그러면 CPU 하드웨어의 **캐시 일관성 프로토콜(MESI)** 이 알아서 CPU 0의 L1 캐시에 있던 최신 64바이트를 L3 인터커넥트를 타고 **CPU 1의 L1 캐시로 직접 배달**해 줍니다! (RAM까지 갔다 올 필요도 없이 코어 간 캐시 전송, 약 20~40ns!)

---

## 3-3. 대원칙 ③: 왜 미친 듯이 `alignas(64)`와 Hot/Cold 분리를 했는가? (False Sharing 방지)

CPU 하드웨어는 데이터를 4바이트(`uint32_t`) 단위가 아니라 **무조건 64바이트 덩어리(Cache Line)** 단위로 주고받습니다.

만약 `irq_cpu_stats`를 분리하지 않고 한 덩어리에 다 몰아넣었다면?
- CPU 0의 eBPF가 `softirq_exit` 때 누적 통계(`softirq_total_ns`, `softirq_sum_sq_us` 등 — Control Plane이 10ms 뒤에나 쓸 값!)를 고칠 때마다,
- 같은 64바이트에 붙어있는 `in_irq_mask`까지 싸잡혀서 CPU 1~3의 캐시가 무효화됩니다(**False Sharing = 가짜 공유**).

그래서 **물리적으로 64바이트 경계를 칼같이 잘랐습니다 (`bpf/shared_structs.h:43-60`)**:

```text
irq_cpu_stats (128 Bytes = 정확히 캐시라인 2칸, 64B 정렬)
┌──────────────────────────────────────────────────────────────────────┐
│ Cache Line 0 [Offset 0 .. 63]  —  HOT (Data Plane L0..L3 전용!)      │
│  [0..3]   in_irq_mask      (4B)  : bit0=HardIRQ, bit1=SoftIRQ        │
│  [4..7]   cur_softirq_vec  (4B)  : 현재 SoftIRQ 종류 (3=NET_RX)      │
│  [8..15]  hardirq_start_ns (8B)  : Hard IRQ 시작 시각                │
│  [16..23] softirq_start_ns (8B)  : SoftIRQ 시작 시각                 │
│  [24..63] _hot_pad[5]      (40B) : ◀ 벽! 뒤쪽과 캐시라인 완전 격리!  │
├──────────────────────────────────────────────────────────────────────┤
│ Cache Line 1 [Offset 64 .. 127] — COLD (Control Plane CPU 4 전용!)   │
│  [64..71]  hardirq_total_ns     (8B)                                 │
│  [72..79]  hardirq_cnt          (8B)                                 │
│  [80..87]  softirq_total_ns     (8B)                                 │
│  [88..95]  softirq_cnt          (8B)                                 │
│  [96..103] softirq_sum_sq_us    (8B) : 2차 모멘트 E[D^2] 계산용      │
│  [104..111] softirq_max_ns      (8B)                                 │
│  [112..119] sched_switch_cnt    (8B)                                 │
│  [120..127] ksoftirqd_switch_cnt(8B) : 스필오버 감시용               │
└──────────────────────────────────────────────────────────────────────┘
```
- `L1~L3`(Data Plane)는 **오직 Cache Line 0만** 읽습니다 → Cache Line 1이 아무리 변해도 캐시 오염 0!
- `main`(Control Plane, CPU 4)은 **10ms마다 Cache Line 1**의 누적값 차분만 읽습니다!

---

## 3-4. 대원칙 ④: `SWMR 이중 버퍼(PolicyDoubleBuffer)`는 캐시와 RAM에서 어떻게 움직이는가?

- **물리적 본적지**: `bench` 프로세스의 유저 RAM (`run_benchmark()` 스택 영역).
- **구조**: 똑같이 생긴 정책표 2장(`tables_[0]`, `tables_[1]`) + "지금 몇 번 표가 진짜냐?"를 가리키는 이정표 1개(`active_idx_`, **별도 64B 캐시라인**).
- **왜 SWMR (Single Writer, Multiple Readers) + 이중 버퍼인가?**
  - 만약 정책표가 **1장**뿐인데 CPU 4(`main`)가 그 표의 `tau_base`와 `expected_irq`를 고치는 도중에 CPU 1(`L1`)이 읽어버리면? 반은 옛날 값, 반은 새 값이 섞인 **찢어진 데이터(Torn Read)** 를 읽게 됩니다! 그렇다고 정책표에 또 락(mutex)을 걸면 락을 잡으려고 또 락을 잡는 주객전도가 됩니다.
- **캐시 위에서의 실제 움직임 (이게 예술입니다!)**:
  1. **평소 9.999ms 동안**: CPU 4는 잠들어 있고 아무것도 안 씁니다. 그러면 `active_idx_`와 현재 활성 표(`tables_[0]`)가 **CPU 0, 1, 2, 3 각자의 L1 캐시에 `Shared(S)` 상태로 복사되어 상주**합니다! 4개 코어가 동시에 아무리 읽어도 충돌 0, **0.44 나노초** 만에 읽음!
  2. **10ms가 딱 되는 순간**: CPU 4(`main`)가 깨어나서 **아무도 안 보고 있는 뒷면 표(`tables_[1]`)** 에만 새 정책을 천천히 씁니다. (CPU 0~3이 보고 있는 `tables_[0]` 캐시는 **1바이트도 안 건드림!**)
  3. **발행(Publish) 1줄**: 다 쓰고 나면 마지막에 딱 한 줄 `active_idx_.store(1, memory_order_release)`를 실행합니다!
  4. **다음 조회 순간**: CPU 0~3은 바뀐 `active_idx_`(1)와 새 `tables_[1]`을 각자 L1 캐시로 딱 한 번만 당겨오고, 그다음 10ms 동안 다시 L1 캐시 히트 100%로 초고속 주행합니다!

---

# 4강. 프로젝트의 모든 자료구조 완전 도감 (빠짐없이 전수 정리)

프로젝트 전체에 등장하는 **모든 자료구조**를 4개 계층으로 빠짐없이 나열했습니다.

## 4-1. [계층 1] 커널 ↔ 유저 `mmap` 공유 맵 3개 (`bpf/shared_structs.h`, `bpf/irq_mon.bpf.c`)

| 이름 (BPF Map / C 구조체) | 물리적 위치 & 매핑 | 크기 & 정렬 | 누가 언제 갱신(Write)? | 어떨 때 누가 사용(Read)? |
| :--- | :--- | :--- | :--- | :--- |
| **`irq_stats_map`**<br>`struct irq_cpu_stats[16]` | 커널 RAM 1페이지(4KB) ↔ `bench`에 **`PROT_READ` `mmap`** | 엔트리당 **128B** (Hot CL0 64B + Cold CL1 64B) | **커널 eBPF 5개 훅**이 Hard IRQ / SoftIRQ / `sched_switch` **발생 즉시** 해당 CPU 슬롯 갱신 | • **CL0(Hot)**: `irqware_d`/`irqware_c` 경합 대기자가 진입 시 + **매 8스핀마다**<br>• **CL1(Cold)**: CPU 4 `main`이 **10ms마다** 차분 + 시작/끝 통계 |
| **`fg_state_map`**<br>`struct fg_state` (1개) | 커널 RAM 1페이지(4KB) ↔ `bench`에 **`PROT_READ \| PROT_WRITE` `mmap`** | **128B** (CL0: `workers[4]`, CL1: `num_preempted_cs`, `total_preempt_events`) | • **유저 `L0~L3`**: 시작 시 `tid` 등록, `FlexGuard` CS 진입/탈출 시 `in_cs` 토글<br>• **커널 `handle_sched_switch`**: 문맥전환 시에만 `is_preempted` 및 `num_preempted_cs` 증감 | • `FlexGuardLock` 대기자가 경합 시 + **매 8스핀마다** `num_preempted_cs == 0` 확인<br>• `main`이 시작/끝 `total_preempt_events` 차분 출력 |
| **`irq_dur_ring_map`**<br>`struct irq_dur_ring[16]` | 커널 RAM 2페이지(8KB) ↔ `bench`에 **`PROT_READ` `mmap`** | 엔트리당 **320B** (CL0: `write_idx`, CL1~4: `dur_us[64]`) | **커널 `handle_softirq_exit`** 가 SoftIRQ **종료 시마다** 개별 길이(`dur_ns/1000`)를 64칸 링에 기록 | **v5 B-1 비침습 확장 슬롯**: 현재 Gate 3에서는 미사용(0 ns 간섭). 향후 Gate 4(`irqware_mrl`)가 10ms마다 읽어 경험적 MRL 계산용 |

---

## 4-2. [계층 2] 유저 Data Plane ↔ Control Plane 핵심 공유 구조체 (`src/`)

*(물리적 본적지: 모두 `bench` 프로세스 `run_benchmark()` 스택 RAM, 워커 스레드들이 포인터/참조로 공유, 하드웨어 캐시로 자동 이동)*

| 이름 (파일) | 내부 필드 & 캐시라인 분리 | 누가 언제 갱신(Write)? | 어떨 때 누가 사용(Read)? |
| :--- | :--- | :--- | :--- |
| **`PolicyDoubleBuffer policy`**<br>(`src/control_plane.h:41-86`) | • `PolicyTable tables_[2]` (각 `alignas(64)`, ~192B): `budget_normal_disc[4]`, `budget_in_irq_disc[4]`, `tau_base_cont[4]`, `expected_irq_ns[4]`, `cpark_ns`<br>• `alignas(64) atomic<uint32_t> active_idx_` (별도 CL) | **Single Writer**: CPU 4 `main`이 시작 전 1회 초기화 + **10ms마다** `ControlPlane::tick()`에서 비활성 슬롯 작성 후 `active_idx_` 플립 (`release`) | **Multiple Readers**: CPU 0~3의 `irqware_d`/`irqware_c` 대기자가 **경합 시 + 매 8스핀마다** `active_idx_.load(acquire)`로 Lock-free 읽기 |
| **`SampleRing sample_rings[4]`**<br>(`src/timing.h:153-171`) | 코어별 `alignas(64)` (각 1,088B):<br>• `atomic<uint64_t> write_idx`<br>• `atomic<uint64_t> slots[128]` (128칸 순환 버퍼) | **코어별 Single Producer**: 각 `L_c`가 **매 CS 종료 직후 (1/1 매 반복!)** 자신의 **`wall_hold_ns`** (보유시간!)를 `push()` (`release`) | **Single Consumer**: CPU 4 `main`이 **10ms마다** `copy_ring_samples(c)`로 최근 최대 128개를 자기 로컬 `scratch_[128]`에 복사해 CDF $\tau^*$ 계산 |
| **`IrqAwareFutexLock`**<br>(`src/locks.h:70-161`) | **캐시라인 2칸 분리**:<br>• CL0: `alignas(64) atomic<uint32_t> state_` (`0`=해제, `1`=잠김, `2`=대기자있음)<br>• CL1: `alignas(64) atomic<int32_t> owner_cpu_` (`-1` 또는 `0..3`) | `L0~L3`가 락 획득 시 `state_=1(or 2)`, `owner_cpu_=my_cpu` / 파킹 직전 `state_=2` / `unlock()` 시 `owner_cpu_=-1`, `state_=0` (+ `prev==2`면 `futex_wake`) | `L0~L3`가 획득/스핀 중 `state_` 감시 + 경합 시 **`owner_cpu_`를 읽어 "어느 코어가 락을 쥐고 있나?" 확인** 후 `irq_stats_map[owner_cpu]`와 `PolicyTable[owner_cpu]` 조회 |
| **비교용 락 객체 3종**<br>(`src/locks.h:182-342`) | `BackoffLock::state_`, `MutexLock::mtx_`, `AdaptiveMutexLock::mtx_` (전부 `alignas(64)`) | `L0~L3`가 `lock()`/`unlock()` 시 갱신 | `L0~L3`가 락 경합 시 사용 |

---

## 4-3. [계층 3] 워크로드 연산 버퍼 (캐시 계층 의도적 설계!)

| 이름 | 물리적 위치 & 캐시 상주성 | 크기 / 정렬 | 누가 언제 쓰나? | 설계 의도 |
| :--- | :--- | :--- | :--- | :--- |
| **`shared_counter`** + **`shared_buf[32]`** | `run_benchmark()` 스택 (공유 RAM → **락 보유 코어 L1d로 계속 캐시라인 이동**) | `8B` + `256B` (4 CL), 각 `alignas(64)` | `L0~L3`가 **CS 내부에서만** 독점 수정 (`bench.cpp:862-863`) | 실제 멀티스레드 CS의 공유 캐시라인 이동 비용 반영 + 종료 시 `shared_counter == sum(total_ops)` 무결성 검증 |
| **`local_buf[32]`** | 각 `L0~L3` 스레드 스택 (**자기 코어 L1d 상주**) | `256B` (4 CL), `alignas(64)` | 각 `L_c`가 **Non-CS 구간**에서만 수정 | 락 바깥의 순수 로컬 작업 모사 (코어 간 캐시 충돌 0) |
| **`bg_buf[512]`** | 각 `B1~B3` 스레드 스택 (**48KB L1d 안에 100% 상주!**) | `4KB`, `alignas(64)` | 각 `B_i`가 `L_i` 파킹 중일 때 500 step 단위 수정 | **L3 캐시 오염 0** — 배경 작업이 돌아도 `L0~L3`의 캐시를 밀어내지 않도록 의도적으로 4KB로 설계 |
| **`int_buf[32]`** | Mode A `fifo_thread` 스택 (CPU 0 L1d) | `256B`, `alignas(64)` | Mode A `fifo99` 버스트 busy-wait 중에만 수정 | `fifo_burst_us`만큼 정확히 CPU 0 점유 |

---

## 4-4. [계층 4] Control Plane 내부 · 동기화 · 측정 결과 · 네트워크 버퍼

| 이름 | 물리적 위치 | 누가 언제 갱신? | 어떨 때 누가 사용? |
| :--- | :--- | :--- | :--- |
| **`ControlPlane` 내부 상태**<br>(`prev_stats_[4]`, `ewma_rms_D_us_[4]`, `ewma_mean_D_us_[4]`, `scratch_[128]`, `trace_`) | `run_benchmark()` 스택 + `trace_`는 시작 전 `reserve()`된 **힙** (CPU 4) | CPU 4 `main`이 **10ms마다** `tick()` 안에서 직전 스냅샷 차분, EWMA 갱신, `scratch_` 정렬, `trace_.push_back()` | `tick()` 자체 연산 (런타임 `malloc` 0회!) + 종료 후 `main`이 `<tag>_ctrl_trace.csv` 저장 |
| **동기화 플래그 4종**<br>(`ready_count`, `start_futex`, `phase`, `stop_flag`) | `run_benchmark()` 스택 (각 `alignas(64)`, 4개 독립 CL) | `ready_count`: 워커 준비 시 +1 / 나머지 3개: `main`이 단계 전환(`0=warmup → 1=measure → 2=stop`) 시 기록 | 모든 워커가 매 반복 `phase`를 relaxed load로 확인 (평소 각 코어 L1에 Shared 상주) |
| **`lock_res[4]`** (내부 `samples` 벡터 포함) | `run_benchmark()` 스택 + `samples`는 `SCHED_FIFO` 진입 전 `resize()+clear()`로 **사전 폴트(pre-fault)된 힙** (최대 2M개/코어) | `L0~L3`가 `phase==1` 동안 매 반복 `{ts, wait, wall_hold, cpu_hold, stolen}` 기록 + 종료 시 `rusage`/ops 기록 | 종료 후 `main`이 정렬/백분위(P50/P99) 계산 후 `summary.csv`, `per_core.csv`, `<tag>_samples.csv` 저장 |
| **`bg_res[3]`, `fifo_res`** | `run_benchmark()` 스택 (각 `alignas(64)`) | 각 스레드 종료 직전 1회 기록 | 종료 후 `main`이 CSV 및 콘솔 요약 출력 |
| **`udp_burst_sender` 버퍼**<br>(`payload`, `iovs`, `msgs`, `env_logs[8192]`) | **별도 프로세스 힙** (`calloc`, CPU 5) + 커널 `SO_SNDBUF=4MB` | 시작 시 1회 할당 (루프 내 0 malloc). `env_logs`는 Exp 5에서 10ms마다 RAM 기록 | 매 버스트 `sendmmsg()` 호출 + 종료 시 `env_logs` CSV flush |
| **`udp_sink` 버퍼**<br>(`bufs[64][256]`, `iovs`, `msgs`) | **별도 프로세스 정적(BSS)/스택** (CPU 5) + 커널 `SO_RCVBUF=8MB` | 매 `recvmmsg()` 호출 시 커널이 도착 패킷 복사 | 소켓 수신 버퍼 드레인 전용 (내용 즉시 폐기) |
| **커널 `softnet_data` 백로그 큐** | **커널 CPU 0 per-CPU RAM** (`netdev_max_backlog=16384`) | CPU 5 `veth_xmit()` → `enqueue_to_backlog(skb, cpu=0)`가 적재 | CPU 0의 인라인 `NET_RX_SOFTIRQ` (`process_backlog()`)가 꺼내어 UDP 소켓 큐로 배달 |

---

# 5강. 누가 호출하고 / 언제 갱신하고 / 어떨 때 갖다 쓰나? (4대 루프 & 시퀀스)

전체 시스템이 살아 움직일 때 **서로 다른 속도로 돌아가는 4개의 톱니바퀴(루프)** 로 이해하면 절대 안 헷갈립니다.

## 5-1. 4대 톱니바퀴 (빠른 순 → 느린 순)

| 톱니바퀴 | 언제 돌아가나? (주기/트리거) | 누가 호출하나? (코어 & 주체) | 무엇을 읽나? | 무엇을 갱신하나? |
| :--- | :--- | :--- | :--- | :--- |
| **① 커널 인터럽트 & eBPF 톱니** | **이벤트 발생 즉시** (수 µs~수백 µs, 불규칙) | **CPU 0 커널** (비가시 컨텍스트가 eBPF 5개 훅 직접 호출) | 커널 tracepoint `ctx`, `fg_state_map` | `irq_stats_map[cpu]` (Hot CL0 + Cold CL1), `irq_dur_ring_map[cpu]`, `fg_state_map` |
| **② Data Plane 락 경합 톱니** | **락이 이미 잠겨있을 때(경합) + 스핀 8회마다** *(비경합 시엔 아예 안 돎!)* | **CPU 0~3 대기자** (`L0~L3` → `lock_with_policy()` → `get_*_spin_budget()`) | `state_`, `owner_cpu_`, `PolicyDoubleBuffer` (활성 슬롯), `irq_stats_map[owner_cpu]` (**Hot CL0만!**) | `state_`, `owner_cpu_` (획득/파킹/해제 시) |
| **③ CS 표본 생산 톱니** | **매 CS 끝날 때마다 (1/1)** (약 20~100 µs마다) | **CPU 0~3 각 워커** (`L0~L3` → `sample_rings[c].push()`) | `CLOCK_MONOTONIC`, `CLOCK_THREAD_CPUTIME_ID` | `sample_rings[c]` (128칸 SPSC), `lock_res[c].samples` (`phase==1`) |
| **④ Control Plane 정책 갱신 톱니** | **정확히 10ms마다** (`sleep_until_mono_ns`) | **CPU 4 `main` 스레드** (`ControlPlane::tick()`) | `irq_stats_map[0..3]` (**Cold CL1** 차분), `sample_rings[0..3]` (최대 128개 복사) | `PolicyDoubleBuffer` (**비활성 슬롯** 작성 후 `active_idx_` 플립), `prev_stats_`, `ewma_*`, `trace_` |

---

## 5-2. 대기자(Data Plane)가 락 정책별로 무엇을 갖다 쓰고 어떻게 판단하는가?

락이 비어있을 때(`state_ == 0 → 1` CAS 성공)는 **7개 락 모두 eBPF나 시계를 단 1번도 안 부릅니다!**  
**오직 락이 이미 잠겨서 경합(Contention)이 터졌을 때 + 스핀 8번 돌 때마다** 아래 표대로 예산을 결정합니다.

| 락 알고리즘 | 대기자(Data Plane)가 읽는 자료구조 | 시계(`now_mono_ns`) 호출? | 스핀 예산(`budget_ns`) 판단 공식 (실제 코드) | 조회 비용 (`--bench-overhead`) |
| :--- | :--- | :---: | :--- | :--- |
| **`ttas`** | 없음 | X | `UINT64_MAX` (끝까지 무한 스핀 → `B1~B3` 100% 기아) | — |
| **`flexguard`** | `fg_state_map->num_preempted_cs` | X | `num_preempted_cs == 0 ? UINT64_MAX : 0`<br>*(Mode A `fifo99`는 감지해 파킹, Mode B 인라인 SoftIRQ는 **맹점이라 무한 스핀!**)* | — |
| **`irqware_d`** (이산형 A) | `PolicyTable` (SWMR) + `irq_stats_map[oc].in_irq_mask` (Hot CL0) | **X (0회)** | `in_irq_mask != 0`이면 `budget_in_irq_disc[oc]` (`burst_regime ? 0 : tau_disc`),<br>아니면 `budget_normal_disc[oc]` (`tau_disc`) | no_irq: **0.44 ns**<br>in_irq: **0.52 ns** |
| **`irqware_c`** (연속형 B) | `PolicyTable` (SWMR) + `irq_stats_map[oc]` (Hot CL0: `in_irq_mask`, `*_start_ns`) | **IRQ 중일 때만 vDSO 1회** | ① `tau_base == 0`이면 즉시 `0` (CS 자체가 $C_{\text{park}}$보다 김)<br>② `mask1 != 0` → `start_ns` 읽기 → **`mask2` 이중 확인** (`(mask2 & mask1)==0`이면 방금 끝난 것이므로 `tau_base` 유지)<br>③ `elapsed = now - start_ns` (`> 5ms`면 VM 스톨 가드로 `0`)<br>④ `rem_irq = (exp_irq > elapsed) ? (exp_irq - elapsed) : (exp_irq / 2)` (꼬리 보호)<br>⑤ `est_total_wait = rem_irq + budget/2`<br>⑥ `rem_irq >= cpark_ns \|\| est_total_wait >= cpark_ns` → **`0` (즉시 파킹!)**<br>⑦ `else if (rem_irq > budget)` → `budget = rem_irq` (짧은 IRQ는 헛잠 방지, 끝까지 스핀!) | no_irq: **0.45 ns**<br>in_irq: **18.32 ns** |

---

## 5-3. 전체 시스템 구조도 & 1회 SoftIRQ 폭격 시퀀스 (Mermaid)

### 전체 구조도 (프로세스 · 스레드 · 커널 컨텍스트 · 메모리 계층 한눈에 보기)

```mermaid
flowchart TB
    subgraph CPU5["CPU 5 (SCHED_OTHER 0) — 별도 OS 프로세스 2개"]
        TX["프로세스 ②: udp_burst_sender\n(ns_tx netns, sendmmsg 발사대)"]
        RX["프로세스 ③: udp_sink\n(root netns, recvmmsg 하수구)"]
    end

    subgraph KERNEL["Linux Kernel Space (스레드 아님 = 비가시 컨텍스트)"]
        VETH["veth_tx -> veth_rx\n(RPS rps_cpus = 1 -> CPU 0 강제 배정)"]
        IPI["CPU 0 Hard IRQ (IPI)\n-> irq_exit() 인라인 __do_softirq()\n-> net_rx_action() (sched_switch 0회!)"]
        EBPF["eBPF 5개 Tracepoints (JIT 콜백)\nirq_handler_entry/exit, softirq_entry/exit, sched_switch"]
        MAP1[("irq_stats_map[16]\n[커널 RAM <-> 유저 mmap RO]\nCL0 HOT: in_irq_mask, start_ns, vec\nCL1 COLD: total_ns, cnt, sum_sq_us, ksoftirqd")]
        MAP2[("fg_state_map\n[커널 RAM <-> 유저 mmap RW]\nworkers[4], num_preempted_cs")]
        MAP3[("irq_dur_ring_map[16]\n[커널 RAM <-> 유저 mmap RO]\n64칸 개별 dur_us (Gate 4용)")]
    end

    subgraph BENCH["프로세스 ①: ./bench (단일 메모리 공간 공유, 스레드 8개)"]
        subgraph DATA["CPU 0 ~ 3 — Data Plane"]
            C0["CPU 0\nL0 (SCHED_FIFO 10)\n※ B0 없음! (Mode A 시 FIFO 99 추가)"]
            C13["CPU 1, 2, 3\nL1..L3 (SCHED_FIFO 10)\nB1..B3 (SCHED_IDLE 0, L1d 4KB)"]
            LOCK["IrqAwareFutexLock\nCL0: state_(0/1/2) | CL1: owner_cpu_"]
            RING[("SampleRing[0..3]\n128칸 SPSC (매 CS wall_hold_ns)")]
        end

        subgraph CTRL["CPU 4 — Control Plane"]
            MAIN["main 스레드 (SCHED_OTHER 0)\n10ms마다 ControlPlane::tick()\nCDF tau* + EWMA RMS(D) 계산\n종료 후 CSV 4종 출력"]
            SWMR[("PolicyDoubleBuffer (SWMR)\ntables_[0] <-> tables_[1]\n별도 CL: atomic active_idx_")]
        end
    end

    TX -->|"UDP 패킷 버스트"| VETH
    VETH -->|"CPU 0 softnet_data 적재 + IPI"| IPI
    IPI -.->|"L0를 sched_switch 없이 얼림\n(wall_hold 팽창, cpu_hold 고정)"| C0
    IPI -->|"소켓 수신 큐 배달 -> CPU 5 깨움"| RX
    IPI -->|"커널 이벤트 발화"| EBPF
    EBPF -->|"즉시 갱신"| MAP1
    EBPF -->|"sched_switch 시에만 갱신"| MAP2
    EBPF -->|"softirq_exit 시 기록"| MAP3

    C0 <-->|"락 경합/획득/해제"| LOCK
    C13 <-->|"락 경합/획득/해제\n(파킹 시 B1..B3 즉시 실행!)"| LOCK
    C0 & C13 -->|"매 CS 종료 시 1/1 push"| RING

    MAP1 -->|"Hot CL0 (0-copy 읽기\n경합 시 & 매 8스핀)"| C0 & C13
    SWMR -->|"Lock-free 활성 표 읽기\n(평소 L1 캐시 Shared 0.44ns)"| C0 & C13
    MAP2 -.->|"FlexGuard 전용 조회"| C0 & C13

    MAP1 -->|"Cold CL1 (10ms마다 차분)"| MAIN
    RING -->|"최근 128표본 복사 (10ms마다)"| MAIN
    MAIN -->|"뒷면 슬롯 작성 후\nactive_idx_ 1번 플립 (10ms마다)"| SWMR
```

### 1회 SoftIRQ 폭격 시 타임라인 시퀀스 (Mode B + `irqware_c`)

```mermaid
sequenceDiagram
    participant TX as CPU 5: udp_burst_sender (프로세스)
    participant K0 as CPU 0 커널 (IPI/SoftIRQ/eBPF, 비스레드)
    participant L0 as CPU 0: L0 (스레드, FIFO 10)
    participant L1 as CPU 1: L1 (스레드, FIFO 10)
    participant B1 as CPU 1: B1 (스레드, IDLE 0)
    participant M4 as CPU 4: main (스레드, OTHER 0)
    participant RX as CPU 5: udp_sink (프로세스)

    Note over M4: 10ms마다 Cold CL1 + SampleRing 읽어<br/>SWMR PolicyDoubleBuffer 뒷면 갱신 후 active_idx_ 플립

    L0->>L0: 락 획득 (state=1, owner_cpu=0) -> CS 진입
    TX->>K0: sendmmsg(K pkts) -> veth_rx (RPS=CPU 0) -> IPI 발사
    K0->>K0: Hard IRQ -> irq_exit() -> 인라인 NET_RX_SOFTIRQ 진입<br/>eBPF: irq_stats_map[0] CL0에 start_ns, in_irq_mask|=2 기록
    Note over L0: L0는 sched_switch 0회로 산 채로 얼음!<br/>(FlexGuard는 감지 불가!)

    L1->>L1: lock.lock(1) 경합! owner_cpu=0 확인
    L1->>K0: mmap 0-copy로 irq_stats_map[0] CL0 읽기 (in_irq_mask=2!)
    L1->>M4: SWMR 활성 PolicyTable 읽기 (L1 캐시 히트)
    L1->>L1: rem_irq = expected_irq - (now - start_ns) >= C_park -> budget = 0!
    L1->>L1: state=2 설정 -> futex_wait() 즉시 파킹 (Sleep)
    Note over B1: L1이 잠들자마자 CPU 1 스케줄러가<br/>B1(SCHED_IDLE 0) 즉시 실행 -> bg_ops 급상승!

    K0->>RX: UDP 패킷 소켓 큐 배달 -> CPU 5 udp_sink 깨워서 recvmmsg 드레인
    K0->>K0: eBPF softirq_exit: in_irq_mask&=~2 먼저 해제 -> start_ns=0 -> CL1 통계/sum_sq_us 갱신
    L0->>L0: L0 해동 -> CS 마저 완료 -> SampleRing[0].push(wall_hold_ns)
    L0->>L1: unlock() (state=0, prev==2) -> futex_wake()로 L1 기상
    Note over B1: L1(FIFO 10) 복귀 -> B1 즉시 양보
```

---

## 5-4. `./bench` 실행 시작부터 CSV 저장까지 전체 생애주기 (7단계)

1. **안전 가드**: `alarm(duration + warmup + 15)` 설정, 온라인 CPU 수 확인 (Mode B는 6 vCPU 필수).
2. **eBPF 로드 & `mmap`**: `BpfSession`이 `bpf/irq_mon.bpf.o`의 5개 tracepoint를 커널에 붙이고, 3개 맵을 `mmap` 매핑.
3. **CPU 4 고정 & 순수 캘리브레이션**: `main`을 조용한 CPU 4(`SCHED_OTHER 0`)에 고정하고 `CLOCK_THREAD_CPUTIME_ID`로 `iters_per_us` 측정 (CPU 0에서 하면 veth SoftIRQ에 오염되므로 반드시 CPU 4!).
4. **워커 생성 & 사전 폴트**: `B1~B3`(CPU 1~3, `SCHED_IDLE 0`), `L0~L3`(CPU 0~3, `samples` 사전 폴트 + `fg_map`에 `tid` 등록 후 `SCHED_FIFO 10`), (Mode A면 `fifo_thread` CPU 0 `SCHED_FIFO 99`) 생성 → 전원 `start_futex`에서 일제 출발!
5. **Warmup (`phase = 0`, 기본 500ms)**: 워커 정상 가동(`SampleRing` 채움), `main`은 10ms마다 `tick(false, 0)` 실행 (로그 미기록).
6. **Measure (`phase = 1`, 기본 5s / Exp 4는 12s)**: 전환 직전 CPU 0 eBPF 시작 스냅샷 캡처 → `L0~L3` `EventSample` 기록 + `B1~B3` `bg_ops` 카운트 + `main` 10ms마다 `tick(true, ms)` (SWMR 플립 + `trace_` 기록).
7. **Stop & 후처리 (`phase = 2`)**: eBPF 종료 스냅샷 → **내림차순 join (`FIFO 99 → FIFO 10 → IDLE 0`)** → `shared_counter == sum(total_ops)` 무결성 검증 → 백분위 계산 후 CSV 4종(`summary.csv`, `per_core.csv`, `*_samples.csv`, `*_ctrl_trace.csv`) 출력.

---

# 6강. 발표 Q&A 방어 치트시트 (교수님·청중 예상 질문 8선)

1. **Q. CPU 0에 왜 `B0`가 없나요?**  
   → CPU 0은 IRQ 폭격을 맞는 락 보유자(피해) 코어입니다. 우리가 보려는 것은 *"피해 코어(CPU 0)가 멈췄을 때, 나머지 대기자 코어(CPU 1~3)가 헛스핀을 멈추고 파킹해 배경 작업(`B1~B3`)에 CPU를 얼마나 양보하는가"* 이므로 `B1~B3`만 CPU 1~3에 배치했습니다.
2. **Q. `udp_sink`는 왜 따로 CPU 5에 띄우나요?**  
   → UDP 패킷을 소켓 수신 버퍼에서 빼주지 않으면 버퍼가 꽉 차서 패킷이 드롭됩니다. 그렇다고 CPU 0~3에 두면 유저 프로세스 간섭이 생기므로, 송신기(`udp_burst_sender`)와 수신 드레인(`udp_sink`)을 모두 CPU 5에 격리해 **오직 커널 인라인 `NET_RX_SOFTIRQ`만 CPU 0에 들어가도록** 순수하게 통제했습니다.
3. **Q. 인라인 SoftIRQ가 왜 "비가시(Invisible)"인가요? `ksoftirqd`랑 뭐가 다른가요?**  
   → 인라인 SoftIRQ는 별도 스레드가 아니라 Hard IRQ 종료 직전(`irq_exit`)에 스케줄러(`__schedule`)를 거치지 않고 현재 실행 중인 `L0`의 실행 흐름을 멈춰 세운 채 커널 컨텍스트에서 바로 돌아갑니다. 따라서 `sched_switch`가 0회라 `FlexGuard` 눈에 안 보입니다. 반면 `ksoftirqd/0`는 예산 초과 시 깨어나는 진짜 커널 스레드라 `sched_switch`에 보입니다. 우리는 `ksoftirqd_switch_cnt ≈ 0`을 검증해 순수 인라인 상태만 측정했습니다.
4. **Q. 유저 공간 락이 매번 커널 eBPF 맵을 읽으면 시스템 콜 때문에 느려지지 않나요?**  
   → `BPF_F_MMAPABLE`로 커널 RAM 페이지를 유저 주소 공간에 직접 `mmap`했기 때문에 **시스템 콜이 0회**입니다. 또한 경합이 없는 Fast-path에서는 아예 읽지 않고, 경합 시에만 Hot 캐시라인 1칸(64B)을 일반 메모리 읽기(하드웨어 MESI 캐시 전송)로 읽어 `irqware_d` ~0.5ns, `irqware_c` ~18ns에 불과합니다.
5. **Q. `irq_cpu_stats`를 왜 64바이트 Hot/Cold로 쪼갰나요?**  
   → CPU 캐시는 64바이트 단위로 이동합니다. Data Plane 대기자는 앞 64B(`in_irq_mask`, `start_ns`)만 읽고, Control Plane은 10ms마다 뒤 64B(누적 카운터)를 읽습니다. 같은 캐시라인에 두면 커널이 종료 통계를 쓸 때마다 대기자 코어 L1 캐시가 무효화되는 False Sharing이 터지므로 물리적으로 분리했습니다.
6. **Q. Control Plane은 별도 스레드인가요? CPU 0~3에 간섭을 안 주나요?**  
   → 별도 스레드가 아니라 **CPU 4의 `main` 스레드가 10ms마다 깨어나 직접 실행**합니다. 1회 연산이 ~0.35~0.38µs(CPU 4 점유율 0.004% 미만)이고, 정책 전달은 Lock-free SWMR 이중 버퍼의 `active_idx_` 원자적 플립 1번이라 CPU 0~3 간섭이 0입니다.
7. **Q. SWMR 이중 버퍼는 평소 RAM에서 읽나요, 캐시에서 읽나요?**  
   → 물리적 본적지는 유저 RAM이지만, 10ms 동안 아무도 안 고치므로 CPU 0~3 각자의 **L1 캐시에 Shared 상태로 상주**해 0.44ns로 읽습니다. 10ms마다 CPU 4가 아무도 안 보는 뒷면 슬롯만 고친 뒤 `active_idx_`를 뒤집을 때만 딱 1번 캐시가 갱신됩니다.
8. **Q. 왜 `SampleRing`에 대기자의 `wait_ns`가 아니라 보유자의 `wall_hold_ns`를 넣나요?**  
   → `wait_ns`는 내가 선택한 락 정책(스핀 vs 파킹)에 따라 값이 바뀌어 피드백 루프가 오염됩니다. 반면 보유자의 `wall_hold_ns`는 락 정책과 무관하게 순수한 **CS 길이 + IRQ 침탈 시간**을 반영하므로, 객관적인 CDF 최적 $\tau^*$를 구할 수 있습니다.
