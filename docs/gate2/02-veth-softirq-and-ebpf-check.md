# 02. `--bench-overhead` & `veth` 인라인 SoftIRQ / eBPF 단독 점검

자동 검증 스크립트(`verify_gate2.sh`)를 한 번에 돌리기 전에, **Gate 2의 핵심 엔진 3가지**가 각각 깔끔하게 동작하는지 눈으로 직접 확인하고 원리를 체감합니다.

> **실행 전 10초 점검 (`[VM SSH 안]`)**:
> ```bash
> cd /home/clyde/irqlock
> cat /proc/sys/kernel/sched_rt_runtime_us
> # 반드시 -1 이어야 합니다! (950000이면: sudo sysctl -w kernel.sched_rt_runtime_us=-1)
> # 선택(노이즈 차단): sudo systemctl stop gdm3
> ```
root@clyde-VMware-Virtual-Platform:/home/clyde/irqlock# sudo systemctl stop gdm3
Warning: The unit file, source configuration file or drop-ins of gdm3.service changed on disk. Run 'systemctl daemon-reload' to reload units.
---

## Step A. Data Plane / Control Plane 오버헤드 실측 (`--bench-overhead`)

먼저 제안 기법 2종(`ours_discrete` vs `ours_continuous`)의 순수 결정 비용을 1,000만 회 반복으로 실측합니다:

```bash
sudo ./bench --bench-overhead --cpark_us 18 --out_dir results/trial_g2
```
[bench-overhead] data_iters=10000000 ctrl_iters=10000 M=128 cpark_us=18
  dataplane_ns: ours_discrete(no_irq)=0.44  ours_discrete(in_irq)=0.52
  dataplane_ns: ours_continuous(no_irq)=0.46  ours_continuous(in_irq)=17.89
  ctrlplane_us: discrete_8grid=0.353  continuous_O_MlogM=0.369

### 출력 읽는 법
```text
[bench-overhead] data_iters=10000000 ctrl_iters=10000 M=128 cpark_us=18
  dataplane_ns: ours_discrete(no_irq)=X.XX  ours_discrete(in_irq)=X.XX
  dataplane_ns: ours_continuous(no_irq)=X.XX  ours_continuous(in_irq)=XX.XX
  ctrlplane_us: discrete_8grid=X.XXX  continuous_O_MlogM=X.XXX
```

- **`no_irq` (0% 무부하)**: `ours_discrete`와 `ours_continuous` 모두 `now_ns()`를 호출하지 않으므로 **수 ns ~ 십수 ns** 수준으로 거의 같습니다.
- **`in_irq` (IRQ 진행 중)**: `ours_continuous`는 경과시간 차감을 위해 vDSO `clock_gettime(CLOCK_MONOTONIC)` 1회를 호출하므로 `ours_discrete`보다 약 15~30 ns 더 걸립니다. (수십 µs 임계영역/버스트 대비 `< 0.2%` 수준!)
- **`ctrlplane_us`**: 10 ms(10,000 µs)마다 CPU 4에서 1번 도는 CDF 솔버가 `discrete_8grid`와 `continuous_O_MlogM`(M=128) 모두 **수 µs** 안에 끝나는 것을 확인합니다!

---

## Step B. `veth` + RPS(CPU 0) 세팅 & 인라인 `NET_RX_SOFTIRQ` 단건 확인

이제 Mode B 네트워크 파이프라인을 직접 올려보고, **CPU 5에서 쏜 UDP 버스트가 CPU 0의 인라인 `NET_RX_SOFTIRQ`로 정확히 꽂히는지** eBPF 카운터로 확인합니다!

```bash
# 1) netns ns_tx + veth_tx <-> veth_rx 생성 및 RPS = CPU 0 고정
sudo bash net/setup_veth.sh

# 2) CPU 5에 UDP 수신 드레인(udp_sink) 백그라운드 실행
sudo ./net/udp_sink --ip 10.10.0.2 --port 9000 --cpu 5 &
SINK_PID=$!

# 3) CPU 5(ns_tx)에 UDP 버스트 생성기(K=120, gap=500us) 백그라운드 실행
sudo ip netns exec ns_tx ./net/udp_burst_sender \
    --dst 10.10.0.2 --port 9000 --burst_pkts 120 --gap_us 500 --cpu 5 &
SENDER_PID=$!

# 4) 3초만 ttas로 돌려서 eBPF가 CPU 0 SoftIRQ를 정확히 잡는지 확인!
sudo ./bench --lock ttas --cs_us 10 --non_cs_us 20 --duration 3 --cpark_us 18 \
    --mode veth --burst_param 120 --out_dir results/trial_g2 --tag smoke_veth

# 5) 정리 (반드시 실행!)
sudo kill $SENDER_PID $SINK_PID 2>/dev/null || true
wait 2>/dev/null || true
sudo bash net/teardown_veth.sh
```
[setup_veth] OK: ns_tx(veth_tx 10.10.0.1) <-> root(veth_rx 10.10.0.2), rps_cpus=00000000,00000000,00000000,00000001
[1] 4411
[2] 4412
[calibration] CPU 0 iters_per_us=381.310 (cs_us=10 -> 3813 iters, non_cs_us=20 -> 7626 iters)
[bench] tag=smoke_veth lock=ttas mode=veth cs_us=10 burst=120 cpark_us=18 warmup_ms=500 elapsed=3.000s
  integrity:  PASS (shared_counter=443861 == total_ops; measure_ops=378174)
  throughput: lock_ops/s=126042.9  bg_ops/s=195657.6  avg_bg_cpu=5.07%  avg_lock_cpu=96.19%
  wait_ns:    p50=2044  p99=86829
  cpu0_hold:  wall_p50=6.05us wall_p99=64.68us | cpu_p50=6.04us cpu_p99=64.44us | stolen_mean=0.18us
  cpu0_csw:   L0 vol=0 invol=11
  ebpf_cpu0:  softirq=15.79% (cnt=48789 mean_D=9.71us E_D2=124.6us^2) sched_sw=25 ksoftirqd=3 fg_preempt_events=0 ctrl_mean=0.00us
[udp_sink] done: drained=950944 pkts (10.10.0.2:9000 cpu=5)
[udp_burst_sender] done: bursts=7925 pkts=951000 (K=120 gap_us=500 step_sec=0)
[teardown_veth] OK: ns_tx and veth_rx cleaned up.

### 출력에서 꼭 확인할 3가지 핵심 숫자 (`ebpf_cpu0:` 줄!)
```text
  ebpf_cpu0:  softirq=XX.XX% (cnt=XXXX mean_D=XX.XXus E_D2=XXXX.Xus^2) sched_sw=XX ksoftirqd=0 fg_preempt_events=0 ctrl_mean=0.00us
```
1. **`softirq=XX.XX%` & `mean_D=XX.XXus`**:
   - CPU 0에서 `NET_RX_SOFTIRQ` 시간이 크게 올라가고(`> 5%`), `mean_D` 또는 `sqrt(E_D2)`가 `$C_{\mathrm{park}} = 18\,\mu\text{s}$` 이상으로 찍혀야 합니다!
   - *(만약 `softirq`가 너무 약하거나(`mean_D < 18us`) 너무 세서 `ksoftirqd`가 뜬다면, 4번 문서의 `--burst_pkts` / `--gap_us` 튜닝 가이드를 참고하세요.)*
2. **`ksoftirqd=0` (또는 아주 작은 값)**:
   - 커널 스레드 `ksoftirqd/0`로 빠지지 않고 **인라인 SoftIRQ**로 실행되었다는 결정적 증거입니다!
3. **`cpu0_hold: wall_p99` > `cpu_p50`**:
   - `L0`의 `cpu_p50`는 `~10us`로 고정된 채 `wall_p99`만 크게 팽창하면 Mode B 주입 완벽 성공!

*(테스트 폴더 정리: `rm -rf results/trial_g2`)*

---

## ✅ 2단계 완료 체크포인트

- [ ] `--bench-overhead`가 에러 없이 완료되고 `ours_discrete` vs `ours_continuous`의 ns/µs 차이를 출력했는가?
- [ ] `setup_veth.sh` → `smoke_veth` 실행에서 eBPF가 **에러 없이 5개 tracepoint에 부착**되고, `ebpf_cpu0:`에 `softirq > 5%`, `ksoftirqd ≈ 0`이 찍혔는가?
- [ ] `teardown_veth.sh`로 `ns_tx`와 `veth_rx`를 깔끔히 정리했는가?

모두 확인되었다면 바로 **[03-gate2-verification-and-reading-results.md](./03-gate2-verification-and-reading-results.md)** 로 넘어가 Gate 2 전체 자동 검증을 돌립시다!
