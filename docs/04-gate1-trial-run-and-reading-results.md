# 04. Gate 1 시험 구동 & 출력 결과 해석 가이드

이제 직접 프로그램을 돌려보고, 출력되는 숫자들이 **"물리적·시스템적으로 무슨 의미인지"** 읽는 법을 배웁니다.  
시험 구동은 **A → B → C** 3단계로 작고 안전하게 시작합니다.

> **실행 전 10초 점검**:
> 1. Windows 호스트에서 무거운 작업(영상 재생, 게임, 대용량 빌드 등)을 잠깐 멈춰두세요.
> 2. 재부팅을 했었다면 `sched_rt_runtime_us`가 `-1`인지 한 번 더 확인하세요:
>    ```bash
>    cat /proc/sys/kernel/sched_rt_runtime_us
>    # -1이 아니라면: sudo sysctl -w kernel.sched_rt_runtime_us=-1
>    ```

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

### 2) CPU 0에 20% 간섭 주입 (`ttas`, `fifo99`, 주기 1000µs 중 200µs 선점, 3초)
```bash
sudo ./bench --lock ttas --cs_us 20 --non_cs_us 20 --duration 3 \
    --mode fifo99 --fifo_period_us 1000 --fifo_burst_us 200 \
    --out_dir results/trial --tag trial_ttas_fifo200
```

### 3) 같은 조건에서 `mutex`로 비교 (`mutex`, `fifo99`, 3초)
```bash
sudo ./bench --lock mutex --cs_us 20 --non_cs_us 20 --duration 3 \
    --mode fifo99 --fifo_period_us 1000 --fifo_burst_us 200 \
    --out_dir results/trial --tag trial_mutex_fifo200
```

### 출력 한 줄씩 해석하는 법 (★ 핵심 교육 ★)
실행하면 아래와 비슷한 로그가 출력됩니다. 각 줄에서 **무엇을 확인해야 하는지** 익혀두세요:

```text
[calibration] CPU 0 iters_per_us=XXXX.XXX (cs_us=20 -> NNNNN iters, non_cs_us=20 -> NNNNN iters)
[gate1] tag=trial_ttas_fifo200 lock=ttas mode=fifo99 cs_us=20 burst_us=200 elapsed=3.000s
  integrity: PASS (shared_counter=... == sum_ops)
  throughput: lock_ops/s=...  bg_ops/s=...  avg_bg_cpu=0.00%  avg_lock_cpu=95.xx%
  wait_ns:    p50=...  p99=...
  cpu0_hold:  wall_p50=20.xxus wall_p99=22x.xxus | cpu_p50=20.xxus cpu_p99=2x.xxus | stolen_mean=...us
  cpu0_csw:   L0 vol=... invol=... | fifo99 bursts=3000 avg_burst=200.xxus
```

1. **`integrity: PASS (shared_counter == sum_ops)`**:
   - 락이 깨지지 않고 정확하게 상호 배제(mutual exclusion)를 지켰다는 증거입니다. 불일치하면 프로그램이 즉시 `FATAL`로 중단됩니다.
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
- [ ] `sudo bash scripts/verify_gate1.sh` 마지막에 **`GATE 1 VERIFICATION PASSED (ALL CHECKS GREEN)!`** 이 출력되었는가?
- [ ] `results/gate1/summary.csv`, `per_core.csv`, `*_samples.csv` 파일들이 정상 생성되었는가?

만약 어느 하나라도 `[FAIL]`이 떴거나, 모두 통과해서 다음 단계(Gate 2) 준비 정보를 뽑고 싶다면 **[05-troubleshooting-and-gate2-prep.md](./05-troubleshooting-and-gate2-prep.md)** 로 이동하세요!
