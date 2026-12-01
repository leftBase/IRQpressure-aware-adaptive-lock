# 03. 호스트 크로스컴파일 & `scp` VM 주입 가이드 (`git clone` 없이 가볍게!)

VM에 `git clone`을 하거나 무거운 컴파일러를 깔지 않고, **Windows 호스트(WSL2)에서 리눅스 바이너리를 빌드한 뒤 `scp`로 VM에 0.5초 만에 주입(Deploy)** 하는 깔끔한 워크플로우입니다.

---

## 0. 왜 Windows 네이티브 `g++`가 아니라 **WSL2 Ubuntu**에서 빌드하나요?

- Windows용 컴파일러(MSVC, MinGW)는 `.exe`(Windows PE)만 만들고, 리눅스 전용 커널 API(`<linux/futex.h>`, `SYS_futex`, `PTHREAD_MUTEX_ADAPTIVE_NP`, `CLOCK_THREAD_CPUTIME_ID`)를 컴파일할 수 없습니다.
- 반면 현재 PC에 설치된 **WSL2 Ubuntu**는 진짜 Linux x86_64 ELF 바이너리를 빌드할 수 있습니다!
- **glibc 호환성 규칙 (중요!)**:
  - WSL2가 **Ubuntu 24.04 (`glibc 2.39`)** 또는 **Ubuntu 22.04 (`glibc 2.35`)** 라면, 여기서 빌드한 `bench` 바이너리는 **Ubuntu 24.04 VM (`glibc 2.39`)에서 100% 그대로 실행**됩니다!
  - *(단, WSL2의 Ubuntu 버전이 VM보다 더 높으면 실행 시 `GLIBC_2.xx not found`가 뜰 수 있으니, 1단계에서 버전을 한 번만 확인합니다.)*

---

## 1. 빌드하기 전에: 우리가 주입할 Gate 1 구성 3분 요약

| 파일 | 역할 | 핵심 포인트 |
| :--- | :--- | :--- |
| `src/pinning.h` | 스레드를 CPU 0~5에 고정 & `SCHED_FIFO`/`SCHED_IDLE` 설정 | CPU 4·5에 `SCHED_FIFO` 배치 시 즉시 거부(VM Freeze Guard) |
| `src/timing.h` | `CLOCK_MONOTONIC` vs `CLOCK_THREAD_CPUTIME_ID` + 고정 반복 캘리브레이션 | 선점돼도 `cpu_hold_ns`는 고정, `wall_hold_ns`만 팽창 |
| `src/locks.h` | Gate 1 비교 락 3종: `ttas`, `mutex`, `adaptive` | 3-상태 futex 락 (`saw_waiters`로 lost wakeup 방지) |
| `src/bench.cpp` | 오케스트레이터(`--calibrate-cpark`, Mode A `fifo99`, 무결성 검사, CSV 1~3) | `alarm(duration + 15)` 안전장치, 측정 중 `malloc`/I/O 0회 |
| `scripts/verify_gate1.sh` | Gate 1 자동 검증 스크립트 | `--skip-build` 옵션으로 주입된 `bench`를 지우지 않고 바로 검증 가능! |

---

## 2. ★ 추천 방식 (방식 A): WSL2에서 빌드 → `bench` 바이너리만 `scp` 주입

### Step 1. Windows에서 WSL2 상태 확인
Windows PowerShell에서 아래 명령어를 실행합니다:

```powershell
wsl -l -v
```

- `Ubuntu` 또는 `Ubuntu-24.04` / `Ubuntu-22.04`가 보이면 바로 **Step 2**로!
- 만약 WSL 배포판이 아직 없다면(한 번도 안 깔았다면):
  ```powershell
  wsl --install -d Ubuntu-24.04
  ```
  *(만약 WSL2를 새로 깔기 싫거나 나중에 Hyper-V를 끄고 싶다면, 아래 **3절(방식 B: `scp`로 소스 40KB만 주입)** 를 쓰면 WSL2 없이도 `git clone` 없이 똑같이 초경량으로 됩니다!)*

### Step 2. WSL2에서 Gate 1 빌드 (`bench` 생성)
Windows PowerShell에서 WSL을 열어 프로젝트 폴더로 바로 이동합니다:

```powershell
wsl
```

이제 WSL(리눅스 프롬프트) 안에서 실행합니다:
```bash
# 1) glibc 버전 확인 (VM은 2.39 -> WSL이 2.39 이하이면 완벽 호환!)
ldd --version | head -n 1

# 2) WSL에 g++, make가 없다면 최초 1회만 설치
sudo apt update && sudo apt install -y build-essential

# 3) Windows 작업 폴더로 이동
cd /mnt/c/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock

# 4) Gate 1 빌드 (경고 0개 확인!)
make clean && make gate1

# 5) 리눅스 x86_64 ELF 바이너리가 맞는지 확인
file ./bench
```
`file ./bench` 출력에 `ELF 64-bit LSB pie executable, x86-64, ... dynamically linked`가 보이면 크로스 빌드 성공입니다!  
*(Gate 2에서는 여기 WSL에 `clang`, `llvm`, `libbpf-dev`를 깔아서 `irq_mon.bpf.o` + `bench`까지 전부 호스트에서 빌드해 주입하면 됩니다!)*

### Step 3. VM에 작업 폴더 만들고 `scp`로 주입 (0.5초!)
먼저 **Windows PowerShell**로 돌아와서(WSL에서 `exit` 또는 새 PowerShell 탭), 아래 변수에 본인 VM 아이디와 진짜 IP(`hostname -I` 결과)를 넣고 실행합니다:

```powershell
# 본인 VM 아이디와 진짜 IP로 수정하세요 (끝이 .255 아님!)
$VM = "<우분투아이디>@192.168.24.<진짜끝자리>"
$PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

# 1) VM에 작업 폴더 생성 (최초 1회)
ssh $VM "mkdir -p ~/irqlock/scripts"

# 2) 빌드된 bench 바이너리 + 검증 스크립트 딱 2개만 VM에 주입!
scp "$PROJ\bench" "${VM}:~/irqlock/bench"
scp "$PROJ\scripts\verify_gate1.sh" "${VM}:~/irqlock/scripts/verify_gate1.sh"

# 3) 실행 권한 부여 + Windows CRLF 줄바꿈 자동 제거 (★ 필수 ★)
ssh $VM "chmod +x ~/irqlock/bench && sed -i 's/\r$//' ~/irqlock/scripts/verify_gate1.sh"
```

> **팁: 매번 비밀번호 치기 귀찮다면 (SSH 키 등록 — 10초 컷!)**
> ```powershell
> # 키가 없다면 생성 (엔터 3번)
> if (!(Test-Path "$env:USERPROFILE\.ssh\id_ed25519")) { ssh-keygen -t ed25519 -N '""' -f "$env:USERPROFILE\.ssh\id_ed25519" }
> # 공개키를 VM에 등록 (비밀번호 마지막 1번만 입력)
> type "$env:USERPROFILE\.ssh\id_ed25519.pub" | ssh $VM "mkdir -p ~/.ssh && chmod 700 ~/.ssh && cat >> ~/.ssh/authorized_keys && chmod 600 ~/.ssh/authorized_keys"
> ```
> 이제부터는 `ssh`와 `scp`가 비밀번호 없이 0.5초 만에 통과합니다!

### Step 4. VM에서 주입된 바이너리 동작 확인
SSH로 VM에 접속한 상태에서 확인합니다:

```bash
cd ~/irqlock
./bench --help
ldd ./bench
```
- `./bench --help`에 옵션 목록이 깔끔하게 뜨고,
- `ldd ./bench`에 `not found`가 단 하나도 없으면 **주입 완벽 성공**입니다!

> **★ 중요 주의사항 (4단계에서 실행할 때!)**  
> 바이너리만 주입한 상태에서는 `verify_gate1.sh` 실행 시 반드시 **`--skip-build`** 옵션을 붙이세요!
> ```bash
> sudo bash scripts/verify_gate1.sh --skip-build
> ```
> *(옵션 없이 실행하면 스크립트가 `make clean && make gate1`을 시도해 주입한 `bench`를 지워버립니다!)*

---

## 3. (대안 — 방식 B) WSL2 없이 `scp`로 초경량 소스(40 KB)만 주입 → VM에서 2초 빌드

만약 나중에 Hyper-V를 꺼서 WSL2를 못 쓰게 되거나, WSL2를 쓰고 싶지 않다면 **`git clone` 없이** 딱 소스 파일 6개(총 ~40 KB)만 `scp`로 던지고 VM에서 2초 만에 빌드하는 방법도 있습니다.

1. VM에 `build-essential` 최초 1회 설치 (`sudo apt install -y build-essential`)
2. Windows PowerShell에서 실행:
   ```powershell
   $VM = "<우분투아이디>@192.168.24.<진짜끝자리>"
   $PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

   ssh $VM "mkdir -p ~/irqlock/src ~/irqlock/scripts"
   scp "$PROJ\Makefile" "${VM}:~/irqlock/"
   scp "$PROJ\src\*" "${VM}:~/irqlock/src/"
   scp "$PROJ\scripts\verify_gate1.sh" "${VM}:~/irqlock/scripts/"
   ssh $VM "sed -i 's/\r$//' ~/irqlock/Makefile ~/irqlock/src/* ~/irqlock/scripts/verify_gate1.sh"
   ```
3. VM에서 빌드:
   ```bash
   cd ~/irqlock && make clean && make gate1
   ```

---

## ✅ 3단계 완료 체크포인트

VM의 `~/irqlock` 폴더에서 아래 명령어를 실행해 모두 `[PASS]`인지 확인하세요:

```bash
cd ~/irqlock
[ -x ./bench ] && ./bench --help >/dev/null && echo "[PASS] bench binary runs on VM" || echo "[FAIL] bench not runnable"
bash -n scripts/verify_gate1.sh && echo "[PASS] verify_gate1.sh syntax OK" || echo "[FAIL] script syntax error"
grep -q $'\r' scripts/verify_gate1.sh && echo "[FAIL] CRLF detected!" || echo "[PASS] Clean LF line endings"
```

3개 모두 `[PASS]`라면 이제 바로 **[04-gate1-trial-run-and-reading-results.md](./04-gate1-trial-run-and-reading-results.md)** 로 넘어가 첫 시험 구동을 합시다!
