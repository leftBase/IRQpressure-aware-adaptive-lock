# 01. Gate 2 WSL2 크로스컴파일 & `scp` VM 주입 가이드

> **터미널 위치 한눈에 보기 (Gate 1의 `03`번과 동일한 3단계 흐름!)**
>
> | 단계 | `[실행 위치]` | SSH 접속? | 하는 일 |
> | :--- | :--- | :---: | :--- |
> | **Step 1** | **Windows 안의 WSL2** (`wsl`) | **X (로컬)** | `clang`, `llvm`, `libbpf-dev` 1회 설치 → `make clean && make gate2` 빌드 |
> | **Step 2** | **Windows PowerShell** (`exit` 후) | **X (로컬→VM 전송)** | 빌드된 바이너리 3개 + eBPF 오브젝트 1개 + 스크립트 3개를 `scp`로 `/home/clyde/irqlock` 주입 |
> | **Step 3** | **VM SSH 안** (`ssh clyde@192.168.14.128`) | **O (VM 안)** | 주입된 파일·라이브러리(`libbpf.so.1`) 링크 확인 |

---

## Step 1. `[Windows 안의 WSL2 — SSH X]` eBPF 컴파일러 설치 & Gate 2 전체 빌드

Windows PowerShell(`PS C:\Users\dnalq>`)에서 `wsl`을 입력해 로컬 WSL2 Ubuntu로 들어갑니다:

```powershell
wsl
```

이제 WSL2(리눅스 프롬프트) 안에서 실행합니다:

```bash
# 1) Gate 2 크로스컴파일 도구 최초 1회 설치 (clang, llvm, libbpf-dev)
sudo apt update && sudo apt install -y clang llvm libbpf-dev pkg-config

# 2) Windows 프로젝트 폴더로 이동
cd /mnt/c/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock

# 3) Gate 2 전체 빌드 (경고 0개 확인!)
make clean && make gate2

# 4) 산출물 4개 정상 생성 확인
file ./bench bpf/irq_mon.bpf.o net/udp_burst_sender net/udp_sink
```

### 정상 출력 확인 포인트
- `make gate2`가 **경고(warning) 0개, 에러 0개**로 끝나야 합니다.
- `file` 출력에 아래 4줄이 모두 정상적으로 떠야 합니다:
  - `./bench`: `ELF 64-bit LSB pie executable, x86-64, ...`
  - `bpf/irq_mon.bpf.o`: `ELF 64-bit LSB relocatable, eBPF, version 1 (SYSV), with debug_info, ...`
  - `net/udp_burst_sender`: `ELF 64-bit LSB pie executable, x86-64, ...`
  - `net/udp_sink`: `ELF 64-bit LSB pie executable, x86-64, ...`

---

## Step 2. `[Windows PowerShell — SSH X, 단 VM은 켜둔 상태]` `scp`로 VM 주입 (1초!)

먼저 WSL2에서 **`exit`** 를 입력해 Windows PowerShell(`PS C:\Users\dnalq>`)로 돌아옵니다.  
그다음 아래 명령어를 그대로 실행합니다 (Gate 1에서 등록한 SSH 키 덕분에 비밀번호 없이 통과합니다!):

```powershell
$VM = "clyde@192.168.14.128"
$PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

# 1) VM 작업 하위 폴더 생성
ssh $VM "mkdir -p /home/clyde/irqlock/bpf /home/clyde/irqlock/net /home/clyde/irqlock/scripts"

# 2) 빌드된 바이너리 3개 + eBPF 오브젝트 1개 주입
scp "$PROJ\bench"                "${VM}:/home/clyde/irqlock/bench"
scp "$PROJ\bpf\irq_mon.bpf.o"    "${VM}:/home/clyde/irqlock/bpf/irq_mon.bpf.o"
scp "$PROJ\net\udp_burst_sender" "${VM}:/home/clyde/irqlock/net/udp_burst_sender"
scp "$PROJ\net\udp_sink"         "${VM}:/home/clyde/irqlock/net/udp_sink"

# 3) 셸 스크립트 3개 주입
scp "$PROJ\net\setup_veth.sh"         "${VM}:/home/clyde/irqlock/net/setup_veth.sh"
scp "$PROJ\net\teardown_veth.sh"      "${VM}:/home/clyde/irqlock/net/teardown_veth.sh"
scp "$PROJ\scripts\verify_gate2.sh"   "${VM}:/home/clyde/irqlock/scripts/verify_gate2.sh"

# 4) 실행 권한 부여 + Windows CRLF(\r) 자동 제거 (★ 필수 ★)
ssh $VM "chmod +x /home/clyde/irqlock/bench /home/clyde/irqlock/net/udp_burst_sender /home/clyde/irqlock/net/udp_sink /home/clyde/irqlock/net/*.sh /home/clyde/irqlock/scripts/verify_gate2.sh && sed -i 's/\r$//' /home/clyde/irqlock/net/*.sh /home/clyde/irqlock/scripts/verify_gate2.sh"
```

---

## Step 3. `[VM SSH 안 — 여기서부터 SSH 접속 O]` 주입 확인 & 체크포인트

Windows PowerShell에서 VM에 SSH로 접속합니다:

```powershell
ssh clyde@192.168.14.128
```

VM에 들어간 뒤 아래 체크포인트 스크립트를 실행합니다 (`sudo -i`를 쓰시더라도 반드시 절대 경로 `/home/clyde/irqlock`으로 이동하세요!):

```bash
cd /home/clyde/irqlock

echo "--- Gate 2 주입 최종 점검 ---"
[ -x ./bench ] && ./bench --help >/dev/null 2>&1 && echo "[PASS] bench runnable" || echo "[FAIL] bench not runnable"
ldd ./bench | grep -q "libbpf.so.1" && ! ldd ./bench | grep -q "not found" && echo "[PASS] libbpf.so.1 linked OK" || echo "[FAIL] missing shared lib"
[ -f bpf/irq_mon.bpf.o ] && echo "[PASS] bpf/irq_mon.bpf.o present" || echo "[FAIL] missing irq_mon.bpf.o"
[ -x net/udp_burst_sender ] && [ -x net/udp_sink ] && echo "[PASS] UDP sender & sink runnable" || echo "[FAIL] UDP binaries missing"
bash -n net/setup_veth.sh && bash -n net/teardown_veth.sh && bash -n scripts/verify_gate2.sh && echo "[PASS] Shell scripts syntax OK" || echo "[FAIL] script syntax error"
! grep -q $'\r' net/setup_veth.sh net/teardown_veth.sh scripts/verify_gate2.sh && echo "[PASS] Clean LF line endings" || echo "[FAIL] CRLF detected"
```

6개 모두 `[PASS]`라면 바로 **[02-veth-softirq-and-ebpf-check.md](./02-veth-softirq-and-ebpf-check.md)** 로 넘어갑시다!
