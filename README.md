# IRQ-Pressure-Aware Adaptive Futex Lock Benchmark

Linux (Ubuntu 24.04 VM, 6 vCPUs: CPU 0..5) 환경에서 IRQ/SoftIRQ 선점이 락 경합과 백그라운드 처리량에 미치는 영향을 측정하고, 2단계 IRQ-인지 적응형 Futex 락(`Ours`)을 검증하기 위한 실험 저장소입니다.

## 문서 구조

- [docs/spec.md](docs/spec.md): 최종 확장판 스펙 (v2, Gate 1~3 기준)
- [docs/gemini-code-1796065966085.md](docs/gemini-code-1796065966085.md): 초기 v1 영문 스펙 원문
- [docs/gemini-spec-v1.ko.md](docs/gemini-spec-v1.ko.md): 초기 v1 스펙 한국어 번역본

## 디렉터리 구조 (현재: Gate 1 완료)

```text
Bigdata_project/
├── Makefile                  # Gate 1: bench 빌드 (g++ -std=c++17 -O2 -Wall -Wextra -pthread)
├── README.md
├── .gitignore
├── docs/
│   ├── spec.md               # v2 완전판 스펙 (정리본)
│   ├── gemini-code-1796065966085.md
│   ├── gemini-spec-v1.ko.md  # v1 한국어 번역본
│   └── README.md
├── src/
│   ├── pinning.h             # CPU 코어 핀닝, SCHED_FIFO/SCHED_IDLE/SCHED_OTHER 설정 (Fail-Fast)
│   ├── timing.h              # CLOCK_MONOTONIC / CLOCK_THREAD_CPUTIME_ID, 고정 반복 캘리브레이션, SampleRing
│   ├── locks.h               # 3-state futex Spin-then-Park + ttas, mutex, adaptive
│   └── bench.cpp             # L0..L3, B1..B3, Mode A (fifo99), --calibrate-cpark, CSV 1~3 출력
└── scripts/
    └── verify_gate1.sh       # Ubuntu 24.04 VM용 Gate 1 통과 기준 자동 검증 스크립트
```

*(Gate 2에서 `bpf/`, `net/`, `src/control_plane.h`, `backoff`/`flexguard`/`ours`, CSV 4가 추가되고, Gate 3에서 `scripts/run_sweeps.py`, `scripts/plot_results.py`가 추가됩니다.)*

## Gate 1 빌드 및 검증 방법 (Ubuntu 24.04 VM, 6 vCPUs)

```bash
# 1. 빌드
make gate1

# 2. C_park 실측 (futex_wait -> futex_wake 왕복 캘리브레이션)
sudo ./bench --calibrate-cpark

# 3. Gate 1 통과 기준 자동 검증 실행
sudo bash scripts/verify_gate1.sh
```

### 수동 단일 실행 예시

```bash
# Mode A (SCHED_FIFO 99 간섭: 주기 1000us, 버스트 200us)
sudo ./bench --lock ttas --cs_us 20 --non_cs_us 20 --duration 3 \
    --cpark_us 10 --mode fifo99 --fifo_period_us 1000 --fifo_burst_us 200 \
    --out_dir results/gate1 --tag ttas_fifo99_200
```
