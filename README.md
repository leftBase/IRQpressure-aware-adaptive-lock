# IRQ-Pressure-Aware Adaptive Futex Lock Benchmark

Linux (Ubuntu 24.04 VM, 6 vCPUs: CPU 0..5) 환경에서 IRQ/SoftIRQ 선점이 락 경합과 백그라운드 처리량에 미치는 영향을 측정하고, 2단계 IRQ-인지 적응형 Futex 락(`irqware_d` vs `irqware_c`)을 검증하기 위한 실험 저장소입니다.

## 문서 구조 (`docs/`)

- **전체 기준 스펙**
  - [docs/irq_aware_lock_benchmark_specification_v4.md](docs/irq_aware_lock_benchmark_specification_v4.md): **최종 기준 스펙 (Full v4: Discrete vs. Continuous, 1/1 128-slot SampleRing, `--warmup_ms 500`, 프리셋 스윕)**
  - [docs/v3 to v4 변경점과 가이드.md](docs/v3%20to%20v4%20변경점과%20가이드.md): v3 → v4 변경점 요약 및 최종 검증 가이드
  - [docs/spec.md](docs/spec.md) / [docs/gemini-spec-v1.ko.md](docs/gemini-spec-v1.ko.md): 이전 v1/v2 스펙 (참고용)
- **단계별 가이드 (Gate별 폴더 정리)**
  - **Gate 1 (완료 ✅)**: [docs/gate1/00-setup-roadmap.md](docs/gate1/00-setup-roadmap.md) (`00`~`05`: VM 세팅, RT Throttling 해제, WSL2 빌드·주입, Gate 1 검증 통과)
  - **Gate 2 (완료 ✅)**: [docs/gate2/00-gate2-roadmap.md](docs/gate2/00-gate2-roadmap.md) (`00`~`05`: eBPF + `veth` SoftIRQ + Control Plane + 7종 락 검증 통과, Extra 연구노트)
  - **Gate 3 (실행 & 스윕 아카이브)**:
    - [docs/gate3/00-gate3-roadmap-and-guide.md](docs/gate3/00-gate3-roadmap-and-guide.md): Gate 3 최초 실행 가이드 (Try 01)
    - [docs/gate3/02-try02-rebuild-and-pareto-guide.md](docs/gate3/02-try02-rebuild-and-pareto-guide.md): **Try 02 무지성 재빌드 & `6×7` 밀집 파레토 스윕 가이드**
    - [docs/try/README.md](docs/try/README.md): **회차별 스윕 아카이브 (`try/01`, `try/02`, ...)** — 휴리스틱, 입력 변수, 그래프, 포스트모템 영구 보관

## 디렉터리 구조 (현재: Gate 2 구현 완료)

```text
IRQpressure-aware-adaptive-lock/
├── Makefile                  # Gate 2: irq_mon.bpf.o, bench, udp_burst_sender, udp_sink 빌드
├── README.md
├── .gitignore
├── bpf/
│   ├── shared_structs.h      # 64B 정렬 eBPF <-> 유저 C++ 공용 구조체 (irq_cpu_stats, fg_state)
│   └── irq_mon.bpf.c         # hardirq + softirq + sched_switch (FlexGuard + ksoftirqd, BPF_F_MMAPABLE)
├── net/
│   ├── setup_veth.sh         # ns_tx(veth_tx 10.10.0.1) <-> root(veth_rx 10.10.0.2), RPS=CPU 0
│   ├── teardown_veth.sh      # ns_tx / veth_rx 정리
│   ├── udp_burst_sender.c    # CPU 5 sendmmsg() 생성기 (Paced / Burst / Dynamic Step)
│   └── udp_sink.c            # CPU 5 recvmmsg() 드레인
├── src/
│   ├── pinning.h             # CPU 코어 핀닝, SCHED_FIFO/SCHED_IDLE/SCHED_OTHER (VM Freeze Guard)
│   ├── timing.h              # CLOCK_MONOTONIC / CLOCK_THREAD_CPUTIME_ID, 캘리브레이션, SampleRing(128, 1/1)
│   ├── control_plane.h       # 10ms Control Plane, Discrete 8-grid & Exact Continuous CDF, SWMR 더블 버퍼
│   ├── locks.h               # 7종 락: ttas, backoff, mutex, adaptive, flexguard, irqware_d, irqware_c
│   └── bench.cpp             # 오케스트레이터, Mode A/B, --calibrate-cpark, --bench-overhead, CSV 1~4
├── scripts/
│   ├── verify_gate1.sh       # Gate 1 자동 검증 스크립트 (--skip-build)
│   └── verify_gate2.sh       # Gate 2 자동 검증 스크립트 (--skip-build)
└── docs/
    ├── gate1/                # Gate 1 넘버링 가이드 (00 ~ 05)
    ├── gate2/                # Gate 2 넘버링 가이드 (00 ~ 04)
    └── ...
```

*(Gate 3에서 `scripts/run_sweeps.py`, `scripts/plot_results.py`, `docs/gate3/`가 추가됩니다.)*

## 빠른 빌드 및 검증 명령 (WSL2 크로스컴파일 → VM 실행)

```bash
# 1) WSL2에서 Gate 2 전체 빌드
make clean && make gate2

# 2) VM (/home/clyde/irqlock)에서 Gate 2 자동 검증 (--cpark_us 18 실측값 적용)
sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18
```
