# 02. Try 02 무지성 복붙 재빌드 & 밀집 파레토 스윕 가이드

Try 01 포렌식에서 찾은 버그들(`bench.cpp` CPU 4 캘리브레이션, `control_plane.h` `irqware_c` 역전 버그, `udp_burst_sender.c` 타이머 슬랙)과 **`6×7` 밀집 파레토 스윕 (`fig6`)** 을 반영한 재빌드 → 검증 → 스윕 → `docs/try/02` 아카이브까지 **그대로 복붙만 하면 끝나는 절차**입니다.

---

## Step 1. `[WSL2 터미널]` 전체 재빌드 (`bench` + `irq_mon.bpf.o` + `udp_burst_sender`)

> **중요**: 이번에 `net/udp_burst_sender.c`도 수정됐으므로 반드시 `make clean && make gate2`로 전부 다시 빌드합니다.

```bash
cd /mnt/c/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock
make clean && make gate2
ls -lh bench bpf/irq_mon.bpf.o net/udp_burst_sender net/udp_sink
```
* 에러 0개, 경고 0개면 성공!

---

## Step 2. `[Windows PowerShell — SSH 바깥]` VM으로 바이너리 & 스크립트 주입

> **주의**: 반드시 **SSH 들어가기 전 Windows PowerShell**에서 실행하세요! (`net/udp_burst_sender` 포함 6개 파일 전부 복사)

```powershell
$VM = "clyde@192.168.14.128"
$PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

# 1) 재빌드된 바이너리 3종 주입 (udp_burst_sender 포함!)
scp "$PROJ\bench"                      "${VM}:/home/clyde/irqlock/bench"
scp "$PROJ\bpf\irq_mon.bpf.o"          "${VM}:/home/clyde/irqlock/bpf/irq_mon.bpf.o"
scp "$PROJ\net\udp_burst_sender"       "${VM}:/home/clyde/irqlock/net/udp_burst_sender"

# 2) 수정된 검증 / 스윕 / 플롯 스크립트 3종 주입
scp "$PROJ\scripts\verify_gate2.sh"    "${VM}:/home/clyde/irqlock/scripts/verify_gate2.sh"
scp "$PROJ\scripts\run_sweeps.py"      "${VM}:/home/clyde/irqlock/scripts/run_sweeps.py"
scp "$PROJ\scripts\plot_results.py"    "${VM}:/home/clyde/irqlock/scripts/plot_results.py"

# 3) 실행권한 + Windows 줄바꿈(\r) 제거
ssh $VM "chmod +x /home/clyde/irqlock/bench /home/clyde/irqlock/net/udp_burst_sender /home/clyde/irqlock/scripts/*.sh /home/clyde/irqlock/scripts/*.py && sed -i 's/\r$//' /home/clyde/irqlock/scripts/*.sh /home/clyde/irqlock/scripts/*.py"
```

---

## Step 3. `[VM SSH 안]` CPU 4 캘리브레이션 검증 → 2분 시운전 → Try 02 풀 스윕

```bash
ssh clyde@192.168.14.128
```
VM 접속 후 아래 그대로 복붙:

```bash
cd /home/clyde/irqlock
sudo systemctl stop gdm3 2>/dev/null || true

# 1) Gate 2 회귀 + 신규 Check #6 (CPU 4 캘리브레이션 가드: CPU 1 wall_hold_p50 ∈ 17..23us) 확인!
sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18
```
* **확인 포인트**: `[calibration] CPU 4 ...`가 찍히고, 맨 아래 `CPU 4 Calibration Guard ... [PASS]` 포함 **`ALL CHECKS GREEN`** 이 떠야 다음으로 넘어갑니다!

```bash
# 2) 2.5분 시운전 (fig0~fig6 + pareto_points.csv 생성 확인)
sudo python3 scripts/run_sweeps.py --preset quick --cpark_us 18 --out_dir results/try02_quick
python3 scripts/plot_results.py --in_dir results/try02_quick --fig_dir figures_try02_quick
ls -lh figures_try02_quick/
```
* `fig0` ~ `fig6_pareto_frontier.png` (7종) + `pareto_points.csv`가 전부 생성되면 바로 본 스윕 고!

```bash
# 3) Try 02 본 스윕 (~28분: Exp 0~4 + 6x7=42셀 밀집 파레토 그리드, main_cs=12us)
sudo python3 scripts/run_sweeps.py --preset standard --cpark_us 18 --main_cs_us 12 --out_dir results/try02

# 4) 7종 논문 그래프 + 파레토 CSV 생성
python3 scripts/plot_results.py --in_dir results/try02 --fig_dir figures_try02
ls -lh figures_try02/

# 5) scp 회수용 소유권 정리
sudo chown -R clyde:clyde /home/clyde/irqlock/results/try02 /home/clyde/irqlock/figures_try02
```

*(※ 만약 Exp 3 파레토 42셀만 2회 반복으로 빠르게 뽑고 싶으면 `--preset pareto` (~19분)도 가능!)*

---

## Step 4. `[Windows PowerShell — SSH 바깥]` 결과 회수 + `docs/try/02` 자동 아카이브

```powershell
$VM = "clyde@192.168.14.128"
$PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

# 1) 원본 CSV + 그래프 회수
scp -r "${VM}:/home/clyde/irqlock/results/try02"       "$PROJ\results\"
scp -r "${VM}:/home/clyde/irqlock/figures_try02"       "$PROJ\"

# 2) docs/try/02 아카이브 폴더에 그래프 + sweep_config 복사 (영구 보관!)
Copy-Item "$PROJ\figures_try02\*"                      "$PROJ\docs\try\02-clean-cal-dense-pareto\figures\" -Force
Copy-Item "$PROJ\results\try02\sweep_config.json"      "$PROJ\docs\try\02-clean-cal-dense-pareto\" -Force
```

회수 끝나면 대화창에 **"try02 가져왔어"** 라고 말씀하시면 바로 그래프 7종 + `pareto_points.csv` + `per_core.csv` 캘리브레이션 무결성까지 검증하고 `docs/try/02-clean-cal-dense-pareto/README.md` 분석표까지 꽉 채워드리겠습니다!
