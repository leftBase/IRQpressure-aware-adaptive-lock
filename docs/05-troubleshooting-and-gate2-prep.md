# 05. 트러블슈팅 진단표 & Gate 2 진입 전 수집 체크리스트

시험 구동 중 문제가 생겼다면 **1절 진단표**에서 에러 메시지를 찾아 바로 해결하세요.  
Gate 1을 `ALL CHECKS GREEN`으로 통과했다면, **2절의 정보 수집 명령어**를 실행해 결과를 보관(또는 AI 어시스턴트에게 공유)하면 Gate 2(eBPF + `veth` SoftIRQ + `Ours`) 구현을 오차 없이 바로 시작할 수 있습니다.

---

## 1. 자주 겪는 에러 / FAIL 진단표

### 케이스 1: `[FAIL] ttas starves B1..B3 under fifo99: avg_bg_cpu=4.xx%`
- **원인**: 99% 확률로 **Linux RT Throttling(`sched_rt_runtime_us = 950000`)** 이 켜져 있습니다! (재부팅 후 초기화되었을 가능성 높음)
- **확인**:
  ```bash
  cat /proc/sys/kernel/sched_rt_runtime_us
  ```
- **해결**:
  ```bash
  sudo sysctl -w kernel.sched_rt_runtime_us=-1
  sudo bash scripts/verify_gate1.sh
  ```

---

### 케이스 2: `FATAL: pthread_setschedparam(policy=1, prio=10) failed: Operation not permitted`
- **원인 A**: `sudo` 없이 실행했습니다.
- **원인 B**: `sudo`를 붙였는데도 실패한다면, Docker/컨테이너 내부이거나 systemd cgroup RT 대역폭 제한에 걸린 경우입니다.
- **해결**:
  1. 반드시 `sudo ./bench ...` 또는 `sudo bash scripts/verify_gate1.sh`로 실행하세요.
  2. 컨테이너(WSL/Docker)가 아닌 **진짜 VM(VMware/VirtualBox)** 인지 확인하세요.
  3. `sudo chrt -f 99 true`가 실패한다면 `cat /sys/fs/cgroup/cpu.rt_runtime_us` 등을 확인하고, `02`번 문서의 `sched_rt_runtime_us=-1` 적용 후 재시도하세요.

---

### 케이스 3: `scripts/verify_gate1.sh: line 2: set: pipefail\r: invalid option name` 또는 `$'\r': command not found`
- **원인**: Windows에서 파일을 복사해 와서 줄바꿈이 `CRLF(\r\n)`로 남아 있습니다.
- **해결**:
  ```bash
  sed -i 's/\r$//' scripts/verify_gate1.sh Makefile src/*.h src/*.cpp
  sudo bash scripts/verify_gate1.sh
  ```

---

### 케이스 4: `FATAL: Gate 1 requires at least 5 online CPUs ... Found 2.` (또는 `4`)
- **원인**: VM의 프로세서 수가 6 vCPU로 설정되지 않았습니다.
- **해결**: VM을 완전히 종료(`sudo poweroff`) → 하이퍼바이저 VM 설정 → CPU를 **1 Socket × 6 Cores (총 6 vCPUs)** 로 변경 → 재부팅 후 `nproc`가 `6`인지 확인.

---

### 케이스 5: `[FAIL] CPU 0 cpu_hold_p50 stays near cs_us=20.0us: none=35.xxus ...`
- **원인**: `bench` 시작 시 CPU 0에서 캘리브레이션할 때와 실제 측정할 때 **호스트 PC의 CPU 클럭이 크게 변했거나**, 호스트 PC가 과부하 상태(CPU 오버커밋 / 절전 모드 / 배터리 모드)입니다.
- **해결**:
  1. Windows 호스트 전원 어댑터 연결 + 전원 모드 **최고의 성능**.
  2. 호스트에서 무거운 프로그램(크롬 유튜브, 게임, 컴파일 등) 종료.
  3. VM 내부에서 `htop`으로 다른 프로세스가 CPU를 쓰고 있지 않은지 확인 (`unattended-upgrades`, `apt`, `snapd` 등).
  4. 다시 `sudo bash scripts/verify_gate1.sh` 실행.

---

### 케이스 6: `--calibrate-cpark`의 `cpark_us median`이 너무 크거나(예: > 50µs) `p99`가 수 ms로 튐
- **원인**:
  - 호스트 물리/논리 코어가 부족해서 vCPU가 호스트 스케줄러에게 자주 뺏김(`steal time`), 또는
  - Windows의 **코어 격리(메모리 무결성) / Hyper-V(WHPX)** 때문에 VMware/VirtualBox가 간접 가상화로 실행 중.
- **진단 명령어 (VM 내부에서 steal time 확인)**:
  ```bash
  mpstat -P ALL 1 3
  ```
  `%steal` 컬럼이 평상시에도 `0.00`이 아니라 높게 찍히면 호스트 CPU 경합이 원인입니다.
- **해결**: 호스트 작업 정리 후 재측정. 그래도 VMware에서 `cpark_us` 지터가 극심하다면, VMware 로그(`vmware.log`)에서 `Monitor Mode: ULM` vs `CPL0` 여부를 확인하고 필요 시 Windows 메모리 무결성 설정 점검을 고려합니다.

---

### 케이스 7: `[FAIL] At burst=0, mutex degrades lock wait P99 vs ttas`
- **원인**: 매우 드물게 가상화 환경의 순간 지터로 3초 측정에서 `ttas_none`에 큰 스파이크가 1번 튀어 `ttas`의 P99가 일시적으로 `mutex`보다 커졌을 수 있습니다.
- **해결**: 호스트 노이즈를 줄인 뒤 `sudo bash scripts/verify_gate1.sh`를 한 번 더 실행해 일시적 스파이크인지 확인하세요. 만약 반복해서 발생하면 `results/gate1/summary.csv` 내용을 확인해 원인을 진단합니다.

---

### 케이스 8: 실행 중 터미널이 몇 초 동안 멈춘 것처럼 보임
- **정상 여부 확인**:
  - `verify_gate1.sh`는 9개 테스트 × 3초 + 캘리브레이션이므로 **총 35~45초 정도** 걸립니다. 그 사이에는 각 테스트가 끝날 때마다 로그가 한 번씩 출력됩니다.
  - 혹시 진짜 멈춘 것 같아도 최대 `duration + 15초`(약 18초)가 지나면 `bench.cpp`의 **`alarm()` 안전장치**가 자동으로 프로세스를 종료하고 셸로 돌려보내 줍니다.
  - `CPU 4, 5`는 항상 비어 있으므로, 새 SSH 창을 열어 `sudo killall -9 bench`로도 즉시 중단할 수 있습니다.

---

## 2. ★ Gate 1 통과 후: Gate 2 진입을 위해 수집할 4가지 필수 정보 ★

Gate 1이 `ALL CHECKS GREEN`으로 통과했다면 축하합니다! 🎉  
이제 다음 단계(**Gate 2: `irq_mon.bpf.c` + `veth` SoftIRQ + `Control Plane` + `Ours`**)로 넘어가기 전에, **실제 내 VM의 커널 구조체와 측정 결과**를 추출해 두어야 합니다.

> **왜 커널 `format` 파일을 꼭 뽑아야 하나요?** ([spec.md](./spec.md) §0.5 규칙)  
> eBPF 프로그램(`irq_mon.bpf.c`)은 커널 tracepoint 컨텍스트의 바이트 오프셋을 정확히 맞춰야 커널 verifier를 통과하고 올바른 값을 읽습니다. 커널 버전마다 필드 오프셋이 미세하게 다를 수 있으므로, **절대 추측하지 않고 실제 VM의 `/sys/kernel/tracing/events/.../format`을 직접 확인**하는 것이 필수 규칙입니다.

아래 명령어를 통째로 실행하면 `gate1_env_report.txt` 파일 하나로 깔끔하게 모입니다:

```bash
{
  echo "==================== 1. SYSTEM & KERNEL ===================="
  lsb_release -a 2>/dev/null || true
  uname -a
  lscpu | grep -E "Model name|CPU\(s\):|Thread|Core|Socket|NUMA|Hypervisor"
  echo "sched_rt_runtime_us = $(cat /proc/sys/kernel/sched_rt_runtime_us)"
  echo "clang: $(clang --version | head -n 1)"
  echo "bpftool: $(bpftool --version | head -n 1)"
  echo "BTF: $(ls -lh /sys/kernel/btf/vmlinux 2>&1)"

  echo ""
  echo "==================== 2. C_PARK CALIBRATION ===================="
  sudo ./bench --calibrate-cpark

  echo ""
  echo "==================== 3. GATE 1 SUMMARY CSV ===================="
  cat results/gate1/summary.csv

  echo ""
  echo "==================== 4. TRACEPOINT FORMATS (FOR GATE 2 eBPF) ===================="
  for ev in \
    irq/irq_handler_entry \
    irq/irq_handler_exit \
    irq/softirq_entry \
    irq/softirq_exit \
    sched/sched_switch; do
      echo "--- ${ev} ---"
      sudo cat "/sys/kernel/tracing/events/${ev}/format"
  done
} | tee gate1_env_report.txt
```

### 다음 할 일
1. 위 명령어로 생성된 `gate1_env_report.txt` 내용을 확인하고 (또는 그대로 복사해서) 나에게 전달해 주세요!
2. 전달해 주시면 그 실제 환경 정보(정확한 `cpark_us`, 커널 tracepoint 오프셋, Gate 1 기준선 수치)를 바탕으로 **Gate 2 (`bpf/irq_mon.bpf.c`, `net/setup_veth.sh`, `udp_burst_sender.c`, `control_plane.h`, `backoff`/`flexguard`/`ours`)** 를 100% VM 맞춤형으로 구현할 수 있습니다.
