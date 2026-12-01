# 01. 호스트 점검 및 Ubuntu 24.04 VM 생성 (6 vCPUs)

이 단계에서는 **실험 데이터의 신뢰도를 결정짓는 물리/가상 하드웨어 토대**를 만듭니다.  
"그냥 리눅스만 깔리면 되는 것 아닌가요?"라고 생각하기 쉽지만, 마이크로초(µs) 단위 락 실험에서는 하이퍼바이저 설정 하나가 측정 노이즈를 10배 이상 키울 수 있습니다. 하나씩 이유를 이해하며 설정해 봅시다.

---

## 1. Windows 호스트 사전 점검 (VM 만들기 전)

VM을 만들기 전에 현재 사용 중인 Windows PC(호스트)의 상태를 먼저 확인하세요.

### 1-1. 호스트 CPU 코어 수 & RAM 여유 확인
- 작업 관리자(`Ctrl + Shift + Esc`) → **성능** 탭 → **CPU** 확인:
  - **논리 프로세서(스레드) 수**: 최소 **8개 이상** 권장 (VM에 6 vCPU를 주고 호스트 Windows가 2개 이상 여유를 써야 CPU 뺏김(`steal time`)이 줄어듭니다).
  - 만약 호스트 논리 프로세서가 정확히 6개라면: 실험을 돌릴 때 호스트의 다른 모든 프로그램(크롬, 유튜브, IDE 등)을 최소화해야 합니다.
- **메모리(RAM)**: 호스트에 여유 RAM이 최소 8~10 GB 이상 있는지 확인하세요.

### 1-2. 전원 관리 설정 (노트북이라면 필수!)
- **전원 어댑터를 반드시 연결**하세요. 배터리 모드에서는 호스트 CPU 클럭이 수시로 요동쳐 `timing.h`의 루프 캘리브레이션(`iters_per_us`)이 깨집니다.
- Windows 설정 → **전원 및 배터리** → 전원 모드를 **최고의 성능(고성능)** 으로 설정하세요.

### 1-3. Windows 하이퍼바이저 충돌 확인 (VMware / VirtualBox 사용자 주의)
- Windows에서 **코어 격리(메모리 무결성)** 나 **WSL2 / Hyper-V** 가 켜져 있으면, VMware/VirtualBox가 네이티브 하드웨어 가상화(VT-x/AMD-V) 대신 Windows Hypervisor Platform(WHPX) 위에서 동작할 수 있습니다.
- 동작 자체는 되지만, WHPX 경유 시 `futex_wait`/`futex_wake` 지연시간과 타이머 지터가 커질 수 있습니다.
- **지금 당장 WSL2를 지울 필요는 없습니다!** 우선 설치 후 `04`번 단계에서 `--calibrate-cpark` 수치를 보고 비정상적으로 높거나 지터가 심할 때만 조치를 취하면 됩니다. (다만 이 원인을 미리 알고 계셔야 나중에 당황하지 않습니다.)

---

## 2. Ubuntu 24.04 ISO 선택 가이드

Ubuntu 24.04 LTS 공식 사이트에서 ISO를 다운로드합니다.

- **강력 권장: `Ubuntu 24.04.x LTS Server (AMD64)`**
  - **이유**: GUI(GNOME 데스크톱, 그래픽 컴포지터, 알림 데몬 등)가 아예 없어서 백그라운드 CPU/IRQ 노이즈가 거의 0에 가깝습니다. RAM도 수백 MB밖에 안 씁니다.
  - 어차피 Windows 터미널(PowerShell)이나 VS Code에서 **SSH로 접속해서 작업**하는 것이 복사/붙여넣기와 파일 확인에 훨씬 편합니다.
- *(선택)* 이미 `Ubuntu 24.04 Desktop` ISO를 받아두셨다면 써도 되지만, 실험을 돌릴 때는 화면을 끄거나 불필요한 GUI 앱을 모두 닫고 SSH로 접속해서 돌려야 합니다.

---

## 3. VM 하드웨어 생성 설정 (핵심!)

VMware Workstation Pro / Player 기준입니다. (VirtualBox를 쓰시는 경우 괄호 안의 명칭을 참고하세요.)

### 3-1. 기본 가상 머신 생성
1. **Create a New Virtual Machine** → **Custom (advanced)** 선택 (세부 옵션을 직접 확인하기 위함).
2. **I will install the operating system later** 선택 (Easy Install을 쓰면 커스텀 설정이 꼬일 수 있으므로 직접 설치 권장).
3. Guest OS: **Linux** → **Ubuntu 64-bit**.
4. VM 이름 예: `ubuntu24-irqlock-exp` (경로에 한글/공백이 없는 폴더 권장).

### 3-2. 프로세서(CPU) 설정 — ★ 가장 중요 ★
- **Number of processors (소켓 수)**: `1`
- **Number of cores per processor (소켓당 코어 수)**: `6`
- **Total processor cores**: **`6`**
  - *(VirtualBox: 시스템 → 프로세서 → 프로세서 수 `6`, 실행 제한 `100%`)*
- **왜 `6 sockets × 1 core`가 아니라 `1 socket × 6 cores`인가요?**
  - 실제 서버/데스크톱의 단일 소켓 멀티코어 토폴로지(공유 L3 캐시)를 모사하기 위함이며, 리눅스 스케줄러가 불필요한 NUMA 밸런싱을 시도하지 않도록 합니다.
- **가상화 옵션 체크 (VMware)**:
  - `Virtualize Intel VT-x/EPT or AMD-V/RVI`: 체크하지 않아도 eBPF와 `bench`는 동작하지만, 필요 시 기본값 유지.
  - `Virtualize CPU performance counters`: 가능하면 **체크** (`perf` 등 프로파일링 도구 사용 시 유용).

### 3-3. 메모리(RAM) 설정
- **권장: `8192 MB` (8 GB)** (호스트 RAM이 16 GB 이하로 넉넉하지 않다면 최소 `4096 MB` = 4 GB).
- **이유**:
  - `src/bench.cpp`는 측정 루프 중 `malloc`/페이지 폴트 지연을 없애기 위해 시작 전에 코어당 최대 2,000,000개 샘플(`EventSample` 40바이트 × 4코어 ≈ 320 MB)을 미리 확보(pre-fault)합니다.
  - Gate 2에서 `clang`/`llvm`으로 eBPF 컴파일 및 Python `pandas`/`matplotlib` 그래프 생성까지 여유 있게 돌리려면 8 GB가 쾌적합니다.

### 3-4. 디스크(Storage) 설정
- **크기**: **`30 GB` ~ `40 GB`** (Thin Provisioning / 동적 할당, Single file 또는 Split 모두 무관).
- Ubuntu Server + 커널 헤더 + `clang`/`llvm` + 실험 CSV 수십~수백 MB를 넉넉히 담을 수 있습니다.

### 3-5. 네트워크 설정 (SSH 접속용)
- **NAT** (기본값, 가장 간편) 또는 **Bridged** 선택.
  - **NAT**를 써도 호스트(Windows)에서 VM의 IP(`192.168.x.x`)로 바로 SSH 접속이 됩니다(VMware NAT).
  - VirtualBox에서 NAT를 쓰는 경우에는 `설정 → 네트워크 → 고급 → 포트 포워딩`에서 `호스트 127.0.0.1:2222 → 게스트 22`를 추가하거나, 어댑터 2에 `호스트 전용 어댑터(Host-Only)`를 붙이세요.

### 3-6. 노이즈 유발 장치 제거 (선택이지만 강력 권장)
실험 중 불필요한 가상 인터럽트(IRQ)가 CPU 0으로 들어오는 것을 줄이기 위해 VM 하드웨어 설정에서 아래 장치를 **Remove** 하세요:
- **Sound Card** (제거)
- **Printer** (제거)
- **USB Controller** (제거 — 서버 CLI/SSH로만 쓸 경우)

### 3-7. ISO 마운트
- **CD/DVD (SATA)** → **Use ISO image file** → 다운로드한 `ubuntu-24.04.x-live-server-amd64.iso` 지정.

---

## 4. Ubuntu 24.04 Server 설치 시 주의할 선택 항목

VM 전원을 켜고 설치 마법사를 따라갑니다. 대부분 기본값(Enter)으로 넘겨도 되지만, **아래 4가지는 꼭 확인**하세요.

1. **Installation type**: `Ubuntu Server` (기본값, Minimized 말고 일반 Ubuntu Server 선택 — 기본 유틸리티 포함).
2. **Storage configuration**: 기본값(Use an entire disk) 사용.
   - *(팁)* LVM을 쓰면 기본 할당이 디스크 절반만 잡히는 경우가 있으니, 디스크 용량을 전부 쓰고 싶다면 `Set up this disk as an LVM group` 체크를 해제하거나 설치 후 파티션 크기를 최대로 맞추세요.
3. **Profile setup**: 기억하기 쉬운 짧은 영문 아이디/비밀번호 설정 (예: `exp` 또는 본인 아이디).
4. **SSH Setup — ★ 필수 체크 ★**:
   - `[X] Install OpenSSH server` 에 반드시 스페이스바로 체크하세요!
5. **Featured Server Snaps**: 아무것도 체크하지 말고 `Done` (불필요한 백그라운드 서비스 방지).
6. 설치 완료 후 `Reboot Now` → 엔터(ISO 제거 안내 시).

---

## 5. 설치 직후 SSH 접속 연결하기

VM 콘솔 창은 복붙이 불편하므로, 지금부터는 Windows PowerShell에서 SSH로 접속해 작업합니다.

1. VM 콘솔에서 로그인 후 IP 주소 확인:
   ```bash
   ip -4 addr show
   ```
   (`ens33`, `enp0s3` 등의 인터페이스에 찍힌 `192.168.x.x` 또는 `10.x.x.x` 주소를 확인하세요.)

2. Windows에서 PowerShell을 열고 접속:
   ```powershell
   ssh <우분투아이디>@<VM_IP주소>
   ```
   *(VirtualBox NAT 포트포워딩을 썼다면: `ssh -p 2222 <우분투아이디>@127.0.0.1`)*

---

## ✅ 1단계 완료 체크포인트 (전부 확인 후 2단계로!)

SSH로 접속한 Ubuntu 터미널에서 아래 명령어를 실행하고 결과를 확인하세요.

```bash
echo "=== OS ===" && lsb_release -d
echo "=== Kernel ===" && uname -r
echo "=== CPU Count ===" && nproc
echo "=== CPU Topology ===" && lscpu | grep -E "Model name|CPU\(s\):|Thread|Core|Socket|NUMA"
echo "=== Memory ===" && free -h
echo "=== Disk ===" && df -h /
```

### 통과 기준
- [ ] **OS**: `Ubuntu 24.04.x LTS` 인가?
- [ ] **Kernel**: `6.8.x` 이상인가?
- [ ] **CPU Count (`nproc`)**: 정확히 **`6`** 이 출력되는가?
- [ ] **CPU Topology**: `Socket(s): 1`, `Core(s) per socket: 6` (또는 총 온라인 CPU `0-5`) 인가?
- [ ] **Memory**: 총 메모리 4 GB 이상(권장 8 GB)인가?
- [ ] **SSH**: Windows PowerShell에서 복사/붙여넣기하며 원활하게 명령어가 실행되는가?

전부 체크되었다면 다음 단계 **[02-ubuntu-kernel-and-packages.md](./02-ubuntu-kernel-and-packages.md)** 로 이동하세요!
