# 03. 호스트 크로스컴파일 & `scp` VM 주입 가이드 (`git clone` 없이 가볍게!)

VM에 `git clone`을 하거나 무거운 컴파일러를 깔지 않고, **Windows 호스트(WSL2)에서 리눅스 바이너리를 빌드한 뒤 `scp`로 VM에 0.5초 만에 주입(Deploy)** 하는 워크플로우입니다.

> **★ 먼저 한눈에 보기: 이 문서는 터미널 위치가 3곳으로 나뉩니다! ★**  
> `02`번 문서는 전부 VM SSH 안에서 실행했지만, `03`번 문서는 아래 표처럼 **실행 위치가 단계마다 바뀝니다.** 각 단계 제목의 `[실행 위치]` 배지를 꼭 보고 실행하세요!
>
> | 단계 | `[실행 위치]` | SSH 접속 상태? | 하는 일 |
> | :--- | :--- | :---: | :--- |
> | **Step 1** | **Windows PowerShell** (`PS C:\Users\dnalq>`) | **X (로컬)** | WSL2 `Ubuntu-24.04` 설치 확인 |
> | **Step 2** | **Windows 안의 WSL2** (`wsl` 입력 후) | **X (로컬)** | 리눅스용 `./bench` 바이너리 크로스컴파일 |
> | **Step 3** | **Windows PowerShell** (`exit`로 WSL 나온 뒤) | **X (로컬→VM 전송)** | `bench`와 `verify_gate1.sh`를 `scp`로 VM(`/home/clyde/irqlock`)에 주입 |
> | **Step 4 & 체크포인트** | **VM SSH 접속 후** (`ssh clyde@192.168.14.128`) | **O (VM 안)** | 주입된 `/home/clyde/irqlock/bench` 실행 확인 |

---

## 0. 왜 Windows 네이티브 `g++`가 아니라 **WSL2 Ubuntu**에서 빌드하나요?

- Windows용 컴파일러(MSVC, MinGW)는 `.exe`(Windows PE)만 만들고, 리눅스 전용 커널 API(`<linux/futex.h>`, `SYS_futex`, `PTHREAD_MUTEX_ADAPTIVE_NP`, `CLOCK_THREAD_CPUTIME_ID`)를 컴파일할 수 없습니다.
- 반면 **WSL2 Ubuntu**는 진짜 Linux x86_64 ELF 바이너리를 빌드할 수 있습니다.
- **glibc 호환성 규칙 (중요!)**:
  - WSL2가 **Ubuntu 24.04 (`glibc 2.39`)** 또는 **Ubuntu 22.04 (`glibc 2.35`)** 라면, 여기서 빌드한 `bench` 바이너리는 **Ubuntu 24.04.5 VM (`glibc 2.39`)에서 100% 그대로 실행**됩니다.
  - *(WSL2의 Ubuntu 버전이 VM보다 더 높으면 실행 시 `GLIBC_2.xx not found`가 뜰 수 있으므로, Step 2에서 `ldd --version`을 한 번 확인합니다.)*

---

## 1. 빌드하기 전에: 우리가 주입할 Gate 1 (v4 반영 완료) 구성 요약

| 파일 | 역할 | 핵심 포인트 |
| :--- | :--- | :--- |
| `src/pinning.h` | 스레드를 CPU 0~5에 고정 & `SCHED_FIFO`/`SCHED_IDLE` 설정 | CPU 4·5에 `SCHED_FIFO` 배치 시 즉시 거부(VM Freeze Guard) |
| `src/timing.h` | `CLOCK_MONOTONIC` vs `CLOCK_THREAD_CPUTIME_ID` + 고정 반복 캘리브레이션 + `SampleRing`(**128칸, 1/1 매 반복 기록**) | 선점돼도 `cpu_hold_ns`는 고정, `wall_hold_ns`만 팽창 (v4 반응성 10배 개선) |
| `src/locks.h` | Gate 1 비교 락 3종: `ttas`, `mutex`, `adaptive` | 3-상태 futex 락 (`saw_waiters`로 lost wakeup 방지) |
| `src/bench.cpp` | 오케스트레이터(`--calibrate-cpark`, **`--warmup_ms 500` + `--duration 5` 2단계 측정**, Mode A `fifo99`, 무결성 검사, CSV 1~3) | `alarm(duration + warmup + 15)` 안전장치, 측정 중 `malloc`/I/O 0회 |
| `scripts/verify_gate1.sh` | Gate 1 자동 검증 스크립트 | **`--skip-build`** 옵션으로 주입된 `bench`를 지우지 않고 바로 검증 가능! |

---

## 2. ★ 추천 방식 (방식 A): WSL2에서 빌드 → `bench` 바이너리만 `scp` 주입

### Step 1. `[Windows PowerShell — SSH X]` WSL2 배포판 확인 및 설치

Windows PowerShell(`PS C:\Users\dnalq>`)에서 실행합니다:

```powershell
wsl -l -v
```

- `Ubuntu` 또는 `Ubuntu-24.04` / `Ubuntu-22.04`가 보이면 바로 **Step 2**로 이동하세요.
- 만약 **"Linux용 Windows 하위 시스템에 설치된 배포가 없습니다"** 가 뜬다면(재부팅 후에도 배포판이 자동 설치되지 않은 경우):
  ```powershell
  wsl --install -d Ubuntu-24.04
  # (Microsoft Store 오류가 나면 아래 명령 사용)
  # wsl --install -d Ubuntu-24.04 --web-download
  ```
  설치가 끝나고 뜨는 Ubuntu 창에서 리눅스 아이디/비밀번호를 1회 설정하면 등록이 완료됩니다.
- *(만약 WSL2를 새로 깔기 싫거나 나중에 Hyper-V를 끄고 싶다면, 아래 **3절(방식 B: `scp`로 소스 40KB만 주입)** 을 쓰면 WSL2 없이도 똑같이 됩니다.)*

---

### Step 2. `[Windows 안의 WSL2 — SSH X]` Gate 1 빌드 (`bench` 생성)

Windows PowerShell에서 `wsl`을 입력해 로컬 WSL 리눅스 셸로 들어갑니다:

```powershell
wsl
```

이제 WSL 프롬프트(리눅스) 안에서 실행합니다:

```bash
# 1) glibc 버전 확인 (VM은 2.39 -> WSL이 2.39 이하이면 완벽 호환)
ldd --version | head -n 1

# 2) WSL에 g++, make가 없다면 최초 1회만 설치
sudo apt update && sudo apt install -y build-essential

# 3) Windows 프로젝트 폴더로 이동
cd /mnt/c/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock

# 4) Gate 1 빌드 (경고 0개 확인!)
make clean && make gate1

# 5) 리눅스 x86_64 ELF 바이너리가 맞는지 확인
file ./bench
```

- 정상 출력 예시:
  ```text
  rm -f bench
  rm -rf build
  g++ -std=c++17 -O2 -Wall -Wextra -pthread -Isrc src/bench.cpp -o bench -pthread
  ```
- `file ./bench`에 `ELF 64-bit LSB pie executable, x86-64, ... dynamically linked`가 나오면 크로스 빌드 성공입니다.
- *(Gate 2에서는 여기 WSL에 `clang`, `llvm`, `libbpf-dev`를 설치해서 `irq_mon.bpf.o` + `bench`까지 전부 호스트에서 빌드해 주입합니다.)*

---

### Step 3. `[Windows PowerShell — SSH X, 단 VM은 켜둔 상태]` VM에 `scp`로 주입 (0.5초!)

먼저 **`exit`를 입력해 WSL에서 Windows PowerShell(`PS C:\Users\dnalq>`)로 돌아옵니다.** (또는 새 PowerShell 창 열기)

> **계정/경로 통일 규칙 (중요!)**:  
> 이 프로젝트는 **`clyde@192.168.14.128`** 계정의 **`/home/clyde/irqlock`** 경로로 통일합니다.  
> *(IP가 재부팅 등으로 바뀌었다면 VM에서 `hostname -I`로 확인한 주소로 `$VM`만 바꿔주세요. 끝자리가 `.255`인 브로드캐스트 주소가 아닙니다!)*

```powershell
$VM = "clyde@192.168.14.128"
$PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

# 1) VM에 작업 폴더 생성 (최초 1회)
ssh $VM "mkdir -p ~/irqlock/scripts"

# 2) 빌드된 bench 바이너리 + 검증 스크립트 딱 2개만 VM에 주입
scp "$PROJ\bench" "${VM}:~/irqlock/bench"
scp "$PROJ\scripts\verify_gate1.sh" "${VM}:~/irqlock/scripts/verify_gate1.sh"

# 3) 실행 권한 부여 + Windows CRLF 줄바꿈 자동 제거 (★ 필수 ★)
ssh $VM "chmod +x ~/irqlock/bench && sed -i 's/\r$//' ~/irqlock/scripts/verify_gate1.sh"
```

> **팁: 매번 비밀번호 치기 귀찮다면 (SSH 공개키 등록 — 최초 1회만)**  
> *(이미 등록 완료했다면 건너뛰세요!)*
> ```powershell
> if (!(Test-Path "$env:USERPROFILE\.ssh\id_ed25519")) { ssh-keygen -t ed25519 -N '""' -f "$env:USERPROFILE\.ssh\id_ed25519" }
> type "$env:USERPROFILE\.ssh\id_ed25519.pub" | ssh $VM "mkdir -p ~/.ssh && chmod 700 ~/.ssh && cat >> ~/.ssh/authorized_keys && chmod 600 ~/.ssh/authorized_keys"
> ```
> 등록 후에는 `ssh`와 `scp`가 비밀번호 없이 바로 통과합니다.

---

### Step 4. `[VM SSH 안 — 여기서부터 SSH 접속 O]` 주입된 바이너리 동작 확인

먼저 Windows PowerShell에서 **VM에 SSH로 접속**합니다:

```powershell
ssh clyde@192.168.14.128
# (같은 PowerShell 창에 $VM 변수가 살아있다면 `ssh $VM` 도 동일)
```

이제 프롬프트가 `clyde@clyde-VMware-Virtual-Platform:~$`로 바뀌면(VM 안), 아래 명령을 실행합니다:

```bash
cd /home/clyde/irqlock
./bench --help
ldd ./bench
```

- `./bench --help`에 `--warmup_ms`, `--duration`, `--calibrate-cpark` 등 옵션 목록이 깔끔하게 뜨고,
- `ldd ./bench`에 `not found`가 단 하나도 없으면 **주입 완벽 성공**입니다!

> **★ 치명적 함정 주의: `sudo -i`를 쳤을 때 `cd ~/irqlock`가 안 되는 이유! ★**  
> - `scp`로 주입한 파일은 **`clyde` 계정의 홈 폴더(`/home/clyde/irqlock`)** 에 있습니다.
> - 그런데 `sudo -i`를 입력하면 계정이 `root`로 바뀌면서 `~`가 **`/root`** 로 바뀌기 때문에, `cd ~/irqlock`를 치면 `/root/irqlock: 그런 파일이나 디렉터리가 없습니다` 에러가 납니다!
> - **올바른 사용법 (둘 중 편한 방식 하나 선택)**:
>   1. **추천**: `clyde` 계정 그대로 `/home/clyde/irqlock`에서 `sudo ./bench ...` / `sudo bash scripts/verify_gate1.sh --skip-build` 실행 *(이미 `NOPASSWD:ALL` 설정을 해두었다면 `sudo`를 쳐도 비밀번호를 묻지 않습니다!)*
>   2. **`root` 셸로 들어가고 싶을 때**: `sudo -i` 후 반드시 **절대 경로 `cd /home/clyde/irqlock`** 로 이동하거나, 현재 폴더를 유지하는 **`sudo -s`** 를 사용하세요.

> **★ 중요 주의사항 (4단계에서 실행할 때!) ★**  
> 바이너리만 주입한 상태에서는 `verify_gate1.sh` 실행 시 반드시 **`--skip-build`** 옵션을 붙이세요!
> ```bash
> sudo bash scripts/verify_gate1.sh --skip-build
> ```
> *(옵션 없이 실행하면 스크립트가 `make clean && make gate1`을 시도해 주입한 `bench`를 지워버립니다!)*

---

## 3. (대안 — 방식 B) WSL2 없이 `scp`로 초경량 소스(40 KB)만 주입 → VM에서 2초 빌드

만약 나중에 Hyper-V를 꺼서 WSL2를 못 쓰게 되거나, WSL2를 쓰고 싶지 않다면 **`git clone` 없이** 소스 파일 6개(총 ~40 KB)만 `scp`로 던지고 VM에서 2초 만에 빌드하는 방법도 있습니다.

1. `[VM SSH 안]` `build-essential` 최초 1회 설치:
   ```bash
   sudo apt install -y build-essential
   ```
2. `[Windows PowerShell — SSH X]` 소스 파일 전송:
   ```powershell
   $VM = "clyde@192.168.14.128"
   $PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

   ssh $VM "mkdir -p ~/irqlock/src ~/irqlock/scripts"
   scp "$PROJ\Makefile" "${VM}:~/irqlock/"
   scp "$PROJ\src\*" "${VM}:~/irqlock/src/"
   scp "$PROJ\scripts\verify_gate1.sh" "${VM}:~/irqlock/scripts/"
   ssh $VM "sed -i 's/\r$//' ~/irqlock/Makefile ~/irqlock/src/* ~/irqlock/scripts/verify_gate1.sh"
   ```
3. `[VM SSH 안]` 빌드:
   ```bash
   cd /home/clyde/irqlock && make clean && make gate1
   ```

---

## ✅ 3단계 완료 체크포인트

`[VM SSH 안]`에서 (`clyde`든 `root`든 상관없이 절대 경로 `/home/clyde/irqlock`으로 이동 후) 아래 명령어를 실행해 모두 `[PASS]`인지 확인하세요:

```bash
cd /home/clyde/irqlock
[ -x ./bench ] && ./bench --help >/dev/null && echo "[PASS] bench binary runs on VM" || echo "[FAIL] bench not runnable"
bash -n scripts/verify_gate1.sh && echo "[PASS] verify_gate1.sh syntax OK" || echo "[FAIL] script syntax error"
grep -q $'\r' scripts/verify_gate1.sh && echo "[FAIL] CRLF detected!" || echo "[PASS] Clean LF line endings"
```

3개 모두 `[PASS]`라면 이제 바로 **[04-gate1-trial-run-and-reading-results.md](./04-gate1-trial-run-and-reading-results.md)** 로 넘어가 첫 시험 구동을 합시다!
