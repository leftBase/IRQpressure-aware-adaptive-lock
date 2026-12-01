# 00. VM 세팅 & Gate 1 시험 구동 전체 로드맵

> **이 가이드를 읽는 법**  
> 이 실험은 단순한 앱 실행이 아니라, 리눅스 커널의 **실시간 스케줄러(`SCHED_FIFO`/`SCHED_IDLE`)**, **마이크로초(µs) 단위 락 경합**, 그리고 다음 단계(Gate 2)의 **eBPF 커널 트레이싱 + `veth` SoftIRQ 주입**까지 다루는 정밀 시스템 실험입니다.  
> 그래서 **VM 환경 세팅이 10%만 어긋나도 실험 결과가 완전히 왜곡**되거나 검증 스크립트가 실패합니다.  
> 아래 `01` → `05` 순서대로, **각 문서 맨 아래의 체크포인트가 전부 통과(PASS)한 뒤에만 다음 문서로 넘어가세요.**

---

## 전체 진행 순서 한눈에 보기

| 단계 | 문서 | 핵심 목표 | 예상 소요 |
| :---: | :--- | :--- | :---: |
| **1단계** | [01-host-and-vm-creation.md](./01-host-and-vm-creation.md) | 호스트(Ryzen 9600X / 16GB) 맞춤 점검 + VMware 25H2(6 vCPU, 4GB RAM, 20GB) 설정 & SSH 연결 | 10~15분 |
| **2단계** | [02-ubuntu-kernel-and-packages.md](./02-ubuntu-kernel-and-packages.md) | 20GB VM 경량 런타임 패키지 설치, **RT Throttling 해제**, 노이즈 차단, Gate 2 eBPF 사전 점검, **스냅샷 생성** | 10분 |
| **3단계** | [03-repo-setup-and-build.md](./03-repo-setup-and-build.md) | `git clone` 없이 호스트(WSL2) 크로스컴파일 → `scp`로 `bench` 바이너리 VM 주입 | 5분 |
| **4단계** | [04-gate1-trial-run-and-reading-results.md](./04-gate1-trial-run-and-reading-results.md) | `$C_{\mathrm{park}}$` 실측, 수동 단일 실행 결과 해석, `verify_gate1.sh --skip-build` 자동 검증 통과 | 10분 |
| **5단계** | [05-troubleshooting-and-gate2-prep.md](./05-troubleshooting-and-gate2-prep.md) | 실패/에러별 즉시 해결 가이드 + Gate 2 진입을 위해 추출할 4가지 정보 수집 | 5분 |

---

## 시작 전 꼭 기억해야 할 3가지 원칙

1. **왜 6 vCPU가 필수인가요?**
   - 이 실험은 코어별로 역할이 엄격하게 분리되어 있습니다([spec.md](../spec.md) §2).
   - **CPU 0**: Lock Worker `L0` + 간섭 폭격 대상 (`SCHED_FIFO 99` 또는 `NET_RX_SOFTIRQ`)
   - **CPU 1~3**: Lock Worker `L1~L3` (`SCHED_FIFO 10`) + Background Worker `B1~B3` (`SCHED_IDLE 0`)
   - **CPU 4**: Main 스레드 + Control Plane (`SCHED_OTHER`) — **VM이 얼지 않게 지켜주는 안전 코어**
   - **CPU 5**: `veth` UDP 패킷 생성기/수신기 (`SCHED_OTHER`, Gate 2용)
   - 코어가 5개 미만이면 `bench`가 시작조차 하지 않고 즉시 종료(Fail-Fast)합니다.

2. **왜 리눅스 기본 설정 그대로 돌리면 실패하나요?**
   - 리눅스 커널은 기본적으로 실시간(`SCHED_FIFO`) 프로세스가 CPU를 100% 독점하지 못하도록 **매 1초마다 50ms(5%) 강제로 멈추는 안전장치(RT Throttling)** 가 켜져 있습니다.
   - 이 설정을 끄지 않으면 `ttas`(순수 스핀락) 테스트 중 50ms마다 강제로 멈춰서 백그라운드 작업(`B1~B3`)이 실행돼 버리고, **Gate 1 검증이 실패**합니다. `02`번 문서에서 안전하게 해제하는 법을 정확히 배웁니다.

3. **반드시 스냅샷(Snapshot)을 찍어두세요.**
   - `02`번 문서까지 마치고 나면 VM의 "깨끗한 기준 상태"가 완성됩니다.
   - 이때 VM 스냅샷을 1개 찍어두면, 나중에 Gate 2에서 네트워크 네임스페이스(`netns`), `veth`, eBPF 등을 테스트하다가 꼬여도 10초 만에 깨끗한 상태로 되돌릴 수 있습니다.

---

준비되셨다면 바로 **[01-host-and-vm-creation.md](./01-host-and-vm-creation.md)** 로 넘어가서 1단계부터 시작합시다!
