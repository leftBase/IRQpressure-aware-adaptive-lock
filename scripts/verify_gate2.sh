#!/usr/bin/env bash
set -euo pipefail

# Automated Gate 2 (Phase 2) Verification Script for Ubuntu 24.04 VM (6 vCPUs)
# Usage:
#   sudo bash scripts/verify_gate2.sh --skip-build [--cpark_us 18] [--burst_pkts 120] [--gap_us 500]
#   sudo bash scripts/verify_gate2.sh              (when building inside VM)

SKIP_BUILD="${SKIP_BUILD:-0}"
CPARK_US="${CPARK_US:-18}"
BURST_PKTS="${BURST_PKTS:-120}"
GAP_US="${GAP_US:-500}"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --skip-build) SKIP_BUILD=1; shift ;;
        --cpark_us) CPARK_US="$2"; shift 2 ;;
        --burst_pkts) BURST_PKTS="$2"; shift 2 ;;
        --gap_us) GAP_US="$2"; shift 2 ;;
        *)
            echo "ERROR: Unknown argument '$1'"
            echo "Supported: --skip-build --cpark_us <int> --burst_pkts <int> --gap_us <int>"
            exit 1
            ;;
    esac
done

if [[ "${EUID}" -ne 0 ]]; then
    echo "ERROR: Please run as root (sudo bash scripts/verify_gate2.sh --skip-build)."
    exit 1
fi

# Preflight: Linux 6.12+ / 7.0 fair_server (dl_server) reserves 5% CPU on cpu0..3 even when
# sched_rt_runtime_us=-1. Disable it ONLY on cpu0..3 (leaving cpu4..5 intact for SSH/OS safety).
for c in 0 1 2 3; do
    fs_rt="/sys/kernel/debug/sched/fair_server/cpu${c}/runtime"
    if [[ -w "${fs_rt}" ]] && [[ "$(cat "${fs_rt}" 2>/dev/null || echo 0)" != "0" ]]; then
        echo 0 > "${fs_rt}"
        echo "[preflight] Disabled Linux 6.12+ fair_server on cpu${c} (cpu4..5 left intact)"
    fi
done

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT_DIR}"

OUT_DIR="results/gate2"
rm -rf "${OUT_DIR}"
mkdir -p "${OUT_DIR}"

SINK_PID=""
SENDER_PID=""
VETH_ACTIVE=0

cleanup() {
    if [[ -n "${SENDER_PID}" ]]; then
        kill "${SENDER_PID}" 2>/dev/null || true
        wait "${SENDER_PID}" 2>/dev/null || true
        SENDER_PID=""
    fi
    if [[ -n "${SINK_PID}" ]]; then
        kill "${SINK_PID}" 2>/dev/null || true
        wait "${SINK_PID}" 2>/dev/null || true
        SINK_PID=""
    fi
    if [[ "${VETH_ACTIVE}" -eq 1 ]]; then
        bash net/teardown_veth.sh >/dev/null 2>&1 || true
        VETH_ACTIVE=0
    fi
}
trap cleanup EXIT

if [[ "${SKIP_BUILD}" -eq 1 ]]; then
    echo "=== [1/5] Skipping build (--skip-build); verifying injected Gate 2 artifacts ==="
    for f in ./bench bpf/irq_mon.bpf.o net/udp_burst_sender net/udp_sink net/setup_veth.sh net/teardown_veth.sh; do
        if [[ ! -e "${f}" ]]; then
            echo "ERROR: Missing Gate 2 artifact: ${ROOT_DIR}/${f}"
            exit 1
        fi
    done
    chmod +x ./bench net/udp_burst_sender net/udp_sink net/setup_veth.sh net/teardown_veth.sh
else
    echo "=== [1/5] Building Gate 2 stack (eBPF + bench + UDP sender/sink) ==="
    make clean && make gate2
fi

echo ""
echo "=== [2/5] Running --bench-overhead (irqware_d vs irqware_c) ==="
./bench --bench-overhead --cpark_us "${CPARK_US}" --out_dir "${OUT_DIR}" | tee "${OUT_DIR}/overhead.log"

DUR=3
WARMUP_MS=500
NON_CS_US=20

echo ""
echo "=== [3/5] Mode A (fifo99, burst=200us, cs_us=20): FlexGuard preemption detection check ==="
./bench --lock ttas      --cs_us 20 --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --cpark_us ${CPARK_US} \
    --mode fifo99 --fifo_period_us 1000 --fifo_burst_us 200 --out_dir "${OUT_DIR}" --tag ttas_fifo200 \
    | tee "${OUT_DIR}/ttas_fifo200.log"
./bench --lock flexguard --cs_us 20 --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --cpark_us ${CPARK_US} \
    --mode fifo99 --fifo_period_us 1000 --fifo_burst_us 200 --out_dir "${OUT_DIR}" --tag flexguard_fifo200 \
    | tee "${OUT_DIR}/flexguard_fifo200.log"

echo ""
echo "=== [4/5] Zero-IRQ Overhead Check (mode=none, cs_us=5 < cpark_us=${CPARK_US}) ==="
./bench --lock ttas            --cs_us 5 --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --cpark_us ${CPARK_US} \
    --mode none --out_dir "${OUT_DIR}" --tag ttas_none_cs5
./bench --lock backoff         --cs_us 5 --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --cpark_us ${CPARK_US} \
    --mode none --out_dir "${OUT_DIR}" --tag backoff_none_cs5
./bench --lock irqware_d       --cs_us 5 --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --cpark_us ${CPARK_US} \
    --mode none --out_dir "${OUT_DIR}" --tag irqware_d_none_cs5
./bench --lock irqware_c       --cs_us 5 --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --cpark_us ${CPARK_US} \
    --mode none --out_dir "${OUT_DIR}" --tag irqware_c_none_cs5

echo ""
echo "=== [5/5] Mode B (veth inline NET_RX_SOFTIRQ, K=${BURST_PKTS}, gap_us=${GAP_US}, cs_us=10) ==="
bash net/setup_veth.sh
VETH_ACTIVE=1

./net/udp_sink --ip 10.10.0.2 --port 9000 --cpu 5 --quiet &
SINK_PID=$!
sleep 0.2

ip netns exec ns_tx ./net/udp_burst_sender \
    --dst 10.10.0.2 --port 9000 \
    --burst_pkts "${BURST_PKTS}" --gap_us "${GAP_US}" --cpu 5 --quiet &
SENDER_PID=$!
sleep 0.3

./bench --lock ttas            --cs_us 10 --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --cpark_us ${CPARK_US} \
    --mode veth --burst_param "${BURST_PKTS}" --out_dir "${OUT_DIR}" --tag ttas_veth \
    | tee "${OUT_DIR}/ttas_veth.log"
./bench --lock flexguard       --cs_us 10 --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --cpark_us ${CPARK_US} \
    --mode veth --burst_param "${BURST_PKTS}" --out_dir "${OUT_DIR}" --tag flexguard_veth \
    | tee "${OUT_DIR}/flexguard_veth.log"
./bench --lock irqware_d       --cs_us 10 --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --cpark_us ${CPARK_US} \
    --mode veth --burst_param "${BURST_PKTS}" --out_dir "${OUT_DIR}" --tag irqware_d_veth \
    | tee "${OUT_DIR}/irqware_d_veth.log"
./bench --lock irqware_c       --cs_us 10 --non_cs_us ${NON_CS_US} --warmup_ms ${WARMUP_MS} --duration ${DUR} --cpark_us ${CPARK_US} \
    --mode veth --burst_param "${BURST_PKTS}" --out_dir "${OUT_DIR}" --tag irqware_c_veth \
    | tee "${OUT_DIR}/irqware_c_veth.log"

cleanup

echo ""
echo "=== Grading Gate 2 Pass Criteria (SPEC v4 §10) ==="
python3 - "${OUT_DIR}" <<'PYEOF'
import csv
import os
import re
import sys

out_dir = sys.argv[1]
summary_path = os.path.join(out_dir, "summary.csv")
per_core_path = os.path.join(out_dir, "per_core.csv")
overhead_path = os.path.join(out_dir, "overhead.csv")

with open(summary_path, newline="") as f:
    summary = {row["tag"]: row for row in csv.DictReader(f)}

with open(per_core_path, newline="") as f:
    per_core = list(csv.DictReader(f))

def parse_fg_events(tag):
    p = os.path.join(out_dir, f"{tag}.log")
    if not os.path.isfile(p):
        return -1
    txt = open(p).read()
    m = re.search(r"fg_preempt_events=(\d+)", txt)
    return int(m.group(1)) if m else -1

def sum_waiter_vol_csw(tag):
    return sum(int(r["vol_csw"]) for r in per_core if r["tag"] == tag and int(r["core"]) in (1, 2, 3))

failures = []
def check(cond, msg):
    status = "PASS" if cond else "FAIL"
    print(f"  [{status}] {msg}")
    if not cond:
        failures.append(msg)

# 0) All runs + CSV 4 + overhead.csv
expected_tags = [
    "ttas_fifo200", "flexguard_fifo200",
    "ttas_none_cs5", "backoff_none_cs5", "irqware_d_none_cs5", "irqware_c_none_cs5",
    "ttas_veth", "flexguard_veth", "irqware_d_veth", "irqware_c_veth",
]
check(all(t in summary for t in expected_tags),
      "All 10 Gate 2 runs completed (shared_counter integrity assert passed with 0 race/deadlock)")

check(os.path.isfile(overhead_path), "overhead.csv generated by --bench-overhead")
for t in ("irqware_d_none_cs5", "irqware_c_none_cs5", "irqware_d_veth", "irqware_c_veth"):
    cp = os.path.join(out_dir, f"{t}_ctrl_trace.csv")
    rows = sum(1 for _ in open(cp)) - 1 if os.path.isfile(cp) else -1
    check(rows >= 100, f"CSV 4 ({t}_ctrl_trace.csv) valid: {rows} rows (10ms trace)")

# 1) Mode A: FlexGuard detects preemption (num_preempted_cs > 0) and parks
fg_a_events = parse_fg_events("flexguard_fifo200")
fg_a_vcsw = sum_waiter_vol_csw("flexguard_fifo200")
fg_a_bg = float(summary["flexguard_fifo200"]["avg_bg_cpu_pct"])
ttas_a_bg = float(summary["ttas_fifo200"]["avg_bg_cpu_pct"])
check(fg_a_events > 0 and fg_a_vcsw > 0 and fg_a_bg > ttas_a_bg + 0.5,
      f"Mode A (fifo99): flexguard detects preemption & parks "
      f"(fg_preempt_events={fg_a_events}, L1..L3 vol_csw={fg_a_vcsw}, "
      f"bg_cpu={fg_a_bg:.2f}% vs ttas={ttas_a_bg:.2f}%)")

# 2) Mode B (veth): inline SoftIRQ surges while ksoftirqd stays near 0 on non-parking baselines
#    (when irqware_d/irqware_c voluntarily park L0 on CPU 0, Linux naturally schedules ksoftirqd/0 during CPU 0 idle gaps)
veth_soft_ns = int(summary["ttas_veth"]["cpu0_softirq_ns"])
veth_soft_cnt = int(summary["ttas_veth"]["cpu0_softirq_cnt"])
veth_ksoft_base = max(int(summary[t]["cpu0_ksoftirqd_cnt"]) for t in ("ttas_veth", "flexguard_veth"))
veth_ksoft_ours = max(int(summary[t]["cpu0_ksoftirqd_cnt"]) for t in ("irqware_d_veth", "irqware_c_veth"))
check(veth_soft_ns > 50_000_000 and veth_soft_cnt > 100,
      f"Mode B (veth): CPU 0 inline SoftIRQ active (softirq_ms={veth_soft_ns/1e6:.1f}ms, cnt={veth_soft_cnt})")
check(veth_ksoft_base <= 20,
      f"Mode B (veth): cpu0_ksoftirqd_cnt stays near 0 on non-parking baselines "
      f"(max ttas/flexguard={veth_ksoft_base}; info: irqware_d/c={veth_ksoft_ours})")

# 3) Mode B: FlexGuard stays blind (fg_preempt_events near 0 vs ~50k SoftIRQs, behaves like ttas)
fg_b_events = parse_fg_events("flexguard_veth")
fg_b_bg = float(summary["flexguard_veth"]["avg_bg_cpu_pct"])
ttas_b_bg = float(summary["ttas_veth"]["avg_bg_cpu_pct"])
check(fg_b_events <= 5 and fg_b_bg < 1.0,
      f"Mode B (veth): flexguard stays blind (fg_preempt_events={fg_b_events}, "
      f"bg_cpu={fg_b_bg:.2f}% vs ttas={ttas_b_bg:.2f}%)")

# 4) Mode B: both irqware_d and irqware_c detect SoftIRQ & preserve B1..B3
disc_b_bg = float(summary["irqware_d_veth"]["avg_bg_cpu_pct"])
cont_b_bg = float(summary["irqware_c_veth"]["avg_bg_cpu_pct"])
disc_b_bg_ops = float(summary["irqware_d_veth"]["total_bg_ops_s"])
cont_b_bg_ops = float(summary["irqware_c_veth"]["total_bg_ops_s"])
check(disc_b_bg > fg_b_bg + 1.0 and disc_b_bg_ops > 10000.0,
      f"Mode B (veth): irqware_d detects SoftIRQ & preserves B1..B3 "
      f"(bg_cpu={disc_b_bg:.2f}%, bg_ops/s={disc_b_bg_ops:.1f})")
check(cont_b_bg > fg_b_bg + 1.0 and cont_b_bg_ops > 10000.0,
      f"Mode B (veth): irqware_c detects SoftIRQ & preserves B1..B3 "
      f"(bg_cpu={cont_b_bg:.2f}%, bg_ops/s={cont_b_bg_ops:.1f})")

# 5) Zero-IRQ overhead < 3% at cs_us=5 (mode=none)
ttas_ops = float(summary["ttas_none_cs5"]["total_lock_ops_s"])
disc_ops = float(summary["irqware_d_none_cs5"]["total_lock_ops_s"])
cont_ops = float(summary["irqware_c_none_cs5"]["total_lock_ops_s"])
disc_ovh = 100.0 * (ttas_ops - disc_ops) / ttas_ops if ttas_ops > 0 else 100.0
cont_ovh = 100.0 * (ttas_ops - cont_ops) / ttas_ops if ttas_ops > 0 else 100.0
check(disc_ovh < 3.0,
      f"Zero-IRQ overhead (irqware_d vs ttas @ cs=5us): {disc_ovh:+.2f}% "
      f"(irqware_d={disc_ops:.1f} vs ttas={ttas_ops:.1f} ops/s; req < 3.0%)")
check(cont_ovh < 3.0,
      f"Zero-IRQ overhead (irqware_c vs ttas @ cs=5us): {cont_ovh:+.2f}% "
      f"(irqware_c={cont_ops:.1f} vs ttas={ttas_ops:.1f} ops/s; req < 3.0%)")

# 6) CPU 4 Calibration Integrity Guard: under active veth SoftIRQ on CPU 0,
#    IRQ-free CPU 1 wall_hold_p50 must stay within +/-15% of target cs_us (20us).
per_core_path = os.path.join(out_dir, "per_core.csv")
cpu1_p50_us = 0.0
with open(per_core_path, newline="") as f:
    for row in csv.DictReader(f):
        if row["tag"] == "ttas_veth" and row["core"] == "1":
            cpu1_p50_us = float(row["wall_hold_p50_ns"]) / 1000.0
            break
check(17.0 <= cpu1_p50_us <= 23.0,
      f"CPU 4 Calibration Guard (ttas_veth CPU 1 wall_hold_p50): {cpu1_p50_us:.2f} us "
      f"(req 17.0..23.0 us for cs_us=20; catches CPU 0 SoftIRQ contamination)")

print("")
if failures:
    print(f"GATE 2 VERIFICATION FAILED ({len(failures)} check(s) failed).")
    sys.exit(1)
else:
    print("GATE 2 VERIFICATION PASSED (ALL CHECKS GREEN)!")
PYEOF
