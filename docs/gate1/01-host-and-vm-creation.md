# 01. 호스트 점검 및 Ubuntu 24.04 VM 생성 (6 vCPUs)

이 단계에서는 **실험 데이터의 신뢰도를 결정짓는 물리/가상 하드웨어 토대**를 만듭니다.  
"그냥 리눅스만 깔리면 되는 것 아닌가요?"라고 생각하기 쉽지만, 마이크로초(µs) 단위 락 실험에서는 하이퍼바이저 설정 하나가 측정 노이즈를 10배 이상 키울 수 있습니다. 하나씩 이유를 이해하며 설정해 봅시다.

---

## 1. Windows 호스트 사전 점검 (VM 만들기 전)

VM을 만들기 전에 현재 사용 중인 Windows PC(호스트)의 상태를 먼저 확인하세요.

### 1-1. 호스트 CPU 코어 수 & RAM 여유 확인
- 작업 관리자(`Ctrl + Shift + Esc`) → **성능** 탭 → **CPU** 확인:
  - **논리 프로세서(스레드) 수**: 최소 **8개 이상** 권장 (VM에 6 vCPU를 주고 호스트 Windows가 2개 이상 여유를 써야 CPU 뺏김(`steal time`)이 줄어듭니다).
  - *사용자 메모: `소켓1`*
  - 만약 호스트 논리 프로세서가 정확히 6개라면: 실험을 돌릴 때 호스트의 다른 모든 프로그램(크롬, 유튜브, IDE 등)을 최소화해야 합니다.
- **메모리(RAM)**: 호스트에 여유 RAM이 최소 8~10 GB 이상 있는지 확인하세요.

### 1-2. 전원 관리 설정 (노트북이라면 필수!)
- **전원 어댑터를 반드시 연결**하세요. 배터리 모드에서는 호스트 CPU 클럭이 수시로 요동쳐 `timing.h`의 루프 캘리브레이션(`iters_per_us`)이 깨집니다.
- Windows 설정 → **전원 및 배터리** → 전원 모드를 **최고의 성능(고성능)** 으로 설정하세요.

> **[사용자 호스트 사양 확인]**
> - 데스크톱 / **AMD Ryzen 5 9600X** (소켓 1, 물리 6코어 / **논리 프로세서 12스레드**, 3.90GHz, L3 32MB, 가상화 사용)
> - **RAM 16.0 GB DDR5** (현재 사용 중 8.4 GB, **사용 가능 6.7 GB**)
> - GPU: NVIDIA GeForce RTX 5060 Ti
>
> **[선생님 답변 — 호스트 사양 진단]**
> - **CPU는 매우 좋습니다!** 최신 Ryzen 9600X에 논리 12스레드라서 VM에 6 vCPU를 줘도 호스트 Windows에 6스레드 여유가 남습니다. 데스크톱이므로 배터리 클럭 저하 걱정도 없고, Windows 전원 모드만 `균형 조정` → `최고의 성능`으로 두면 아주 안정적입니다.
> - **★ RAM 설정만 수정하세요!**: 호스트 총 RAM이 16 GB이고 현재 여유가 6.7 GB이므로, VM에 8 GB를 주면 호스트 Windows가 스왑(페이징)을 써서 오히려 VM 지연시간이 튑니다. **VM RAM은 `4096 MB` (4 GB)** 로 설정하는 것이 이 PC의 최적값입니다! (아래 `3-3` 참고)

### 1-3. Windows 하이퍼바이저 충돌 확인 (VMware / VirtualBox 사용자 주의)
- Windows에서 **코어 격리(메모리 무결성)** 나 **WSL2 / Hyper-V** 가 켜져 있으면, VMware/VirtualBox가 네이티브 하드웨어 가상화(VT-x/AMD-V) 대신 Windows Hypervisor Platform(WHPX) 위에서 동작할 수 있습니다.
- 동작 자체는 되지만, WHPX 경유 시 `futex_wait`/`futex_wake` 지연시간과 타이머 지터가 커질 수 있습니다.
- **지금 당장 WSL2를 지울 필요는 없습니다!** 우선 설치 후 `04`번 단계에서 `--calibrate-cpark` 수치를 보고 비정상적으로 높거나 지터가 심할 때만 조치를 취하면 됩니다. (다만 이 원인을 미리 알고 계셔야 나중에 당황하지 않습니다.)

> *사용자 메모: `이거 저번에 하이퍼 v끄려는데 잘 안됐음 좋은 방법이 필요..`*
>
> **[선생님 답변 — Hyper-V가 왜 잘 안 꺼지는지 & 확실한 대처법]**
> 1. **먼저 결론부터: 지금 당장 Hyper-V를 끄지 마세요!**
>    - 만약 WSL2를 크로스컴파일 용도로 쓰시려면 **Hyper-V 기반(가상 머신 플랫폼)이 켜져 있어야 WSL2가 동작**합니다.
>    - 그리고 VMware 25H2는 Hyper-V(WHPX) 위에서도 Ubuntu 24.04 + `bench` + eBPF가 정상 동작합니다. 우선 현재 상태에서 `04`번 단계의 `--calibrate-cpark`를 찍어보고, 수치가 깔끔하면 굳이 Hyper-V를 끌 필요가 없습니다!
> 2. **만약 나중에 지터가 너무 심해서 Hyper-V를 완전히 끄고 싶을 때 (왜 저번에 안 꺼졌는가?)**:
>    - 보통 "Windows 기능 켜기/끄기"에서 Hyper-V만 끄면 **Windows 11의 VBS(가상화 기반 보안) / 코어 격리(메모리 무결성)** 가 뒤에서 하이퍼바이저를 계속 살려놓기 때문에 안 꺼집니다!
>    - 확인법: Windows 검색 → `msinfo32`(시스템 정보) → 아래쪽 **`가상화 기반 보안`** 항목이 `실행 중`이면 VBS가 붙잡고 있는 것입니다.
>    - 완전히 끄는 3단계(필요할 때만 실행):
>      1. Windows 보안 → 장치 보안 → **코어 격리 세부 정보** → **메모리 무결성 끔(Off)**
>      2. Windows 기능 켜기/끄기 → `Hyper-V`, `가상 머신 플랫폼`, `Windows 하이퍼바이저 플랫폼`, `Linux용 Windows 하위 시스템` 전부 체크 해제
>      3. 관리자 PowerShell에서 `bcdedit /set hypervisorlaunchtype off` 실행 후 **재부팅** (그래도 `msinfo32`에 VBS가 살아있으면 Microsoft 공식 `DG_Readiness_Tool`로 VBS/Credential Guard 해제)
>    - *(주의: 이렇게 끄면 WSL2/Docker Desktop은 못 쓰게 되므로, 꼭 필요할 때만 진행하세요!)*
---

## 2. Ubuntu 24.04 ISO 선택 가이드

Ubuntu 24.04 LTS 공식 사이트에서 ISO를 다운로드합니다.

- **강력 권장: `Ubuntu 24.04.x LTS Server (AMD64)`**
  - **이유**: GUI(GNOME 데스크톱, 그래픽 컴포지터, 알림 데몬 등)가 아예 없어서 백그라운드 CPU/IRQ 노이즈가 거의 0에 가깝습니다. RAM도 수백 MB밖에 안 씁니다.
  - 어차피 Windows 터미널(PowerShell)이나 VS Code에서 **SSH로 접속해서 작업**하는 것이 복사/붙여넣기와 파일 확인에 훨씬 편합니다.
- *(선택)* 이미 `Ubuntu 24.04 Desktop` ISO를 받아두셨다면 써도 되지만, 실험을 돌릴 때는 화면을 끄거나 불필요한 GUI 앱을 모두 닫고 SSH로 접속해서 돌려야 합니다.

---

> *사용자 메모: `지금 vmware 25H2에 24.04.4`*
>
> **[선생님 답변]**
> **아주 좋은 최신 조합입니다!** 이미 Ubuntu 24.04.4가 설치되어 있으니 **새로 설치할 필요 없이**, 아래에서 설정만 확인하고 부족한 부분만 콘솔 명령어로 보완하면 됩니다.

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

> *사용자 메모: `둘다 팝업창 뜨면서 안돼`*
>
> **[선생님 답변 — 왜 팝업이 뜨는지 & 해결]**
> - **1-3번에서 말씀하신 Hyper-V/VBS가 켜져 있어서 뜨는 정상적인 팝업입니다!** (VMware가 WHPX 모드일 때는 Nested AMD-V와 PMU 카운터를 패스스루하지 못합니다.)
> - **두 항목 모두 체크 해제(꺼짐) 상태로 두세요!** 우리 실험(Gate 1 `bench`, Gate 2 `eBPF` + `veth` + `Control Plane`, Gate 3 Python)은 **둘 다 꺼져 있어도 100% 정상 동작합니다!** (네스티드 VM이나 `perf stat` 하드웨어 카운터를 필수로 쓰지 않습니다.)

### 3-3. 메모리(RAM) 설정
- **현재 PC(호스트 16 GB, 여유 6.7 GB) 기준 권장: `4096 MB` (4 GB)** *(호스트 RAM이 32 GB 이상일 때만 8 GB 권장)*
- **이유**:
  - `src/bench.cpp`는 측정 루프 중 `malloc`/페이지 폴트 지연을 없애기 위해 시작 전에 코어당 최대 2,000,000개 샘플(`EventSample` 40바이트 × 4코어 ≈ 320 MB)을 미리 확보(pre-fault)합니다.
  - Ubuntu Server + `bench` 320 MB + eBPF 런타임만 돌리는 구조(크로스컴파일/주입 방식)에서는 **4 GB로 차고 넘칩니다!**

### 3-4. 디스크(Storage) 설정
- **크기**: 기본 권장 `30 GB` ~ `40 GB` (VM 내부 빌드 기준) / **크로스컴파일+주입 방식이면 `20 GB`도 충분!**

> *사용자 메모: `20기가임`*
>
> **[선생님 답변 — 20 GB 디스크 관리 팁]**
> - **20 GB 그대로 쓰셔도 됩니다!** 특히 크로스컴파일+주입 방식으로 VM 안에 무거운 `clang`/`llvm`(수백 MB~1GB+)을 안 깔면 20 GB로 여유롭습니다.
> - **단, 아래 4-2번(LVM 디스크 절반만 잡히는 함정)만 꼭 확인하세요!** 20 GB로 만들었는데 실제로는 10 GB만 `/`에 잡혀 있는 경우가 아주 흔합니다. 아래 명령어로 확인하고 10초 만에 20 GB 전체로 늘릴 수 있습니다.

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

## 4. Ubuntu 24.04 Server 설치 시 주의할 선택 항목 (이미 설치했다면 상태 확인!)

이미 Ubuntu 24.04.4가 설치되어 있으므로, 기억 안 나는 3가지를 **VM 콘솔에서 직접 확인·보완**하면 됩니다. (재설치 불필요!)

1. **Installation type**: `Ubuntu Server` (기본값).
2. **Storage configuration (LVM 용량 확인)**:
   > *사용자 메모: `이거 어케 해ㅑㅆ는지 기억안남`*
   >
   > **[선생님 답변 — VM 콘솔에서 10초 만에 확인 & 20GB 전부 쓰기]**
   > VM 콘솔에 로그인해서 `df -h /` 를 쳐보세요. 가용 13기가
   > - `Size`가 `18G~19G`로 보이면 → **이미 20GB 전부 사용 중! 그대로 진행.**
   > - `Size`가 `9.5G~10G`로 절반만 보이면 → LVM 기본값으로 반만 잡힌 것입니다. 아래 2줄을 치면 즉시 20GB 전체로 늘어납니다:
   >   ```bash
   >   sudo lvextend -l +100%FREE /dev/ubuntu-vg/ubuntu-lv
   >   sudo resize2fs /dev/ubuntu-vg/ubuntu-lv
   >   df -h /
   >   ```
3. **Profile setup**: 설정해 둔 우분투 아이디/비밀번호 사용.
4. **SSH Setup — ★ 필수 확인 ★**:
   > *사용자 메모: `이ㅣ거 어케했는지 기억안남`*
   >
   > **[선생님 답변 — OpenSSH 설치 여부 확인 및 즉시 켜기]**
   > VM 콘솔에서 아래 명령어를 쳐보세요:
   > ```bash
   > systemctl status ssh
   > ```
   > - `active (running)`이 뜨면 → **이미 설치·실행 중!**
   > - `Unit ssh.service could not be found`가 뜨면 → 아직 안 깔린 것이므로 바로 설치하세요:
   >   ```bash
   >   sudo apt update && sudo apt install -y openssh-server
   >   sudo systemctl enable --now ssh
   >   ```
   > - 혹시 방화벽(`ufw`)이 켜져 있을 수도 있으니 확인:
   >   ```bash
   >   sudo ufw status
   >   # 만약 Status: active인데 22/tcp ALLOW가 없다면:
   >   sudo ufw allow ssh
   >   ```
5. **Featured Server Snaps**:
   > *사용자 메모: `이거 기억안남`*
   >
   > **[선생님 답변 — 확인법]**
   > VM 콘솔에서 `snap list` 를 쳐보세요. `core22`, `snapd`, `lxd` 정도만 있거나 비어 있으면 전혀 문제없습니다.
6. 설치 완료 후 재부팅 완료 상태면 바로 아래 5번(SSH 연결)으로 진행하세요.

---

## 5. 설치 직후 SSH 접속 연결하기 (★ 복붙 + 파일 주입의 핵심 통로 ★)

> *사용자 메모: `아 복붙 클립보드 공유랑 공유 폴더 어케 하더라`*
>
> **[선생님 답변 — 왜 VMware 클립보드/공유폴더가 필요 없는가?]**
> - **Ubuntu Server(까만 CLI 화면)** 에서는 원래 VMware의 GUI 클립보드 공유(복붙)가 동작하지 않습니다!
> - **공유 폴더(hgfs)도 세팅할 필요 없습니다!** 공유 폴더는 권한·줄바꿈(CRLF)·I/O 지연 문제가 잦습니다.
> - 대신 **SSH 한 번만 뚫어 놓으면**:
>   1. **복붙**: Windows PowerShell(또는 Windows Terminal)에서 SSH로 들어가므로 `Ctrl+C` / 우클릭(`Ctrl+Shift+V`) 복붙이 100% 자유롭습니다!
>   2. **파일 주입**: Windows PowerShell에서 `scp` 명령어 1줄로 크로스컴파일한 바이너리/스크립트를 0.5초 만에 VM으로 밀어 넣을 수 있습니다! (Windows에 이미 `ssh.exe`, `scp.exe`가 기본 내장되어 있습니다.)

### 5-1. 진짜 VM IP 주소 확인하기 (★ 브로드캐스트 주소 주의! ★)

> *사용자 메모: `192.168.24.255로 보였고 해봣는데 타임아웃`*
>
> **[선생님 답변 — 타임아웃 원인 100% 해결!!]**
> - **`192.168.24.255`는 VM IP가 아니라 브로드캐스트(`brd`) 주소입니다!!** 끝자리가 `.255`인 주소로 SSH를 시도하면 무조건 타임아웃이 납니다.
> - `ip -4 addr show` 출력은 이렇게 생겼습니다:
>   `inet 192.168.24.XXX/24 ... brd 192.168.24.255`
>   → **`brd` 뒤가 아니라, `inet` 바로 뒤에 있는 `192.168.24.XXX`** (예: `.128`, `.129` 등)가 진짜 VM IP입니다!
> - 절대 헷갈리지 않게 **진짜 IP만 딱 출력하는 명령어**를 VM 콘솔에 치세요:
192.168.14.128/24
>   ```bash
>   hostname -I
>   ```
>   *(대문자 아이 `I` 입니다! 예: `192.168.14.128` 처럼 진짜 IP 하나만 깔끔하게 나옵니다.)*
> - 동시에 SSH 서버가 22번 포트에서 대기 중인지도 확인:
>   ```bash
>   sudo ss -tlnp | grep :22
>   ```
>   (`LISTEN ... :22`가 안 나오면 위 4-4번 `sudo apt install -y openssh-server`를 실행하세요!)


> **[선생님 답변 — `apt list --upgradable` 업그레이드 여부 & Ubuntu Desktop 꿀팁]**
> - **SSH 접속 (`clyde@192.168.14.128`) 완벽 성공 축하드립니다!** 🎉
> - **위 `apt upgrade`는 안 하셔도 됩니다! (오히려 스킵 추천)**
>   - 뜬 목록 대부분이 `gnome-shell`, `gdm3`, `mesa`, `webkit` 같은 GUI 데스크톱 패키지라서 업그레이드하면 시간도 오래 걸리고 20 GB 디스크 용량만 더 차지합니다.
>   - `02`번 문서에서 `sudo apt update`만 하고, `apt upgrade`는 건너뛴 채 필요한 경량 런타임 패키지만 `apt install` 하세요!
> - **보너스 꿀팁 (Ubuntu Desktop 노이즈 차단)**:
>   - 현재 VM이 Ubuntu Desktop이라 화면(`gdm3`)이 RAM/CPU를 조금 씁니다. 실험을 돌릴 때 SSH에서 `sudo systemctl stop gdm3`로 GUI만 잠시 꺼두면 Ubuntu Server처럼 초경량 상태가 됩니다! (재부팅하면 GUI 다시 뜸)

### 5-2. Windows PowerShell에서 SSH 접속
확인된 진짜 IP로 접속합니다:

```powershell
ssh clyde@192.168.14.128
```

*(최초 접속 시 `Are you sure you want to continue connecting (yes/no)?`가 뜨면 `yes` 입력 후 우분투 비밀번호 입력)*

---

## ✅ 1단계 완료 체크포인트 (전부 확인 후 2단계로!)

SSH로 접속한 Ubuntu 터미널에서 아래 명령어를 복사/붙여넣기해 실행하고 결과를 확인하세요.

```bash
echo "=== OS ===" && lsb_release -d
No LSB modules are available.
Description:    Ubuntu 24.04.4 LTS
echo "=== Kernel ===" && uname -r
=== Kernel ===
7.0.0-44-generic
echo "=== CPU Count ===" && 
=== CPU Count ===
6
echo "=== CPU Topology ===" && lscpu | grep -E "Model name|CPU\(s\):|Thread|Core|Socket|NUMA"
Socket|NUMA"
=== CPU Topology ===
모델 이름:                        AMD Ryzen 5 9600X 6-Core Processor
NUMA 노드:                        1
NUMA 노드0 CPU:                   0-5
echo "=== Memory ===" && free -h
=== Memory ===
               총계         사용        여분      공유    버퍼/캐시    가용
메모리:        3.8Gi       1.2Gi       1.2Gi        30Mi       1.7Gi       2.6Gi
스  왑:           0B          0B          0B

echo "=== Disk ===" && df -h /
파일 시스템     크기  사용  가용 사용% 마운트위치
/dev/sda2        20G  6.0G   13G   32% /
```

### 통과 기준
- [ ㅇ] **OS**: `Ubuntu 24.04.4 LTS` 인가?
- [ ] **Kernel**: `6.8.x` 이상인가?
- [ ] **CPU Count (`nproc`)**: 정확히 **`6`** 이 출력되는가? *(만약 6이 아니라면 VM 종료 후 VMware 설정에서 `1 Socket × 6 Cores`로 수정)*
- [ ] **CPU Topology**: `Socket(s): 1`, `Core(s) per socket: 6` (온라인 CPU `0-5`) 인가?
- [ ] **Memory**: **`4 GB` (`4096 MB`)** 로 잡혀 있는가?
- [ ] **Disk**: `df -h /`에서 20GB 전체(`~18-19G`)가 잡혀 있는가? *(10G만 잡혀 있으면 4-2번 LVM 확장 실행)*
- [ ] **SSH**: Windows PowerShell에서 `hostname -I`로 확인한 진짜 IP로 SSH 접속 및 복붙이 잘 되는가?

전부 체크되었다면 다음 단계 **[02-ubuntu-kernel-and-packages.md](./02-ubuntu-kernel-and-packages.md)** 로 이동하세요!
