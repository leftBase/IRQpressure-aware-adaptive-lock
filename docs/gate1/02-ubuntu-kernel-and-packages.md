# 02. Ubuntu 패키지 설치 및 커널/실시간 스케줄링 세팅 (필수 점검)

> **가장 중요한 문서입니다.**  
> 1단계에서 Ubuntu 24.04 VM을 띄웠다면, 이제 이 VM을 **"정밀 커널/락 벤치마크 머신"**으로 다듬어야 합니다.  
> 특히 **3절의 RT Throttling 설정**을 놓치면 Gate 1 자동 검증이 실패하므로, 원리까지 꼭 읽고 넘어가세요!

---

## 1. 패키지 목록 갱신 및 필수 패키지 설치 (20 GB VM 경량 런타임 + Python 내부 실행 기준)

> **크로스컴파일 + 주입 + VM 내부 Python 실행 조합**:  
> - 무거운 C/eBPF 컴파일러(`clang`/`llvm`, `g++`)는 호스트(WSL2)에 두고 VM에는 **런타임 + Python 분석 패키지**만 설치합니다!  
> - **주의: `sudo apt upgrade`는 절대 치지 마세요!** (Ubuntu Desktop이라 GUI 패키지 수백 개가 쏟아져 나옵니다. 아래처럼 `sudo apt update`로 목록만 갱신하고 필요한 패키지만 콕 집어 설치하면 가볍게 끝납니다.)

> *사용자 메모: `아니 이것만 쳐도 열심히 존나 많이 받잖아`*
>
> **[선생님 답변]**
> 죄송합니다! 아까 `01`번에서 스킵하라고 해놓고 `02`번 코드블록에 `&& sudo apt upgrade -y`가 그대로 남아 있었네요! 지금 바로 제거했습니다. 이미 받으셨다면 손해는 전혀 없고(어차피 한 번 받으면 끝), 앞으로는 `sudo apt update`만 치시면 됩니다!

```bash
sudo apt update
```

### 1-1. VM 필수 패키지 (런타임 + Gate 3 우분투 내부 Python 스윕/그래프용)
```bash
sudo apt install -y \
    python3 \
    python3-numpy \
    python3-pandas \
    python3-matplotlib \
    iproute2 \
    ethtool \
    net-tools \
    libbpf1 \
    linux-tools-common \
    linux-tools-$(uname -r) \
    htop \
    sysstat
```

- `python3`, `python3-numpy`, `python3-pandas`, `python3-matplotlib`: Gate 1 검증 + Gate 3 `run_sweeps.py`/`plot_results.py`를 **우분투 내부에서 바로 실행**하기 위한 패키지
- `iproute2`, `ethtool`: Gate 2 `veth` / `netns` / RPS 설정용
- `libbpf1`: Gate 2에서 크로스컴파일된 `bench`가 런타임에 링크할 `libbpf` 공유 라이브러리
- `linux-tools-$(uname -r)`: Gate 2 eBPF 점검용 `bpftool`

> *(참고: 만약 나중에 호스트에서 크로스컴파일 대신 `scp`로 소스만 밀어넣고 VM에서 직접 `make`를 돌리고 싶다면, 그때 `sudo apt install -y build-essential`만 약 200 MB 추가 설치하면 됩니다.)*

### 설치 확인
```bash
python3 -c "import numpy, pandas, matplotlib; print('Python stack OK')"
bpftool --version
ldconfig -p | grep libbpf
```
세 명령어 모두 정상 출력되어야 합니다.

---

## 2. VMware Tools 확인 (VMware 사용자만)

Ubuntu 24.04 Server는 대부분 `open-vm-tools`가 자동 설치되지만, 확인해 둡니다:
```bash
sudo apt install -y open-vm-tools
```
*(VirtualBox 사용자는 이 단계를 건너뛰어도 됩니다. SSH로 작업할 것이므로 Guest Additions가 필수는 아닙니다.)*

---

## 3. ★ 치명적 함정 #1: Linux RT Throttling 해제 (`sched_rt_runtime_us`) ★

이 부분을 정확히 이해하고 넘어가야 합니다.

### 왜 이게 문제가 되나요?
우리 실험의 핵심 설계를 복습해 봅시다([spec.md](../spec.md) §2):
- CPU 1~3에는 Lock Worker `L1~L3`가 **`SCHED_FIFO` 우선순위 10**으로, Background Worker `B1~B3`가 **`SCHED_IDLE` 우선순위 0**으로 같이 배치됩니다.
- `ttas`(순수 스핀락) 테스트에서는 `L1~L3`가 락을 기다릴 때 **잠들지 않고 100% CPU를 스핀**하기 때문에, 이론적으로 `B1~B3`는 CPU를 **0%에 가깝게 기아(starve)** 당해야 합니다.
- **그런데 리눅스 커널 기본 설정에는 `RT Throttling`이라는 안전장치가 켜져 있습니다!**
  - 기본값: `sched_rt_period_us = 1000000` (1초), `sched_rt_runtime_us = 950000` (0.95초).
  - 뜻: *"실시간(`SCHED_FIFO`) 스레드가 1초 중 0.95초를 넘게 쓰면, 나머지 **0.05초(50ms = 5%)** 동안 강제로 멈추고 일반/IDLE 스레드에게 CPU를 넘겨라!"*
- **결과**:
  1. `ttas`가 100% 스핀하는데도 매 1초마다 50ms씩 커널이 강제로 멈춰버려서, `B1~B3`가 **~5% CPU를 먹게 됩니다!**
  2. 그러면 `scripts/verify_gate1.sh`의 핵심 통과 기준인 `ttas_bg_cpu < 1.0%` 조건이 **FAIL** 합니다!
  3. 게다가 `L0`의 `wall_hold_p99`에 50ms짜리 거대한 가짜 스파이크가 껴서 데이터가 오염됩니다!

### 어떻게 해결하고, VM이 얼지 않게 어떻게 안전을 보장하나요?
1. 먼저 현재 값을 확인합니다:
   ```bash
   cat /proc/sys/kernel/sched_rt_period_us
   cat /proc/sys/kernel/sched_rt_runtime_us
   ```
   아마 `1000000`과 `950000`이 나올 것입니다.

2. RT Throttling을 해제(`-1`)합니다:
   ```bash
   sudo sysctl -w kernel.sched_rt_runtime_us=-1
   ```

3. **잠깐! 이걸 `-1`로 바꾸면 VM이 영영 얼어붙지 않나요?**
   - **안전합니다! 이유 2가지:**
     - 우리 코드는 **CPU 0~3**에만 `SCHED_FIFO`를 배치하고, **CPU 4와 CPU 5는 무조건 `SCHED_OTHER`로 비워둡니다**(`src/pinning.h`에 코드 레벨 차단 가드레일 존재). 따라서 SSH 데몬과 커널 하우스키핑, Main 스레드는 CPU 4~5에서 항상 정상 동작합니다.
     - `src/bench.cpp`의 `main()` 첫머리에 **`alarm(duration_sec + 15)`** (VM Freeze Guard)가 걸려 있어서, 설령 버그로 데드락이 걸려도 `duration + 15초` 뒤 커널이 프로세스를 무조건 강제 종료합니다.

4. **주의**: `sudo sysctl -w ...`는 **재부팅하면 원래값(`950000`)으로 돌아갑니다.**
   - 안전을 위해 `/etc/sysctl.conf`에 영구 등록하기보다는, **VM을 새로 켤 때마다 실험 전에 `sudo sysctl -w kernel.sched_rt_runtime_us=-1`을 한 번 쳐주거나**, 원한다면 `/etc/sysctl.d/99-irqlock-exp.conf`에 등록하세요.
   - 영구 적용을 원한다면:
     ```bash
     echo "kernel.sched_rt_runtime_us = -1" | sudo tee /etc/sysctl.d/99-irqlock-exp.conf
     sudo sysctl --system
     ```
     *(실험이 끝난 뒤 이 파일만 지우면 원복됩니다.)*

---

## 4. ★ 치명적 함정 #2: 백그라운드 노이즈 서비스 정지 ★

실험 도중 우분투가 갑자기 보안 업데이트를 받거나(`unattended-upgrades`), 인터럽트를 다른 코어로 옮겨버리면(`irqbalance`) 측정값이 흔들립니다.

### 4-1. `irqbalance` 중지 및 비활성화
Gate 2에서 `veth_rx` SoftIRQ를 CPU 0에 고정할 때 `irqbalance`가 개입하는 것을 원천 차단합니다.
```bash
sudo systemctl stop irqbalance 2>/dev/null || true
sudo systemctl disable irqbalance 2>/dev/null || true
systemctl status irqbalance --no-pager 2>&1 | head -n 5
```
(`inactive (dead)` 또는 `could not be found`면 정상입니다.)

### 4-2. 자동 업데이트 타이머 중지 & "업데이트 하세요" 팝업/알림 영구 차단
```bash
sudo systemctl stop apt-daily.timer apt-daily-upgrade.timer unattended-upgrades 2>/dev/null || true
sudo systemctl disable apt-daily.timer apt-daily-upgrade.timer 2>/dev/null || true
```
> **참고**: 위 명령어는 **아무 출력 없이 조용히 프롬프트로 돌아오는 것이 100% 정상**입니다! (확인하려면 `systemctl is-active apt-daily.timer apt-daily-upgrade.timer` → `inactive` 확인)

**Ubuntu Desktop에서 "업데이트 하세요(Software Updater)" 팝업과 SSH 로그인 업데이트 문구까지 완전히 끄기:**
```bash
# 1) APT 백그라운드 자동 체크 자체를 0으로 차단
sudo tee /etc/apt/apt.conf.d/20auto-upgrades <<'EOF'
APT::Periodic::Update-Package-Lists "0";
APT::Periodic::Unattended-Upgrade "0";
APT::Periodic::Download-Upgradeable-Packages "0";
EOF

# 2) SSH 로그인할 때마다 뜨는 "N updates can be applied..." 문구 끄기
sudo chmod -x /etc/update-motd.d/90-updates-available /etc/update-motd.d/91-release-upgrade 2>/dev/null || true

# 3) GUI "Software Updater" 팝업 비활성화 (clyde 일반 계정에서 실행)
gsettings set com.ubuntu.update-notifier no-show-notifications true 2>/dev/null || true
gsettings set com.ubuntu.update-notifier regular-auto-launch-interval 3650 2>/dev/null || true
```

---

## 5. 실시간 스케줄링 권한(`SCHED_FIFO`) 테스트

`bench`는 `pthread_setschedparam(..., SCHED_FIFO, 10)`과 `SCHED_FIFO 99`를 호출합니다.  
지금 VM에서 `sudo`로 실시간 스케줄링이 막힘없이 되는지 1초 만에 테스트합니다:

```bash
sudo chrt -f 10 echo "SCHED_FIFO 10 OK"
sudo chrt -f 99 echo "SCHED_FIFO 99 OK"
sudo chrt -i 0 echo "SCHED_IDLE 0 OK"
```
세 줄 모두 에러 없이 `OK`가 출력되어야 합니다!  
*(만약 `Operation not permitted`가 뜨면 5번 문서의 트러블슈팅을 확인하세요.)*

---

## 6. Gate 2(eBPF & veth) 커널 기능 사전 점검 (미리 확인!)

아직 Gate 2 코드는 작성 전이지만, 지금 만든 VM 커널이 Gate 2 요구사항([spec.md](../spec.md) §0.5, §4, §5)을 100% 지원하는지 지금 확인해 두어야 안심할 수 있습니다.

### 6-1. 커널 BTF 존재 확인
```bash
ls -lh /sys/kernel/btf/vmlinux
```
파일이 존재하고 수 MB 크기로 보이면 통과!

### 6-2. tracefs 및 5개 필수 Tracepoint `format` 파일 확인
```bash
for ev in \
  irq/irq_handler_entry \
  irq/irq_handler_exit \
  irq/softirq_entry \
  irq/softirq_exit \
  sched/sched_switch; do
    p="/sys/kernel/tracing/events/${ev}/format"
    if sudo test -r "$p"; then
        echo "[OK] $p"
    else
        echo "[MISSING] $p"
    fi
done
```
5개 모두 `[OK]`가 나와야 합니다!  
*(만약 전부 `[MISSING]`이면 tracefs가 마운트 안 된 것이므로 `sudo mount -t tracefs nodev /sys/kernel/tracing` 후 다시 확인하세요.)*

### 6-3. `ip netns` (네트워크 네임스페이스) 동작 확인
```bash
sudo ip netns add test_ns && sudo ip netns list && sudo ip netns delete test_ns
```
`test_ns`가 출력되고 에러 없이 삭제되면 통과!

---

## 7. ★ 지금 바로 VM 스냅샷(Snapshot)을 찍으세요! ★

여기까지 전부 통과했다면, **완벽하게 세팅된 깨끗한 기준 VM 상태**가 만들어졌습니다.

1. SSH에서 안전하게 시스템 종료하거나(권장), 실행 중 스냅샷 생성:
   ```bash
   sudo sync
   ```
2. VMware 메뉴: **VM → Snapshot → Take Snapshot...**
   - 이름 예: `01-clean-ubuntu24-6vcpu-ready`
   - 메모: `Ubuntu 24.04, 6vCPU, build+eBPF packages, RT throttling off, irqbalance off`
   *(VirtualBox: 머신 → 스냅샷 찍기)*

> **왜 지금 찍나요?**  
> 앞으로 Gate 1, Gate 2, 커널 모듈이나 네트워크 설정을 실험하다가 실수해도 단 10초 만에 이 상태로 복귀할 수 있습니다.

---

## ✅ 2단계 완료 체크포인트 (한 번에 점검하기)

아래 스크립트를 그대로 복붙해 실행했을 때 **모든 항목이 `[PASS]`** 여야 합니다:

```bash
echo "--- 2단계 최종 점검 ---"
[ "$(nproc)" -eq 6 ] && echo "[PASS] nproc == 6" || echo "[FAIL] nproc=$(nproc)"
[ "$(cat /proc/sys/kernel/sched_rt_runtime_us)" -eq -1 ] && echo "[PASS] sched_rt_runtime_us == -1" || echo "[FAIL] sched_rt_runtime_us=$(cat /proc/sys/kernel/sched_rt_runtime_us)"
sudo chrt -f 99 true 2>/dev/null && echo "[PASS] SCHED_FIFO 99 allowed" || echo "[FAIL] SCHED_FIFO 99 denied"
sudo chrt -i 0 true 2>/dev/null && echo "[PASS] SCHED_IDLE 0 allowed" || echo "[FAIL] SCHED_IDLE 0 denied"
command -v python3 >/dev/null && command -v bpftool >/dev/null && ldconfig -p | grep -q libbpf && echo "[PASS] Runtime tools (python3, bpftool, libbpf1) installed" || echo "[FAIL] Missing runtime tools"
[ -f /sys/kernel/btf/vmlinux ] && echo "[PASS] Kernel BTF present" || echo "[FAIL] No BTF"
sudo test -r /sys/kernel/tracing/events/irq/softirq_entry/format && echo "[PASS] tracefs IRQ events readable" || echo "[FAIL] tracefs not readable"
```

7개 모두 `[PASS]`이고 스냅샷까지 찍었다면 **[03-repo-setup-and-build.md](./03-repo-setup-and-build.md)** 로 넘어갑시다!
