#!/usr/bin/env bash
set -euo pipefail

# Automated Gate 1 (Phase 1) Verification Script for Ubuntu 24.04 VM (6 vCPUs)
# Usage:
#   sudo bash scripts/verify_gate1.sh              # clean build + verify
#   sudo bash scripts/verify_gate1.sh --skip-build # use pre-built injected ./bench binary
# `--skip-build` 옵션으로 주입된 `bench`를 지우지 않고 바로 검증 가능! 

SKIP_BUILD="${SKIP_BUILD:-0}"
for arg in "$@"; do
    case "$arg" in
        --skip-build) SKIP_BUILD=1 ;;
        *)
            echo "ERROR: Unknown argument '$arg' (supported: --skip-build)"
            exit 1
            ;;
    esac
done

if [[ "${EUID}" -ne 0 ]]; then
    echo "ERROR: Please run as root (sudo bash scripts/verify_gate1.sh [--skip-build]) for SCHED_FIFO / SCHED_IDLE."
    exit 1
fi

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT_DIR}"

OUT_DIR="results/gate1"
rm -rf "${OUT_DIR}"
mkdir -p "${OUT_DIR}"

if [[ "${SKIP_BUILD}" -eq 1 ]]; then
    echo "=== [1/4] Skipping build (--skip-build); verifying injected ./bench ==="
    if [[ ! -x ./bench ]]; then
        echo "ERROR: ./bench not found or not executable in ${ROOT_DIR}"
        exit 1
    fi
else
    echo "=== [1/4] Building Gate 1 binary ==="
    make clean && make gate1
fi

echo ""
echo "=== [2/4] Running --calibrate-cpark ==="
./bench --calibrate-cpark

echo ""
echo "=== [3/4] Running Gate 1 verification matrix (Mode none & Mode A fifo99, warmup=500ms) ==="
WARMUP_MS=500
DUR=3
CS_US=20
NON_CS_US=20
PERIOD_US=1000

# Zero-interference baseline (burst=0) at short CS (5us) & standard CS (20us)
./bench --lock ttas     --cs_us 5        --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --mode none --out_dir "${OUT_DIR}" --tag ttas_none_cs5
./bench --lock mutex    --cs_us 5        --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --mode none --out_dir "${OUT_DIR}" --tag mutex_none_cs5
./bench --lock ttas     --cs_us ${CS_US} --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --mode none --out_dir "${OUT_DIR}" --tag ttas_none
./bench --lock mutex    --cs_us ${CS_US} --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --mode none --out_dir "${OUT_DIR}" --tag mutex_none
./bench --lock adaptive --cs_us ${CS_US} --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --mode none --out_dir "${OUT_DIR}" --tag adaptive_none

# Mode A (SCHED_FIFO 99) burst=200us (20% CPU 0 preemption)
./bench --lock ttas     --cs_us ${CS_US} --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --mode fifo99 --fifo_period_us ${PERIOD_US} --fifo_burst_us 200 --out_dir "${OUT_DIR}" --tag ttas_fifo200
./bench --lock mutex    --cs_us ${CS_US} --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --mode fifo99 --fifo_period_us ${PERIOD_US} --fifo_burst_us 200 --out_dir "${OUT_DIR}" --tag mutex_fifo200
./bench --lock adaptive --cs_us ${CS_US} --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --mode fifo99 --fifo_period_us ${PERIOD_US} --fifo_burst_us 200 --out_dir "${OUT_DIR}" --tag adaptive_fifo200

# Mode A (SCHED_FIFO 99) burst=400us (40% CPU 0 preemption) to verify stolen_ns & wall_hold scaling
./bench --lock ttas     --cs_us ${CS_US} --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --mode fifo99 --fifo_period_us ${PERIOD_US} --fifo_burst_us 400 --out_dir "${OUT_DIR}" --tag ttas_fifo400

echo ""
echo "=== [4/4] Verifying Gate 1 Pass Criteria ==="
python3 - "${OUT_DIR}" "${CS_US}" <<'PYEOF'
import csv
import os
import sys

out_dir = sys.argv[1]
cs_us = float(sys.argv[2])

summary_path = os.path.join(out_dir, "summary.csv")
per_core_path = os.path.join(out_dir, "per_core.csv")

with open(summary_path, newline="") as f:
    summary = {row["tag"]: row for row in csv.DictReader(f)}

with open(per_core_path, newline="") as f:
    per_core_rows = list(csv.DictReader(f))

core0 = {row["tag"]: row for row in per_core_rows if int(row["core"]) == 0}

failures = []

def check(cond, msg):
    status = "PASS" if cond else "FAIL"
    print(f"  [{status}] {msg}")
    if not cond:
        failures.append(msg)

# 1) All 9 tags present + CSV 3 sample files exist and <= 50,000 rows
expected_tags = [
    "ttas_none_cs5", "mutex_none_cs5",
    "ttas_none", "mutex_none", "adaptive_none",
    "ttas_fifo200", "mutex_fifo200", "adaptive_fifo200", "ttas_fifo400"
]
check(all(t in summary for t in expected_tags), "All 9 Gate 1 runs completed (shared_counter assert passed on all)")

for t in expected_tags:
    sp = os.path.join(out_dir, f"{t}_samples.csv")
    exists = os.path.isfile(sp)
    rows = sum(1 for _ in open(sp)) - 1 if exists else -1
    check(exists and 0 < rows <= 50000, f"CSV 3 ({t}_samples.csv) valid: rows={rows} (<= 50000)")

# 2) CPU hold stays constant near cs_us while wall hold & stolen time expand with burst_us
c0_cpu_none = float(core0["ttas_none"]["cpu_hold_p50_ns"]) / 1000.0
c0_cpu_200 = float(core0["ttas_fifo200"]["cpu_hold_p50_ns"]) / 1000.0
c0_cpu_400 = float(core0["ttas_fifo400"]["cpu_hold_p50_ns"]) / 1000.0
c0_wall99_none = float(summary["ttas_none"]["cpu0_wall_p99_ns"]) / 1000.0
c0_wall99_200 = float(summary["ttas_fifo200"]["cpu0_wall_p99_ns"]) / 1000.0
c0_wall99_400 = float(summary["ttas_fifo400"]["cpu0_wall_p99_ns"]) / 1000.0
stolen_none = float(summary["ttas_none"]["cpu0_stolen_mean_ns"]) / 1000.0
stolen_200 = float(summary["ttas_fifo200"]["cpu0_stolen_mean_ns"]) / 1000.0
stolen_400 = float(summary["ttas_fifo400"]["cpu0_stolen_mean_ns"]) / 1000.0

check(
    abs(c0_cpu_none - cs_us) < cs_us * 0.45 and
    abs(c0_cpu_200 - cs_us) < cs_us * 0.45 and
    abs(c0_cpu_400 - cs_us) < cs_us * 0.45,
    f"CPU 0 cpu_hold_p50 stays near cs_us={cs_us}us: none={c0_cpu_none:.2f}us, burst200={c0_cpu_200:.2f}us, burst400={c0_cpu_400:.2f}us"
)
check(
    c0_wall99_400 > c0_wall99_200 > c0_wall99_none + 50.0,
    f"CPU 0 wall_hold_p99 expands with burst_us: none={c0_wall99_none:.1f}us -> burst200={c0_wall99_200:.1f}us -> burst400={c0_wall99_400:.1f}us"
)
check(
    stolen_400 > stolen_200 > stolen_none,
    f"CPU 0 stolen_mean grows with burst_us: none={stolen_none:.2f}us -> burst200={stolen_200:.2f}us -> burst400={stolen_400:.2f}us"
)

# 3) ttas starves B1..B3 while mutex recovers B1..B3 throughput
ttas_bg_cpu = float(summary["ttas_fifo200"]["avg_bg_cpu_pct"])
mutex_bg_cpu = float(summary["mutex_fifo200"]["avg_bg_cpu_pct"])
ttas_bg_ops = float(summary["ttas_fifo200"]["total_bg_ops_s"])
mutex_bg_ops = float(summary["mutex_fifo200"]["total_bg_ops_s"])

check(
    ttas_bg_cpu < 1.0,
    f"ttas starves B1..B3 under fifo99: avg_bg_cpu={ttas_bg_cpu:.2f}% (bg_ops/s={ttas_bg_ops:.1f})"
)
check(
    mutex_bg_cpu > 5.0 and mutex_bg_ops > ttas_bg_ops * 10.0 + 1000.0,
    f"mutex recovers B1..B3 under fifo99: avg_bg_cpu={mutex_bg_cpu:.2f}% (bg_ops/s={mutex_bg_ops:.1f})"
)

# 4) At burst=0 (mode=none, short CS=5us), mutex degrades 0-IRQ lock wait P99 compared to ttas
ttas_p99_cs5 = float(summary["ttas_none_cs5"]["p99_wait_ns"]) / 1000.0
mutex_p99_cs5 = float(summary["mutex_none_cs5"]["p99_wait_ns"]) / 1000.0
ttas_p99_cs20 = float(summary["ttas_none"]["p99_wait_ns"]) / 1000.0
mutex_p99_cs20 = float(summary["mutex_none"]["p99_wait_ns"]) / 1000.0
check(
    mutex_p99_cs5 > ttas_p99_cs5 or mutex_p99_cs20 > ttas_p99_cs20,
    f"At burst=0, mutex degrades lock wait P99 vs ttas: "
    f"cs5(ttas={ttas_p99_cs5:.2f}us, mutex={mutex_p99_cs5:.2f}us), "
    f"cs20(ttas={ttas_p99_cs20:.2f}us, mutex={mutex_p99_cs20:.2f}us)"
)

print("")
if failures:
    print(f"GATE 1 VERIFICATION FAILED ({len(failures)} check(s) failed).")
    sys.exit(1)
else:
    print("GATE 1 VERIFICATION PASSED (ALL CHECKS GREEN)!")
PYEOF
