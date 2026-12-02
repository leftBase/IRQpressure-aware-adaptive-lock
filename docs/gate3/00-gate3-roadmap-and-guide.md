# 00. Gate 3 실행 가이드 (v5 A군·B-1 패치 적용 → 자동 스윕 & 논문 그래프 6종)

Gate 2 통과를 바탕으로 **SPEC v5의 A군(A-1, A-2, A-3) + B-1(`irq_dur_ring_map`)** 이 반영되었고, **Gate 3 자동화 파이프라인(`scripts/run_sweeps.py`, `scripts/plot_results.py`)** 이 준비되었습니다.  
*(※ Gate 4 — `ours_mrl_pressure` / `--envelope` / Exp 5 — 는 SPEC v5 §0.7 원칙에 따라 Gate 3 완료 후 별도 지시 시 진행합니다.)*

---

## Step 1. `[WSL2 안]` v5 패치 빌드 (`irq_mon.bpf.o` + `bench`)

eBPF 구조체 레이아웃(A-3 64B Hot/Cold 분리 + B-1 `irq_dur_ring_map`)과 C++ 코드(A-1 EWMA 감쇠 + A-2 레이스·5ms 가드)가 바뀌었으므로 **반드시 `make clean && make gate2`** 로 둘 다 다시 빌드합니다:

```bash
cd /mnt/c/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock
make clean && make gate2
file ./bench bpf/irq_mon.bpf.o
```
* 경고 0개, 에러 0개로 빌드되는지 확인하세요. (컴파일 타임 `static_assert`로 128B / 오프셋 64 / 320B 정렬이 자동 검증됩니다.)

---

## Step 2. `[Windows PowerShell — SSH 바깥]` VM으로 주입

> **주의 (`ssh: Could not resolve hostname c` 에러 방지!)**:  
> `C:\Users\...` 경로는 반드시 **Windows PowerShell**에서 실행해야 합니다! (WSL이나 Git Bash 안에서 `C:\...`를 쓰면 리눅스 `scp`가 `C:`를 원격 호스트 이름으로 착각합니다. WSL에서 `scp`할 때는 `/mnt/c/Users/...`를 쓰세요!)

```powershell
$VM = "clyde@192.168.14.128"
$PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

# 1) 새로 빌드된 v5 bench + irq_mon.bpf.o 주입 (필수!)
scp "$PROJ\bench"                    "${VM}:/home/clyde/irqlock/bench"
scp "$PROJ\bpf\irq_mon.bpf.o"        "${VM}:/home/clyde/irqlock/bpf/irq_mon.bpf.o"

# 2) Gate 3 Python 스크립트 2개 + verify_gate2.sh 주입
scp "$PROJ\scripts\verify_gate2.sh"  "${VM}:/home/clyde/irqlock/scripts/verify_gate2.sh"
scp "$PROJ\scripts\run_sweeps.py"    "${VM}:/home/clyde/irqlock/scripts/run_sweeps.py"
scp "$PROJ\scripts\plot_results.py"  "${VM}:/home/clyde/irqlock/scripts/plot_results.py"

# 3) 권한 부여 + Windows 줄바꿈(\r) 제거
ssh $VM "chmod +x /home/clyde/irqlock/bench /home/clyde/irqlock/scripts/*.sh /home/clyde/irqlock/scripts/*.py && sed -i 's/\r$//' /home/clyde/irqlock/scripts/*.sh /home/clyde/irqlock/scripts/*.py"
```

---

## Step 3. `[VM SSH 안]` v5 회귀 테스트 → `quick` 시운전 → `standard` 풀 스윕

```bash
cd /home/clyde/irqlock
sudo systemctl stop gdm3 2>/dev/null || true

# 1) v5 (A-1, A-2, A-3, B-1) 반영 후 Gate 2 회귀 테스트 (ALL CHECKS GREEN 확인!)
sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18

# 2) Gate 3 파이프라인 2분 시운전 (--preset quick)
sudo python3 scripts/run_sweeps.py --preset quick --cpark_us 18 --out_dir results/gate3_quick
python3 scripts/plot_results.py --in_dir results/gate3_quick --fig_dir figures_quick
```

`quick`에서 그래프가 깔끔하게 뽑히는 걸 확인했다면, 이제 발표/논문용 전체 데이터셋(**Exp 0~4, 7종 락, 3회 반복, ~25분**)을 돌립니다!

```bash
# 3) 발표용 풀 스윕 (~25분; 중간에 끊겨도 --only-exp / --only-lock 으로 부분 재실행 가능!)
sudo python3 scripts/run_sweeps.py --preset standard --cpark_us 18 --out_dir results/gate3

# 4) 6종 논문 그래프 생성 -> figures/
python3 scripts/plot_results.py --in_dir results/gate3 --fig_dir figures
ls -lh figures/
```

### 선택: 버스트 강도(`Short` / `Boundary` / `Heavy`) 커스텀 튜닝
기본값은 이 VM 실측치에 맞춘 `--short 25:300 --boundary 150:600 --heavy 300:1200`입니다.  
만약 K-프로브 결과에 맞춰 바꾸고 싶으면 옵션만 넘기면 됩니다:
```bash
sudo python3 scripts/run_sweeps.py --preset standard --cpark_us 18 \
    --short 20:300 --boundary 150:600 --heavy 300:1200 --out_dir results/gate3
```

### 부분 재실행 (특정 실험이나 특정 락만 다시 돌릴 때)
```bash
# 예: Exp 4 (12초 동적 스텝)만 다시 돌리기 (다른 Exp 데이터 유지!)
sudo python3 scripts/run_sweeps.py --preset standard --cpark_us 18 --only-exp 4 --out_dir results/gate3

# 예: irqware_c 락만 다시 돌리기
sudo python3 scripts/run_sweeps.py --preset standard --cpark_us 18 --only-lock irqware_c --out_dir results/gate3
```

---

## Step 4. `[Windows PowerShell — SSH 바깥]` 생성된 그래프 & CSV 회수

먼저 VM에서 소유권만 정리(`sudo` 실행 시 root 소유 방지):
```bash
# [VM SSH 안]
sudo chown -R clyde:clyde /home/clyde/irqlock/results /home/clyde/irqlock/figures*
```

그다음 **Windows PowerShell**에서 1초 만에 회수:
```powershell
$VM = "clyde@192.168.14.128"
$PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

scp -r "${VM}:/home/clyde/irqlock/figures"       "$PROJ\"
scp -r "${VM}:/home/clyde/irqlock/results/gate3" "$PROJ\results\"
```

### 생성되는 6종 그래프 (`figures/`)
1. `fig0_overhead_table.png` (+ `.csv`): $C_{\mathrm{park}}$, Data Plane ns, Control Plane µs (`irqware_d` vs `irqware_c`)
2. `fig1_mgf_variance.png`: Exp 1 — 동일 평균 부하에서 Paced vs Med vs Heavy의 $\lambda c\,\mathbb{E}[D^2]$ 이론값 vs 실측 분산 & 꼬리 분포
3. `fig2_main_7locks.png`: Exp 2 — 7종 락 비교(Lock ops/s, BG CPU%, Wait P99) + Mode A vs Mode B FlexGuard 맹점 대조
4. `fig3_heatmap_2d.png`: Exp 3 — `cs_us` × `burst` 2D 승자 히트맵 + Zero-IRQ 오버헤드 `< 3%` 검증
5. `fig4_dynamic_step.png`: Exp 4 — 12초 ON/OFF 동적 스텝 시계열 (`irqware_d` 이진 절벽 vs `irqware_c` v5 A-1 부드러운 EWMA 감쇠)
6. `fig5_discrete_vs_continuous.png`: `irqware_d` vs `irqware_c` 전용 Ablation 비교
