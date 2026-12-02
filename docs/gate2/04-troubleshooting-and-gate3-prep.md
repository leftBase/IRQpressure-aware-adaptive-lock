# 04. Gate 2 트러블슈팅 진단표 & Gate 3 진입 전 리포트 수집

Gate 2 검증 중 `[FAIL]`이나 에러가 났다면 **1절 진단표**에서 바로 해결하세요.  
`ALL CHECKS GREEN`으로 통과했다면 **2절의 리포트 추출 명령어**를 실행해 결과를 전달해 주시면, 이 VM의 실제 `veth` 버스트 특성(`Short / Boundary / Heavy` 패킷 수 `K`와 `gap_us`)에 100% 맞춘 **Gate 3 (`scripts/run_sweeps.py` & `scripts/plot_results.py`)** 를 작성할 수 있습니다!

---

## 1. Gate 2 자주 겪는 에러 / FAIL 진단표

### 케이스 1: WSL2 `make gate2` 시 `fatal error: 'asm/types.h' file not found` 또는 `bpf/bpf_helpers.h: No such file or directory`
- **원인**: WSL2에 `libbpf-dev` 또는 `linux-libc-dev`가 안 깔렸거나 멀티아치 헤더 경로가 누락됨.
- **해결 (`[WSL2 안]`)**:
  ```bash
  sudo apt update && sudo apt install -y clang llvm libbpf-dev linux-libc-dev gcc-multilib
  make clean && make gate2
  ```

### 케이스 2: VM에서 `./bench` 실행 시 `FATAL: bpf_object__load(...) failed` 또는 `bpf_program__attach(...) failed`
- **원인 A**: `sudo` 없이 실행했습니다.
- **원인 B**: `bpf/irq_mon.bpf.o`가 현재 폴더 기준 `bpf/irq_mon.bpf.o`에 없습니다.
- **해결**:
  1. 반드시 `/home/clyde/irqlock` 안에서 `sudo`로 실행하세요.
  2. 정확한 커널 Verifier 로그를 보고 싶다면:
     ```bash
     sudo bpftool prog load bpf/irq_mon.bpf.o /sys/fs/bpf/test_irq_mon 2>&1 || true
     sudo rm -f /sys/fs/bpf/test_irq_mon
     ```

### 케이스 3: Mode B (`veth`)에서 `cpu0_ksoftirqd_cnt`가 20보다 크게 올라감
- **원인**: `burst_pkts`가 너무 크거나 `gap_us`가 너무 짧아서, 커널의 `netdev_budget` / `MAX_SOFTIRQ_TIME` (2ms)을 초과해 `ksoftirqd/0` 커널 스레드가 깨어났습니다.
- **해결**: `--burst_pkts`를 줄이거나 `--gap_us`를 늘려서 인라인 SoftIRQ 구간으로 맞춥니다:
  ```bash
  sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18 --burst_pkts 80 --gap_us 600
  ```

### 케이스 4: Mode B (`veth`)에서 `irqware_d` / `irqware_c`의 `bg_cpu` 회복이 약함
- **원인**: `K=120` 패킷의 1회 SoftIRQ 버스트 길이(`mean_D`, `rms_D`)가 아직 `$C_{\mathrm{park}} = 18\,\mu\text{s}$`보다 작아서, 알고리즘이 "짧은 IRQ이므로 스핀이 이득"이라고 정상 판단했을 수 있습니다!
- **확인**: `results/gate2/irqware_d_veth_ctrl_trace.csv`에서 `cpu0_mean_D_us`, `cpu0_E_D2_us2`, `burst_regime` 확인.
- **해결**: 버스트 패킷 수(`--burst_pkts`)를 키우면 1회 `NET_RX_SOFTIRQ` 지속 시간 $D$가 커집니다:
  ```bash
  sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18 --burst_pkts 200 --gap_us 800
  ```

### 케이스 5: `Zero-IRQ overhead` 체크가 `3.0%`를 간발의 차(예: `3.5%`)로 넘김
- **원인**: VMware/호스트의 일시적인 3초 실행 지터 또는 GUI(`gdm3`) 백그라운드 노이즈.
- **해결**:
  ```bash
  sudo systemctl stop gdm3 2>/dev/null || true
  sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18
  ```

---

## 2. ★ Gate 2 통과 후: Gate 3 진입을 위해 수집할 필수 리포트 ★

Gate 2가 `ALL CHECKS GREEN`으로 통과했다면, Gate 3의 `run_sweeps.py`에서 **`Short` ($D < 18\,\mu\text{s}$), `Boundary` ($D \approx 18\,\mu\text{s}$), `Heavy` ($D \gg 18\,\mu\text{s}$)** 3단계 `veth` 파라미터(`K`, `gap_us`)를 정확히 캘리브레이션하기 위해 아래 리포트를 추출해 주세요!

`[VM SSH 안]`의 `/home/clyde/irqlock`에서 실행:

```bash
cd /home/clyde/irqlock
{
  echo "==================== 1. GATE 2 OVERHEAD CSV ===================="
  cat results/gate2/overhead.csv

  echo ""
  echo "==================== 2. GATE 2 SUMMARY CSV ===================="
  cat results/gate2/summary.csv

  echo ""
  echo "==================== 3. GATE 2 MODE A vs B FLEXGUARD LOGS ===================="
  grep -E "^\[bench\]|throughput:|ebpf_cpu0:" \
    results/gate2/ttas_fifo200.log results/gate2/flexguard_fifo200.log \
    results/gate2/ttas_veth.log results/gate2/flexguard_veth.log \
    results/gate2/irqware_d_veth.log results/gate2/irqware_c_veth.log

  echo ""
  echo "==================== 4. CTRL TRACE SAMPLE (FIRST 10 ROWS) ===================="
  echo "--- irqware_d_veth_ctrl_trace.csv ---"
  head -n 11 results/gate2/irqware_d_veth_ctrl_trace.csv
  echo "--- irqware_c_veth_ctrl_trace.csv ---"
  head -n 11 results/gate2/irqware_c_veth_ctrl_trace.csv

  echo ""
  echo "==================== 5. VETH BURST K-CALIBRATION PROBE (K=1, 20, 60, 120, 200) ===================="
  for c in 0 1 2 3; do
    fs_rt="/sys/kernel/debug/sched/fair_server/cpu${c}/runtime"
    [ -w "${fs_rt}" ] && echo 0 | sudo tee "${fs_rt}" >/dev/null
  done
  sudo bash net/setup_veth.sh >/dev/null
  sudo ./net/udp_sink --ip 10.10.0.2 --port 9000 --cpu 5 --quiet &
  SINK_PID=$!
  sleep 0.2
  for K in 1 20 60 120 200; do
    GAP=$(( K * 5 ))
    if [ "${GAP}" -lt 200 ]; then GAP=200; fi
    sudo ip netns exec ns_tx ./net/udp_burst_sender --dst 10.10.0.2 --port 9000 --burst_pkts ${K} --gap_us ${GAP} --cpu 5 --quiet &
    SPID=$!
    sleep 0.2
    echo "--- K=${K} gap_us=${GAP} ---"
    sudo ./bench --lock ttas --cs_us 20 --non_cs_us 20 --warmup_ms 200 --duration 2 --cpark_us 18 \
        --mode veth --burst_param ${K} --out_dir results/gate2_probe --tag "probe_k${K}" | grep -E "cpu0_hold:|ebpf_cpu0:"
    sudo kill ${SPID} 2>/dev/null || true
    wait ${SPID} 2>/dev/null || true
  done
  sudo kill ${SINK_PID} 2>/dev/null || true
  wait ${SINK_PID} 2>/dev/null || true
  sudo bash net/teardown_veth.sh >/dev/null
} | tee gate2_env_report.txt
```

### 다음 할 일 (`cat` 복붙 없이 Windows로 1초 만에 가져오기!)
1. **Windows PowerShell**(SSH 바깥)에서 아래 1줄로 `gate2_env_report.txt`를 바로 프로젝트 폴더로 가져오세요:
   ```powershell
   scp clyde@192.168.14.128:/home/clyde/irqlock/gate2_env_report.txt C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock\docs\gate2\gate2_env_report.txt
   ```
   *(만약 `sudo`로 실행해서 파일 소유권이 `root`라 `scp`가 막히면 VM에서 `sudo chown clyde:clyde /home/clyde/irqlock/gate2_env_report.txt` 한 번만 실행 후 `scp`!)*
2. 가져온 뒤 대화창에 "가져왔어"라고만 말씀하시면 제가 바로 읽고, 5번 섹션(`K=1, 20, 60, 120, 200` 실측 프로브)의 실제 `mean_D`와 `sqrt(E_D2)` 수치를 보고 **Gate 3 (`scripts/run_sweeps.py`, `scripts/plot_results.py`, `docs/gate3/`)** 를 이 VM에 100% 맞춰 구현해 드리겠습니다!
