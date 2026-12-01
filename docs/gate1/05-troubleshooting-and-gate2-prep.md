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
  sudo bash scripts/verify_gate1.sh --skip-build
  ```

---

### 케이스 2: `FATAL: pthread_setschedparam(policy=1, prio=10) failed: Operation not permitted`
- **원인 A**: `sudo` 없이 실행했습니다.
- **원인 B**: `sudo`를 붙였는데도 실패한다면, Docker/컨테이너 내부이거나 systemd cgroup RT 대역폭 제한에 걸린 경우입니다.
- **해결**:
  1. 반드시 `sudo ./bench ...` 또는 `sudo bash scripts/verify_gate1.sh --skip-build`로 실행하세요.
  2. 컨테이너(WSL/Docker)가 아닌 **진짜 VM(VMware/VirtualBox)** 인지 확인하세요.
  3. `sudo chrt -f 99 true`가 실패한다면 `cat /sys/fs/cgroup/cpu.rt_runtime_us` 등을 확인하고, `02`번 문서의 `sched_rt_runtime_us=-1` 적용 후 재시도하세요.

---

### 케이스 3: `scripts/verify_gate1.sh: line 2: set: pipefail\r: invalid option name` 또는 `$'\r': command not found`
- **원인**: Windows에서 파일을 복사해 와서 줄바꿈이 `CRLF(\r\n)`로 남아 있습니다.
- **해결**:
  ```bash
  sed -i 's/\r$//' scripts/verify_gate1.sh
  sudo bash scripts/verify_gate1.sh --skip-build
  ```
  *(방식 B로 `Makefile`과 `src/`까지 주입했다면 `sed -i 's/\r$//' scripts/verify_gate1.sh Makefile src/*.h src/*.cpp` 후 `--skip-build` 없이 실행)*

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
  4. 다시 `sudo bash scripts/verify_gate1.sh --skip-build` 실행.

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
- **해결**: 호스트 노이즈를 줄인 뒤 `sudo bash scripts/verify_gate1.sh --skip-build`를 한 번 더 실행해 일시적 스파이크인지 확인하세요. 만약 반복해서 발생하면 `results/gate1/summary.csv` 내용을 확인해 원인을 진단합니다.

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

> **왜 커널 `format` 파일을 꼭 뽑아야 하나요?** ([irq_aware_lock_benchmark_specification_v4.md](../irq_aware_lock_benchmark_specification_v4.md) §0.5 규칙)  
> eBPF 프로그램(`irq_mon.bpf.c`)은 커널 tracepoint 컨텍스트의 바이트 오프셋을 정확히 맞춰야 커널 verifier를 통과하고 올바른 값을 읽습니다. 커널 버전마다 필드 오프셋이 미세하게 다를 수 있으므로, **절대 추측하지 않고 실제 VM의 `/sys/kernel/tracing/events/.../format`을 직접 확인**하는 것이 필수 규칙입니다.

`[VM SSH 안]`의 `/home/clyde/irqlock`에서 아래 명령어를 통째로 실행하면 `gate1_env_report.txt` 파일 하나로 깔끔하게 모입니다:

```bash
cd /home/clyde/irqlock
{
  echo "==================== 1. SYSTEM & KERNEL ===================="
  lsb_release -a 2>/dev/null || true
  uname -a
  lscpu | grep -E "Model name|CPU\(s\):|Thread|Core|Socket|NUMA|Hypervisor"
  echo "sched_rt_runtime_us = $(cat /proc/sys/kernel/sched_rt_runtime_us)"
  echo "bpftool: $(bpftool --version 2>/dev/null | head -n 1 || echo 'missing')"
  echo "libbpf: $(ldconfig -p | grep libbpf | head -n 1)"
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
2. 전달해 주시면 그 실제 환경 정보(정확한 `cpark_us`, 커널 tracepoint 오프셋, Gate 1 기준선 수치)를 바탕으로 **v4 스펙 Gate 2 (`bpf/irq_mon.bpf.c`, `net/setup_veth.sh`, `udp_burst_sender.c`, `control_plane.h`, `backoff`/`flexguard`/`ours_discrete`/`ours_continuous`, `--bench-overhead`, CSV 4)** 를 100% VM 맞춤형으로 구현할 수 있습니다.

==================== 1. SYSTEM & KERNEL ====================
Distributor ID: Ubuntu
Description:    Ubuntu 24.04.5 LTS
Release:        24.04
Codename:       noble
Linux clyde-VMware-Virtual-Platform 7.0.0-44-generic #44~24.04.1-Ubuntu SMP PREEMPT_DYNAMIC Tue Nov 10 20:33:11 UTC 2 x86_64 x86_64 x86_64 GNU/Linux
모델 이름:                        AMD Ryzen 5 9600X 6-Core Processor
BIOS 모델 이름:                   AMD Ryzen 5 9600X 6-Core Processor               CPU @ 3.9GHz
NUMA 노드:                        1
NUMA 노드0 CPU:                   0-5
sched_rt_runtime_us = -1
bpftool: bpftool v7.7.0
libbpf:         libbpf.so.1 (libc6,x86-64) => /lib/x86_64-linux-gnu/libbpf.so.1
BTF: -r--r--r-- 1 root root 6.9M 12월  2 03:50 /sys/kernel/btf/vmlinux

==================== 2. C_PARK CALIBRATION ====================
[calibrate-cpark] rounds=50000 (CPU 0 <-> CPU 1, SCHED_FIFO 10)
[calibrate-cpark] futex_rtt_us: median=35.688 mean=41.426 p99=95.078
[calibrate-cpark] cpark_us (one-way = rtt/2): median=17.844 mean=20.713 p99=47.539

==================== 3. GATE 1 SUMMARY CSV ====================
tag,lock,mode,cs_us,burst_param,total_lock_ops_s,total_bg_ops_s,avg_bg_cpu_pct,avg_lock_cpu_pct,p50_wait_ns,p99_wait_ns,cpu0_wall_p99_ns,cpu0_cpu_p99_ns,cpu0_stolen_mean_ns,cpu0_softirq_ns,cpu0_softirq_cnt,cpu0_E_D2_us2,cpu0_sched_switch_cnt,cpu0_ksoftirqd_cnt,ctrl_mean_us
ttas_none_cs5,ttas,none,5,0,152229.11,0.00,0.00,100.00,30,5761,6022,5891,8.96,0,0,0.00,0,0,0.00
mutex_none_cs5,mutex,none,5,0,100485.21,287306.71,6.01,89.61,30,80421,6322,5941,71.78,0,0,0.00,27649,0,0.00
ttas_none,ttas,none,20,0,47491.19,0.00,0.00,100.00,21330,255891,42219,42320,29.77,0,0,0.00,1,0,0.00
mutex_none,mutex,none,20,0,25002.90,2276626.02,57.02,39.93,107922,368227,26870,26801,136.67,0,0,0.00,18496,0,0.00
adaptive_none,adaptive,none,20,0,25194.32,2224657.58,55.73,41.37,108083,384658,27181,27062,134.04,0,0,0.00,18206,0,0.00
ttas_fifo200,ttas,fifo99,20,200,45623.29,0.00,0.00,96.22,21170,365116,245371,50015,3920.11,0,0,0.00,2199,0,0.00
mutex_fifo200,mutex,fifo99,20,200,24730.66,2299443.28,57.87,38.26,107702,423135,32972,33093,996.82,0,0,0.00,16576,0,0.00
adaptive_fifo200,adaptive,fifo99,20,200,25024.53,2254257.27,56.71,39.69,107372,472578,47669,39304,1640.54,0,0,0.00,16291,0,0.00
ttas_fifo400,ttas,fifo99,20,400,43783.12,0.00,0.00,92.27,21080,527761,449084,52550,9421.41,0,0,0.00,2320,0,0.00

==================== 4. TRACEPOINT FORMATS (FOR GATE 2 eBPF) ====================
--- irq/irq_handler_entry ---
name: irq_handler_entry
ID: 157
format:
        field:unsigned short common_type;       offset:0;       size:2; signed:0;
        field:unsigned char common_flags;       offset:2;       size:1; signed:0;
        field:unsigned char common_preempt_count;       offset:3;       size:1; signed:0;
        field:int common_pid;   offset:4;       size:4; signed:1;

        field:int irq;  offset:8;       size:4; signed:1;
        field:__data_loc char[] name;   offset:12;      size:4; signed:0;

print fmt: "irq=%d name=%s", REC->irq, __get_str(name)
--- irq/irq_handler_exit ---
name: irq_handler_exit
ID: 156
format:
        field:unsigned short common_type;       offset:0;       size:2; signed:0;
        field:unsigned char common_flags;       offset:2;       size:1; signed:0;
        field:unsigned char common_preempt_count;       offset:3;       size:1; signed:0;
        field:int common_pid;   offset:4;       size:4; signed:1;

        field:int irq;  offset:8;       size:4; signed:1;
        field:int ret;  offset:12;      size:4; signed:1;

print fmt: "irq=%d ret=%s", REC->irq, REC->ret ? "handled" : "unhandled"
--- irq/softirq_entry ---
name: softirq_entry
ID: 155
format:
        field:unsigned short common_type;       offset:0;       size:2; signed:0;
        field:unsigned char common_flags;       offset:2;       size:1; signed:0;
        field:unsigned char common_preempt_count;       offset:3;       size:1; signed:0;
        field:int common_pid;   offset:4;       size:4; signed:1;

        field:unsigned int vec; offset:8;       size:4; signed:0;

print fmt: "vec=%u [action=%s]", REC->vec, __print_symbolic(REC->vec, { 0, "HI" }, { 1, "TIMER" }, { 2, "NET_TX" }, { 3, "NET_RX" }, { 4, "BLOCK" }, { 5, "IRQ_POLL" }, { 6, "TASKLET" }, { 7, "SCHED" }, { 8, "HRTIMER" }, { 9, "RCU" })
--- irq/softirq_exit ---
name: softirq_exit
ID: 154
format:
        field:unsigned short common_type;       offset:0;       size:2; signed:0;
        field:unsigned char common_flags;       offset:2;       size:1; signed:0;
        field:unsigned char common_preempt_count;       offset:3;       size:1; signed:0;
        field:int common_pid;   offset:4;       size:4; signed:1;

        field:unsigned int vec; offset:8;       size:4; signed:0;

print fmt: "vec=%u [action=%s]", REC->vec, __print_symbolic(REC->vec, { 0, "HI" }, { 1, "TIMER" }, { 2, "NET_TX" }, { 3, "NET_RX" }, { 4, "BLOCK" }, { 5, "IRQ_POLL" }, { 6, "TASKLET" }, { 7, "SCHED" }, { 8, "HRTIMER" }, { 9, "RCU" })
--- sched/sched_switch ---
name: sched_switch
ID: 310
format:
        field:unsigned short common_type;       offset:0;       size:2; signed:0;
        field:unsigned char common_flags;       offset:2;       size:1; signed:0;
        field:unsigned char common_preempt_count;       offset:3;       size:1; signed:0;
        field:int common_pid;   offset:4;       size:4; signed:1;

        field:char prev_comm[16];       offset:8;       size:16;        signed:0;
        field:pid_t prev_pid;   offset:24;      size:4; signed:1;
        field:int prev_prio;    offset:28;      size:4; signed:1;
        field:long prev_state;  offset:32;      size:8; signed:1;
        field:char next_comm[16];       offset:40;      size:16;        signed:0;
        field:pid_t next_pid;   offset:56;      size:4; signed:1;
        field:int next_prio;    offset:60;      size:4; signed:1;

print fmt: "prev_comm=%s prev_pid=%d prev_prio=%d prev_state=%s%s ==> next_comm=%s next_pid=%d next_prio=%d", REC->prev_comm, REC->prev_pid, REC->prev_prio, (REC->prev_state & ((((0x00000000 | 0x00000001 | 0x00000002 | 0x00000004 | 0x00000008 | 0x00000010 | 0x00000020 | 0x00000040) + 1) << 1) - 1)) ? __print_flags(REC->prev_state & ((((0x00000000 | 0x00000001 | 0x00000002 | 0x00000004 | 0x00000008 | 0x00000010 | 0x00000020 | 0x00000040) + 1) << 1) - 1), "|", { 0x00000001, "S" }, { 0x00000002, "D" }, { 0x00000004, "T" }, { 0x00000008, "t" }, { 0x00000010, "X" }, { 0x00000020, "Z" }, { 0x00000040, "P" }, { 0x00000080, "I" }) : "R", REC->prev_state & (((0x00000000 | 0x00000001 | 0x00000002 | 0x00000004 | 0x00000008 | 0x00000010 | 0x00000020 | 0x00000040) + 1) << 1) ? "+" : "", REC->next_comm, REC->next_pid, REC->next_prio
