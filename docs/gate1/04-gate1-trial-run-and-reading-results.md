# 04. Gate 1 시험 구동 & 출력 결과 해석 가이드

이제 직접 프로그램을 돌려보고, 출력되는 숫자들이 **"물리적·시스템적으로 무슨 의미인지"** 읽는 법을 배웁니다.  
시험 구동은 **A → B → C** 3단계로 작고 안전하게 시작합니다.

> **실행 전 10초 점검 (`[VM SSH 안]`에서 실행)**:
> 1. Windows 호스트에서 무거운 작업(영상 재생, 게임, 대용량 빌드 등)을 잠깐 멈춰두세요.
> 2. 작업 폴더로 이동하세요 (`clyde`든 `sudo -i`한 `root`든 절대 경로로 이동하면 안 헷갈립니다):
>    ```bash
>    cd /home/clyde/irqlock
>    ```
> 3. 재부팅을 했었다면 `sched_rt_runtime_us`가 `-1`인지 한 번 더 확인하세요:
>    ```bash
>    cat /proc/sys/kernel/sched_rt_runtime_us
>    # -1이 아니라면: sudo sysctl -w kernel.sched_rt_runtime_us=-1
>    ```
> 4. *(선택 — Ubuntu Desktop 노이즈 최소화)* GUI 화면을 잠시 끄고 싶다면 `sudo systemctl stop gdm3` (재부팅 시 자동 복구).

---

## Step A. `$C_{\mathrm{park}}$` 실측 (`--calibrate-cpark`)

가장 먼저, 지금 만든 이 VM에서 스레드가 `futex_wait()`로 잠들었다가 `futex_wake()`로 깨어나는 비용(`$C_{\mathrm{park}}$`)이 정확히 몇 µs인지 실측합니다.

```bash
sudo ./bench --calibrate-cpark
```

### 출력 예시 및 읽는 법
```text
[calibrate-cpark] rounds=50000 (CPU 0 <-> CPU 1, SCHED_FIFO 10)
[calibrate-cpark] futex_rtt_us: median=XX.XXX mean=XX.XXX p99=XX.XXX
[calibrate-cpark] cpark_us (one-way = rtt/2): median=YY.YYY mean=YY.YYY p99=YY.YYY
```
[calibrate-cpark] rounds=50000 (CPU 0 <-> CPU 1, SCHED_FIFO 10)
[calibrate-cpark] futex_rtt_us: median=35.677 mean=41.061 p99=95.240
[calibrate-cpark] cpark_us (one-way = rtt/2): median=17.838 mean=20.530 p99=47.620

root@clyde-VMware-Virtual-Platform:/home/clyde/irqlock# sudo systemctl stop gdm3
root@clyde-VMware-Virtual-Platform:/home/clyde/irqlock# sudo ./bench --calibrate-cpark
[calibrate-cpark] rounds=50000 (CPU 0 <-> CPU 1, SCHED_FIFO 10)
[calibrate-cpark] futex_rtt_us: median=35.486 mean=41.742 p99=101.730
[calibrate-cpark] cpark_us (one-way = rtt/2): median=17.743 mean=20.871 p99=50.865

- **무슨 테스트인가요?**
  - CPU 0과 CPU 1에 `SCHED_FIFO 10` 스레드 2개를 고정하고 `futex_wait` ↔ `futex_wake` 핑퐁을 50,000번 왕복합니다.
  - 왕복(RTT) 1회에는 `wait + wake` 전환이 2번 들어가므로, **편도(`rtt / 2`)가 곧 1회 park-wake 비용인 `$C_{\mathrm{park}}$`** 입니다.
- **정상 범위는 어느 정도인가요?**
  - 일반 VMware/VirtualBox 환경에서는 보통 **`cpark_us median`이 약 3 µs ~ 20 µs** 사이에 찍힙니다.
  - **주의**: 만약 `median`이 50~100 µs 이상으로 비정상적으로 높거나 `p99`가 수천 µs로 튄다면, 호스트 CPU 과부하 또는 Windows Hyper-V/WHPX 충돌 가능성이 큽니다 (`05`번 문서 참고).
- **★ 메모해 두세요!**: 여기서 나온 **`cpark_us median`** 값(반올림한 정수)은 Gate 2에서 우리 알고리즘(`Ours`)의 `--cpark_us` 기준값이 됩니다! (예: `median=8.42`라면 `--cpark_us 8` 또는 `9`).

---

## Step B. 수동 단일 실행 맛보기 (원리 체감하기)

자동 검증 스크립트를 바로 돌리기 전에, **간섭 없음(`mode=none`)** 과 **간섭 있음(`mode=fifo99`, 200µs 버스트)** 딱 2번만 직접 돌려보며 숫자의 변화를 눈으로 확인합시다.

### 1) 간섭 없는 기본 실행 (`ttas`, 3초)
```bash
sudo ./bench --lock ttas --cs_us 20 --non_cs_us 20 --duration 3 \
    --mode none --out_dir results/trial --tag trial_ttas_none
```
[calibration] CPU 0 iters_per_us=651.253 (cs_us=20 -> 13025 iters, non_cs_us=20 -> 13025 iters)
[gate1] tag=trial_ttas_none lock=ttas mode=none cs_us=20 burst_us=0 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=161933 == total_ops; measure_ops=137783)
  throughput: lock_ops/s=45924.4  bg_ops/s=197709.7  avg_bg_cpu=5.05%  avg_lock_cpu=96.21%
  wait_ns:    p50=20949  p99=280022
  cpu0_hold:  wall_p50=19.55us wall_p99=45.03us | cpu_p50=19.55us cpu_p99=45.20us | stolen_mean=0.04us
  cpu0_csw:   L0 vol=0 invol=10

### 2) CPU 0에 20% 간섭 주입 (`ttas`, `fifo99`, 주기 1000µs 중 200µs 선점, 3초)
```bash
sudo ./bench --lock ttas --cs_us 20 --non_cs_us 20 --duration 3 \
    --mode fifo99 --fifo_period_us 1000 --fifo_burst_us 200 \
    --out_dir results/trial --tag trial_ttas_fifo200
```
[calibration] CPU 0 iters_per_us=632.499 (cs_us=20 -> 12650 iters, non_cs_us=20 -> 12650 iters)
[gate1] tag=trial_ttas_fifo200 lock=ttas mode=fifo99 cs_us=20 burst_us=200 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=160223 == total_ops; measure_ops=136474)
  throughput: lock_ops/s=45486.0  bg_ops/s=197679.3  avg_bg_cpu=5.05%  avg_lock_cpu=92.36%
  wait_ns:    p50=20348  p99=331337
  cpu0_hold:  wall_p50=18.98us wall_p99=237.25us | cpu_p50=18.98us cpu_p99=51.45us | stolen_mean=3.45us
  cpu0_csw:   L0 vol=0 invol=2337 | fifo99 bursts=2332 avg_burst=187.80us
### 3) 같은 조건에서 `mutex`로 비교 (`mutex`, `fifo99`, 3초)
```bash
sudo ./bench --lock mutex --cs_us 20 --non_cs_us 20 --duration 3 \
    --mode fifo99 --fifo_period_us 1000 --fifo_burst_us 200 \
    --out_dir results/trial --tag trial_mutex_fifo200
```
[calibration] CPU 0 iters_per_us=647.490 (cs_us=20 -> 12950 iters, non_cs_us=20 -> 12950 iters)
[gate1] tag=trial_mutex_fifo200 lock=mutex mode=fifo99 cs_us=20 burst_us=200 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=86164 == total_ops; measure_ops=74724)
  throughput: lock_ops/s=24904.6  bg_ops/s=2294793.7  avg_bg_cpu=57.98%  avg_lock_cpu=38.16%
  wait_ns:    p50=106658  p99=465506
  cpu0_hold:  wall_p50=19.62us wall_p99=40.04us | cpu_p50=19.54us cpu_p99=38.17us | stolen_mean=1.26us
  cpu0_csw:   L0 vol=16263 invol=231 | fifo99 bursts=2762 avg_burst=193.84us
### 출력 한 줄씩 해석하는 법 (★ 핵심 교육 ★)
실행하면 아래와 비슷한 로그가 출력됩니다. 각 줄에서 **무엇을 확인해야 하는지** 익혀두세요:

```text
[calibration] CPU 0 iters_per_us=XXXX.XXX (cs_us=20 -> NNNNN iters, non_cs_us=20 -> NNNNN iters)
[gate1] tag=trial_ttas_fifo200 lock=ttas mode=fifo99 cs_us=20 burst_us=200 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=... == total_ops; measure_ops=...)
  throughput: lock_ops/s=...  bg_ops/s=...  avg_bg_cpu=0.00%  avg_lock_cpu=95.xx%
  wait_ns:    p50=...  p99=...
  cpu0_hold:  wall_p50=20.xxus wall_p99=22x.xxus | cpu_p50=20.xxus cpu_p99=2x.xxus | stolen_mean=...us
  cpu0_csw:   L0 vol=... invol=... | fifo99 bursts=3000 avg_burst=200.xxus
```

1. **`integrity: PASS (shared_counter == total_ops; measure_ops=...)`**:
   - 워밍업(`warmup_ms=500`) + 측정(`duration`) 전체 구간에서 락이 상호 배제(mutual exclusion)를 완벽히 지켰다는 증거이고, 처리량(`lock_ops/s`)과 지연시간 분포는 깔끔하게 **측정 구간(`measure_ops`)** 만으로 계산됩니다(v4 스펙 §3.2).
2. **`cpu0_hold: wall_p99` vs `cpu_p50`** — ★ 이 실험의 가장 중요한 검증 포인트! ★
   - `trial_ttas_none`에서는 `wall_p50 ≈ 20us`, `cpu_p50 ≈ 20us`로 둘 다 비슷합니다.
   - `trial_ttas_fifo200`에서는 CPU 0의 `L0`가 임계영역(20µs) 도중에 `SCHED_FIFO 99`(200µs)에게 선점을 당하므로:
     - **`cpu_p50`는 여전히 ~20µs 근처로 유지**되어야 합니다! (고정 반복 루프 캘리브레이션이 정상 작동했다는 뜻!)
     - **`wall_p99`는 ~220µs 이상으로 크게 팽창**해야 합니다! (`20µs CS + 200µs 선점`)
     - **`stolen_mean`** 도 `none` 대비 크게 늘어나야 합니다.
3. **`avg_bg_cpu`와 `bg_ops/s`의 극적인 대조 (`ttas` vs `mutex`)**:
   - `trial_ttas_fifo200`: `L1~L3`가 `ttas`로 계속 스핀하면서 CPU 1~3을 점유하므로, `B1~B3`는 실행 기회를 거의 못 얻어 **`avg_bg_cpu`가 0%대(`< 1.0%`)** 로 굶어 죽습니다(Starvation)!
   - `trial_mutex_fifo200`: `L0`가 선점되어 락을 오래 쥐고 있을 때 `L1~L3`가 `futex_wait`로 잠들기 때문에, 그 틈에 `B1~B3`가 깨어나 **`avg_bg_cpu`가 크게 회복(`> 5%`, 보통 수십 %)** 됩니다!
4. **`fifo99 bursts=... avg_burst=200.xxus`**:
   - 3초 동안 주기 1000µs(1ms)이므로 약 3,000번 내외의 버스트가 발생하고 평균 버스트 길이가 200µs 근처로 찍혀야 정상입니다.

*(시험 폴더 정리: `rm -rf results/trial`은 나중에 원할 때 지우면 됩니다.)*

---

## Step C. Gate 1 자동 검증 스크립트 실행 (`verify_gate1.sh`)

맛보기 실행의 의미가 이해되었다면, 이제 전체 Gate 1 통과 기준을 자동으로 검증합니다! (약 35~45초 소요)

- **크로스컴파일로 `./bench`만 VM에 주입한 경우 (권장):**
  ```bash
  sudo bash scripts/verify_gate1.sh --skip-build
  ```
  === [1/4] Skipping build (--skip-build); verifying injected ./bench ===

=== [2/4] Running --calibrate-cpark ===
[calibrate-cpark] rounds=50000 (CPU 0 <-> CPU 1, SCHED_FIFO 10)
[calibrate-cpark] futex_rtt_us: median=35.470 mean=42.542 p99=112.092
[calibrate-cpark] cpark_us (one-way = rtt/2): median=17.735 mean=21.271 p99=56.046

=== [3/4] Running Gate 1 verification matrix (Mode none & Mode A fifo99, warmup=500ms) ===
[calibration] CPU 0 iters_per_us=661.407 (cs_us=5 -> 3307 iters, non_cs_us=20 -> 13228 iters)
[gate1] tag=ttas_none_cs5 lock=ttas mode=none cs_us=5 burst_us=0 warmup_ms=500 elapsed=3.001s
  integrity: PASS (shared_counter=506850 == total_ops; measure_ops=430917)
  throughput: lock_ops/s=143612.3  bg_ops/s=199080.6  avg_bg_cpu=5.05%  avg_lock_cpu=96.20%
  wait_ns:    p50=30  p99=6012
  cpu0_hold:  wall_p50=5.25us wall_p99=6.13us | cpu_p50=5.25us cpu_p99=5.97us | stolen_mean=0.01us
  cpu0_csw:   L0 vol=0 invol=6
[calibration] CPU 0 iters_per_us=660.602 (cs_us=5 -> 3303 iters, non_cs_us=20 -> 13212 iters)
[gate1] tag=mutex_none_cs5 lock=mutex mode=none cs_us=5 burst_us=0 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=329344 == total_ops; measure_ops=301297)
  throughput: lock_ops/s=100426.5  bg_ops/s=290257.3  avg_bg_cpu=6.16%  avg_lock_cpu=89.44%
  wait_ns:    p50=30  p99=81621
  cpu0_hold:  wall_p50=5.43us wall_p99=6.28us | cpu_p50=5.34us cpu_p99=5.94us | stolen_mean=0.07us
  cpu0_csw:   L0 vol=27529 invol=1
[calibration] CPU 0 iters_per_us=658.123 (cs_us=20 -> 13162 iters, non_cs_us=20 -> 13162 iters)
[gate1] tag=ttas_none lock=ttas mode=none cs_us=20 burst_us=0 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=163794 == total_ops; measure_ops=139847)
  throughput: lock_ops/s=46611.0  bg_ops/s=199358.8  avg_bg_cpu=5.05%  avg_lock_cpu=96.20%
  wait_ns:    p50=21162  p99=249973
  cpu0_hold:  wall_p50=19.74us wall_p99=42.35us | cpu_p50=19.73us cpu_p99=42.29us | stolen_mean=0.04us
  cpu0_csw:   L0 vol=0 invol=10
[calibration] CPU 0 iters_per_us=660.779 (cs_us=20 -> 13216 iters, non_cs_us=20 -> 13216 iters)
[gate1] tag=mutex_none lock=mutex mode=none cs_us=20 burst_us=0 warmup_ms=500 elapsed=3.001s
  integrity: PASS (shared_counter=85960 == total_ops; measure_ops=74755)
  throughput: lock_ops/s=24914.1  bg_ops/s=2278588.9  avg_bg_cpu=57.10%  avg_lock_cpu=39.75%
  wait_ns:    p50=107732  p99=371621
  cpu0_hold:  wall_p50=20.00us wall_p99=27.22us | cpu_p50=19.92us cpu_p99=27.15us | stolen_mean=0.13us
  cpu0_csw:   L0 vol=18573 invol=0
[calibration] CPU 0 iters_per_us=660.706 (cs_us=20 -> 13214 iters, non_cs_us=20 -> 13214 iters)
[gate1] tag=adaptive_none lock=adaptive mode=none cs_us=20 burst_us=0 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=87538 == total_ops; measure_ops=76279)
  throughput: lock_ops/s=25424.5  bg_ops/s=2224437.4  avg_bg_cpu=55.69%  avg_lock_cpu=41.55%
  wait_ns:    p50=107101  p99=385177
  cpu0_hold:  wall_p50=20.00us wall_p99=27.16us | cpu_p50=19.92us cpu_p99=27.02us | stolen_mean=0.12us
  cpu0_csw:   L0 vol=18150 invol=0
[calibration] CPU 0 iters_per_us=660.159 (cs_us=20 -> 13203 iters, non_cs_us=20 -> 13203 iters)
[gate1] tag=ttas_fifo200 lock=ttas mode=fifo99 cs_us=20 burst_us=200 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=153626 == total_ops; measure_ops=130692)
  throughput: lock_ops/s=43559.2  bg_ops/s=199099.4  avg_bg_cpu=5.05%  avg_lock_cpu=92.40%
  wait_ns:    p50=21182  p99=344527
  cpu0_hold:  wall_p50=19.81us wall_p99=239.83us | cpu_p50=19.80us cpu_p99=44.59us | stolen_mean=3.53us
  cpu0_csw:   L0 vol=0 invol=2215 | fifo99 bursts=2214 avg_burst=195.90us
[calibration] CPU 0 iters_per_us=658.907 (cs_us=20 -> 13178 iters, non_cs_us=20 -> 13178 iters)
[gate1] tag=mutex_fifo200 lock=mutex mode=fifo99 cs_us=20 burst_us=200 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=86030 == total_ops; measure_ops=74612)
  throughput: lock_ops/s=24868.4  bg_ops/s=2306248.6  avg_bg_cpu=57.97%  avg_lock_cpu=38.22%
  wait_ns:    p50=107070  p99=410587
  cpu0_hold:  wall_p50=19.95us wall_p99=34.30us | cpu_p50=19.87us cpu_p99=35.33us | stolen_mean=1.11us
  cpu0_csw:   L0 vol=16465 invol=212 | fifo99 bursts=2761 avg_burst=197.22us
[calibration] CPU 0 iters_per_us=659.970 (cs_us=20 -> 13199 iters, non_cs_us=20 -> 13199 iters)
[gate1] tag=adaptive_fifo200 lock=adaptive mode=fifo99 cs_us=20 burst_us=200 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=87276 == total_ops; measure_ops=75867)
  throughput: lock_ops/s=25287.2  bg_ops/s=2257118.0  avg_bg_cpu=56.61%  avg_lock_cpu=39.80%
  wait_ns:    p50=106679  p99=472427
  cpu0_hold:  wall_p50=19.98us wall_p99=43.45us | cpu_p50=19.90us cpu_p99=39.02us | stolen_mean=1.40us
  cpu0_csw:   L0 vol=16146 invol=272 | fifo99 bursts=2747 avg_burst=197.06us
[calibration] CPU 0 iters_per_us=659.731 (cs_us=20 -> 13195 iters, non_cs_us=20 -> 13195 iters)
[gate1] tag=ttas_fifo400 lock=ttas mode=fifo99 cs_us=20 burst_us=400 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=147348 == total_ops; measure_ops=125363)
  throughput: lock_ops/s=41784.4  bg_ops/s=197970.5  avg_bg_cpu=5.02%  avg_lock_cpu=88.48%
  wait_ns:    p50=21111  p99=516593
  cpu0_hold:  wall_p50=19.80us wall_p99=441.50us | cpu_p50=19.79us cpu_p99=48.87us | stolen_mean=9.57us
  cpu0_csw:   L0 vol=0 invol=2325 | fifo99 bursts=2321 avg_burst=390.73us

=== [4/4] Verifying Gate 1 Pass Criteria ===
  [PASS] All 9 Gate 1 runs completed (shared_counter assert passed on all)
  [PASS] CSV 3 (ttas_none_cs5_samples.csv) valid: rows=47880 (<= 50000)
  [PASS] CSV 3 (mutex_none_cs5_samples.csv) valid: rows=43043 (<= 50000)
  [PASS] CSV 3 (ttas_none_samples.csv) valid: rows=46616 (<= 50000)
  [PASS] CSV 3 (mutex_none_samples.csv) valid: rows=37378 (<= 50000)
  [PASS] CSV 3 (adaptive_none_samples.csv) valid: rows=38140 (<= 50000)
  [PASS] CSV 3 (ttas_fifo200_samples.csv) valid: rows=43564 (<= 50000)
  [PASS] CSV 3 (mutex_fifo200_samples.csv) valid: rows=37306 (<= 50000)
  [PASS] CSV 3 (adaptive_fifo200_samples.csv) valid: rows=37934 (<= 50000)
  [PASS] CSV 3 (ttas_fifo400_samples.csv) valid: rows=41788 (<= 50000)
  [PASS] CPU 0 cpu_hold_p50 stays near cs_us=20.0us: none=19.73us, burst200=19.80us, burst400=19.79us
  [PASS] CPU 0 wall_hold_p99 expands with burst_us: none=42.4us -> burst200=239.8us -> burst400=441.5us
  [PASS] CPU 0 stolen_mean grows with burst_us: none=0.04us -> burst200=3.53us -> burst400=9.57us
  [FAIL] ttas starves B1..B3 under fifo99: avg_bg_cpu=5.05% (bg_ops/s=199099.4)
  [PASS] mutex recovers B1..B3 under fifo99: avg_bg_cpu=57.97% (bg_ops/s=2306248.6)
  [PASS] At burst=0, mutex degrades lock wait P99 vs ttas: cs5(ttas=6.01us, mutex=81.62us), cs20(ttas=249.97us, mutex=371.62us)

GATE 1 VERIFICATION FAILED (1 check(s) failed).
- *(VM 안에 `Makefile`과 `src/`를 넣고 직접 빌드까지 같이 돌릴 경우에만 `sudo bash scripts/verify_gate1.sh`)*

### 이 스크립트가 자동으로 수행하는 4단계
1. `[1/4]` `--skip-build` 시 주입된 `./bench` 실행 가능 여부 확인 (기본 모드에서는 `make clean && make gate1`)
2. `[2/4]` `./bench --calibrate-cpark` 실행
3. `[3/4]` 총 9개 시나리오 실행 (각 3초):
   - 간섭 없음(`none`): `ttas(cs=5)`, `mutex(cs=5)`, `ttas(cs=20)`, `mutex(cs=20)`, `adaptive(cs=20)`
   - 간섭 20%(`fifo99, burst=200us`): `ttas`, `mutex`, `adaptive`
   - 간섭 40%(`fifo99, burst=400us`): `ttas`
4. `[4/4]` Python 자동 채점기 실행 — 아래 4대 핵심 조건을 모두 검사합니다:
   - **검사 1**: 9개 실험 모두 `shared_counter` 무결성 통과 + CSV 3 (`<tag>_samples.csv`) 9개 파일 모두 존재 & 50,000행 이하
   - **검사 2**: CPU 0의 `cpu_hold_p50`는 `20µs` 근처로 일정하게 유지되면서, `wall_hold_p99`와 `stolen_mean`은 `none → burst200 → burst400` 순으로 단조 증가
   - **검사 3**: `fifo200`에서 `ttas`는 `B1..B3`를 기아(`avg_bg_cpu < 1.0%`)로 만드는 반면, `mutex`는 `B1..B3`를 회복(`avg_bg_cpu > 5.0%` & 처리량 10배 이상)
   - **검사 4**: 간섭이 없는 `burst=0` 조건에서는 `mutex`의 락 대기 `P99` 지연시간이 `ttas`보다 악화됨 (즉, "무조건 mutex가 좋은 게 아니다 — 그래서 적응형 락이 필요하다!"는 실험 동기를 검증)

### 최종 목표 출력
맨 마지막 줄에 아래 문구가 떠야 합니다:
```text
GATE 1 VERIFICATION PASSED (ALL CHECKS GREEN)!
```

---

## Step D. 생성된 3종 CSV 파일 눈으로 확인하기

자동 검증을 통과했다면, `results/gate1/` 폴더에 실제로 어떤 데이터 파일들이 생성되었는지 확인해 보세요:

```bash
ls -lh results/gate1/
```
합계 12M
-rw-r--r-- 1 root root 1.3M 12월  2 03:33 adaptive_fifo200_samples.csv
-rw-r--r-- 1 root root 1.3M 12월  2 03:33 adaptive_none_samples.csv
-rw-r--r-- 1 root root 1.3M 12월  2 03:33 mutex_fifo200_samples.csv
-rw-r--r-- 1 root root 1.3M 12월  2 03:32 mutex_none_cs5_samples.csv
-rw-r--r-- 1 root root 1.3M 12월  2 03:33 mutex_none_samples.csv
-rw-r--r-- 1 root root 3.9K 12월  2 03:33 per_core.csv
-rw-r--r-- 1 root root 1.3K 12월  2 03:33 summary.csv
-rw-r--r-- 1 root root 1.4M 12월  2 03:33 ttas_fifo200_samples.csv
-rw-r--r-- 1 root root 1.4M 12월  2 03:33 ttas_fifo400_samples.csv
-rw-r--r-- 1 root root 1.3M 12월  2 03:32 ttas_none_cs5_samples.csv
-rw-r--r-- 1 root root 1.5M 12월  2 03:32 ttas_none_samples.csv

1. **CSV 1 (`summary.csv`)** — 전체 9개 실행의 핵심 지표 요약표:
   ```bash
   column -t -s, results/gate1/summary.csv | less -S
   ```
   *(빠져나오려면 키보드 `q`)*
2. **CSV 2 (`per_core.csv`)** — 코어 0~3별 상세 수치(자발적/비자발적 문맥 전환 `vol_csw`, `invol_csw` 확인 가능!):
   ```bash
   head -n 15 results/gate1/per_core.csv | column -t -s,
   ```
3. **CSV 3 (`<tag>_samples.csv`)** — CDF 및 MGF 분산 그래프용 원시 이벤트 서브샘플:
   ```bash
   head -n 10 results/gate1/ttas_fifo200_samples.csv
   wc -l results/gate1/*_samples.csv
   ```

---

## ✅ 4단계 완료 체크포인트

- [ ] `sudo ./bench --calibrate-cpark`의 `cpark_us median` 값을 확인하고 메모했는가?
- [ ] `sudo bash scripts/verify_gate1.sh --skip-build` 마지막에 **`GATE 1 VERIFICATION PASSED (ALL CHECKS GREEN)!`** 이 출력되었는가? *(방식 B로 소스까지 넣은 경우엔 `--skip-build` 생략 가능)*
- [ ] `results/gate1/summary.csv`, `per_core.csv`, `*_samples.csv` 파일들이 정상 생성되었는가?

만약 어느 하나라도 `[FAIL]`이 떴거나, 모두 통과해서 다음 단계(Gate 2) 준비 정보를 뽑고 싶다면 **[05-troubleshooting-and-gate2-prep.md](./05-troubleshooting-and-gate2-prep.md)** 로 이동하세요!

 • C_park 실측: median = 17.74 µs (p99 = 50.87 µs) → VMware 정상 범위(3~20 µs) 안입니다! Hyper-V/WSL2 끌 필요 전혀 없습니다. Gate 2 기준값은 --cpark_us 18 로 잡으면 됩니다.
    • 고정 반복 캘리브레이션 & 선점 팽창:
    • cpu_hold_p50: 19.73 µs → 19.80 µs → 19.79 µs (오차 0.1 µs 미만으로 완벽 고정!)
    • wall_hold_p99: 42.4 µs → 239.8 µs (+200µs) → 441.5 µs (+400µs)
    • stolen_mean: 0.04 µs → 3.53 µs → 9.57 µs
  • 실험 동기 검증:
      • burst=0, cs=5µs에서 mutex P99(81.62 µs)가 ttas(6.01 µs)보다 13.6배 악화
      • fifo200에서 mutex가 B1..B3 CPU를 57.97% (230만 ops/s) 까지 완벽 회복

      === [1/4] Skipping build (--skip-build); verifying injected ./bench ===

=== [2/4] Running --calibrate-cpark ===
[calibrate-cpark] rounds=50000 (CPU 0 <-> CPU 1, SCHED_FIFO 10)
[calibrate-cpark] futex_rtt_us: median=35.637 mean=43.296 p99=111.559
[calibrate-cpark] cpark_us (one-way = rtt/2): median=17.819 mean=21.648 p99=55.779

=== [3/4] Running Gate 1 verification matrix (Mode none & Mode A fifo99, warmup=500ms) ===
[calibration] CPU 0 iters_per_us=661.315 (cs_us=5 -> 3307 iters, non_cs_us=20 -> 13226 iters)
[gate1] tag=ttas_none_cs5 lock=ttas mode=none cs_us=5 burst_us=0 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=532731 == total_ops; measure_ops=456731)
  throughput: lock_ops/s=152229.1  bg_ops/s=0.0  avg_bg_cpu=0.00%  avg_lock_cpu=100.00%
  wait_ns:    p50=30  p99=5761
  cpu0_hold:  wall_p50=5.25us wall_p99=6.02us | cpu_p50=5.25us cpu_p99=5.89us | stolen_mean=0.01us
  cpu0_csw:   L0 vol=0 invol=0
[calibration] CPU 0 iters_per_us=661.931 (cs_us=5 -> 3310 iters, non_cs_us=20 -> 13239 iters)
[gate1] tag=mutex_none_cs5 lock=mutex mode=none cs_us=5 burst_us=0 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=329181 == total_ops; measure_ops=301493)
  throughput: lock_ops/s=100485.2  bg_ops/s=287306.7  avg_bg_cpu=6.01%  avg_lock_cpu=89.61%
  wait_ns:    p50=30  p99=80421
  cpu0_hold:  wall_p50=5.44us wall_p99=6.32us | cpu_p50=5.35us cpu_p99=5.94us | stolen_mean=0.07us
  cpu0_csw:   L0 vol=27649 invol=0
[calibration] CPU 0 iters_per_us=661.154 (cs_us=20 -> 13223 iters, non_cs_us=20 -> 13223 iters)
[gate1] tag=ttas_none lock=ttas mode=none cs_us=20 burst_us=0 warmup_ms=500 elapsed=3.001s
  integrity: PASS (shared_counter=166317 == total_ops; measure_ops=142502)
  throughput: lock_ops/s=47491.2  bg_ops/s=0.0  avg_bg_cpu=0.00%  avg_lock_cpu=100.00%
  wait_ns:    p50=21330  p99=255891
  cpu0_hold:  wall_p50=19.83us wall_p99=42.22us | cpu_p50=19.82us cpu_p99=42.32us | stolen_mean=0.03us
  cpu0_csw:   L0 vol=0 invol=1
[calibration] CPU 0 iters_per_us=660.357 (cs_us=20 -> 13207 iters, non_cs_us=20 -> 13207 iters)
[gate1] tag=mutex_none lock=mutex mode=none cs_us=20 burst_us=0 warmup_ms=500 elapsed=3.001s
  integrity: PASS (shared_counter=86357 == total_ops; measure_ops=75024)
  throughput: lock_ops/s=25002.9  bg_ops/s=2276626.0  avg_bg_cpu=57.02%  avg_lock_cpu=39.93%
  wait_ns:    p50=107922  p99=368227
  cpu0_hold:  wall_p50=19.99us wall_p99=26.87us | cpu_p50=19.91us cpu_p99=26.80us | stolen_mean=0.14us
  cpu0_csw:   L0 vol=18496 invol=0
[calibration] CPU 0 iters_per_us=661.714 (cs_us=20 -> 13234 iters, non_cs_us=20 -> 13234 iters)
[gate1] tag=adaptive_none lock=adaptive mode=none cs_us=20 burst_us=0 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=86953 == total_ops; measure_ops=75595)
  throughput: lock_ops/s=25194.3  bg_ops/s=2224657.6  avg_bg_cpu=55.73%  avg_lock_cpu=41.37%
  wait_ns:    p50=108083  p99=384658
  cpu0_hold:  wall_p50=20.04us wall_p99=27.18us | cpu_p50=19.95us cpu_p99=27.06us | stolen_mean=0.13us
  cpu0_csw:   L0 vol=18206 invol=0
[calibration] CPU 0 iters_per_us=661.398 (cs_us=20 -> 13228 iters, non_cs_us=20 -> 13228 iters)
[gate1] tag=ttas_fifo200 lock=ttas mode=fifo99 cs_us=20 burst_us=200 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=159827 == total_ops; measure_ops=136885)
  throughput: lock_ops/s=45623.3  bg_ops/s=0.0  avg_bg_cpu=0.00%  avg_lock_cpu=96.22%
  wait_ns:    p50=21170  p99=365116
  cpu0_hold:  wall_p50=19.84us wall_p99=245.37us | cpu_p50=19.83us cpu_p99=50.02us | stolen_mean=3.92us
  cpu0_csw:   L0 vol=0 invol=2199 | fifo99 bursts=2198 avg_burst=196.39us
[calibration] CPU 0 iters_per_us=660.146 (cs_us=20 -> 13203 iters, non_cs_us=20 -> 13203 iters)
[gate1] tag=mutex_fifo200 lock=mutex mode=fifo99 cs_us=20 burst_us=200 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=85506 == total_ops; measure_ops=74195)
  throughput: lock_ops/s=24730.7  bg_ops/s=2299443.3  avg_bg_cpu=57.87%  avg_lock_cpu=38.26%
  wait_ns:    p50=107702  p99=423135
  cpu0_hold:  wall_p50=19.99us wall_p99=32.97us | cpu_p50=19.90us cpu_p99=33.09us | stolen_mean=1.00us
  cpu0_csw:   L0 vol=16345 invol=231 | fifo99 bursts=2759 avg_burst=197.34us
[calibration] CPU 0 iters_per_us=659.831 (cs_us=20 -> 13197 iters, non_cs_us=20 -> 13197 iters)
[gate1] tag=adaptive_fifo200 lock=adaptive mode=fifo99 cs_us=20 burst_us=200 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=86472 == total_ops; measure_ops=75086)
  throughput: lock_ops/s=25024.5  bg_ops/s=2254257.3  avg_bg_cpu=56.71%  avg_lock_cpu=39.69%
  wait_ns:    p50=107372  p99=472578
  cpu0_hold:  wall_p50=19.99us wall_p99=47.67us | cpu_p50=19.90us cpu_p99=39.30us | stolen_mean=1.64us
  cpu0_csw:   L0 vol=15990 invol=301 | fifo99 bursts=2744 avg_burst=196.71us
[calibration] CPU 0 iters_per_us=660.070 (cs_us=20 -> 13201 iters, non_cs_us=20 -> 13201 iters)
[gate1] tag=ttas_fifo400 lock=ttas mode=fifo99 cs_us=20 burst_us=400 warmup_ms=500 elapsed=3.000s
  integrity: PASS (shared_counter=152952 == total_ops; measure_ops=131362)
  throughput: lock_ops/s=43783.1  bg_ops/s=0.0  avg_bg_cpu=0.00%  avg_lock_cpu=92.27%
  wait_ns:    p50=21080  p99=527761
  cpu0_hold:  wall_p50=19.80us wall_p99=449.08us | cpu_p50=19.79us cpu_p99=52.55us | stolen_mean=9.42us
  cpu0_csw:   L0 vol=0 invol=2320 | fifo99 bursts=2320 avg_burst=390.31us

=== [4/4] Verifying Gate 1 Pass Criteria ===
  [PASS] All 9 Gate 1 runs completed (shared_counter assert passed on all)
  [PASS] CSV 3 (ttas_none_cs5_samples.csv) valid: rows=45674 (<= 50000)
  [PASS] CSV 3 (mutex_none_cs5_samples.csv) valid: rows=43071 (<= 50000)
  [PASS] CSV 3 (ttas_none_samples.csv) valid: rows=47501 (<= 50000)
  [PASS] CSV 3 (mutex_none_samples.csv) valid: rows=37512 (<= 50000)
  [PASS] CSV 3 (adaptive_none_samples.csv) valid: rows=37798 (<= 50000)
  [PASS] CSV 3 (ttas_fifo200_samples.csv) valid: rows=45629 (<= 50000)
  [PASS] CSV 3 (mutex_fifo200_samples.csv) valid: rows=37098 (<= 50000)
  [PASS] CSV 3 (adaptive_fifo200_samples.csv) valid: rows=37543 (<= 50000)
  [PASS] CSV 3 (ttas_fifo400_samples.csv) valid: rows=43788 (<= 50000)
  [PASS] CPU 0 cpu_hold_p50 stays near cs_us=20.0us: none=19.82us, burst200=19.83us, burst400=19.79us
  [PASS] CPU 0 wall_hold_p99 expands with burst_us: none=42.2us -> burst200=245.4us -> burst400=449.1us
  [PASS] CPU 0 stolen_mean grows with burst_us: none=0.03us -> burst200=3.92us -> burst400=9.42us
  [PASS] ttas starves B1..B3 under fifo99: avg_bg_cpu=0.00% (bg_ops/s=0.0)
  [PASS] mutex recovers B1..B3 under fifo99: avg_bg_cpu=57.87% (bg_ops/s=2299443.3)
  [PASS] At burst=0, mutex degrades lock wait P99 vs ttas: cs5(ttas=5.76us, mutex=80.42us), cs20(ttas=255.89us, mutex=368.23us)

GATE 1 VERIFICATION PASSED (ALL CHECKS GREEN)!