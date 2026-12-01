# 03. Gate 2 자동 검증 (`verify_gate2.sh`) & 결과 해석 가이드

이제 Gate 2 통과 기준([SPEC v4 §10](../irq_aware_lock_benchmark_specification_v4.md#L225-L229)) 3대 핵심 조건을 한 번에 자동 검증합니다! (약 45~55초 소요)

---

## Step A. Gate 2 자동 검증 실행 (`[VM SSH 안]`)

```bash
cd /home/clyde/irqlock
sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18
```

> **참고**:
> - 종료되거나 중간에 `Ctrl+C`를 눌러도 `trap cleanup EXIT`가 `udp_burst_sender`, `udp_sink`, `ns_tx`/`veth_rx`를 자동으로 깨끗이 정리합니다.
> - 만약 2단계(`smoke_veth`)에서 `K=120, gap_us=500`이 너무 약하거나 너무 강했다면 아래처럼 인자를 조절해 실행할 수 있습니다:
>   ```bash
>   sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18 --burst_pkts 150 --gap_us 600
>   ```

---

## Step B. 이 스크립트가 검증하는 5단계 & 통과 기준 해석

1. **`[1/5]` 주입 산출물 점검**: `./bench`, `bpf/irq_mon.bpf.o`, `net/udp_burst_sender`, `net/udp_sink`, `net/setup_veth.sh`, `net/teardown_veth.sh` 존재 확인.
2. **`[2/5]` `--bench-overhead`**: `results/gate2/overhead.csv` 생성 및 `ours_discrete` vs `ours_continuous` ns/µs 비용 기록.
3. **`[3/5]` Mode A (`fifo99`, 200µs 선점)**: `ttas` vs **`flexguard`**
   - **통과 의미**: `flexguard`가 스케줄러 선점을 정상 감지(`fg_preempt_events > 0`, `L1..L3 vol_csw > 0`)하고 `B1..B3`를 회복합니다. 즉 *"우리 FlexGuard 구현이 고장 난 게 아니라, 원래 스케줄러 선점에서는 잘 작동한다!"* 는 것을 증명합니다.
4. **`[4/5]` 0% 무부하 오버헤드 (`mode=none`, `cs_us=5 < cpark_us=18`)**: `ttas`, `backoff`, `ours_discrete`, `ours_continuous`
   - **통과 의미**: IRQ가 없을 때 `ours_discrete`와 `ours_continuous`가 불필요하게 잠들지 않고 `ttas` 대비 **`< 3.0%` 오버헤드** 안에서 스핀 성능을 유지합니다.
5. **`[5/5]` Mode B (`veth` 인라인 `NET_RX_SOFTIRQ`, `cs_us=10`)**: `ttas`, `flexguard`, `ours_discrete`, `ours_continuous`
   - **통과 의미 (이 연구의 하이라이트!)**:
     - `cpu0_softirq_ns`가 크게 발생하고 `cpu0_ksoftirqd_cnt ≈ 0` (진짜 인라인 SoftIRQ).
     - **`flexguard`는 완전히 맹점 상태** (`fg_preempt_events == 0`, `avg_bg_cpu < 1.0%` — `ttas`와 똑같이 `B1..B3`를 굶김!).
     - **`ours_discrete`와 `ours_continuous` 둘 다** SoftIRQ를 감지해 `B1..B3` 처리량을 확실히 회복합니다!

### 최종 목표 출력
```text
GATE 2 VERIFICATION PASSED (ALL CHECKS GREEN)!
```

---

## Step C. 생성된 4종 CSV + `overhead.csv` 눈으로 확인하기

```bash
cd /home/clyde/irqlock
ls -lh results/gate2/

# 1) 전체 요약표 (CSV 1)
column -t -s, results/gate2/summary.csv | less -S

# 2) 오버헤드 비교표 (overhead.csv)
column -t -s, results/gate2/overhead.csv

# 3) Control Plane 10ms 시계열 (CSV 4 — ours_discrete vs ours_continuous)
head -n 15 results/gate2/ours_disc_veth_ctrl_trace.csv | column -t -s,
head -n 15 results/gate2/ours_cont_veth_ctrl_trace.csv | column -t -s,
```

`ours_disc_veth_ctrl_trace.csv`에서는 `burst_regime=1`일 때 `in_irq_budget_or_exp_us`가 `0.0000`(이진 절벽)으로 떨어지고, `ours_cont_veth_ctrl_trace.csv`에서는 `in_irq_budget_or_exp_us`에 연속 추정치 `expected_irq_us`가 부드럽게 추적되는 것을 확인할 수 있습니다!

---

## ✅ 3단계 완료 체크포인트

- [ ] `sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18` 마지막에 **`GATE 2 VERIFICATION PASSED (ALL CHECKS GREEN)!`** 이 출력되었는가?
- [ ] `results/gate2/summary.csv`, `per_core.csv`, `*_samples.csv`, `*_ctrl_trace.csv`, `overhead.csv`가 모두 생성되었는가?

실패 항목이 있거나, 모두 통과해서 Gate 3 진입 리포트를 뽑으려면 **[04-troubleshooting-and-gate3-prep.md](./04-troubleshooting-and-gate3-prep.md)** 로 넘어가세요!
