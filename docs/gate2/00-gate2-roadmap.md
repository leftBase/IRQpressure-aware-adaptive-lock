# 00. Gate 2 전체 로드맵 (eBPF + `veth` SoftIRQ + Control Plane + `Ours`)

> **Gate 1(`docs/gate1/`)을 통과하셨습니다!**  
> 이제 이 연구의 핵심인 **커널 eBPF IRQ 감지기**, **인라인 `NET_RX_SOFTIRQ` 폭격기(`Mode B`)**, **SOSP '25 `FlexGuard` 맹점 대조**, 그리고 **제안 기법 2종(`ours_discrete` vs `ours_continuous`)** 을 빌드·주입·검증합니다.  
> 모든 기준은 [irq_aware_lock_benchmark_specification_v4.md](../irq_aware_lock_benchmark_specification_v4.md)와 Gate 1에서 실측한 VM 환경(`Linux 7.0.0-44-generic`, `$C_{\mathrm{park}} = 18\,\mu\text{s}$`)에 100% 맞춰져 있습니다.

---

## 전체 진행 순서 (`01` → `04`)

| 단계 | 문서 | `[실행 위치]` | 핵심 목표 | 예상 소요 |
| :---: | :--- | :--- | :--- | :---: |
| **1단계** | [01-wsl2-cross-compile-and-deploy.md](./01-wsl2-cross-compile-and-deploy.md) | **WSL2 → PowerShell → VM SSH** | WSL2에 `clang`/`libbpf-dev` 설치 → `make gate2` 4개 산출물 빌드 → `scp`로 `/home/clyde/irqlock` 주입 | 5분 |
| **2단계** | [02-veth-softirq-and-ebpf-check.md](./02-veth-softirq-and-ebpf-check.md) | **VM SSH 안** (`/home/clyde/irqlock`) | `--bench-overhead` 실행 + `setup_veth.sh` / eBPF 인라인 `NET_RX_SOFTIRQ` 동작 맛보기 점검 | 5분 |
| **3단계** | [03-gate2-verification-and-reading-results.md](./03-gate2-verification-and-reading-results.md) | **VM SSH 안** (`/home/clyde/irqlock`) | `verify_gate2.sh --skip-build` 자동 검증 통과 & Mode A/B 결과·CSV 4(`ctrl_trace.csv`) 해석 | 5분 |
| **4단계** | [04-troubleshooting-and-gate3-prep.md](./04-troubleshooting-and-gate3-prep.md) | **VM SSH 안** (`/home/clyde/irqlock`) | Gate 2 트러블슈팅 진단표 + Gate 3(`run_sweeps.py`, `plot_results.py`) 진입 전 `gate2_env_report.txt` 추출 | 5분 |

---

## Gate 2에 새로 추가된 파일 3분 요약

| 파일 | 역할 | 핵심 설계 (SPEC v4) |
| :--- | :--- | :--- |
| `bpf/shared_structs.h` | 커널 eBPF ↔ 유저 C++ 공용 64B 정렬 구조체 | `irq_cpu_stats` (128B), `fg_state` (128B) — 캐시라인 false sharing 0 |
| `bpf/irq_mon.bpf.c` | 5개 커널 Tracepoint eBPF 모니터 | Gate 1에서 실측한 Linux `7.0.0-44-generic` 오프셋 100% 일치(`_Static_assert` 검증) + `BPF_F_MMAPABLE` |
| `net/setup_veth.sh` / `teardown_veth.sh` | `ns_tx`(`veth_tx`) ↔ root(`veth_rx`) 세팅/정리 | `veth_rx` RPS = CPU 0(`rps_cpus=1`), GRO/LRO/GSO/TSO off, 정적 ARP |
| `net/udp_burst_sender.c` | CPU 5(`ns_tx`) `sendmmsg()` UDP 버스트 생성기 | `--burst_pkts K`, `--gap_us G`, Exp 4용 `--step_sec 3` 지원 |
| `net/udp_sink.c` | CPU 5(root ns) `recvmmsg()` UDP 수신 드레인 | CPU 0..3을 건드리지 않고 `10.10.0.2:9000` 버퍼를 즉시 비움 |
| `src/control_plane.h` | CPU 4 10 ms Control Plane + SWMR 더블 버퍼 | Variant A(8-격자 이산 CDF + 이진 스위치) & Variant B($O(M\log M)$ 연속 CDF + 경과시간 잔여 차감) |
| `src/locks.h` | 필수 7종 락 전체 완성 | `ttas`, `backoff`, `mutex`, `adaptive`, `flexguard`, `ours_discrete`, `ours_continuous` |
| `src/bench.cpp` | eBPF `mmap` + Mode B + `--bench-overhead` + CSV 4 | `ctrl_trace.csv` + `overhead.csv` 출력, `fg_preempt_events` 계측 |
| `scripts/verify_gate2.sh` | Gate 2 통과 기준 자동 검증기 | `--skip-build` 지원, 종료 시 `veth`/sender/sink 자동 정리(`trap`) |

---

## Gate 2 통과 기준 (SPEC v4 §10)

1. **Mode A (`fifo99`)**: `flexguard`가 스케줄러 선점을 감지(`fg_preempt_events > 0`)하고 `futex_wait`으로 park하여 `B1..B3`를 회복한다.
2. **Mode B (`veth` 인라인 SoftIRQ)**:
   - CPU 0에 인라인 `NET_RX_SOFTIRQ`가 강하게 발생하면서 `cpu0_ksoftirqd_cnt`는 `0` 근처를 유지한다.
   - `flexguard`는 인라인 SoftIRQ를 전혀 못 보고(`fg_preempt_events == 0`) `ttas`처럼 `B1..B3`를 기아 상태로 만든다.
   - 반면 **`ours_discrete`와 `ours_continuous` 둘 다** SoftIRQ를 감지해 `B1..B3` 처리량을 보존하고, `0%` 무부하(`cs_us=5`)에서는 `ttas` 대비 **`< 3%` 오버헤드**를 유지한다.
3. **무결성 & 오버헤드 계측**: 모든 실행이 `shared_counter` 무결성 단언을 0-race/0-deadlock으로 통과하고, `--bench-overhead`가 `ours_discrete` vs `ours_continuous`의 정확한 ns/µs 비용 차이를 기록한다.

준비되셨다면 바로 **[01-wsl2-cross-compile-and-deploy.md](./01-wsl2-cross-compile-and-deploy.md)** 로 넘어갑시다!
