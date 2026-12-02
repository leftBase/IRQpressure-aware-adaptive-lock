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
sudo bash scripts/verify_gate2.sh --skip-build --cpark_us 18
=== [1/5] Skipping build (--skip-build); verifying injected Gate 2 artifacts ===

=== [2/5] Running --bench-overhead (ours_discrete vs ours_continuous) ===
[bench-overhead] data_iters=10000000 ctrl_iters=10000 M=128 cpark_us=18
  dataplane_ns: ours_discrete(no_irq)=0.44  ours_discrete(in_irq)=0.52
  dataplane_ns: ours_continuous(no_irq)=0.45  ours_continuous(in_irq)=18.32
  ctrlplane_us: discrete_8grid=0.350  continuous_O_MlogM=0.377

=== [3/5] Mode A (fifo99, burst=200us, cs_us=20): FlexGuard preemption detection check ===
[calibration] CPU 0 iters_per_us=658.721 (cs_us=20 -> 13174 iters, non_cs_us=20 -> 13174 iters)
[bench] tag=ttas_fifo200 lock=ttas mode=fifo99 cs_us=20 burst=200 cpark_us=18 warmup_ms=500 elapsed=3.001s
  integrity:  PASS (shared_counter=153194 == total_ops; measure_ops=130341)
  throughput: lock_ops/s=43439.2  bg_ops/s=197284.1  avg_bg_cpu=5.07%  avg_lock_cpu=92.39%
  wait_ns:    p50=21260  p99=342764
  cpu0_hold:  wall_p50=19.82us wall_p99=245.66us | cpu_p50=19.81us cpu_p99=50.43us | stolen_mean=3.95us
  cpu0_csw:   L0 vol=0 invol=2216 | fifo99 bursts=2207 avg_burst=196.31us
  ebpf_cpu0:  softirq=0.01% (cnt=47 mean_D=5.43us E_D2=45.1us^2) sched_sw=4435 ksoftirqd=0 fg_preempt_events=0 ctrl_mean=0.00us
[calibration] CPU 0 iters_per_us=660.429 (cs_us=20 -> 13209 iters, non_cs_us=20 -> 13209 iters)
[bench] tag=flexguard_fifo200 lock=flexguard mode=fifo99 cs_us=20 burst=200 cpark_us=18 warmup_ms=500 elapsed=3.001s
  integrity:  PASS (shared_counter=152072 == total_ops; measure_ops=129448)
  throughput: lock_ops/s=43140.5  bg_ops/s=305016.7  avg_bg_cpu=7.76%  avg_lock_cpu=89.62%
  wait_ns:    p50=21250  p99=348885
  cpu0_hold:  wall_p50=19.94us wall_p99=246.37us | cpu_p50=19.91us cpu_p99=52.13us | stolen_mean=3.67us
  cpu0_csw:   L0 vol=4 invol=2130 | fifo99 bursts=2199 avg_burst=198.41us
  ebpf_cpu0:  softirq=0.01% (cnt=62 mean_D=4.90us E_D2=90.3us^2) sched_sw=4421 ksoftirqd=1 fg_preempt_events=530 ctrl_mean=0.00us

=== [4/5] Zero-IRQ Overhead Check (mode=none, cs_us=5 < cpark_us=18) ===
[calibration] CPU 0 iters_per_us=660.834 (cs_us=5 -> 3304 iters, non_cs_us=20 -> 13217 iters)
[bench] tag=ttas_none_cs5 lock=ttas mode=none cs_us=5 burst=0 cpark_us=18 warmup_ms=500 elapsed=3.000s
  integrity:  PASS (shared_counter=505843 == total_ops; measure_ops=432084)
  throughput: lock_ops/s=144006.3  bg_ops/s=197634.6  avg_bg_cpu=5.06%  avg_lock_cpu=96.20%
  wait_ns:    p50=30  p99=6132
  cpu0_hold:  wall_p50=5.26us wall_p99=6.22us | cpu_p50=5.26us cpu_p99=6.02us | stolen_mean=0.01us
  cpu0_csw:   L0 vol=0 invol=11
  ebpf_cpu0:  softirq=0.01% (cnt=33 mean_D=6.14us E_D2=50.3us^2) sched_sw=24 ksoftirqd=0 fg_preempt_events=0 ctrl_mean=0.00us
[calibration] CPU 0 iters_per_us=650.460 (cs_us=5 -> 3252 iters, non_cs_us=20 -> 13009 iters)
[bench] tag=backoff_none_cs5 lock=backoff mode=none cs_us=5 burst=0 cpark_us=18 warmup_ms=500 elapsed=3.001s
  integrity:  PASS (shared_counter=502993 == total_ops; measure_ops=428913)
  throughput: lock_ops/s=142946.6  bg_ops/s=197948.9  avg_bg_cpu=5.07%  avg_lock_cpu=96.19%
  wait_ns:    p50=30  p99=22122
  cpu0_hold:  wall_p50=5.17us wall_p99=6.21us | cpu_p50=5.17us cpu_p99=5.99us | stolen_mean=0.01us
  cpu0_csw:   L0 vol=0 invol=8
  ebpf_cpu0:  softirq=0.01% (cnt=32 mean_D=7.02us E_D2=70.3us^2) sched_sw=17 ksoftirqd=0 fg_preempt_events=0 ctrl_mean=0.00us
[calibration] CPU 0 iters_per_us=660.123 (cs_us=5 -> 3301 iters, non_cs_us=20 -> 13202 iters)
[bench] tag=ours_disc_none_cs5 lock=ours_discrete mode=none cs_us=5 burst=0 cpark_us=18 warmup_ms=500 elapsed=3.000s
  integrity:  PASS (shared_counter=503534 == total_ops; measure_ops=428784)
  throughput: lock_ops/s=142912.1  bg_ops/s=205577.5  avg_bg_cpu=5.31%  avg_lock_cpu=95.41%
  wait_ns:    p50=30  p99=6882
  cpu0_hold:  wall_p50=5.24us wall_p99=6.37us | cpu_p50=5.24us cpu_p99=6.10us | stolen_mean=0.01us
  cpu0_csw:   L0 vol=514 invol=5
  ebpf_cpu0:  softirq=0.01% (cnt=266 mean_D=1.44us E_D2=13.1us^2) sched_sw=1039 ksoftirqd=0 fg_preempt_events=0 ctrl_mean=2.07us
[calibration] CPU 0 iters_per_us=660.517 (cs_us=5 -> 3303 iters, non_cs_us=20 -> 13210 iters)
[bench] tag=ours_cont_none_cs5 lock=ours_continuous mode=none cs_us=5 burst=0 cpark_us=18 warmup_ms=500 elapsed=3.001s
  integrity:  PASS (shared_counter=499032 == total_ops; measure_ops=425201)
  throughput: lock_ops/s=141705.3  bg_ops/s=233545.6  avg_bg_cpu=6.01%  avg_lock_cpu=94.39%
  wait_ns:    p50=30  p99=6392
  cpu0_hold:  wall_p50=5.25us wall_p99=6.27us | cpu_p50=5.25us cpu_p99=6.06us | stolen_mean=0.02us
  cpu0_csw:   L0 vol=756 invol=4
  ebpf_cpu0:  softirq=0.00% (cnt=36 mean_D=2.61us E_D2=10.2us^2) sched_sw=1522 ksoftirqd=0 fg_preempt_events=0 ctrl_mean=8.17us

=== [5/5] Mode B (veth inline NET_RX_SOFTIRQ, K=120, gap_us=500, cs_us=10) ===
[setup_veth] OK: ns_tx(veth_tx 10.10.0.1) <-> root(veth_rx 10.10.0.2), rps_cpus=00000000,00000000,00000000,00000001
[calibration] CPU 0 iters_per_us=379.871 (cs_us=10 -> 3799 iters, non_cs_us=20 -> 7597 iters)
[bench] tag=ttas_veth lock=ttas mode=veth cs_us=10 burst=120 cpark_us=18 warmup_ms=500 elapsed=3.000s
  integrity:  PASS (shared_counter=441062 == total_ops; measure_ops=374554)
  throughput: lock_ops/s=124831.7  bg_ops/s=194016.5  avg_bg_cpu=5.05%  avg_lock_cpu=96.18%
  wait_ns:    p50=2104  p99=88276
  cpu0_hold:  wall_p50=6.05us wall_p99=65.61us | cpu_p50=6.04us cpu_p99=65.51us | stolen_mean=0.17us
  cpu0_csw:   L0 vol=0 invol=15
  ebpf_cpu0:  softirq=15.41% (cnt=46641 mean_D=9.91us E_D2=135.1us^2) sched_sw=41 ksoftirqd=4 fg_preempt_events=0 ctrl_mean=0.00us
[calibration] CPU 0 iters_per_us=381.080 (cs_us=10 -> 3811 iters, non_cs_us=20 -> 7622 iters)
[bench] tag=flexguard_veth lock=flexguard mode=veth cs_us=10 burst=120 cpark_us=18 warmup_ms=500 elapsed=3.000s
  integrity:  PASS (shared_counter=444544 == total_ops; measure_ops=377967)
  throughput: lock_ops/s=125980.4  bg_ops/s=194745.7  avg_bg_cpu=5.05%  avg_lock_cpu=95.36%
  wait_ns:    p50=1974  p99=88607
  cpu0_hold:  wall_p50=6.05us wall_p99=65.57us | cpu_p50=6.05us cpu_p99=65.35us | stolen_mean=0.17us
  cpu0_csw:   L0 vol=3 invol=9
  ebpf_cpu0:  softirq=15.83% (cnt=47763 mean_D=9.95us E_D2=149.6us^2) sched_sw=342 ksoftirqd=160 fg_preempt_events=5 ctrl_mean=0.00us
[calibration] CPU 0 iters_per_us=391.331 (cs_us=10 -> 3913 iters, non_cs_us=20 -> 7827 iters)
[bench] tag=ours_disc_veth lock=ours_discrete mode=veth cs_us=10 burst=120 cpark_us=18 warmup_ms=500 elapsed=3.000s
  integrity:  PASS (shared_counter=392755 == total_ops; measure_ops=335097)
  throughput: lock_ops/s=111687.9  bg_ops/s=472812.7  avg_bg_cpu=11.81%  avg_lock_cpu=86.73%
  wait_ns:    p50=1733  p99=178847
  cpu0_hold:  wall_p50=6.35us wall_p99=61.10us | cpu_p50=6.27us cpu_p99=60.84us | stolen_mean=0.16us
  cpu0_csw:   L0 vol=16725 invol=0
  ebpf_cpu0:  softirq=16.24% (cnt=40756 mean_D=11.96us E_D2=226.5us^2) sched_sw=34306 ksoftirqd=1720 fg_preempt_events=0 ctrl_mean=2.52us
[calibration] CPU 0 iters_per_us=378.654 (cs_us=10 -> 3787 iters, non_cs_us=20 -> 7573 iters)
[bench] tag=ours_cont_veth lock=ours_continuous mode=veth cs_us=10 burst=120 cpark_us=18 warmup_ms=500 elapsed=3.000s
  integrity:  PASS (shared_counter=372175 == total_ops; measure_ops=317134)
  throughput: lock_ops/s=105694.4  bg_ops/s=605374.9  avg_bg_cpu=15.25%  avg_lock_cpu=83.23%
  wait_ns:    p50=1804  p99=198033
  cpu0_hold:  wall_p50=6.20us wall_p99=60.52us | cpu_p50=6.11us cpu_p99=60.00us | stolen_mean=0.17us
  cpu0_csw:   L0 vol=18480 invol=0
  ebpf_cpu0:  softirq=16.29% (cnt=40000 mean_D=12.22us E_D2=232.4us^2) sched_sw=37953 ksoftirqd=1897 fg_preempt_events=0 ctrl_mean=11.05us

=== Grading Gate 2 Pass Criteria (SPEC v4 §10) ===
  [PASS] All 10 Gate 2 runs completed (shared_counter integrity assert passed with 0 race/deadlock)
  [PASS] overhead.csv generated by --bench-overhead
  [PASS] CSV 4 (ours_disc_none_cs5_ctrl_trace.csv) valid: 300 rows (10ms trace)
  [PASS] CSV 4 (ours_cont_none_cs5_ctrl_trace.csv) valid: 300 rows (10ms trace)
  [PASS] CSV 4 (ours_disc_veth_ctrl_trace.csv) valid: 300 rows (10ms trace)
  [PASS] CSV 4 (ours_cont_veth_ctrl_trace.csv) valid: 300 rows (10ms trace)
  [PASS] Mode A (fifo99): flexguard detects preemption & parks (fg_preempt_events=530, L1..L3 vol_csw=1578, bg_cpu=7.76% vs ttas=5.07%)
  [PASS] Mode B (veth): CPU 0 inline SoftIRQ active (softirq_ms=462.4ms, cnt=46641)
  [FAIL] Mode B (veth): cpu0_ksoftirqd_cnt stays near 0 (max across runs=1897)
  [FAIL] Mode B (veth): flexguard stays blind (fg_preempt_events=5, bg_cpu=5.05% vs ttas=5.05%)
  [PASS] Mode B (veth): ours_discrete detects SoftIRQ & preserves B1..B3 (bg_cpu=11.81%, bg_ops/s=472812.7)
  [PASS] Mode B (veth): ours_continuous detects SoftIRQ & preserves B1..B3 (bg_cpu=15.25%, bg_ops/s=605374.9)
  [PASS] Zero-IRQ overhead (ours_discrete vs ttas @ cs=5us): +0.76% (ours=142912.1 vs ttas=144006.3 ops/s; req < 3.0%)
  [PASS] Zero-IRQ overhead (ours_continuous vs ttas @ cs=5us): +1.60% (ours=141705.3 vs ttas=144006.3 ops/s; req < 3.0%)

GATE 2 VERIFICATION FAILED (2 check(s) failed).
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
