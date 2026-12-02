#!/usr/bin/env python3
"""
Gate 3/4/5 Automated Experimental Sweep Orchestrator (Exp 0..6 + Dense 2D Pareto + Envelope + Adversarial).

Presets:
  --preset slides      (~12 min) : [Default] Exp 0 + Exp 2 core + Exp 4 step + Exp 5 (6 locks -> 4 slide figures)
  --preset quick       (~2.5 min): duration=2s, reps=1, smoke test across Exp 0..5 + Pareto
  --preset gate4       (~16 min) : Dedicated Gate 4 suite (Exp 0 + Exp 2 core + Exp 4 + Exp 5 incl. envbimodal)
  --preset adversarial (~5.5 min): Exp 6 Red-Team torture suite (advrss, advlag, advtiny, advcs2)
  --preset standard    (~28 min) : Exp 1/2 (dur=5s, reps=3) + Exp 3 dense 6x7 Pareto grid + Exp 4
  --preset pareto      (~19 min) : Dense 6 cs_us x 7 burst regimes (42 cells x 6 locks, dur=3s, reps=2)
  --preset envelope    (~12 min) : Exp 0 + Exp 5 realistic aperiodic random-envelope suite (4 scenarios x 8 locks x 3 seeds)
  --preset full        (~65 min) : Full publication dataset (Exp 0..5)

Partial re-runs (overwrites only matching tags without wiping other runs):
  --only-exp <0|1|2|3|4|5|6>
  --only-lock <ttas|backoff|mutex|adaptive|flexguard|irqware_d|irqware_c|irqware_p>

Usage (inside Ubuntu VM as root):
  cd /home/clyde/irqlock
  sudo python3 scripts/run_sweeps.py --preset slides --cpark_us 18 --out_dir results/slides
  sudo python3 scripts/run_sweeps.py --preset gate4 --cpark_us 18 --out_dir results/try04
"""

import argparse
import atexit
import csv
import json
import os
import re
import signal
import subprocess
import sys
import time
from pathlib import Path
from typing import Dict, List, Optional, Tuple

ROOT_DIR = Path(__file__).resolve().parent.parent

ALL_7_LOCKS = ["ttas", "backoff", "mutex", "adaptive", "flexguard", "irqware_d", "irqware_c", "irqware_p"]
CORE_5_LOCKS = ["ttas", "mutex", "flexguard", "irqware_d", "irqware_c", "irqware_p"]
QUICK_4_LOCKS = ["ttas", "flexguard", "irqware_d", "irqware_c", "irqware_p"]

BURST_ORDER = ["none", "light", "short", "med", "boundary", "heavy", "extreme"]

# Realistic Aperiodic Random Envelope Scenarios for Exp 5 (all calibrated below ksoftirqd threshold)
ENVELOPE_SCENARIOS: Dict[str, Dict] = {
    "envmixed": {
        "k_min": 25, "k_max": 320,
        "w_min": 50, "w_max": 450,
        "q_min": 60, "q_max": 450,
        "gap_peak": 500, "gap_edge": 1400,
        "bg_k": 4, "bg_gap": 2500,
        "bimodal": False,
        "seed_base": 42,
    },
    "envmicro": {
        "k_min": 40, "k_max": 280,
        "w_min": 25, "w_max": 140,
        "q_min": 30, "q_max": 180,
        "gap_peak": 450, "gap_edge": 1200,
        "bg_k": 0, "bg_gap": 2500,
        "bimodal": False,
        "seed_base": 142,
    },
    "envstorm": {
        "k_min": 80, "k_max": 380,
        "w_min": 150, "w_max": 700,
        "q_min": 150, "q_max": 800,
        "gap_peak": 450, "gap_edge": 1300,
        "bg_k": 6, "bg_gap": 2500,
        "bimodal": False,
        "seed_base": 242,
    },
    "envbimodal": {
        "k_min": 10, "k_max": 340,
        "w_min": 120, "w_max": 600,
        "q_min": 50, "q_max": 350,
        "gap_peak": 450, "gap_edge": 1100,
        "bg_k": 4, "bg_gap": 2500,
        "bimodal": True,
        "seed_base": 342,
    },
}


def parse_pair(spec: str, flag: str) -> Tuple[int, int]:
    parts = spec.split(":")
    if len(parts) != 2:
        raise ValueError(f"{flag} expects K:GAP_US (e.g. 150:600), got '{spec}'")
    k, gap = int(parts[0]), int(parts[1])
    if k <= 0 or gap < 0:
        raise ValueError(f"{flag} requires K>0 and GAP_US>=0, got '{spec}'")
    return k, gap


def parse_int_list(spec: str, flag: str) -> List[int]:
    vals = []
    for tok in spec.split(","):
        tok = tok.strip()
        if not tok:
            continue
        v = int(tok)
        if v <= 0:
            raise ValueError(f"{flag} requires positive integers, got '{spec}'")
        vals.append(v)
    if not vals:
        raise ValueError(f"{flag} cannot be empty")
    return sorted(set(vals))


def preflight_rt_and_fair_server() -> None:
    """Ensure legacy RT throttling and Linux 6.12+/7.0 fair_server are disabled on CPU 0..3."""
    rt_path = Path("/proc/sys/kernel/sched_rt_runtime_us")
    if rt_path.exists():
        cur = rt_path.read_text().strip()
        if cur != "-1":
            print(f"[preflight] sched_rt_runtime_us={cur} -> setting to -1")
            subprocess.run(["sysctl", "-w", "kernel.sched_rt_runtime_us=-1"], check=True)

    disabled = []
    for cpu in (0, 1, 2, 3):
        fs_rt = Path(f"/sys/kernel/debug/sched/fair_server/cpu{cpu}/runtime")
        if fs_rt.exists():
            try:
                val = fs_rt.read_text().strip()
                if val != "0":
                    fs_rt.write_text("0\n")
                    disabled.append(f"cpu{cpu}")
            except OSError as exc:
                print(f"[warn] Could not disable fair_server on cpu{cpu}: {exc}", file=sys.stderr)
    if disabled:
        print(f"[preflight] Disabled Linux 6.12+ fair_server on {', '.join(disabled)} (cpu4..5 kept safe)")


def remove_tag_from_csv(csv_path: Path, tag: str) -> None:
    """Remove any existing rows with matching 'tag' column so partial re-runs stay idempotent."""
    if not csv_path.exists():
        return
    with csv_path.open("r", newline="") as f:
        rows = list(csv.reader(f))
    if not rows:
        return
    header = rows[0]
    if "tag" not in header:
        return
    tag_idx = header.index("tag")
    kept = [header] + [r for r in rows[1:] if len(r) > tag_idx and r[tag_idx] != tag]
    if len(kept) != len(rows):
        tmp = csv_path.with_suffix(csv_path.suffix + ".tmp")
        with tmp.open("w", newline="") as f:
            csv.writer(f).writerows(kept)
        tmp.replace(csv_path)


class VethTrafficManager:
    """Manages netns/veth setup, udp_sink, and udp_burst_sender with guaranteed cleanup."""

    def __init__(self, root: Path):
        self.root = root
        self.veth_up = False
        self.sink_proc: Optional[subprocess.Popen] = None
        self.sender_proc: Optional[subprocess.Popen] = None

    def ensure_up(self) -> None:
        if self.veth_up:
            return
        subprocess.run(["bash", str(self.root / "net/setup_veth.sh")], check=True)
        self.veth_up = True
        self.sink_proc = subprocess.Popen(
            [str(self.root / "net/udp_sink"), "--ip", "10.10.0.2", "--port", "9000", "--cpu", "5", "--quiet"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        time.sleep(0.2)

    def stop_sender(self) -> None:
        if self.sender_proc is not None:
            try:
                self.sender_proc.terminate()
                self.sender_proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.sender_proc.kill()
                self.sender_proc.wait()
            except OSError:
                pass
            self.sender_proc = None

    def set_rps_mask(self, mask_hex: str) -> None:
        self.ensure_up()
        rps_path = Path("/sys/class/net/veth_rx/queues/rx-0/rps_cpus")
        if rps_path.exists():
            rps_path.write_text(f"{mask_hex}\n")

    def start_sender(
        self,
        burst_pkts: int,
        gap_us: int,
        step_sec: int = 0,
        warmup_ms: int = 0,
        env_cfg: Optional[Dict] = None,
        env_log: Optional[Path] = None,
        rss_flows: int = 1,
    ) -> None:
        self.ensure_up()
        self.stop_sender()
        cmd = [
            "ip", "netns", "exec", "ns_tx",
            str(self.root / "net/udp_burst_sender"),
            "--dst", "10.10.0.2",
            "--port", "9000",
            "--burst_pkts", str(burst_pkts),
            "--gap_us", str(gap_us),
            "--cpu", "5",
            "--rss_flows", str(rss_flows),
            "--quiet",
        ]
        if env_cfg is not None:
            cmd.extend([
                "--envelope",
                "--warmup_ms", str(warmup_ms),
                "--seed", str(env_cfg["seed"]),
                "--env_k_min", str(env_cfg["k_min"]),
                "--env_k_max", str(env_cfg["k_max"]),
                "--env_width_min_ms", str(env_cfg["w_min"]),
                "--env_width_max_ms", str(env_cfg["w_max"]),
                "--env_quiet_min_ms", str(env_cfg["q_min"]),
                "--env_quiet_max_ms", str(env_cfg["q_max"]),
                "--env_gap_peak_us", str(env_cfg["gap_peak"]),
                "--env_gap_edge_us", str(env_cfg["gap_edge"]),
                "--env_bg_k", str(env_cfg["bg_k"]),
                "--env_bg_gap_us", str(env_cfg["bg_gap"]),
            ])
            if env_cfg.get("bimodal", False):
                cmd.append("--env_bimodal")
            if env_log is not None:
                cmd.extend(["--env_log", str(env_log)])
        elif step_sec > 0:
            cmd.extend(["--step_sec", str(step_sec), "--warmup_ms", str(warmup_ms)])
        self.sender_proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.25 if (step_sec == 0 and env_cfg is None) else 0.05)

    def teardown(self) -> None:
        self.stop_sender()
        if self.sink_proc is not None:
            try:
                self.sink_proc.terminate()
                self.sink_proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.sink_proc.kill()
                self.sink_proc.wait()
            except OSError:
                pass
            self.sink_proc = None
        if self.veth_up:
            subprocess.run(
                ["bash", str(self.root / "net/teardown_veth.sh")],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
            )
            self.veth_up = False


def run_exp0(bench_bin: Path, out_dir: Path, cpark_override: Optional[int]) -> Dict[str, float]:
    """Exp 0: Measure C_park via --calibrate-cpark and Data/Control overhead via --bench-overhead."""
    print("\n==================== EXP 0: Calibration & Overhead Ablation ====================")
    cpark_info: Dict[str, float] = {}

    proc = subprocess.run([str(bench_bin), "--calibrate-cpark"], capture_output=True, text=True, check=True)
    print(proc.stdout.strip())
    m = re.search(
        r"cpark_us \(one-way = rtt/2\): median=([0-9.]+) mean=([0-9.]+) p99=([0-9.]+)",
        proc.stdout,
    )
    if m:
        cpark_info["cpark_median_us"] = float(m.group(1))
        cpark_info["cpark_mean_us"] = float(m.group(2))
        cpark_info["cpark_p99_us"] = float(m.group(3))

    chosen_cpark = cpark_override if cpark_override is not None else max(
        1, int(round(cpark_info.get("cpark_median_us", 18.0)))
    )
    cpark_info["cpark_used_us"] = float(chosen_cpark)

    ovh_proc = subprocess.run(
        [str(bench_bin), "--bench-overhead", "--cpark_us", str(chosen_cpark), "--out_dir", str(out_dir)],
        capture_output=True,
        text=True,
        check=True,
    )
    print(ovh_proc.stdout.strip())
    return cpark_info


def run_single_bench(
    bench_bin: Path,
    out_dir: Path,
    tag: str,
    lock: str,
    mode: str,
    cs_us: int,
    non_cs_us: int,
    warmup_ms: int,
    duration_sec: int,
    cpark_us: int,
    burst_param: int = 0,
    fifo_period_us: int = 1000,
    fifo_burst_us: int = 200,
    pressure_kappa: float = 2.0,
    pressure_pcrit: float = 0.25,
) -> None:
    remove_tag_from_csv(out_dir / "summary.csv", tag)
    remove_tag_from_csv(out_dir / "per_core.csv", tag)

    cmd = [
        str(bench_bin),
        "--lock", lock,
        "--cs_us", str(cs_us),
        "--non_cs_us", str(non_cs_us),
        "--warmup_ms", str(warmup_ms),
        "--duration", str(duration_sec),
        "--cpark_us", str(cpark_us),
        "--pressure_kappa", str(pressure_kappa),
        "--pressure_pcrit", str(pressure_pcrit),
        "--mode", mode,
        "--out_dir", str(out_dir),
        "--tag", tag,
    ]
    if mode == "fifo99":
        cmd.extend(["--fifo_period_us", str(fifo_period_us), "--fifo_burst_us", str(fifo_burst_us)])
    elif mode == "veth":
        cmd.extend(["--burst_param", str(burst_param)])

    proc = subprocess.run(cmd, capture_output=True, text=True, check=True)
    for line in proc.stdout.splitlines():
        if line.startswith(("[calibration]", "[bench]", "  throughput:", "  wait_ns:", "  cpu0_hold:", "  ebpf_cpu0:")):
            print(line)
    if proc.stderr:
        for line in proc.stderr.splitlines():
            if "[WARN]" in line or "FATAL" in line:
                print(line, file=sys.stderr)


def build_sweep_plan(
    preset: str,
    only_exp: Optional[int],
    only_lock: Optional[str],
    main_cs_us: int,
    cs_grid: List[int],
    profiles: Dict[str, Tuple[int, int]],
    exp1_profiles: Dict[str, Tuple[int, int]],
) -> List[Dict]:
    """Construct deduplicated list of benchmark jobs across Exp 1..4 + dense 2D Pareto grid."""
    if preset == "quick":
        dur, warmup_ms, reps, exp4_dur = 2, 300, 1, 8
        exp3_dur, exp3_reps = 2, 1
        exp5_dur, exp5_reps = 6, 1
        exp1_conds = ["paced", "heavy"]
        exp2_conds = ["none", "short", "heavy", "fifo99"]
        exp2_locks = QUICK_4_LOCKS
        exp3_cs_list = sorted(set([5, main_cs_us, 25]))
        exp3_bursts = ["none", "short", "heavy"]
        exp3_locks = QUICK_4_LOCKS
        exp5_scenarios = ["envmixed"]
        exp5_locks = QUICK_4_LOCKS
        include_exp1, include_exp2, include_exp3, include_exp4, include_exp5 = True, True, True, True, True
    elif preset == "pareto":
        dur, warmup_ms, reps, exp4_dur = 3, 400, 2, 12
        exp3_dur, exp3_reps = 3, 2
        exp5_dur, exp5_reps = 10, 1
        exp1_conds = []
        exp2_conds = []
        exp2_locks = CORE_5_LOCKS
        exp3_cs_list = sorted(set(cs_grid + [main_cs_us]))
        exp3_bursts = BURST_ORDER
        exp3_locks = CORE_5_LOCKS
        exp5_scenarios = []
        exp5_locks = ALL_7_LOCKS
        include_exp1, include_exp2, include_exp3, include_exp4, include_exp5 = False, False, True, False, False
    elif preset == "envelope":
        dur, warmup_ms, reps, exp4_dur = 5, 500, 3, 12
        exp3_dur, exp3_reps = 3, 1
        exp5_dur, exp5_reps = 10, 3
        exp1_conds = []
        exp2_conds = []
        exp2_locks = ALL_7_LOCKS
        exp3_cs_list = []
        exp3_bursts = []
        exp3_locks = CORE_5_LOCKS
        exp5_scenarios = ["envmixed", "envmicro", "envstorm", "envbimodal"]
        exp5_locks = ALL_7_LOCKS
        include_exp1, include_exp2, include_exp3, include_exp4, include_exp5 = False, False, False, False, True
    elif preset == "slides":
        # Compact presentation suite (~12 min, 6 core locks incl. irqware_p): feeds all 4 slide figures directly
        #   Exp 0 (overhead) + Exp 2 (controlled, no generator) + Exp 4 (step) + Exp 5 (envelope generator)
        dur, warmup_ms, reps, exp4_dur = 4, 400, 2, 12
        exp3_dur, exp3_reps = 3, 1
        exp5_dur, exp5_reps = 8, 2
        exp1_conds = []
        exp2_conds = ["none", "short", "boundary", "heavy", "fifo99"]
        exp2_locks = CORE_5_LOCKS
        exp3_cs_list = []
        exp3_bursts = []
        exp3_locks = CORE_5_LOCKS
        exp5_scenarios = ["envmixed", "envbimodal", "envstorm"]
        exp5_locks = CORE_5_LOCKS
        include_exp1, include_exp2, include_exp3, include_exp4, include_exp5 = False, True, False, True, True
        include_exp6 = False
    elif preset == "gate4":
        # Dedicated Gate 4 suite (~16 min): Exp 0 (3-way) + Exp 2 core + Exp 4 step + Exp 5 (incl. envbimodal)
        dur, warmup_ms, reps, exp4_dur = 5, 500, 3, 12
        exp3_dur, exp3_reps = 3, 1
        exp5_dur, exp5_reps = 10, 2
        exp1_conds = []
        exp2_conds = ["none", "short", "boundary", "heavy", "fifo99"]
        exp2_locks = CORE_5_LOCKS
        exp3_cs_list = []
        exp3_bursts = []
        exp3_locks = CORE_5_LOCKS
        exp5_scenarios = ["envmixed", "envbimodal", "envstorm"]
        exp5_locks = CORE_5_LOCKS
        include_exp1, include_exp2, include_exp3, include_exp4, include_exp5 = False, True, False, True, True
        include_exp6 = False
    elif preset == "adversarial":
        # Exp 6 Red-Team Torture Suite (~5.5 min): 4 worst-case traps x 6 core locks x 2 reps (dur=6s)
        dur, warmup_ms, reps, exp4_dur = 6, 500, 2, 12
        exp3_dur, exp3_reps = 3, 1
        exp5_dur, exp5_reps = 10, 2
        exp1_conds, exp2_conds, exp3_cs_list, exp3_bursts, exp5_scenarios = [], [], [], [], []
        exp2_locks, exp3_locks, exp5_locks = CORE_5_LOCKS, CORE_5_LOCKS, CORE_5_LOCKS
        include_exp1, include_exp2, include_exp3, include_exp4, include_exp5 = False, False, False, False, False
        include_exp6 = True
    elif preset == "standard":
        dur, warmup_ms, reps, exp4_dur = 5, 500, 3, 12
        exp3_dur, exp3_reps = 3, 1
        exp5_dur, exp5_reps = 10, 3
        exp1_conds = ["paced", "med", "heavy"]
        exp2_conds = ["none", "light", "short", "med", "boundary", "heavy", "fifo99"]
        exp2_locks = ALL_7_LOCKS
        exp3_cs_list = sorted(set(cs_grid + [main_cs_us]))
        exp3_bursts = BURST_ORDER
        exp3_locks = CORE_5_LOCKS
        exp5_scenarios = ["envmixed", "envmicro", "envstorm"]
        exp5_locks = ALL_7_LOCKS
        include_exp1, include_exp2, include_exp3, include_exp4, include_exp5 = True, True, True, True, False
    else:  # full
        dur, warmup_ms, reps, exp4_dur = 5, 500, 3, 12
        exp3_dur, exp3_reps = 5, 3
        exp5_dur, exp5_reps = 10, 3
        exp1_conds = ["paced", "med", "heavy"]
        exp2_conds = ["none", "light", "short", "med", "boundary", "heavy", "extreme", "fifo99"]
        exp2_locks = ALL_7_LOCKS
        exp3_cs_list = sorted(set(cs_grid + [main_cs_us]))
        exp3_bursts = BURST_ORDER
        exp3_locks = CORE_5_LOCKS
        exp5_scenarios = ["envmixed", "envmicro", "envstorm"]
        exp5_locks = ALL_7_LOCKS
        include_exp1, include_exp2, include_exp3, include_exp4, include_exp5 = True, True, True, True, True

    if preset in ("quick", "pareto", "envelope", "standard", "full"):
        include_exp6 = False

    jobs: List[Dict] = []

    # Exp 1: MGF Proof (Equal Avg PPS: Paced vs Med vs Heavy Burst at main_cs_us)
    if include_exp1 and only_exp in (None, 1):
        for cond in exp1_conds:
            k, gap = exp1_profiles[cond]
            for lock in ("ttas", "irqware_c"):
                for rep in range(1, reps + 1):
                    jobs.append({
                        "exp": 1, "cond": cond, "lock": lock, "mode": "veth",
                        "cs_us": main_cs_us, "non_cs_us": 20, "warmup_ms": warmup_ms, "dur": dur,
                        "burst_pkts": k, "gap_us": gap, "step_sec": 0, "rep": rep,
                        "tag": f"exp1_{cond}_cs{main_cs_us}_{lock}_r{rep}",
                    })

    # Exp 2: Main Head-to-Head (All 7 Locks @ main_cs_us across burst levels + Mode A)
    covered_by_exp2 = set()
    if include_exp2 and only_exp in (None, 2):
        for cond in exp2_conds:
            for lock in exp2_locks:
                for rep in range(1, reps + 1):
                    if cond == "none":
                        mode, k, gap = "none", 0, 0
                    elif cond == "fifo99":
                        mode, k, gap = "fifo99", 200, 0
                    else:
                        mode = "veth"
                        k, gap = profiles[cond]
                    jobs.append({
                        "exp": 2, "cond": cond, "lock": lock, "mode": mode,
                        "cs_us": main_cs_us, "non_cs_us": 20, "warmup_ms": warmup_ms, "dur": dur,
                        "burst_pkts": k, "gap_us": gap, "step_sec": 0, "rep": rep,
                        "tag": f"exp2_{cond}_cs{main_cs_us}_{lock}_r{rep}",
                    })
                covered_by_exp2.add((main_cs_us, cond, lock))

    # Exp 3: Rich 2D Break-even Heatmap & Pareto Frontier Grid (deduplicated against Exp 2!)
    # Group by (burst, cs_us) so udp_burst_sender restarts are minimized!
    if include_exp3 and only_exp in (None, 3):
        for cond in exp3_bursts:
            mode = "none" if cond == "none" else "veth"
            k, gap = (0, 0) if cond == "none" else profiles[cond]
            for cs_us in exp3_cs_list:
                for lock in exp3_locks:
                    if (cs_us, cond, lock) in covered_by_exp2 and only_exp is None:
                        continue
                    for rep in range(1, exp3_reps + 1):
                        jobs.append({
                            "exp": 3, "cond": cond, "lock": lock, "mode": mode,
                            "cs_us": cs_us, "non_cs_us": 20, "warmup_ms": warmup_ms, "dur": exp3_dur,
                            "burst_pkts": k, "gap_us": gap, "step_sec": 0, "rep": rep,
                            "tag": f"exp3_{cond}_cs{cs_us}_{lock}_r{rep}",
                        })

    # Exp 4: Dynamic Step Online Adaptation (12s, 3s ON/OFF toggle @ main_cs_us < C_park!)
    if include_exp4 and only_exp in (None, 4):
        k_heavy, gap_heavy = profiles["heavy"]
        exp4_locks = QUICK_4_LOCKS if preset == "quick" else CORE_5_LOCKS
        exp4_reps = 1 if preset in ("quick", "slides", "standard") else min(reps, 3)
        for lock in exp4_locks:
            for rep in range(1, exp4_reps + 1):
                jobs.append({
                    "exp": 4, "cond": "step", "lock": lock, "mode": "veth",
                    "cs_us": main_cs_us, "non_cs_us": 20, "warmup_ms": warmup_ms, "dur": exp4_dur,
                    "burst_pkts": k_heavy, "gap_us": gap_heavy, "step_sec": 3, "rep": rep,
                    "tag": f"exp4_step_cs{main_cs_us}_{lock}_r{rep}",
                })

    # Exp 5: Realistic Aperiodic Random Envelope Suite (width, peak, frequency all stochastic; same seed across locks!)
    if (include_exp5 or only_exp == 5) and only_exp in (None, 5):
        scenarios = exp5_scenarios if exp5_scenarios else ["envmixed", "envmicro", "envstorm"]
        for sc_name in scenarios:
            sc = ENVELOPE_SCENARIOS[sc_name]
            for rep in range(1, exp5_reps + 1):
                seed = sc["seed_base"] + (rep - 1)
                for lock in exp5_locks:
                    env_cfg = dict(sc)
                    env_cfg["seed"] = seed
                    jobs.append({
                        "exp": 5, "cond": sc_name, "lock": lock, "mode": "veth",
                        "cs_us": main_cs_us, "non_cs_us": 20, "warmup_ms": warmup_ms, "dur": exp5_dur,
                        "burst_pkts": sc["k_max"], "gap_us": sc["gap_peak"], "step_sec": 0, "rep": rep,
                        "env_cfg": env_cfg,
                        "record_env_log": (rep == 1 and lock in ("irqware_p", "irqware_c") and (lock == "irqware_p" or "irqware_p" not in exp5_locks)),
                        "tag": f"exp5_{sc_name}_cs{main_cs_us}_{lock}_r{rep}",
                    })

    # Exp 6: Adversarial Red-Team Torture Tests (designed to expose failure boundaries of irqware_p/c/d!)
    if (include_exp6 or only_exp == 6) and only_exp in (None, 6):
        adv_dur = 6 if preset != "quick" else 3
        adv_reps = 2 if preset != "quick" else 1
        adv_locks = QUICK_4_LOCKS if preset == "quick" else CORE_5_LOCKS
        adv_specs = [
            # 1) All-4-Core RSS SoftIRQ Bombardment (rps_cpus=f, 16 UDP flows -> hits CPU 0..3 simultaneously!)
            {
                "cond": "advrss", "cs_us": main_cs_us, "k": 180, "gap": 350,
                "rps_mask": "f", "rss_flows": 16, "env_cfg": None,
            },
            # 2) Ultra-Short 3..7ms Surprise Bombs (< 10ms Control Plane tick -> Phase-Lag Trap!)
            {
                "cond": "advlag", "cs_us": main_cs_us, "k": 340, "gap": 450,
                "rps_mask": "1", "rss_flows": 1,
                "env_cfg": {
                    "k_min": 240, "k_max": 360, "w_min": 3, "w_max": 7,
                    "q_min": 180, "q_max": 420, "gap_peak": 450, "gap_edge": 900,
                    "bg_k": 0, "bg_gap": 2500, "bimodal": False, "seed_base": 501,
                },
            },
            # 3) High-Frequency Ultra-Short SoftIRQ Rain (K=6, gap=100us -> D<<C_park False-Positive Trap!)
            {
                "cond": "advtiny", "cs_us": main_cs_us, "k": 6, "gap": 100,
                "rps_mask": "1", "rss_flows": 1, "env_cfg": None,
            },
            # 4) Ultra-Short CS=2us Under Heavy Burst (9x below C_park -> Worst-Case P99/Throughput Trap!)
            {
                "cond": "advcs2", "cs_us": 2, "k": profiles["heavy"][0], "gap": profiles["heavy"][1],
                "rps_mask": "1", "rss_flows": 1, "env_cfg": None,
            },
        ]
        for sp in adv_specs:
            for rep in range(1, adv_reps + 1):
                for lock in adv_locks:
                    ecfg = None
                    if sp["env_cfg"] is not None:
                        ecfg = dict(sp["env_cfg"])
                        ecfg["seed"] = ecfg["seed_base"] + (rep - 1)
                    jobs.append({
                        "exp": 6, "cond": sp["cond"], "lock": lock, "mode": "veth",
                        "cs_us": sp["cs_us"], "non_cs_us": 20, "warmup_ms": warmup_ms, "dur": adv_dur,
                        "burst_pkts": sp["k"], "gap_us": sp["gap"], "step_sec": 0, "rep": rep,
                        "rps_mask": sp["rps_mask"], "rss_flows": sp["rss_flows"],
                        "env_cfg": ecfg,
                        "record_env_log": (ecfg is not None and rep == 1 and lock == "irqware_p"),
                        "tag": f"exp6_{sp['cond']}_cs{sp['cs_us']}_{lock}_r{rep}",
                    })

    if only_lock is not None:
        jobs = [j for j in jobs if j["lock"] == only_lock]
    return jobs


def main() -> int:
    parser = argparse.ArgumentParser(description="Gate 3/4 Experimental Sweep Orchestrator (Exp 0..6 + Pareto + Envelope + Adversarial)")
    parser.add_argument("--preset", choices=["quick", "slides", "standard", "pareto", "envelope", "gate4", "adversarial", "full"], default="slides")
    parser.add_argument("--only-exp", type=int, choices=[0, 1, 2, 3, 4, 5, 6], default=None)
    parser.add_argument("--only-lock", choices=ALL_7_LOCKS, default=None)
    parser.add_argument("--cpark_us", type=int, default=None, help="Override calibrated C_park in us (default: auto from Exp 0)")
    parser.add_argument("--pressure_kappa", type=float, default=2.0, help="Gate 4 irqware_p proactive attenuation kappa (default: 2.0)")
    parser.add_argument("--pressure_pcrit", type=float, default=0.25, help="Gate 4 irqware_p high-P fast-park threshold (default: 0.25)")
    parser.add_argument("--main_cs_us", type=int, default=12, help="Main cs_us for Exp 1/2/4 (default: 12us < C_park=18us)")
    parser.add_argument("--cs_grid", type=str, default="3,8,12,16,25,60", help="Comma-separated cs_us grid for Exp 3 Pareto")
    parser.add_argument("--out_dir", type=str, default="results/slides")
    parser.add_argument("--light", type=str, default="10:400", help="Light burst K:GAP_US")
    parser.add_argument("--short", type=str, default="25:300", help="Short burst K:GAP_US (D < C_park)")
    parser.add_argument("--med", type=str, default="75:450", help="Medium burst K:GAP_US")
    parser.add_argument("--boundary", type=str, default="150:600", help="Boundary burst K:GAP_US (D ~ C_park)")
    parser.add_argument("--heavy", type=str, default="300:1200", help="Heavy burst K:GAP_US (D > C_park)")
    parser.add_argument("--extreme", type=str, default="450:1400", help="Extreme burst K:GAP_US (D >> C_park)")
    parser.add_argument("--exp1-paced", type=str, default="15:100", help="Exp 1 Paced K:GAP_US (150k pps)")
    parser.add_argument("--exp1-med", type=str, default="60:400", help="Exp 1 Med K:GAP_US (150k pps)")
    parser.add_argument("--exp1-heavy", type=str, default="240:1600", help="Exp 1 Heavy K:GAP_US (150k pps)")
    parser.add_argument("--dry-run", action="store_true", help="Print planned runs without executing")
    args = parser.parse_args()

    profiles = {
        "light": parse_pair(args.light, "--light"),
        "short": parse_pair(args.short, "--short"),
        "med": parse_pair(args.med, "--med"),
        "boundary": parse_pair(args.boundary, "--boundary"),
        "heavy": parse_pair(args.heavy, "--heavy"),
        "extreme": parse_pair(args.extreme, "--extreme"),
    }
    exp1_profiles = {
        "paced": parse_pair(args.exp1_paced, "--exp1-paced"),
        "med": parse_pair(args.exp1_med, "--exp1-med"),
        "heavy": parse_pair(args.exp1_heavy, "--exp1-heavy"),
    }
    cs_grid = parse_int_list(args.cs_grid, "--cs_grid")

    jobs = build_sweep_plan(
        args.preset, args.only_exp, args.only_lock, args.main_cs_us, cs_grid, profiles, exp1_profiles
    )
    est_sec = sum(j["dur"] + (j["warmup_ms"] / 1000.0) + 0.65 for j in jobs)
    print(f"[sweep] preset={args.preset} jobs={len(jobs)} est_time={est_sec/60.0:.1f} min out_dir={args.out_dir}")
    print(f"[sweep] main_cs_us={args.main_cs_us} cs_grid={cs_grid}")
    print(f"[sweep] Mode B profiles: " + " ".join(f"{k}={v}" for k, v in profiles.items()))
    print(f"[sweep] Exp 1 MGF profiles: paced={exp1_profiles['paced']} med={exp1_profiles['med']} heavy={exp1_profiles['heavy']}")

    if args.dry_run:
        for idx, j in enumerate(jobs, 1):
            print(f"  {idx:3d}. {j['tag']} (exp={j['exp']} mode={j['mode']} cs={j['cs_us']} K={j['burst_pkts']} gap={j['gap_us']} dur={j['dur']}s step={j['step_sec']})")
        return 0

    if os.geteuid() != 0:
        print("ERROR: Please run as root (sudo python3 scripts/run_sweeps.py ...).", file=sys.stderr)
        return 1

    bench_bin = ROOT_DIR / "bench"
    if not bench_bin.exists():
        print(f"ERROR: Missing {bench_bin}. Build with 'make gate2' first.", file=sys.stderr)
        return 1

    out_dir = (ROOT_DIR / args.out_dir) if not Path(args.out_dir).is_absolute() else Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    os.chdir(ROOT_DIR)

    preflight_rt_and_fair_server()

    veth = VethTrafficManager(ROOT_DIR)
    atexit.register(veth.teardown)

    def _sig_handler(signum, _frame):
        print(f"\n[sweep] Caught signal {signum}; cleaning up veth/UDP processes...", file=sys.stderr)
        veth.teardown()
        sys.exit(128 + signum)

    signal.signal(signal.SIGINT, _sig_handler)
    signal.signal(signal.SIGTERM, _sig_handler)

    meta_path = out_dir / "sweep_config.json"
    meta: Dict = json.loads(meta_path.read_text()) if meta_path.exists() else {}

    if args.only_exp in (None, 0):
        cpark_info = run_exp0(bench_bin, out_dir, args.cpark_us)
        meta.update(cpark_info)
        cpark_us = int(round(cpark_info["cpark_used_us"]))
    else:
        cpark_us = args.cpark_us if args.cpark_us is not None else int(round(meta.get("cpark_used_us", 18)))

    meta.update({
        "preset": args.preset,
        "cpark_used_us": cpark_us,
        "pressure_kappa": args.pressure_kappa,
        "pressure_pcrit": args.pressure_pcrit,
        "main_cs_us": args.main_cs_us,
        "cs_grid": cs_grid,
        "profiles": {k: list(v) for k, v in profiles.items()},
        "exp1_profiles": {k: list(v) for k, v in exp1_profiles.items()},
        "envelope_scenarios": ENVELOPE_SCENARIOS,
        "updated_epoch": time.time(),
    })
    meta_path.write_text(json.dumps(meta, indent=2) + "\n")

    if args.only_exp == 0:
        print(f"\n[sweep] Exp 0 complete (cpark_us={cpark_us}).")
        return 0

    t_start = time.time()
    active_sender_cfg: Optional[Tuple[int, int, str, int]] = None

    for idx, j in enumerate(jobs, 1):
        print(f"\n--- [{idx}/{len(jobs)}] Exp {j['exp']} | {j['tag']} (mode={j['mode']} cs={j['cs_us']}us K={j['burst_pkts']} gap={j['gap_us']}us dur={j['dur']}s) ---")
        if j["mode"] == "veth":
            rps_mask = j.get("rps_mask", "1")
            rss_flows = int(j.get("rss_flows", 1))
            veth.set_rps_mask(rps_mask)
            if j.get("env_cfg") is not None:
                # Exp 5/6: restart seeded random envelope fresh per run so all locks face the EXACT same waveform.
                env_log_path = (out_dir / f"{j['tag']}_env_trace.csv") if j.get("record_env_log") else None
                veth.start_sender(
                    j["burst_pkts"],
                    j["gap_us"],
                    warmup_ms=j["warmup_ms"] + 220,
                    env_cfg=j["env_cfg"],
                    env_log=env_log_path,
                    rss_flows=rss_flows,
                )
                active_sender_cfg = None
            elif j["step_sec"] > 0:
                # Exp 4: restart sender fresh per run so ON/OFF step timer aligns with bench measure phase.
                # Add ~220ms to sender warmup_ms to cover CPU 4 calibration (~200ms) before bench warmup starts.
                veth.start_sender(j["burst_pkts"], j["gap_us"], step_sec=j["step_sec"], warmup_ms=j["warmup_ms"] + 220, rss_flows=rss_flows)
                active_sender_cfg = None
            else:
                desired = (j["burst_pkts"], j["gap_us"], rps_mask, rss_flows)
                if active_sender_cfg != desired:
                    veth.start_sender(j["burst_pkts"], j["gap_us"], rss_flows=rss_flows)
                    active_sender_cfg = desired
        else:
            if active_sender_cfg is not None or veth.sender_proc is not None:
                veth.stop_sender()
                active_sender_cfg = None

        run_single_bench(
            bench_bin=bench_bin,
            out_dir=out_dir,
            tag=j["tag"],
            lock=j["lock"],
            mode=j["mode"],
            cs_us=j["cs_us"],
            non_cs_us=j["non_cs_us"],
            warmup_ms=j["warmup_ms"],
            duration_sec=j["dur"],
            cpark_us=cpark_us,
            burst_param=j["burst_pkts"],
            pressure_kappa=args.pressure_kappa,
            pressure_pcrit=args.pressure_pcrit,
        )

        if j["step_sec"] > 0 or j.get("env_cfg") is not None:
            veth.stop_sender()

    veth.teardown()
    elapsed_min = (time.time() - t_start) / 60.0
    print(f"\n[sweep] COMPLETED {len(jobs)} runs in {elapsed_min:.2f} min -> {out_dir}")
    print(f"[sweep] Next: python3 scripts/plot_results.py --in_dir {args.out_dir} --fig_dir figures_slides")
    return 0


if __name__ == "__main__":
    sys.exit(main())
