# 02. Gate 4 (`irqware_p`) 무지성 복붙 재빌드 & Try 04 실행 가이드 (~16분)

* **변경된 바이너리**: `bench` (`irqware_p` + 중복 경고 버그 제거 + 3-way `--bench-overhead`) + `net/udp_burst_sender` (`--env_bimodal` 추가)
* **커널 eBPF (`bpf/irq_mon.bpf.o`)**: **수정 0줄!** (기존 맵 100% 재사용)
* **CLI 튜닝 파라미터**: `--pressure_kappa` (기본 `2.0`), `--pressure_pcrit` (기본 `0.25`) — Try 04 결과 보고 재컴파일 없이 바로 튜닝 가능!

---

## Step 1. `[WSL2 터미널]` 재빌드 (`bench` + `udp_burst_sender`)

```bash
cd /mnt/c/Users/Public/Documents/bigdata/IRQpressure-aware-adaptive-lock
make clean && make gate2
ls -lh bench bpf/irq_mon.bpf.o net/udp_burst_sender
```
* 경고 0개, 에러 0개 확인!

---

## Step 2. `[Windows PowerShell — SSH 바깥]` VM 주입

```powershell
$VM = "clyde@192.168.14.128"
$PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

scp "$PROJ\bench"                    "${VM}:/home/clyde/irqlock/bench"
scp "$PROJ\bpf\irq_mon.bpf.o"        "${VM}:/home/clyde/irqlock/bpf/irq_mon.bpf.o"
scp "$PROJ\net\udp_burst_sender"     "${VM}:/home/clyde/irqlock/net/udp_burst_sender"
scp "$PROJ\scripts\run_sweeps.py"    "${VM}:/home/clyde/irqlock/scripts/run_sweeps.py"
scp "$PROJ\scripts\plot_results.py"  "${VM}:/home/clyde/irqlock/scripts/plot_results.py"

ssh $VM "chmod +x /home/clyde/irqlock/bench /home/clyde/irqlock/net/udp_burst_sender /home/clyde/irqlock/scripts/*.py && sed -i 's/\r$//' /home/clyde/irqlock/scripts/*.py"
```

---

## Step 3. `[VM SSH 안]` 10초 오버헤드 & 단일 테스트 → Try 04 (`--preset gate4`, ~16분)

```bash
cd /home/clyde/irqlock
sudo systemctl stop gdm3 2>/dev/null || true

# 1) 5초 3-way 오버헤드 테스트 (D vs C vs P 나노초/마이크로초 확인!)
sudo ./bench --bench-overhead --cpark_us 18 --out_dir results/try04_check

# 2) Gate 2 회귀 확인 (경고 0개 + ALL CHECKS GREEN 확인!)
sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18

# 3) Try 04 Gate 4 풀 스위트 (~16분: Exp 0 + Exp 2 + Exp 4 + Exp 5 incl. envbimodal!)
sudo python3 scripts/run_sweeps.py --preset gate4 --cpark_us 18 --main_cs_us 12 --pressure_kappa 2.0 --pressure_pcrit 0.25 --out_dir results/try04

# 4) 그래프 생성 (fig0, fig2, fig4, fig7, fig8, 신규 fig9_irqware_p_dynamics.png!)
python3 scripts/plot_results.py --in_dir results/try04 --fig_dir figures_try04
ls -lh figures_try04/

# 5) 소유권 정리
sudo chown -R clyde:clyde /home/clyde/irqlock/results/try04 /home/clyde/irqlock/figures_try04
```

---

## Step 4. `[Windows PowerShell — SSH 바깥]` 회수 & `docs/try/04` 아카이브

```powershell
$VM = "clyde@192.168.14.128"
$PROJ = "C:\Users\Public\Documents\bigdata\IRQpressure-aware-adaptive-lock"

scp -r "${VM}:/home/clyde/irqlock/results/try04"       "$PROJ\results\"
scp -r "${VM}:/home/clyde/irqlock/figures_try04"       "$PROJ\"
Copy-Item "$PROJ\figures_try04\*"                      "$PROJ\docs\try\04-gate4-irqware-p\figures\" -Force
Copy-Item "$PROJ\results\try04\sweep_config.json"      "$PROJ\docs\try\04-gate4-irqware-p\" -Force
```

가져오시고 **"try4 가져왔어"** 하시면 바로 `P(t)`, `S(t)` 파형 + 3세대(`D` vs `C` vs `P`) 분석 + 필요시 `kappa` / `pcrit` 정밀 튜닝 방향까지 짚어 드리겠습니다!
