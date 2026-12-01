# 집 밖에서 데스크톱 원격 제어("완전 탈취") 종합 가이드

노트북(또는 스마트폰)으로 집 밖에서 데스크톱의 **전원을 켜고 끄고**, **터미널/GUI로 자유롭게 조작하고**, **VMware Ubuntu VM을 띄워 벤치마크 스윕(`run_sweeps.py`)을 돌리고 모니터링**하기까지의 모든 방법과 장단점을 정리한 실전 가이드입니다.

> **현재 데스크톱 환경 기준**
> - 호스트: Windows 11 / AMD Ryzen 5 9600X (6C/12T) / 16 GB RAM / NVIDIA RTX 5060 Ti
> - 가상머신: VMware Workstation 25H2 / Ubuntu 24.04 (`192.168.14.128`, NAT)
> - 네트워크: **KT 인터넷 + ipTIME AX3000SE** *(구식 ipTIME 1대 보유 — [5장](#5-내-환경-전용-kt--iptime-ax3000se-0원-실전-세팅-가이드) 참고)*
> - 주요 작업: 마이크로초(µs) 단위 락 벤치마크 & 50분+ 스윕 실험 (**실험 중 호스트 CPU/GPU 노이즈를 최소화하는 것이 핵심!**)

---

## 0. 전체 구조 한눈에 보기 (4계층)

집 밖에서 데탑을 완전히 제어하려면 아래 **4가지 계층**을 각각 해결해야 합니다. 하나라도 빠지면 *"껐더니 다시 못 켠다"*, *"노트북 덮었더니 스윕이 죽었다"*, *"로그인 화면에서 멈췄다"* 같은 사고가 발생합니다.

```mermaid
flowchart LR
    Laptop["외부 노트북 / 스마트폰"] --> L1["1계층: 전원 제어<br/>(WoL / 스마트플러그 / IP-KVM)"]
    Laptop --> L2["2계층: 네트워크 터널<br/>(Tailscale / ZeroTier / 중계앱)"]
    L2 --> L3["3계층: Windows 호스트 제어<br/>(OpenSSH + 보조 GUI 원격)"]
    L3 --> L4["4계층: VM & 스윕 제어<br/>(vmrun nogui + ProxyJump + tmux)"]
```

### 결론부터: 상황별 추천 조합 TOP 3

| 조합 | 구성 요소 | 추천 대상 | 비용 | 실험 노이즈 |
| :--- | :--- | :--- | :---: | :---: |
| **🏆 추천 1: 개발자/실험 최강 하이브리드** | **스마트플러그(또는 공유기 WoL)** + **Tailscale** + **Windows OpenSSH (`vmrun`/`ProxyJump`/`tmux`)** + **비상용 GUI 1개(Chrome 원격 데스크톱 또는 Parsec)** | 터미널·VS Code·VM 스윕이 주 목적이고, 가끔 GUI도 필요한 경우 (**이 프로젝트 최적!**) | 무료 ~ 1.5만 원 | **거의 0 (최상)** |
| **⚡ 추천 2: 5분 초간단 GUI 위주** | **스마트플러그** + **Chrome 원격 데스크톱** (또는 **Parsec / RustDesk**) | 터미널 설정 귀찮고 그냥 마우스로 데탑 화면 전체를 보고 쓰고 싶은 경우 | 무료 ~ 1.5만 원 | 보통 (화면 닫아두면 낮음) |
| **💎 추천 3: BIOS까지 100% 물리 탈취** | **IP-KVM (NanoKVM / JetKVM / PiKVM)** + **Tailscale** | BIOS 진입, 블루스크린 확인, OS 먹통 강제 복구, BitLocker PIN 입력까지 필요한 경우 | 6만 ~ 15만 원 | **0 (하드웨어 분리)** |

---

## 1계층: 집 밖에서 데탑 전원 켜기 / 끄기

컴퓨터가 꺼져 있으면 아무리 좋은 원격 앱도 접속할 수 없습니다. 아래 5가지 방법 중 환경에 맞는 것을 고르세요.

### 방법 비교표

| 방법 | 유선 LAN 필수? | 프리징(다운) 시 강제 재부팅 | 공유기 설정 필요? | 비용 | 난이도 |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **1-A. 공유기 WoL (Wake-on-LAN)** | **필수** (Wi-Fi 대부분 불가) | 불가 | 필요 (공유기 앱/DDNS) | 무료 | 보통 |
| **1-B. 스마트플러그 + BIOS AC 복구** ★ | 불필요 (Wi-Fi도 가능) | **가능** | 불필요 (플러그 앱만 사용) | ~1.5만 원 | **매우 쉬움** |
| **1-C. 스위치봇 (물리 버튼 누르개)** | 불필요 | **가능** (길게 누르기) | 허브 필요 (외부 제어 시) | ~4~6만 원 | 쉬움 |
| **1-D. 상시 미니기기(라즈베리파이 등) + Tailscale WoL** | 데탑 유선 필수 | 불가 | 불필요 | 기기 보유 시 무료 | 높음 |
| **1-E. IP-KVM (NanoKVM / JetKVM / PiKVM)** | 불필요 | **가능** (메인보드 핀 직결) | 불필요 (Tailscale 내장) | 6~15만 원 | 보통 |

---

### 1-A. WoL (Wake-on-LAN) — 무료의 정석

네트워크 카드(NIC)가 대기 전력을 유지하다가 **매직 패킷(Magic Packet)**을 받으면 PC를 켜는 방식입니다.

- **장점**: 추가 비용 0원, OS 정상 종료 상태에서 깔끔하게 켜짐, 공유기(ipTIME, ASUS 등) 앱으로 원터치 부팅 가능.
- **단점**:
  - **데탑이 유선 랜선으로 연결**되어 있어야 함 (대부분의 내장 Wi-Fi는 완전 종료 상태에서 WoL 미지원).
  - 정전이 되거나 멀티탭 전원이 끊겼다가 들어오면 대기 상태가 풀려 WoL이 안 먹는 메인보드가 많음.
  - 통신사 공유기(SK/KT/LG)는 외부 WoL 앱 기능이 없거나 막혀 있는 경우가 많음.
  - 데탑이 블루스크린/프리징으로 멈추면 껐다 켤 수 없음.

#### WoL 필수 설정 3단계 (하나라도 빼먹으면 안 켜짐)
1. **BIOS 설정** (부팅 시 `Del` 또는 `F2`):
   - `ErP Ready` / `Deep Sleep` → **Disabled** (대기전력 차단 해제)
   - `Wake on LAN` / `Power On By PCI-E` / `Resume by PCI-E Device` → **Enabled**
2. **Windows 장치 관리자 → 네트워크 어댑터 → 유선 랜카드 속성**:
   - **고급(Advanced)** 탭: `Wake on Magic Packet` → **Enabled**, `Energy-Efficient Ethernet (EEE)` → **Disabled**
   - **전원 관리(Power Management)** 탭: `이 장치를 사용하여 컴퓨터의 대기 모드를 종료할 수 있음` + `매직 패킷만...` 모두 체크
3. **Windows 빠른 시작 켜기(Fast Startup) 해제 (★가장 흔한 실패 원인!)**:
   - 제어판 → 전원 옵션 → 전원 단추 작동 설정 → 현재 사용할 수 없는 설정 변경 → **`빠른 시작 켜기` 체크 해제**
   - *(또는 관리자 PowerShell에서 `powercfg /h off`)*

---

### 1-B. 스마트 플러그 + BIOS `AC Power Recovery` — ★가장 확실하고 추천

Tapo P110, 헤이홈, 샤오미 같은 Wi-Fi 스마트 플러그에 데탑 본체 전원을 꽂아두고, 메인보드 BIOS에서 **"전기가 들어오면 자동으로 부팅"** 옵션을 켜는 방식입니다.

- **동작 시나리오**:
  1. **켤 때**: 스마트폰 앱에서 스마트 플러그 **ON** → 전기 공급 감지 → 데탑 자동 부팅!
  2. **끌 때**: 원격 터미널/GUI에서 **먼저 Windows 정상 종료(`shutdown /s /t 5`)** → 30초 뒤 본체 팬/LED 꺼진 걸 확인(또는 전력량계 5W 이하 확인) → 스마트 플러그 **OFF**
- **장점**:
  - **Wi-Fi 데탑이어도 100% 동작**, 공유기 기종/통신사 CGNAT 영향 전혀 없음.
  - 데탑이 완전히 얼어붙었을 때 플러그를 껐다 켜서 **하드 리셋(강제 재부팅)** 가능.
  - 전력 측정 기능(예: Tapo P110)이 있는 모델을 사면, **지금 데탑이 켜져 있는지/꺼져 있는지/스윕 돌며 풀로드 중인지 소비전력(W)으로 즉시 확인** 가능!
- **단점**:
  - 1~2만 원 구매 필요.
  - **절대 주의**: Windows가 켜진 상태에서 플러그를 바로 끄면 강제 정전과 같아서 파일/VM 이미지가 깨질 수 있음. 반드시 OS 정상 종료 후 플러그를 꺼야 함.
- **BIOS 설정 위치** (제조사별 명칭):
  - ASUS: `Advanced → APM Configuration → Restore AC Power Loss → Power On`
  - MSI: `Settings → Advanced → Power Management Setup → Restore after AC Power Loss → Power On`
  - Gigabyte: `Settings → Platform Power → AC BACK → Always On`
  - ASRock: `Advanced → South Bridge Configuration → Restore on AC/Power Loss → Power On`

---

### 1-E. IP-KVM (NanoKVM / JetKVM / PiKVM) — 궁극의 하드웨어 탈취

데탑의 **HDMI 출력 + USB 키보드/마우스 + 메인보드 전원 스위치 핀**에 작은 하드웨어 장치를 직접 연결하는 방식입니다.

- **장점**:
  - Windows가 죽든, 블루스크린이 뜨든, **BIOS 화면에 들어가서 설정을 바꾸든, Ubuntu를 새로 깔든** 브라우저에서 실제 모니터 앞에 앉은 것처럼 100% 제어 가능.
  - 호스트 OS에 원격 프로그램을 하나도 깔지 않으므로 **벤치마크 노이즈가 물리적으로 0**.
- **단점**:
  - 하드웨어 구매 비용(Sipeed NanoKVM 기준 약 5~8만 원, JetKVM/PiKVM은 10~15만 원대) 및 케이블 배선 필요.

---

## 2계층: 집 밖에서 데탑까지 네트워크 연결하기

집 공유기는 외부 접속을 막고(NAT), 통신사 IP도 수시로 바뀝니다. 외부 노트북과 집 데탑을 연결하는 4가지 방법입니다.

| 방식 | 포트포워딩 필요? | 고정 IP/DDNS 필요? | SSH/VS Code 직결 | 보안성 | 비용 |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **2-A. Tailscale (Mesh VPN)** ★ | **불필요** | **불필요** | **가능** | **최상 (WireGuard)** | 개인 무료 (100대) |
| **2-B. ZeroTier** | 불필요 | 불필요 | 가능 | 최상 | 개인 무료 (10~25대) |
| **2-C. 공유기 DDNS + WireGuard/OpenVPN** | 공유기 내장 설정 | 필요 (DDNS) | 가능 | 상 | 무료 |
| **2-D. 원격 앱 자체 중계 (CRD/Parsec/RustDesk)** | 불필요 | 불필요 | **불가 (GUI 전용)** | 중~상 | 무료 |

### ★ 강력 추천: Tailscale

- **원리**: 데탑과 노트북에 Tailscale을 설치하고 같은 계정(Google/GitHub 등)으로 로그인하면, 두 기기가 전 세계 어디에 있든 **같은 사설 LAN(`100.x.y.z`)에 꽂힌 것처럼** 암호화된 P2P 직결 터널이 열립니다.
- **장점**:
  - 공유기 포트포워딩/방화벽/통신사 CGNAT 신경 쓸 필요 0.
  - `100.x.y.z` IP가 바뀌지 않고, `home-desktop` 같은 이름(MagicDNS)으로도 접속 가능.
  - **Unattended Mode(무인 모드)**를 켜두면, 데탑이 재부팅되어 **Windows 로그인 화면에 머물러 있어도** 백그라운드 서비스로 자동 연결됨!
- **단점**:
  - 간혹 극도로 엄격한 회사/학교 방화벽에서는 P2P 대신 DERP 중계 서버를 타서 속도가 다소 떨어질 수 있음(그래도 SSH/터미널은 전혀 체감 안 됨).

> [!CAUTION]
> **절대 하지 말 것: 공유기에서 SSH(22)나 RDP(3389) 포트를 외부에 직접 포트포워딩하지 마세요.**  
> 포트를 여는 순간 전 세계 자동화 봇들이 1분 만에 수천 번 비밀번호 대입 공격을 시도합니다. 외부 접속은 반드시 **Tailscale / ZeroTier / 공유기 VPN**을 경유하세요.

---

## 3계층: Windows 데탑 원격 제어 (GUI vs CLI/SSH)

네트워크가 뚫렸다면 이제 데탑을 실제로 조종할 도구를 고릅니다. **CLI(SSH)를 메인으로 쓰고, GUI 도구 1개를 보조/비상용으로 깔아두는 것이 최고**입니다.

### 3-A. GUI 화면 원격 제어 방식 비교

| 도구 | 화질/지연 | Win Home 호스트 | 로그인 화면(잠금 해제) | 모니터 꺼짐 대응 | 벤치마크 영향 | 핵심 장단점 |
| :--- | :---: | :---: | :---: | :---: | :---: | :--- |
| **Chrome 원격 데스크톱 (CRD)** | 보통 | **가능** | **매우 잘 됨** | 비교적 잘 됨 | 낮음~보통 | **설치 1분, 비상용 최강**. 단, 단축키(`Alt+Tab` 등)와 화질이 아쉬움 |
| **Parsec** | **최상 (60fps+)** | **가능** | 서비스 실행 시 가능 | 더미 플러그 권장 | GPU 인코딩 부하 | **RTX 5060 Ti NVENC 활용 초저지연**. 단, 모니터 꺼지면 화면 안 나올 수 있음 |
| **Sunshine + Moonlight** | **최상 (4K/120fps)** | **가능** | 가능 | 가상 디스플레이(VDD) 연동 가능 | GPU 인코딩 부하 | **완전 무료 오픈소스 + Tailscale 직결**. 초기 세팅이 Parsec보다 조금 복잡 |
| **Windows RDP (+Tailscale)** | **텍스트 선명도 최상** | **불가 (Pro 필요)** | **완벽** | **완벽 (모니터 무관)** | 낮음 | **개발/문서 작업 최고**, 원격 접속 시 본체 모니터 자동 잠금. 단, **Win Home 불가** |
| **RustDesk (+Tailscale)** | 상 | **가능** | 가능 | 보통 | 낮음~보통 | **오픈소스 + 파일 전송 편리 + 상업적 차단 없음**. Tailscale IP 직결 시 매우 빠름 |
| **TeamViewer / AnyDesk** | 상 | 가능 | 가능 | 보통 | 낮음~보통 | **비추천**: 무료 사용자도 조금만 자주 쓰면 *"상업적 사용 감지"*로 5분 컷 차단됨 |

#### GUI 도구 선택 가이드
- **Windows 11 Pro라면**: `Tailscale + 기본 RDP` + (비상용) `Chrome 원격 데스크톱`
- **Windows 11 Home이라면**: `Parsec` (또는 `Sunshine+Moonlight` / `RustDesk`) + (비상용) `Chrome 원격 데스크톱`
- **모니터 꺼진 상태에서 Parsec/Moonlight 검은 화면 해결법**:
  1. 물리적 해결: 3,000~5,000원짜리 **HDMI 더미 플러그(가상 모니터 에뮬레이터)**를 RTX 5060 Ti 남는 포트에 꽂아두기 (가장 확실).
  2. 소프트웨어 해결: 오픈소스 **Virtual Display Driver (IddSampleDriver / MikeTheTech VDD)** 설치.

---

### 3-B. CLI / 터미널 원격 제어 — Windows OpenSSH + VS Code Remote (★메인 추천)

우리 프로젝트처럼 터미널, Git, 빌드, VM 제어, Python 스윕 실행이 주력이라면 GUI 화면을 실시간 스트리밍할 필요가 거의 없습니다.

- **장점**:
  - **벤치마크 노이즈 거의 0**: GPU 인코딩도, 화면 캡처도 안 함!
  - **모니터 꺼짐 / 로그인 화면 / Windows Home 여부와 무관**하게 부팅 즉시 100% 접속.
  - 카페 와이파이, KTX, 스마트폰 테더링 같은 **저속/불안정 네트워크에서도 쾌적**.
  - **VS Code Remote-SSH**를 연결하면 노트북의 VS Code로 데탑(및 Ubuntu VM) 파일을 로컬처럼 편집 가능.
- **단점**:
  - 마우스로 눌러야 하는 Windows GUI 프로그램(크롬 브라우저, VMware GUI 설정 창 등)은 조작 불가 → 이럴 때만 3-A의 비상용 GUI를 잠깐 켬.

#### Windows 데탑 OpenSSH Server 3분 세팅 (관리자 PowerShell)

```powershell
# 1. OpenSSH Server 설치
Add-WindowsCapability -Online -Name OpenSSH.Server~~~~0.0.1.0

# 2. 부팅 시 자동 실행 등록 및 즉시 시작
Start-Service sshd
Set-Service -Name sshd -StartupType Automatic

# 3. 기본 셸을 cmd 대신 PowerShell로 변경 (편의성 대폭 상승)
New-ItemProperty -Path "HKLM:\SOFTWARE\OpenSSH" -Name DefaultShell `
  -Value "C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe" -PropertyType String -Force

# 4. 방화벽 규칙 확인 (설치 시 보통 자동 생성됨)
Get-NetFirewallRule -Name *OpenSSH-Server*
```

> [!TIP]
> **SSH 비밀번호 없이 공개키로 자동 로그인하기 (Windows 주의사항)**  
> Windows의 관리자(Administrators) 그룹 계정은 기본 설정상 `~/.ssh/authorized_keys`가 아니라 **`C:\ProgramData\ssh\administrators_authorized_keys`** 파일을 읽습니다!  
> 공개키 로그인을 쓸 때는 해당 파일에 노트북의 `id_ed25519.pub` 내용을 넣거나, `C:\ProgramData\ssh\sshd_config` 맨 아래의 `Match Group administrators` 2줄을 주석(`#`) 처리 후 `Restart-Service sshd` 하세요.

---

## 4계층: 이 프로젝트 맞춤 실전 워크플로우 (VMware VM + 스윕 실행)

이제 데탑에 SSH로 붙었을 때, **마우스 한 번 안 쓰고 VMware VM을 켜고 끄고 스냅샷을 되돌리고 스윕을 돌리는 방법**입니다.

### 4-1. `vmrun`으로 VMware VM 헤드리스(nogui) 제어하기

VMware Workstation에는 CLI 제어 도구인 `vmrun.exe`가 기본 내장되어 있습니다. **`nogui` 옵션**으로 VM을 켜면 VMware GUI 창을 아예 띄우지 않아 호스트 자원 소모와 노이즈가 줄어듭니다.

```powershell
# 편의를 위해 변수 지정 (실제 .vmx 파일 경로로 수정하세요)
$VMRUN = "C:\Program Files (x86)\VMware\VMware Workstation\vmrun.exe"
$VMX   = "C:\Users\dnalq\Documents\Virtual Machines\ubuntu24-irqlock-exp\ubuntu24-irqlock-exp.vmx"

# 1. 현재 실행 중인 VM 목록 확인
& $VMRUN -T ws list

# 2. GUI 창 없이 백그라운드로 VM 부팅 (★핵심)
& $VMRUN -T ws start $VMX nogui

# 3. 부팅된 VM의 현재 IP 확인 (IP가 바뀌었을 때 유용!)
& $VMRUN -T ws getGuestIPAddress $VMX -wait

# 4. 스냅샷 목록 확인 & 실험 망쳤을 때 10초 만에 깨끗한 상태로 복구!
& $VMRUN -T ws listSnapshots $VMX
& $VMRUN -T ws revertToSnapshot $VMX "clean-baseline"
& $VMRUN -T ws start $VMX nogui

# 5. VM 안전 종료 (ACPI 정상 종료 신호 전송)
& $VMRUN -T ws stop $VMX soft
```

> [!TIP]
> 이 명령어들을 Windows PowerShell 프로필(`$PROFILE`)에 `vm-start`, `vm-stop`, `vm-ip` 같은 짧은 함수로 등록해 두면 외부에서 타이핑 1초 만에 VM을 조종할 수 있습니다.

---

### 4-2. 노트북에서 Ubuntu VM으로 "한 방에" 직결하기 (`SSH ProxyJump`)

Ubuntu VM(`192.168.14.128`)은 VMware NAT 안에 숨어 있습니다. 외부 노트북에서 VM으로 바로 들어가는 방법은 2가지입니다.

| 방식 | 설명 | 장단점 |
| :--- | :--- | :--- |
| **방식 A: SSH ProxyJump** ★강력 추천 | 노트북 → (Tailscale) → Windows 호스트 → (VMware NAT) → Ubuntu VM 자동 점프 | **VM 내부에 Tailscale 데몬을 안 깔아도 됨! 벤치마크 IRQ/CPU 노이즈 0!** |
| **방식 B: VM 안에 Tailscale 직접 설치** | Ubuntu VM에 직접 Tailscale 설치 | 설정 단순. 단, 백그라운드 `tailscaled` 네트워크 데몬이 돌아가므로 **정밀 락 실험 VM에는 비추천** |

#### 방식 A 설정: **노트북**의 `~/.ssh/config`에 아래 내용 추가

```sshconfig
# 1. 집 Windows 데스크톱 (Tailscale IP)
Host home-win
    HostName 100.xx.yy.zz
    User dnalq
    ServerAliveInterval 30

# 2. 데스크톱 안의 VMware Ubuntu VM (자동 점프!)
Host home-vm
    HostName 192.168.14.128
    User root
    ProxyJump home-win
    ServerAliveInterval 30
```

이제 집 밖 카페에서 노트북 터미널을 열고:
- 데탑 제어: `ssh home-win`
- Ubuntu VM 직결: **`ssh home-vm`** (알아서 Windows를 징검다리로 통과해 Ubuntu `root#` 프롬프트로 바로 진입!)
- 파일 복사: `scp home-vm:/root/results.csv ./` (실험 결과 CSV를 노트북으로 바로 당겨오기!)
- VS Code 연결: VS Code Remote-SSH에서 `home-vm` 또는 `home-win` 바로 선택 가능!

---

### 4-3. 노트북을 닫아도 스윕(50분+)이 안 죽게 돌리기 (`tmux` 필수!)

SSH 창에서 그냥 `python3 run_sweeps.py`를 돌린 뒤 노트북 덮개를 닫거나 지하철에서 와이파이가 끊기면, **SIGHUP 신호로 스윕 프로세스가 즉시 사망**합니다. 반드시 Ubuntu VM 안에서 **`tmux`**를 쓰세요.

```bash
# 1. (최초 1회) Ubuntu VM에 tmux 설치
apt-get update && apt-get install -y tmux

# 2. 'sweep'이라는 이름의 영구 세션 생성
tmux new -s sweep

# 3. (Ubuntu Desktop VM이라면) GUI 끄고 노이즈 최소화
systemctl stop gdm3

# 4. 스윕 실행 + 로그 파일 동시 저장
python3 scripts/run_sweeps.py --duration 5 2>&1 | tee sweep_$(date +%m%d_%H%M).log
```

- **세션 두고 나가기 (Detach)**: 키보드에서 `Ctrl + b` 누르고 손 뗀 뒤 `d` 입력 → 스윕은 백그라운드에서 계속 돌아감! 이제 SSH 끊고 노트북 닫고 이동해도 안전합니다.
- **나중에 다시 들어가서 진행률 보기 (Attach)**:
  ```bash
  ssh home-vm
  tmux ls                 # 살아있는 세션 목록 확인
  tmux attach -t sweep    # 아까 돌리던 터미널 화면 그대로 복귀!
  ```
- **스크롤 보기**: `tmux` 안에서 `Ctrl + b` → `[` 누르면 방향키/PageUp으로 과거 로그 스크롤 가능 (`q`로 빠져나오기).

---

### 4-4. 정밀 벤치마크 실행 시 "노이즈 0" 모범 루틴

> [!IMPORTANT]
> Parsec/Moonlight/RDP 같은 **GUI 원격 화면 스트리밍을 켜둔 채로 50분 스윕을 돌리면**, Windows 호스트의 GPU 인코딩·화면 캡처·네트워크 패킷이 계속 발생해 VM에 미세한 CPU steal/IRQ 지터를 줄 수 있습니다.

**가장 깔끔한 원격 실험 루틴**:
1. 스마트플러그 ON (또는 공유기 WoL) → 데탑 부팅 (약 20~30초 대기)
2. 노트북에서 `ssh home-win` → `vmrun ... start ... nogui`로 VM 켜기
3. `ssh home-vm` → `tmux new -s sweep` → `systemctl stop gdm3` → 스윕 시작
4. **`Ctrl+b`, `d`로 detach하고 SSH/GUI 연결을 모두 닫아둠** (호스트가 완전히 조용한 상태에서 측정!)
5. 50분 뒤 `ssh home-vm` → `tmux attach -t sweep`으로 완료 확인 → 결과 `scp`로 노트북 전송
6. `poweroff` (VM 종료) → `ssh home-win` → `shutdown /s /t 5` (데탑 정상 종료) → 30초 뒤 스마트플러그 OFF

---

## 5. [내 환경 전용] KT + ipTIME AX3000SE 0원 실전 세팅 가이드

**KT 일반 회선(공인 IP)** + **ipTIME AX3000SE(DDNS · WOL · WireGuard VPN 내장)** 조합이면 스마트플러그를 사지 않아도 **0원으로 전원 켜기(WoL)부터 암호화 VPN 접속까지** 공유기 하나로 해결할 수 있습니다.

### 5-1. 물리 배선 & 구식 ipTIME 처리 원칙

```text
[벽면/KT 모뎀] ──(유선)──▶ [ipTIME AX3000SE (메인)] ──(기가비트 유선 LAN)──▶ [데스크톱]
                                      │
                        (선택: 다른 방 와이파이 확장 시)
                                      └──(LAN↔LAN, 허브모드)──▶ [구식 ipTIME]
```

- **데탑은 반드시 AX3000SE에 유선 LAN 직결**: WoL은 유선 연결이 원칙이며, 기가비트 속도와 안정성을 보장합니다.
- **구식 ipTIME은 메인/데탑 경로에서 완전히 제외**:
  - 구식 모델은 100Mbps 속도 제한, 펌웨어 단종(보안 취약), 이중 NAT, WoL 실패의 원인이 됩니다.
  - 꼭 재활용해야 한다면 **허브 모드**(구식 ipTIME 관리자에서 DHCP 서버 끄기 + 내부 IP를 `192.168.0.2` 등으로 변경 + **WAN이 아닌 LAN 포트끼리 연결**)로 서브 방 와이파이/포트 확장용으로만 쓰세요.

---

### 5-2. 1단계: 이중 NAT 여부 확인 (★가장 먼저 확인!)

데탑 브라우저에서 **`http://192.168.0.1`** (AX3000SE 관리 페이지) 접속 → **관리도구 → 시스템 요약 정보 → 외부 IP 주소(WAN IP)** 확인:

| WAN IP 형태 | 상태 | 조치 |
| :--- | :--- | :--- |
| **`192.168.x.x` / `10.x.x.x` / `172.16~31.x.x`가 아님** (예: `121.x.x.x`, `211.x.x.x`) | **정상 (KT 공인 IP 직결)** | 아래 `5-3`으로 바로 진행! (WOL·WireGuard 100% 동작) |
| **`192.168.x.x` / `10.x.x.x` / `172.16~31.x.x`로 시작** | **이중 NAT** (앞단에 KT 공유기나 공용망 존재) | 아래 해결책 중 하나 선택 |

**이중 NAT 해결책 (우선순위 순)**:
1. **KT 공유기 빼고 직결 (최선)**: KT에서 준 게 단순 모뎀이 아니라 KT Wi-Fi 공유기라면, 벽면/모뎀 랜선에 **AX3000SE를 메인(1번)으로 직접 연결**하세요.
2. **KT 공유기 유지 시 DMZ/SuperDMZ**: KT 공유기를 반드시 앞에 둬야 한다면 KT 공유기 관리 페이지에서 AX3000SE IP를 **DMZ(또는 Twin IP / SuperDMZ)**로 지정하세요.
3. **원룸/기숙사 공용 KT 회선이라 변경 불가 시**: 공유기 외부 접속(DDNS/WireGuard/WOL 앱)은 막히므로, 앞 장의 **스마트플러그 + Tailscale** 조합으로 진행하세요 (이중 NAT를 무시하고 100% 동작).

---

### 5-3. 2단계: AX3000SE 기본 세팅 (5분)

1. **최신 펌웨어 업데이트 & 보안 강화**:
   - `고급 설정 → 시스템 관리 → 펌웨어 업그레이드` (자동 업그레이드 실행)
   - `고급 설정 → 시스템 관리 → 관리자 설정`에서 기본 계정(`admin/admin`)을 반드시 강력한 ID/비밀번호로 변경 + 로그인 보안문자(CAPTCHA) 활성화
2. **데탑 내부 IP 고정 (DHCP 예약)**:
   - `고급 설정 → 네트워크 관리 → DHCP 서버 설정 → 사용 중인 IP 주소 정보`에서 데탑 MAC 주소 선택 → **수동 주소 등록** (예: `192.168.0.10`)
   - 이렇게 고정해 두면 집 내부망/VPN 접속 시 데탑 IP가 절대 바뀌지 않습니다.
3. **무료 ipTIME DDNS 등록**:
   - `고급 설정 → 특수기능 → DDNS 설정`
   - 호스트 이름(예: `myhomepc.iptime.org`), 사용자 이메일 입력 후 추가 → 상태가 **`정상 등록`**인지 확인
4. **WOL 대상 등록**:
   - `고급 설정 → 특수기능 → WOL 기능` → 현재 접속된 데탑 PC 체크 후 `추가` (데탑의 BIOS ErP 끄기 + Windows 빠른 시작 해제도 `1-A`대로 완료 필수!)

---

### 5-4. 3단계: 운영 방식 선택 (A vs B)

AX3000SE 환경에서는 아래 두 방식 중 하나를 고르시면 됩니다.

| 항목 | 방식 A: **AX3000SE WireGuard VPN 올인원** ★보안 최강 | 방식 B: **ipTIME WOL 앱 + Tailscale** ★세팅 간편 |
| :--- | :--- | :--- |
| **전원 켜기 (WoL)** | WireGuard VPN 켜고 `http://192.168.0.1` 접속 → WOL 클릭 | 스마트폰 **ipTIME WOL 앱** 원터치 |
| **SSH / VM 접속** | WireGuard 켠 상태에서 바로 `ssh dnalq@192.168.0.10` (또는 ProxyJump) | Tailscale IP (`100.x.y.z`)로 `ssh home-win` / `ssh home-vm` |
| **공유기 외부 관리 포트** | **닫아둠 (공격 표면 최소!)** | 열어야 함 (비표준 포트 + 강력한 비밀번호 필수) |
| **외부 서버 의존** | **0 (내 공유기 직결)** | Tailscale 계정 / 로그인 서버 의존 |
| **장단점** | 보안·자립성 끝판왕. 초기 WireGuard 키/프로파일 1회 세팅 필요 | WOL 앱 원터치가 편하고, 이중 NAT 환경에서도 Tailscale은 항상 붙음 |

#### 방식 A 설정 요약 (AX3000SE WireGuard VPN)
1. `고급 설정 → 특수기능 → VPN 서버 설정 → WireGuard VPN`:
   - 서버 동작: **실행**, 포트: 기본(`51820`) 또는 임의 UDP 포트, 서버 주소/네트워크는 기본값 유지
   - 외부 접속 주소(Endpoint)에 위에서 만든 **`myhomepc.iptime.org`** 지정
2. **클라이언트(피어) 추가**:
   - 노트북용 1개, 스마트폰용 1개 각각 추가
   - 스마트폰: 공식 **WireGuard 앱** 설치 → 공유기 화면의 **QR코드 스캔**으로 1초 등록!
   - 노트북: 공식 **WireGuard 클라이언트** 설치 → 공유기에서 내려받은 `.conf` 파일 임포트
3. **외부 원격 관리 포트는 닫아두기**:
   - `고급 설정 → 보안 기능 → 공유기 접속/보안 관리 → 원격 관리 포트 사용` → **미사용(꺼짐)** 유지!
4. **사용 루틴**:
   - 밖에서 폰/노트북 WireGuard 토글 ON → 브라우저 `http://192.168.0.1` → WOL로 데탑 켜기 → 노트북 터미널에서 `ssh home-vm` (이때 `~/.ssh/config`의 `home-win` `HostName`을 `192.168.0.10`으로 설정!)

#### 방식 B 설정 요약 (ipTIME WOL 앱 + Tailscale)
1. `고급 설정 → 보안 기능 → 공유기 접속/보안 관리`:
   - `원격 관리 포트 사용` 체크 → 기본 `80` 대신 **임의의 높은 포트(예: `48291`)** 입력 후 저장
2. 스마트폰에 **ipTIME WOL** 앱 설치 → 공유기 추가:
   - 주소: `myhomepc.iptime.org`, 포트: `48291`, 공유기 관리자 ID/PW 입력 → 등록된 데탑 아이콘 터치하면 즉시 부팅!
3. 부팅 후 접속은 `2~4장`의 **Tailscale + Windows OpenSSH + ProxyJump** 그대로 사용.

> [!TIP]
> **그래도 1.5만 원짜리 스마트플러그를 "보험"으로 추가하면 좋은 경우**
> - 데탑을 유선이 아니라 **Wi-Fi**로 써야 하는 경우
> - 며칠씩 집을 비울 때 **데탑이 블루스크린/프리징으로 완전히 먹통**이 되어도 강제로 전원을 내렸다 올려 살려야 하는 경우 (WoL은 OS가 멈춘 상태에서는 끌 수 없음)

---

## 6. 집에 있을 때 딱 1번 해둘 사전 체크리스트

집 밖으로 나가기 전에 **반드시 스마트폰 핫스팟(LTE/5G)에 노트북을 연결해 외부 네트워크 환경으로 리허설**해 보세요!

- [ ] **배선 & 이중 NAT 확인**: 데탑은 AX3000SE **유선 LAN 직결**, `192.168.0.1`에서 WAN IP가 공인 IP인지 확인 (구식 ipTIME은 메인 경로 제외)
- [ ] **AX3000SE 세팅**: 펌웨어 최신화 + 관리자 비번 변경 + 데탑 내부 IP 고정 + DDNS 등록 + WOL 등록 (+ WireGuard VPN 또는 원격 포트 설정)
- [ ] **전원 켜기 (PC 쪽)**: BIOS `ErP Ready = Disabled`, `Wake on LAN = Enabled` + Windows 장치관리자 매직 패킷 허용 + **빠른 시작 켜기(Fast Startup) 해제** *(스마트플러그 병행 시 BIOS `Restore on AC Power Loss = Power On`)*
- [ ] **절전 모드 해제**: Windows 전원 옵션 → 전원 모드는 `최고의 성능`, **절전 모드 전환 = `안 함`** (화면 끄기만 5~10분으로 설정. 절전 들어가면 원격 연결이 끊김!)
- [ ] **VPN / Tailscale 준비**: AX3000SE WireGuard 프로파일을 노트북·폰에 등록 *(및/또는 Tailscale 설치 후 `Preferences → Run Unattended` 체크)*
- [ ] **Windows OpenSSH Server 설치 & 자동 시작** + 노트북 `~/.ssh/config`에 `home-win`, `home-vm` 등록
- [ ] **비상용 GUI 원격 1개 설치**: `Chrome 원격 데스크톱` (가장 안전) + 필요 시 `Parsec` / `RustDesk` 추가
- [ ] **VMware `vmrun` 헤드리스 테스트**: `vmrun -T ws start ... nogui` 및 `stop ... soft` 동작 확인
- [ ] **Ubuntu VM에 `tmux` 설치** 확인
- [ ] **실전 리허설 (스마트폰 핫스팟)**: 데탑 완전 종료 → 외부망(핫스팟)에서 WoL로 전원 켜기 → SSH 접속 → VM 켜기 → `ssh home-vm` → VM 끄기 → 데탑 종료까지 한 사이클 완주!

---

## 7. 자주 겪는 사고 & 해결책 (트러블슈팅)

### Q1. 데탑을 켰는데 Windows 로그인 화면에서 원격 앱이 안 붙어요
- **원인**: 일반 사용자 로그인 후에야 실행되는 앱(예: 기본 설정의 일부 원격 프로그램)은 로그인 전에는 실행되지 않습니다.
- **해결**:
  - **Tailscale Unattended Mode**, **Windows OpenSSH (`sshd` 서비스)**, **Chrome 원격 데스크톱**은 모두 Windows 시스템 서비스로 동작하므로 **로그인 전에도 100% 접속**됩니다.
  - Parsec도 기본 서비스로 실행되지만 모니터가 꺼져 있으면 연결 에러가 날 수 있으니 HDMI 더미 플러그를 꽂거나 CRD로 먼저 로그인하세요.

### Q2. 원격 화면(Parsec/Moonlight)이 검은 화면으로만 나와요
- **원인**: 데탑 모니터 전원이 꺼져 있거나 DisplayPort 절전 상태라 GPU가 출력 디스플레이를 감지하지 못함.
- **해결**: 3~5천 원짜리 **HDMI 더미 플러그**를 그래픽카드 빈 포트에 꽂아두거나, 가상 디스플레이 드라이버(VDD)를 설치하세요. (SSH와 RDP는 모니터 유무와 무관합니다.)

### Q3. 며칠 뒤 갑자기 접속이 안 돼요 (Windows 업데이트 / 절전)
- **원인 1 (절전)**: Windows가 자동으로 절전 모드에 진입함 → 전원 설정에서 절전 `안 함`으로 변경.
- **원인 2 (Windows Update 자동 재부팅)**: 재부팅 후 로그인 화면에서 대기 중이거나 업데이트 중 멈춤 → `Windows 설정 → Windows 업데이트 → 고급 옵션 → 사용 시간` 설정, 그리고 비상용으로 **스마트플러그 + CRD + SSH** 이중 안전망을 두면 대부분 복구됩니다.

### Q4. VMware VM IP(`192.168.14.128`)가 재부팅 후 바뀐 것 같아요
- **즉시 확인**: `ssh home-win` 접속 후 아래 한 줄 실행:
  ```powershell
  & "C:\Program Files (x86)\VMware\VMware Workstation\vmrun.exe" -T ws getGuestIPAddress "C:\경로\ubuntu24-irqlock-exp.vmx"
  ```
- **영구 고정**: VMware 호스트의 `C:\ProgramData\VMware\vmnetdhcp.conf`에서 VM MAC 주소에 `192.168.14.128` 고정 할당하거나, Ubuntu 내부 netplan(`/etc/netplan/*.yaml`)에서 고정 IP 설정.

### Q5. 보안은 안전한가요?
- 공유기 포트포워딩을 전혀 열지 않고 **Tailscale (WireGuard 종단간 암호화)**만 사용하면 외부 인터넷 스캐너에 데탑 자체가 보이지 않습니다.
- Tailscale 계정에 **2단계 인증(2FA)**을 켜고, Windows OpenSSH는 비밀번호 로그인 대신 **SSH 키 인증**을 쓰면 기업용 서버 수준의 보안을 유지할 수 있습니다.
- Ubuntu VM의 `PermitRootLogin yes` 설정(`docs/README.md` 참고)은 VMware 내부 NAT(`192.168.14.x`)에만 열려 있으므로, 호스트 Windows가 안전하다면 외부에서 직접 접근할 수 없습니다.
