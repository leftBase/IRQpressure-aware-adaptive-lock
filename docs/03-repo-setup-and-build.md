# 03. 저장소 가져오기, CRLF 함정 회피 및 Gate 1 빌드

이제 준비된 Ubuntu 24.04 VM 안으로 우리 프로젝트 코드를 가져오고, **지금 내가 무엇을 빌드해서 테스트하는지 이해한 뒤** Gate 1 바이너리(`bench`)를 컴파일합니다.

---

## 1. 저장소 가져오기 (★ 권장: VM 내부에서 직접 `git clone` ★)

### 왜 Windows 공유 폴더(Shared Folder) 대신 `git clone`을 쓰나요?
1. **CRLF 줄바꿈 함정 회피**:
   - Windows에서 작업한 파일들은 줄바꿈 문자가 `\r\n`(CRLF)로 저장되어 있습니다.
   - 만약 Windows 폴더를 그대로 VM 공유 폴더로 마운트하거나 복사하면, 리눅스에서 `scripts/verify_gate1.sh`를 실행할 때 `$'\r': command not found` 에러가 납니다!
   - 반면 Ubuntu VM 안에서 `git clone`으로 받으면 Git 인덱스(LF) 기준으로 **깨끗한 리눅스 줄바꿈(LF)** 으로 자동 체크아웃됩니다.
2. **파일시스템 성능 & 권한 문제 회피**:
   - VMware 공유 폴더(`/mnt/hgfs`) 위에서는 실행 권한(`+x`)이나 빌드 성능이 꼬일 수 있으므로, 반드시 리눅스 로컬 디스크(`~/...`)에서 빌드·실행해야 합니다.

### 실행 명령어
Ubuntu 홈 디렉터리(또는 작업 폴더)에서 클론합니다:

```bash
mkdir -p ~/workspace
cd ~/workspace
git clone https://github.com/leftBase/IRQpressure-aware-adaptive-lock.git
cd IRQpressure-aware-adaptive-lock
```

파일 목록과 브랜치를 확인합니다:
```bash
git status
ls -la
ls -la src/ scripts/
```

> **잠깐! 만약 Windows 로컬에만 수정한 파일이 있거나 `scp`로 직접 복사한 경우라면?**  
> 혹시 Windows에서 파일을 직접 복사해 넣었다면, 아래 명령어로 `CRLF`가 섞여 있는지 확인하고 즉시 제거하세요:
> ```bash
> file scripts/verify_gate1.sh Makefile
> # 출력에 "with CRLF line terminators"가 보이면 아래 실행:
> sed -i 's/\r$//' scripts/verify_gate1.sh Makefile src/*.h src/*.cpp
> ```

---

## 2. 빌드하기 전에: Gate 1 코드가 하는 일 3분 요약

명령어만 따라 치지 말고, 우리가 지금 빌드할 파일 4개가 각각 무슨 역할을 하는지 알아두면 결과를 해석할 때 훨씬 재미있고 문제도 금방 찾습니다.

| 파일 | 역할 | 핵심 포인트 |
| :--- | :--- | :--- |
| `src/pinning.h` | 스레드를 특정 CPU 코어에 고정하고 스케줄링 정책(`SCHED_FIFO`, `SCHED_IDLE`, `SCHED_OTHER`) 적용 | **CPU 4, 5에 `SCHED_FIFO` 설정을 시도하면 즉시 거부(VM Freeze Guard)** |
| `src/timing.h` | `CLOCK_MONOTONIC`(벽시계) vs `CLOCK_THREAD_CPUTIME_ID`(순수 CPU 시간) 측정 + 고정 반복 루프 캘리브레이션 | 임계영역(CS) 안에서 벽시계 루프를 쓰지 않고 **고정 반복 횟수**를 돌려야, 선점을 당해도 `cpu_hold_ns`는 유지되고 `wall_hold_ns`만 늘어남! |
| `src/locks.h` | Gate 1 비교 대상 락 3종 구현: `ttas`, `mutex`, `adaptive` | `ttas`는 3-상태 futex 락(`IrqAwareFutexLock`)에 `budget = UINT64_MAX`(무한 스핀)를 준 순수 스핀락 |
| `src/bench.cpp` | 전체 오케스트레이터: `--calibrate-cpark`, 워커 스레드 `L0..L3`, `B1..B3`, Mode A 간섭기(`fifo99`), 무결성 검사(`shared_counter == sum_ops`), CSV 1~3 저장 | `main()` 시작 시 `alarm(duration + 15)` 설정. 측정 루프 중 `malloc`/I/O **0회**! |
| `scripts/verify_gate1.sh` | Gate 1 자동 검증 스크립트 | 빌드 → `$C_{\mathrm{park}}$` 실측 → 9개 시나리오 실행 → Python으로 Gate 1 통과 기준 자동 채점 |

---

## 3. Gate 1 빌드 실행

프로젝트 루트 디렉터리(`~/workspace/IRQpressure-aware-adaptive-lock`)에서 빌드합니다:

```bash
make clean && make gate1
```

### 정상 출력 예시
```text
rm -f bench
rm -rf build
g++ -std=c++17 -O2 -Wall -Wextra -pthread -Isrc src/bench.cpp -o bench -pthread
```

- **경고(warning)가 단 1개도 없이** 깔끔하게 `bench` 실행 파일이 생성되어야 합니다.
- 컴파일이 끝나면 도움말을 출력해 바이너리가 정상 실행되는지 확인합니다:
  ```bash
  ./bench --help
  ```
- 출력에 `--lock <ttas|mutex|adaptive>`, `--mode <none|fifo99>`, `--calibrate-cpark` 옵션들이 보이면 빌드 성공입니다!

---

## 4. `verify_gate1.sh` 줄바꿈 & 문법 사전 확인

```bash
bash -n scripts/verify_gate1.sh && echo "[PASS] verify_gate1.sh syntax OK"
grep -q $'\r' scripts/verify_gate1.sh && echo "[FAIL] CRLF detected!" || echo "[PASS] Clean LF line endings"
```

---

## ✅ 3단계 완료 체크포인트

- [ ] `git clone`으로 리눅스 로컬 경로(`~/workspace/...`)에 저장소를 받았는가?
- [ ] `make clean && make gate1`이 **경고 0개, 에러 0개**로 통과했는가?
- [ ] `./bench --help`가 정상 출력되는가?
- [ ] `scripts/verify_gate1.sh`가 문법 오류 없고 깨끗한 `LF` 줄바꿈인가?

모두 확인되었다면, 이제 드디어 첫 시험 구동을 하러 **[04-gate1-trial-run-and-reading-results.md](./04-gate1-trial-run-and-reading-results.md)** 로 넘어갑시다!
