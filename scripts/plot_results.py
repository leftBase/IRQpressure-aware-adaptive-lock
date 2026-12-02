#!/usr/bin/env python3
"""
Gate 3 Publication Figure Generator (SPEC v5: fig0 .. fig6 + Pareto Frontier Analysis).

Generates up to 7 publication-quality PNG figures (plus summary & Pareto CSV tables) from
`results/<run_dir>/` produced by `scripts/run_sweeps.py`. Works dynamically with any cs_us
grid and burst profile set (including Try 01 legacy 3x4 data and Try 02+ dense 6x7 grids).

Usage:
  python3 scripts/plot_results.py --in_dir results/try02 --fig_dir figures_try02
"""

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import matplotlib
matplotlib.use("Agg")  # Headless SSH-safe backend
import matplotlib.pyplot as plt
from matplotlib.colors import ListedColormap
from matplotlib.gridspec import GridSpec
import numpy as np
import pandas as pd

LOCK_ORDER = ["ttas", "backoff", "mutex", "adaptive", "flexguard", "irqware_d", "irqware_c", "irqware_p"]
CORE_LOCKS = ["ttas", "mutex", "flexguard", "irqware_d", "irqware_c", "irqware_p"]
BURST_ORDER = ["none", "light", "short", "med", "boundary", "heavy", "extreme"]

LOCK_LABELS = {
    "ttas": "TTAS",
    "backoff": "Backoff",
    "mutex": "Mutex",
    "adaptive": "Adaptive",
    "flexguard": "FlexGuard",
    "irqware_d": "IRQware-D",
    "irqware_c": "IRQware-C",
    "irqware_p": "IRQware-P",
}
LOCK_COLORS = {
    "ttas": "#4c566a",
    "backoff": "#81a1c1",
    "mutex": "#d08770",
    "adaptive": "#ebcb8b",
    "flexguard": "#b48ead",
    "irqware_d": "#2b8cbe",
    "irqware_c": "#d95f02",
    "irqware_p": "#1b9e77",
}
LOCK_MARKERS = {
    "ttas": "s",
    "backoff": "v",
    "mutex": "D",
    "adaptive": "^",
    "flexguard": "X",
    "irqware_d": "o",
    "irqware_c": "*",
    "irqware_p": "P",
}

TAG_RE = re.compile(r"^exp(?P<exp>\d+)_(?P<cond>[a-z0-9]+)_cs(?P<cs>\d+)_(?P<lock>[a-z0-9_]+)_r(?P<rep>\d+)$")


def parse_tag(tag: str) -> Tuple[Optional[int], Optional[str], Optional[int], Optional[int]]:
    m = TAG_RE.match(str(tag))
    if not m:
        return None, None, None, None
    return int(m.group("exp")), m.group("cond"), int(m.group("cs")), int(m.group("rep"))


def ordered_conds(available: List[str]) -> List[str]:
    avail_set = set(available)
    ordered = [c for c in BURST_ORDER if c in avail_set]
    extras = sorted(c for c in avail_set if c not in BURST_ORDER and c != "fifo99")
    return ordered + extras


def med_iqr(series: pd.Series) -> Tuple[float, float, float]:
    vals = pd.to_numeric(series, errors="coerce").dropna().to_numpy()
    if len(vals) == 0:
        return 0.0, 0.0, 0.0
    med = float(np.median(vals))
    q25, q75 = np.percentile(vals, [25, 75])
    return med, max(0.0, med - float(q25)), max(0.0, float(q75) - med)


def pareto_mask_max_max(x: np.ndarray, y: np.ndarray) -> np.ndarray:
    """Return boolean mask of non-dominated points maximizing both x and y."""
    n = len(x)
    is_front = np.ones(n, dtype=bool)
    for i in range(n):
        if not is_front[i]:
            continue
        dominated = (x >= x[i]) & (y >= y[i]) & ((x > x[i]) | (y > y[i]))
        if np.any(dominated):
            is_front[i] = False
    return is_front


def style_axes() -> None:
    plt.rcParams.update({
        "font.size": 10,
        "axes.titlesize": 11,
        "axes.titleweight": "bold",
        "axes.labelsize": 10,
        "legend.fontsize": 8.5,
        "axes.grid": True,
        "grid.alpha": 0.3,
        "figure.dpi": 180,
    })


def detect_main_cs(df: pd.DataFrame, meta: Dict) -> int:
    if "main_cs_us" in meta:
        cand = int(meta["main_cs_us"])
        if cand in df["cs_us"].unique():
            return cand
    exp2 = df[df["exp"] == 2]
    if not exp2.empty:
        return int(exp2["cs_us"].mode().iloc[0])
    cs_vals = sorted(int(v) for v in df["cs_us"].dropna().unique())
    return cs_vals[len(cs_vals) // 2] if cs_vals else 12


def plot_fig0_overhead(in_dir: Path, fig_dir: Path, meta: Dict) -> bool:
    ovh_path = in_dir / "overhead.csv"
    if not ovh_path.exists():
        print("[skip] fig0_overhead_table.png (missing overhead.csv)")
        return False

    df = pd.read_csv(ovh_path)
    df.to_csv(fig_dir / "fig0_overhead_table.csv", index=False)

    has_p = "irqware_p" in df.columns
    dp = df[df["unit"] == "ns"].copy()
    cp = df[df["unit"] == "us"].copy()

    fig, axes = plt.subplots(1, 2, figsize=(11.5 if has_p else 10.5, 4.2))

    ax = axes[0]
    if not dp.empty:
        x = np.arange(len(dp))
        variants = [("irqware_d", "IRQware-D (Discrete)"), ("irqware_c", "IRQware-C (Continuous)")]
        if has_p:
            variants.append(("irqware_p", "IRQware-P (Pressure)"))
        w = 0.78 / len(variants)
        lbl_map = {
            "dataplane_no_irq": "No IRQ\n(0% load)",
            "dataplane_in_irq": "In IRQ\n(High-P Fast)",
            "dataplane_in_irq_mixed": "In IRQ\n(Mixed 4-Bin)",
        }
        for vi, (col_name, lbl) in enumerate(variants):
            offset = (vi - (len(variants) - 1) / 2.0) * w
            bars = ax.bar(x + offset, dp[col_name], w, label=lbl, color=LOCK_COLORS[col_name])
            for bar in bars:
                h = bar.get_height()
                ax.annotate(f"{h:.2f}", (bar.get_x() + bar.get_width() / 2, h),
                            ha="center", va="bottom", fontsize=7.8, xytext=(0, 2), textcoords="offset points")
        ax.set_xticks(x)
        ax.set_xticklabels([lbl_map.get(m, m) for m in dp["metric"]])
        ax.set_ylabel("Fast-Path Lookup Latency (ns)")
        ax.set_title("Data Plane Budget Lookup (10M iters)")
        ax.legend(frameon=True, fontsize=8.0)

    ax = axes[1]
    if not cp.empty:
        row = cp.iloc[0]
        if has_p:
            labels = ["Discrete\n(8-grid)", "Continuous\n(CDF M=128)", "Pressure\n(CDF + 64-ring)"]
            vals = [float(row["irqware_d"]), float(row["irqware_c"]), float(row["irqware_p"])]
            cols = [LOCK_COLORS["irqware_d"], LOCK_COLORS["irqware_c"], LOCK_COLORS["irqware_p"]]
        else:
            labels = ["Discrete\n(8-grid CDF)", "Continuous\n(O(M log M), M=128)"]
            vals = [float(row["irqware_d"]), float(row["irqware_c"])]
            cols = [LOCK_COLORS["irqware_d"], LOCK_COLORS["irqware_c"]]
        bars = ax.bar(labels, vals, width=0.45, color=cols)
        ax.set_ylabel("CDF Solver Time (µs / 10 ms tick)")
        ax.set_title("Control Plane Solver Overhead (CPU 4)")
        ax.set_ylim(0, max(vals) * 1.35)
        for bar in bars:
            h = bar.get_height()
            ax.annotate(f"{h:.3f} µs", (bar.get_x() + bar.get_width() / 2, h),
                        ha="center", va="bottom", fontsize=8.8, xytext=(0, 3), textcoords="offset points")

    cpark_txt = (
        f"Calibrated C_park:\n"
        f"  median = {meta.get('cpark_median_us', meta.get('cpark_used_us', 18)):.2f} µs\n"
        f"  mean   = {meta.get('cpark_mean_us', 0):.2f} µs\n"
        f"  p99    = {meta.get('cpark_p99_us', 0):.2f} µs"
    )
    ax.text(0.97, 0.95, cpark_txt, transform=ax.transAxes, ha="right", va="top",
            fontsize=8.5, bbox=dict(boxstyle="round,pad=0.4", facecolor="#f4f6f8", edgecolor="#888"))

    fig.suptitle("Fig 0. Data Plane / Control Plane Overhead & C_park Calibration", y=1.02)
    fig.tight_layout()
    out = fig_dir / "fig0_overhead_table.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig1_mgf(df: pd.DataFrame, in_dir: Path, fig_dir: Path) -> bool:
    sub = df[(df["exp"] == 1) & (df["lock"] == "ttas")].copy()
    if sub.empty:
        print("[skip] fig1_mgf_variance.png (no Exp 1 rows)")
        return False

    conds = [c for c in ("paced", "med", "heavy") if c in sub["cond"].unique()]
    if not conds:
        return False

    cs_exp1 = int(sub["cs_us"].mode().iloc[0])
    fig, axes = plt.subplots(1, 2, figsize=(11.2, 4.3))

    theo_vals, emp_vals, soft_pcts = [], [], []
    cdf_data: Dict[str, np.ndarray] = {}

    for c in conds:
        crows = sub[sub["cond"] == c]
        t_list, e_list, s_list = [], [], []
        for _, r in crows.iterrows():
            sp = in_dir / f"{r['tag']}_samples.csv"
            if not sp.exists():
                continue
            sdf = pd.read_csv(sp)
            c0 = sdf[sdf["core"] == 0]
            if c0.empty:
                continue
            walls_us = c0["wall_hold_ns"].to_numpy() / 1000.0
            emp_var = float(np.var(walls_us))
            dur_s = max(1e-3, float(c0["timestamp_ns"].max()) / 1e9)
            lam_per_us = float(r["cpu0_softirq_cnt"]) / (dur_s * 1e6)
            cs_us = float(r["cs_us"])
            e_d2 = float(r["cpu0_E_D2_us2"])
            theo_var = lam_per_us * cs_us * e_d2
            t_list.append(theo_var)
            e_list.append(emp_var)
            s_list.append(100.0 * float(r["cpu0_softirq_ns"]) / (dur_s * 1e9))
            if c not in cdf_data:
                cdf_data[c] = np.sort(walls_us)
        theo_vals.append(float(np.median(t_list)) if t_list else 0.0)
        emp_vals.append(float(np.median(e_list)) if e_list else 0.0)
        soft_pcts.append(float(np.median(s_list)) if s_list else 0.0)

    ax = axes[0]
    x = np.arange(len(conds))
    w = 0.35
    ax.bar(x - w / 2, theo_vals, w, label=r"Theory: $\lambda \cdot c \cdot \mathbb{E}[D^2]$", color="#2b8cbe")
    ax.bar(x + w / 2, emp_vals, w, label=r"Empirical: $\mathrm{Var}(\mathrm{wall\_hold})$", color="#d95f02")
    ax.set_xticks(x)
    ax.set_xticklabels([f"{c.capitalize()}\n(SoftIRQ≈{p:.1f}%)" for c, p in zip(conds, soft_pcts)])
    ax.set_ylabel("Variance (µs²)")
    ax.set_title("Same Avg Load, Exploding 2nd Moment E[D²]")
    ax.legend(frameon=True)

    ax = axes[1]
    palette = {"paced": "#1b9e77", "med": "#7570b3", "heavy": "#d95f02"}
    for c in conds:
        if c not in cdf_data:
            continue
        arr = cdf_data[c]
        y = 1.0 - (np.arange(1, len(arr) + 1) / float(len(arr)))
        p99 = float(np.percentile(arr, 99))
        ax.plot(arr, np.maximum(y, 1e-4), label=f"{c.capitalize()} (P99={p99:.1f} µs)",
                color=palette.get(c, "#333"), linewidth=2.0)
    ax.set_yscale("log")
    ax.set_ylim(5e-4, 1.05)
    ax.axhline(0.01, color="#555", linestyle="--", linewidth=1.0, label="P99 line (0.01)")
    ax.set_xlabel("CPU 0 Lock Hold Time wall_hold (µs)")
    ax.set_ylabel("Tail Probability P(Hold > x)")
    ax.set_title(f"Empirical Hold-Time Tail (TTAS, cs={cs_exp1}µs)")
    ax.legend(frameon=True)

    fig.suptitle(f"Fig 1. MGF Variance Proof — Paced vs Burst at Equal Average Load (cs={cs_exp1}µs)", y=1.02)
    fig.tight_layout()
    out = fig_dir / "fig1_mgf_variance.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig2_main_7locks(df: pd.DataFrame, fig_dir: Path, main_cs: int) -> bool:
    sub = df[df["exp"] == 2].copy()
    if sub.empty:
        print("[skip] fig2_main_7locks.png (no Exp 2 rows)")
        return False

    conds = ordered_conds(sub["cond"].unique().tolist())
    locks = [l for l in LOCK_ORDER if l in sub["lock"].unique()]
    if not conds or not locks:
        return False

    fig_w = max(13.0, 2.2 * len(conds) + 4.5)
    fig, axes = plt.subplots(2, 2, figsize=(fig_w, 8.6))
    x = np.arange(len(conds))
    w = 0.82 / max(1, len(locks))

    def grouped_bars(ax, col: str, scale: float, ylabel: str, title: str, logy: bool = False):
        for li, lock in enumerate(locks):
            meds, lo, hi = [], [], []
            for cond in conds:
                s = sub[(sub["cond"] == cond) & (sub["lock"] == lock)][col] * scale
                m, l_err, h_err = med_iqr(s)
                meds.append(m)
                lo.append(l_err)
                hi.append(h_err)
            offset = (li - (len(locks) - 1) / 2.0) * w
            ax.bar(x + offset, meds, w, yerr=[lo, hi], capsize=2,
                   label=LOCK_LABELS.get(lock, lock), color=LOCK_COLORS.get(lock, "#555"),
                   edgecolor="white", linewidth=0.4)
        ax.set_xticks(x)
        ax.set_xticklabels([c.capitalize() for c in conds])
        ax.set_ylabel(ylabel)
        ax.set_title(title)
        if logy:
            ax.set_yscale("log")

    grouped_bars(axes[0, 0], "total_lock_ops_s", 1e-3, "Lock Throughput (k ops/s)", f"(a) Lock Throughput (cs={main_cs}µs)")
    axes[0, 0].legend(ncol=2, frameon=True, loc="best")

    grouped_bars(axes[0, 1], "avg_bg_cpu_pct", 1.0, "Avg BG Worker CPU (%)", "(b) Background Worker Preservation (B1..B3)")

    grouped_bars(axes[1, 0], "p99_wait_ns", 1e-3, "Lock Wait P99 (µs)", "(c) Lock Wait Tail Latency P99", logy=True)

    # (d) Mode A (fifo99) vs Mode B (heavy) FlexGuard Blind-Spot Contrast
    ax = axes[1, 1]
    contrast_locks = [l for l in ("ttas", "flexguard", "irqware_d", "irqware_c", "irqware_p") if l in sub["lock"].unique()]
    contrast_conds = [c for c in ("fifo99", "heavy") if c in sub["cond"].unique()]
    if contrast_locks and contrast_conds:
        cx = np.arange(len(contrast_conds))
        cw = 0.72 / len(contrast_locks)
        for li, lock in enumerate(contrast_locks):
            meds, lo, hi = [], [], []
            for cond in contrast_conds:
                s = sub[(sub["cond"] == cond) & (sub["lock"] == lock)]["avg_bg_cpu_pct"]
                m, l_err, h_err = med_iqr(s)
                meds.append(m)
                lo.append(l_err)
                hi.append(h_err)
            offset = (li - (len(contrast_locks) - 1) / 2.0) * cw
            bars = ax.bar(cx + offset, meds, cw, yerr=[lo, hi], capsize=2,
                          label=LOCK_LABELS.get(lock, lock), color=LOCK_COLORS.get(lock, "#555"))
            for bar in bars:
                h = bar.get_height()
                ax.annotate(f"{h:.1f}%", (bar.get_x() + bar.get_width() / 2, h),
                            ha="center", va="bottom", fontsize=8, xytext=(0, 2), textcoords="offset points")
        ax.set_xticks(cx)
        ax.set_xticklabels([
            "Mode A: fifo99\n(sched_switch Preemption)" if c == "fifo99" else "Mode B: veth Heavy\n(Inline NET_RX_SOFTIRQ)"
            for c in contrast_conds
        ])
        ax.set_ylabel("Avg BG Worker CPU (%)")
        ax.set_title("(d) FlexGuard Blind-Spot: Mode A vs Mode B")
        ax.legend(frameon=True)
    else:
        ax.set_visible(False)

    fig.suptitle(f"Fig 2. Main 7-Lock Comparison across SoftIRQ Regimes (cs_us = {main_cs})", y=1.01)
    fig.tight_layout()
    out = fig_dir / "fig2_main_7locks.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig3_heatmap(df: pd.DataFrame, fig_dir: Path, meta: Dict) -> bool:
    sub = df[df["exp"].isin([2, 3]) & (df["cond"] != "fifo99")].copy()
    cs_list = sorted(int(c) for c in sub["cs_us"].dropna().unique())
    conds = ordered_conds(sub["cond"].dropna().unique().tolist())
    core_locks = [l for l in CORE_LOCKS if l in sub["lock"].unique()]
    if len(cs_list) < 2 or len(conds) < 2 or not core_locks:
        print("[skip] fig3_heatmap_2d.png (need multi-cs & multi-burst rows)")
        return False

    cpark_us = float(meta.get("cpark_used_us", 18.0))
    winner_idx = np.zeros((len(cs_list), len(conds)), dtype=int)
    cell_text: List[List[str]] = [["" for _ in conds] for _ in cs_list]

    for ri, cs in enumerate(cs_list):
        for ci, cond in enumerate(conds):
            cell = sub[(sub["cs_us"] == cs) & (sub["cond"] == cond) & (sub["lock"].isin(core_locks))]
            if cell.empty:
                cell_text[ri][ci] = "N/A"
                continue
            agg = cell.groupby("lock")[["total_lock_ops_s", "avg_bg_cpu_pct"]].median()
            max_lock = max(1e-6, float(agg["total_lock_ops_s"].max()))
            max_bg = float(agg["avg_bg_cpu_pct"].max())
            best_lock, best_score = "", -1.0
            for lk, r in agg.iterrows():
                norm_l = float(r["total_lock_ops_s"]) / max_lock
                norm_b = (float(r["avg_bg_cpu_pct"]) / max_bg) if max_bg > 1.0 else 0.0
                score = norm_l if (cond == "none" and cs < cpark_us) else (0.65 * norm_l + 0.35 * norm_b)
                if score > best_score:
                    best_score = score
                    best_lock = str(lk)
            winner_idx[ri, ci] = core_locks.index(best_lock)
            w_row = agg.loc[best_lock]
            cell_text[ri][ci] = (
                f"{LOCK_LABELS.get(best_lock, best_lock)}\n"
                f"{w_row['total_lock_ops_s']/1e3:.1f}k | BG {w_row['avg_bg_cpu_pct']:.0f}%"
            )

    fig_w = max(13.0, 1.55 * len(conds) + 5.0)
    fig_h = max(4.8, 0.85 * len(cs_list) + 1.8)
    fig, axes = plt.subplots(1, 2, figsize=(fig_w, fig_h), gridspec_kw={"width_ratios": [1.55, 1.0]})

    ax = axes[0]
    cmap = ListedColormap([LOCK_COLORS[l] for l in core_locks])
    ax.imshow(winner_idx, cmap=cmap, vmin=0, vmax=len(core_locks) - 1, aspect="auto", alpha=0.84)
    ax.set_xticks(np.arange(len(conds)))
    ax.set_xticklabels([c.capitalize() for c in conds])
    ax.set_yticks(np.arange(len(cs_list)))
    ax.set_yticklabels([f"cs = {c} µs" for c in cs_list])
    ax.set_title("(a) 2D Regime Winner Map (Pareto Score: 0.65 Lock + 0.35 BG)")
    ax.grid(False)

    # Horizontal divider marking C_park boundary between cs < C_park and cs >= C_park
    below = [i for i, c in enumerate(cs_list) if c < cpark_us]
    above = [i for i, c in enumerate(cs_list) if c >= cpark_us]
    if below and above:
        ax.axhline(below[-1] + 0.5, color="white", linestyle="--", linewidth=2.0)

    txt_fs = 7.3 if len(conds) >= 6 else 8.4
    for ri in range(len(cs_list)):
        for ci in range(len(conds)):
            ax.text(ci, ri, cell_text[ri][ci], ha="center", va="center",
                    fontsize=txt_fs, fontweight="bold", color="white",
                    bbox=dict(boxstyle="round,pad=0.20", facecolor="black", alpha=0.38, edgecolor="none"))

    # Right: Zero-IRQ Overhead vs TTAS across cs_us
    ax = axes[1]
    none_sub = sub[sub["cond"] == "none"]
    ovh_d, ovh_c, bg_c = [], [], []
    for cs in cs_list:
        t_med = float(none_sub[(none_sub["cs_us"] == cs) & (none_sub["lock"] == "ttas")]["total_lock_ops_s"].median())
        d_med = float(none_sub[(none_sub["cs_us"] == cs) & (none_sub["lock"] == "irqware_d")]["total_lock_ops_s"].median())
        c_med = float(none_sub[(none_sub["cs_us"] == cs) & (none_sub["lock"] == "irqware_c")]["total_lock_ops_s"].median())
        c_bg = float(none_sub[(none_sub["cs_us"] == cs) & (none_sub["lock"] == "irqware_c")]["avg_bg_cpu_pct"].median())
        ovh_d.append(100.0 * (t_med - d_med) / t_med if t_med > 0 and not np.isnan(d_med) else 0.0)
        ovh_c.append(100.0 * (t_med - c_med) / t_med if t_med > 0 and not np.isnan(c_med) else 0.0)
        bg_c.append(0.0 if np.isnan(c_bg) else c_bg)

    x = np.arange(len(cs_list))
    w = 0.34
    ax.bar(x - w / 2, ovh_d, w, label="IRQware-D", color=LOCK_COLORS["irqware_d"])
    ax.bar(x + w / 2, ovh_c, w, label="IRQware-C", color=LOCK_COLORS["irqware_c"])
    ax.axhline(3.0, color="#c0392b", linestyle="--", linewidth=1.2, label="3.0% Spin-Zone Limit")
    ax.axhline(0.0, color="#333", linewidth=0.8)
    if below and above:
        ax.axvline(below[-1] + 0.5, color="#2c3e50", linestyle=":", linewidth=1.4, label=f"C_park ≈ {cpark_us:.0f}µs")
    ax.set_xticks(x)
    ax.set_xticklabels([f"{c}µs\n(BG {b:.0f}%)" for c, b in zip(cs_list, bg_c)], fontsize=8.2)
    ax.set_ylabel("Zero-IRQ Throughput Diff vs TTAS (%)")
    ax.set_title("(b) Zero-IRQ Spin Overhead (cs < C_park) vs Intentional Park (cs > C_park)")
    ax.legend(frameon=True, fontsize=8.0)

    fig.suptitle(f"Fig 3. {len(cs_list)}×{len(conds)} Break-even Heatmap & Zero-IRQ Overhead Across CS Lengths", y=1.02)
    fig.tight_layout()
    out = fig_dir / "fig3_heatmap_2d.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig4_dynamic_step(df: pd.DataFrame, in_dir: Path, fig_dir: Path, meta: Dict) -> bool:
    sub = df[df["exp"] == 4].copy()
    if sub.empty:
        print("[skip] fig4_dynamic_step.png (no Exp 4 rows)")
        return False

    cpark_us = float(meta.get("cpark_used_us", 18.0))
    cs_exp4 = int(sub["cs_us"].mode().iloc[0])
    fig, axes = plt.subplots(3, 1, figsize=(11.4, 8.5), sharex=True)

    for ax in axes:
        ax.axvspan(3000, 6000, color="#fce8e6", alpha=0.55, label="Heavy Burst ON" if ax is axes[0] else None)
        ax.axvspan(9000, 12000, color="#fce8e6", alpha=0.55)

    ax1r = axes[1].twinx()
    for lk, col in (("irqware_d", LOCK_COLORS["irqware_d"]), ("irqware_c", LOCK_COLORS["irqware_c"])):
        rows = sub[sub["lock"] == lk]
        if rows.empty:
            continue
        tag = rows.iloc[0]["tag"]
        cp = in_dir / f"{tag}_ctrl_trace.csv"
        if not cp.exists():
            continue
        cdf = pd.read_csv(cp)
        if lk == "irqware_c":
            axes[0].plot(cdf["time_ms"], cdf["cpu0_irq_pressure"] * 100.0, color="#2c3e50",
                         linewidth=1.5, label="CPU 0 IRQ Pressure (%)")
            ax0r = axes[0].twinx()
            ax0r.plot(cdf["time_ms"], cdf["cpu0_mean_D_us"], color="#d95f02",
                      linewidth=1.1, alpha=0.75, label="Mean SoftIRQ D (µs)")
            ax0r.set_ylabel("Mean SoftIRQ D (µs)", color="#d95f02")
            ax0r.grid(False)
            axes[1].plot(cdf["time_ms"], cdf["tau_base_us"], color=col, linewidth=1.8,
                         label="IRQware-C tau_base (µs)")
            ax1r.plot(cdf["time_ms"], cdf["in_irq_budget_or_exp_us"], color="#8c2d04", linestyle=":",
                      linewidth=1.6, alpha=0.9, label="IRQware-C EWMA exp_D (µs, right)")
        else:
            axes[1].plot(cdf["time_ms"], cdf["tau_base_us"], color=col, linestyle="--", alpha=0.75,
                         linewidth=1.5, label="IRQware-D tau_base (µs)")
            axes[1].plot(cdf["time_ms"], cdf["in_irq_budget_or_exp_us"], color=col, linewidth=2.0,
                         label="IRQware-D in-IRQ budget (µs)")

    ax1r.axhline(cpark_us, color="#c0392b", linestyle="-.", linewidth=1.0, alpha=0.7, label=f"C_park={cpark_us:.0f}µs")
    ax1r.set_ylabel("IRQware-C Expected IRQ D (µs)", color="#8c2d04")
    ax1r.grid(False)

    axes[0].set_ylabel("IRQ Pressure (%)")
    axes[0].set_title(f"(a) CPU 0 SoftIRQ Telemetry (10 ms Control Plane, cs={cs_exp4}µs)")
    axes[0].legend(loc="upper left", frameon=True)

    axes[1].set_ylabel("Spin Budget (µs)")
    axes[1].set_title("(b) Online Policy Adaptation: Spin Budget (left) vs EWMA Expected IRQ D (right)")
    h1, l1 = axes[1].get_legend_handles_labels()
    h2, l2 = ax1r.get_legend_handles_labels()
    axes[1].legend(h1 + h2, l1 + l2, ncol=2, loc="upper right", frameon=True, fontsize=8.0)

    for lk in ("ttas", "flexguard", "irqware_d", "irqware_c", "irqware_p"):
        rows = sub[sub["lock"] == lk]
        if rows.empty:
            continue
        tag = rows.iloc[0]["tag"]
        sp = in_dir / f"{tag}_samples.csv"
        if not sp.exists():
            continue
        sdf = pd.read_csv(sp)
        sdf["bin_ms"] = (sdf["timestamp_ns"] // 250_000_000) * 250 + 125
        grp = sdf.groupby("bin_ms")["lock_wait_ns"].quantile(0.99) / 1000.0
        axes[2].plot(grp.index, grp.values, label=LOCK_LABELS[lk],
                     color=LOCK_COLORS[lk], linewidth=1.8)

    axes[2].set_xlabel("Elapsed Measurement Time (ms)")
    axes[2].set_ylabel("Rolling Wait P99 (µs)")
    axes[2].set_title("(c) Rolling 250 ms Lock Wait P99 Across 0% <-> Heavy Step Transitions")
    axes[2].legend(ncol=4, frameon=True)

    fig.suptitle(f"Fig 4. Exp 4 — Dynamic ON/OFF Step Adaptation (12 s, 3 s Toggle, cs={cs_exp4}µs)", y=1.01)
    fig.tight_layout()
    out = fig_dir / "fig4_dynamic_step.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig5_ablation(df: pd.DataFrame, pc_df: Optional[pd.DataFrame], fig_dir: Path, main_cs: int) -> bool:
    sub = df[df["exp"].isin([2, 3]) & df["lock"].isin(["irqware_d", "irqware_c"]) & (df["cond"] != "fifo99")].copy()
    if sub.empty:
        print("[skip] fig5_discrete_vs_continuous.png (no irqware_d/c Exp 2/3 rows)")
        return False

    conds = ordered_conds(sub["cond"].dropna().unique().tolist())
    cs_list = sorted(int(c) for c in sub["cs_us"].dropna().unique())
    if not conds or not cs_list:
        return False

    cs_main = main_cs if main_cs in cs_list else cs_list[len(cs_list) // 2]
    s_main = sub[sub["cs_us"] == cs_main]
    main_conds = ordered_conds(s_main["cond"].dropna().unique().tolist())

    fig, axes = plt.subplots(2, 2, figsize=(12.8, 8.2))
    x = np.arange(len(main_conds))
    w = 0.35

    for ax, col, scale, ylabel, title in (
        (axes[0, 0], "total_lock_ops_s", 1e-3, "Lock Throughput (k ops/s)", f"(a) Lock Throughput @ cs={cs_main}µs"),
        (axes[0, 1], "avg_bg_cpu_pct", 1.0, "Avg BG Worker CPU (%)", f"(b) BG CPU Preservation @ cs={cs_main}µs"),
    ):
        for li, lk in enumerate(("irqware_d", "irqware_c")):
            meds, lo, hi = [], [], []
            for cond in main_conds:
                m, l_e, h_e = med_iqr(s_main[(s_main["cond"] == cond) & (s_main["lock"] == lk)][col] * scale)
                meds.append(m)
                lo.append(l_e)
                hi.append(h_e)
            ax.bar(x + (li - 0.5) * w, meds, w, yerr=[lo, hi], capsize=2,
                   label=LOCK_LABELS[lk], color=LOCK_COLORS[lk])
        ax.set_xticks(x)
        ax.set_xticklabels([c.capitalize() for c in main_conds])
        ax.set_ylabel(ylabel)
        ax.set_title(title)
        ax.legend(frameon=True)

    target_cond = "boundary" if "boundary" in conds else ("heavy" if "heavy" in conds else conds[-1])
    sb = sub[sub["cond"] == target_cond]
    xc = np.arange(len(cs_list))
    ax = axes[1, 0]
    for li, lk in enumerate(("irqware_d", "irqware_c")):
        meds, lo, hi = [], [], []
        for cs in cs_list:
            m, l_e, h_e = med_iqr(sb[(sb["cs_us"] == cs) & (sb["lock"] == lk)]["p99_wait_ns"] * 1e-3)
            meds.append(m)
            lo.append(l_e)
            hi.append(h_e)
        ax.bar(xc + (li - 0.5) * w, meds, w, yerr=[lo, hi], capsize=2,
               label=LOCK_LABELS[lk], color=LOCK_COLORS[lk])
    ax.set_xticks(xc)
    ax.set_xticklabels([f"{c}µs" for c in cs_list])
    ax.set_ylabel("Lock Wait P99 (µs)")
    ax.set_title(f"(c) Wait P99 Across CS Lengths ({target_cond.capitalize()} IRQ)")
    ax.legend(frameon=True)

    # Bottom-right: Waiter vol_csw rate (L1..L3 parks/sec, normalized by run duration)
    ax = axes[1, 1]
    if pc_df is not None and not pc_df.empty:
        waiters = pc_df[pc_df["core"].isin([1, 2, 3])].groupby("tag")["vol_csw"].sum().reset_index()
        merged = s_main.merge(waiters, on="tag", how="left")
        # Normalize parks by actual measurement duration (Exp 2=5s vs Exp 3=3s in standard preset)
        def infer_dur_s(row) -> float:
            # Prefer exact duration if present in meta/samples; fallback to preset defaults
            return 3.0 if int(row["exp"]) == 3 else 5.0
        merged["parks_per_s"] = merged.apply(
            lambda r: float(r["vol_csw"]) / max(1.0, infer_dur_s(r)) if pd.notna(r["vol_csw"]) else 0.0,
            axis=1,
        )
        for li, lk in enumerate(("irqware_d", "irqware_c")):
            meds, lo, hi = [], [], []
            for cond in main_conds:
                m, l_e, h_e = med_iqr(merged[(merged["cond"] == cond) & (merged["lock"] == lk)]["parks_per_s"])
                meds.append(m)
                lo.append(l_e)
                hi.append(h_e)
            ax.bar(x + (li - 0.5) * w, meds, w, yerr=[lo, hi], capsize=2,
                   label=LOCK_LABELS[lk], color=LOCK_COLORS[lk])
        ax.set_xticks(x)
        ax.set_xticklabels([c.capitalize() for c in main_conds])
        ax.set_ylabel("Waiter Park Rate (L1..L3 parks/s)")
        ax.set_title(f"(d) Voluntary Park Rate (L1..L3) @ cs={cs_main}µs")
        ax.legend(frameon=True)
    else:
        ax.set_visible(False)

    fig.suptitle("Fig 5. Discrete (IRQware-D) vs Continuous (IRQware-C) Ablation", y=1.01)
    fig.tight_layout()
    out = fig_dir / "fig5_discrete_vs_continuous.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig6_pareto_frontier(df: pd.DataFrame, fig_dir: Path, main_cs: int) -> bool:
    """
    Fig 6. Multi-Regime Pareto Frontier Analysis across all (cs_us, burst) points:
      (a) Normalized Lock Throughput (% of TTAS) vs BG CPU (%) across ALL (cs, burst) cells + Global Pareto Front
      (b) Lock Throughput (k ops/s) vs Wait Tail P99 (µs) @ main_cs (under IRQ) + Pareto Front
      (c) Burst-Intensity Trajectory @ main_cs (none -> light -> short -> med -> boundary -> heavy -> extreme)
      (d) CS-Length Trajectory @ Boundary/Heavy IRQ (3 -> 8 -> 12 -> 16 -> 25 -> 60 µs)
    """
    sub = df[df["exp"].isin([2, 3]) & (df["cond"] != "fifo99")].copy()
    if sub.empty:
        print("[skip] fig6_pareto_frontier.png (no Exp 2/3 rows)")
        return False

    agg = sub.groupby(["cs_us", "cond", "lock"])[
        ["total_lock_ops_s", "avg_bg_cpu_pct", "p50_wait_ns", "p99_wait_ns"]
    ].median().reset_index()

    # Normalize lock throughput within each (cs_us, cond) cell relative to max (typically TTAS)
    max_per_cell = agg.groupby(["cs_us", "cond"])["total_lock_ops_s"].transform("max")
    agg["norm_lock_pct"] = 100.0 * agg["total_lock_ops_s"] / np.maximum(max_per_cell, 1e-6)

    # Identify per-cell Pareto optimality (maximizing total_lock_ops_s & avg_bg_cpu_pct)
    agg["is_pareto_cell"] = False
    for (cs, cond), grp in agg.groupby(["cs_us", "cond"]):
        mask = pareto_mask_max_max(grp["total_lock_ops_s"].to_numpy(), grp["avg_bg_cpu_pct"].to_numpy())
        agg.loc[grp.index, "is_pareto_cell"] = mask

    agg.to_csv(fig_dir / "pareto_points.csv", index=False)
    print(f"[ok] {fig_dir / 'pareto_points.csv'}")

    fig, axes = plt.subplots(2, 2, figsize=(13.6, 9.4))

    # (a) All IRQ points: Normalized Lock Throughput (%) vs BG CPU (%) + Global Pareto Frontier
    ax = axes[0, 0]
    irq_pts = agg[agg["cond"] != "none"].copy()
    if irq_pts.empty:
        irq_pts = agg.copy()
    for lk in LOCK_ORDER:
        pts = irq_pts[irq_pts["lock"] == lk]
        if pts.empty:
            continue
        sz = 85 if lk in ("irqware_d", "irqware_c") else 48
        ax.scatter(pts["norm_lock_pct"], pts["avg_bg_cpu_pct"],
                   s=sz, alpha=0.78, color=LOCK_COLORS[lk], marker=LOCK_MARKERS[lk],
                   edgecolors="black" if lk in ("irqware_d", "irqware_c") else "white",
                   linewidths=0.6, label=LOCK_LABELS[lk])

    # Global Pareto frontier over all IRQ points
    gmask = pareto_mask_max_max(irq_pts["norm_lock_pct"].to_numpy(), irq_pts["avg_bg_cpu_pct"].to_numpy())
    front = irq_pts[gmask].sort_values("norm_lock_pct")
    if len(front) >= 2:
        ax.plot(front["norm_lock_pct"], front["avg_bg_cpu_pct"],
                color="#111111", linestyle="--", linewidth=1.8, label="Pareto Frontier")
    ax.set_xlabel("Relative Lock Throughput (% of Cell Max)")
    ax.set_ylabel("Avg BG Worker CPU Preservation (%)")
    ax.set_title(f"(a) Global Pareto Space Across All IRQ Regimes ({len(irq_pts)} pts)")
    ax.set_xlim(0, 108)
    ax.set_ylim(-3, max(70, float(irq_pts["avg_bg_cpu_pct"].max()) + 6))
    ax.legend(ncol=2, frameon=True, loc="lower left", fontsize=8.0)

    # (b) Throughput vs Tail Latency (P99 Wait) @ main_cs under IRQ (upper-left = better)
    ax = axes[0, 1]
    s_main_irq = agg[(agg["cs_us"] == main_cs) & (agg["cond"] != "none")].copy()
    if s_main_irq.empty:
        s_main_irq = irq_pts.copy()
    for lk in LOCK_ORDER:
        pts = s_main_irq[s_main_irq["lock"] == lk]
        if pts.empty:
            continue
        sz = 95 if lk in ("irqware_d", "irqware_c") else 55
        ax.scatter(pts["p99_wait_ns"] / 1e3, pts["total_lock_ops_s"] / 1e3,
                   s=sz, alpha=0.82, color=LOCK_COLORS[lk], marker=LOCK_MARKERS[lk],
                   edgecolors="black" if lk in ("irqware_d", "irqware_c") else "white",
                   linewidths=0.6, label=LOCK_LABELS[lk])
    # Pareto front: minimize p99_wait_ns (-p99), maximize total_lock_ops_s
    tmask = pareto_mask_max_max(-s_main_irq["p99_wait_ns"].to_numpy(), s_main_irq["total_lock_ops_s"].to_numpy())
    tfront = s_main_irq[tmask].sort_values("p99_wait_ns")
    if len(tfront) >= 2:
        ax.plot(tfront["p99_wait_ns"] / 1e3, tfront["total_lock_ops_s"] / 1e3,
                color="#111111", linestyle="--", linewidth=1.8, label="Pareto Frontier")
    ax.set_xscale("log")
    ax.set_xlabel("Lock Wait Tail Latency P99 (µs, Lower = Better)")
    ax.set_ylabel("Lock Throughput (k ops/s, Higher = Better)")
    ax.set_title(f"(b) Throughput vs Tail Latency Pareto @ cs={main_cs}µs (Upper-Left = Ideal)")
    ax.legend(ncol=2, frameon=True, loc="best", fontsize=8.0)

    # (c) Burst-Intensity Trajectory @ main_cs
    ax = axes[1, 0]
    s_main = agg[agg["cs_us"] == main_cs]
    b_order = ordered_conds(s_main["cond"].unique().tolist())
    for lk in CORE_LOCKS:
        pts = s_main[s_main["lock"] == lk].set_index("cond").reindex(b_order).dropna()
        if pts.empty:
            continue
        xs = pts["total_lock_ops_s"].to_numpy() / 1e3
        ys = pts["avg_bg_cpu_pct"].to_numpy()
        ax.plot(xs, ys, color=LOCK_COLORS[lk], marker=LOCK_MARKERS[lk], linewidth=2.0,
                markersize=7 if lk in ("irqware_d", "irqware_c") else 5.5, label=LOCK_LABELS[lk])
        # Label endpoints (start=none, end=heaviest) for IRQware-C
        if lk == "irqware_c" and len(pts) >= 2:
            ax.annotate(pts.index[0], (xs[0], ys[0]), textcoords="offset points", xytext=(6, 4), fontsize=7.5, color="#8c2d04")
            ax.annotate(pts.index[-1], (xs[-1], ys[-1]), textcoords="offset points", xytext=(6, -10), fontsize=7.5, color="#8c2d04")
    ax.set_xlabel("Lock Throughput (k ops/s)")
    ax.set_ylabel("Avg BG Worker CPU (%)")
    b_title = f"{b_order[0]} → … → {b_order[-1]}" if len(b_order) >= 2 else (b_order[0] if b_order else "N/A")
    ax.set_title(f"(c) Burst Trajectory @ cs={main_cs}µs ({b_title})")
    ax.legend(frameon=True, loc="best")

    # (d) CS-Length Trajectory @ Boundary or Heavy IRQ
    ax = axes[1, 1]
    avail_conds = ordered_conds(agg["cond"].unique().tolist())
    traj_cond = "heavy" if "heavy" in avail_conds else ("boundary" if "boundary" in avail_conds else (avail_conds[-1] if avail_conds else "none"))
    s_traj = agg[agg["cond"] == traj_cond]
    cs_order = sorted(int(c) for c in s_traj["cs_us"].unique())
    for lk in CORE_LOCKS:
        pts = s_traj[s_traj["lock"] == lk].set_index("cs_us").reindex(cs_order).dropna()
        if pts.empty:
            continue
        xs = pts["norm_lock_pct"].to_numpy()
        ys = pts["avg_bg_cpu_pct"].to_numpy()
        ax.plot(xs, ys, color=LOCK_COLORS[lk], marker=LOCK_MARKERS[lk], linewidth=2.0,
                markersize=7 if lk in ("irqware_d", "irqware_c") else 5.5, label=LOCK_LABELS[lk])
        if lk == "irqware_c":
            for cs_v, xv, yv in zip(pts.index, xs, ys):
                ax.annotate(f"{int(cs_v)}µs", (xv, yv), textcoords="offset points", xytext=(5, 4), fontsize=7.5, color="#8c2d04")
    ax.set_xlabel("Relative Lock Throughput (% of Cell Max)")
    ax.set_ylabel("Avg BG Worker CPU (%)")
    cs_title = f"{cs_order[0]} → {cs_order[-1]} µs" if len(cs_order) >= 2 else (f"{cs_order[0]} µs" if cs_order else "N/A")
    ax.set_title(f"(d) CS-Length Phase Transition @ {traj_cond.capitalize()} IRQ ({cs_title})")
    ax.set_xlim(0, 108)
    ax.legend(frameon=True, loc="lower left")

    fig.suptitle("Fig 6. Multi-Regime Pareto Frontier & Spin-to-Park Trajectories", y=1.01)
    fig.tight_layout()
    out = fig_dir / "fig6_pareto_frontier.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig7_envelope_timeseries(df: pd.DataFrame, in_dir: Path, fig_dir: Path, meta: Dict) -> bool:
    """Exp 5 Time-Series: Ground-truth stochastic envelope K(t) vs CPU 0 SoftIRQ & Policy Tracking."""
    sub = df[df["exp"] == 5].copy()
    if sub.empty:
        print("[skip] fig7_envelope_timeseries.png (no Exp 5 rows)")
        return False

    sc_order = [s for s in ("envbimodal", "envmixed", "envstorm", "envmicro") if s in sub["cond"].unique()]
    if not sc_order:
        sc_order = sorted(sub["cond"].dropna().unique().tolist())
    sc = sc_order[0]
    sc_sub = sub[(sub["cond"] == sc) & (sub["rep"] == 1)]
    if sc_sub.empty:
        sc_sub = sub[sub["cond"] == sc]

    cpark_us = float(meta.get("cpark_used_us", 18.0))
    cs_exp5 = int(sc_sub["cs_us"].mode().iloc[0])

    fig, axes = plt.subplots(3, 1, figsize=(12.2, 8.8), sharex=True)

    # Row 1: Ground-truth Envelope K(t) + CPU 0 SoftIRQ Pressure (%)
    env_df = None
    for env_lk in ("irqware_p", "irqware_c"):
        e_rows = sc_sub[sc_sub["lock"] == env_lk]
        if not e_rows.empty:
            ep = in_dir / f"{e_rows.iloc[0]['tag']}_env_trace.csv"
            if ep.exists():
                env_df = pd.read_csv(ep)
                axes[0].fill_between(env_df["time_ms"], 0, env_df["k_sent"], color="#fdae6b", alpha=0.45,
                                     label="Ground-Truth Envelope Burst K(t) (pkts)")
                axes[0].plot(env_df["time_ms"], env_df["k_sent"], color="#d94801", linewidth=1.2)
                axes[0].set_ylabel("Envelope Burst K (pkts)", color="#d94801")
                break

    ax0r = axes[0].twinx() if env_df is not None else axes[0]
    ax1r = axes[1].twinx()

    for lk, col in (("irqware_d", LOCK_COLORS["irqware_d"]), ("irqware_c", LOCK_COLORS["irqware_c"])):
        rows = sc_sub[sc_sub["lock"] == lk]
        if rows.empty:
            continue
        cp = in_dir / f"{rows.iloc[0]['tag']}_ctrl_trace.csv"
        if not cp.exists():
            continue
        cdf = pd.read_csv(cp)
        if lk == "irqware_c":
            ax0r.plot(cdf["time_ms"], cdf["cpu0_irq_pressure"] * 100.0, color="#2c3e50",
                      linewidth=1.3, alpha=0.88, label="CPU 0 IRQ Pressure (%)")
            ax0r.set_ylabel("CPU 0 IRQ Pressure (%)", color="#2c3e50")
            if env_df is not None:
                ax0r.grid(False)
            axes[1].plot(cdf["time_ms"], cdf["tau_base_us"], color=col, linewidth=1.7,
                         label="IRQware-C tau_base (µs)")
            ax1r.plot(cdf["time_ms"], cdf["in_irq_budget_or_exp_us"], color="#8c2d04", linestyle=":",
                      linewidth=1.5, alpha=0.9, label="IRQware-C EWMA exp_D (µs, right)")
        else:
            axes[1].plot(cdf["time_ms"], cdf["tau_base_us"], color=col, linestyle="--", alpha=0.65,
                         linewidth=1.3, label="IRQware-D tau_base (µs)")
            axes[1].plot(cdf["time_ms"], cdf["in_irq_budget_or_exp_us"], color=col, linewidth=1.8,
                         label="IRQware-D in-IRQ budget (µs)")

    axes[0].set_title(f"(a) Stochastic Aperiodic Envelope Waveform K(t) & CPU 0 SoftIRQ Pressure ({sc}, cs={cs_exp5}µs)")
    h0a, l0a = axes[0].get_legend_handles_labels()
    h0b, l0b = (ax0r.get_legend_handles_labels() if ax0r is not axes[0] else ([], []))
    axes[0].legend(h0a + h0b, l0a + l0b, loc="upper right", frameon=True, fontsize=8.2)

    ax1r.axhline(cpark_us, color="#c0392b", linestyle="-.", linewidth=1.0, alpha=0.75, label=f"C_park={cpark_us:.0f}µs")
    ax1r.set_ylabel("IRQware-C EWMA exp_D (µs)", color="#8c2d04")
    ax1r.grid(False)
    axes[1].set_ylabel("Spin Budget (µs)")
    axes[1].set_title("(b) Real-Time Policy Tracking Across Random Width / Height / Frequency Envelopes")
    h1, l1 = axes[1].get_legend_handles_labels()
    h2, l2 = ax1r.get_legend_handles_labels()
    axes[1].legend(h1 + h2, l1 + l2, ncol=2, loc="upper right", frameon=True, fontsize=8.0)

    # Row 3: Rolling 250ms Wait P99
    for lk in ("ttas", "flexguard", "irqware_d", "irqware_c", "irqware_p"):
        rows = sc_sub[sc_sub["lock"] == lk]
        if rows.empty:
            continue
        sp = in_dir / f"{rows.iloc[0]['tag']}_samples.csv"
        if not sp.exists():
            continue
        sdf = pd.read_csv(sp)
        sdf["bin_ms"] = (sdf["timestamp_ns"] // 250_000_000) * 250 + 125
        grp = sdf.groupby("bin_ms")["lock_wait_ns"].quantile(0.99) / 1000.0
        axes[2].plot(grp.index, grp.values, label=LOCK_LABELS[lk], color=LOCK_COLORS[lk], linewidth=1.7)

    axes[2].set_xlabel("Elapsed Measurement Time (ms)")
    axes[2].set_ylabel("Rolling Wait P99 (µs)")
    axes[2].set_title("(c) Rolling 250 ms Lock Wait P99 Under Identical Seeded Random Envelope")
    axes[2].legend(ncol=4, frameon=True)

    fig.suptitle(f"Fig 7. Exp 5 — Stochastic Random Envelope Tracking ({sc}, Seed-Matched Across Locks)", y=1.01)
    fig.tight_layout()
    out = fig_dir / "fig7_envelope_timeseries.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig8_envelope_7locks(df: pd.DataFrame, fig_dir: Path) -> bool:
    """Exp 5 7-Lock Comparison & Pareto Space across Stochastic Envelope Scenarios."""
    sub = df[df["exp"] == 5].copy()
    if sub.empty:
        print("[skip] fig8_envelope_7locks.png (no Exp 5 rows)")
        return False

    sc_order = [s for s in ("envmixed", "envmicro", "envstorm", "envbimodal") if s in sub["cond"].unique()]
    if not sc_order:
        sc_order = sorted(sub["cond"].dropna().unique().tolist())
    sc_labels = {
        "envmixed": "Mixed\n(50-450ms, K=25..320)",
        "envmicro": "Micro-Spikes\n(25-140ms, K=40..280)",
        "envstorm": "Storms\n(150-700ms, K=80..380)",
        "envbimodal": "Bimodal\n(75% Tiny + 25% Heavy)",
    }
    locks = [l for l in LOCK_ORDER if l in sub["lock"].unique()]
    cs_exp5 = int(sub["cs_us"].mode().iloc[0])

    fig, axes = plt.subplots(2, 2, figsize=(13.2, 8.8))
    x = np.arange(len(sc_order))
    w = 0.80 / max(1, len(locks))

    def grouped(ax, col: str, scale: float, ylabel: str, title: str, logy: bool = False):
        for li, lk in enumerate(locks):
            meds, lo, hi = [], [], []
            for sc in sc_order:
                m, l_e, h_e = med_iqr(sub[(sub["cond"] == sc) & (sub["lock"] == lk)][col] * scale)
                meds.append(m)
                lo.append(l_e)
                hi.append(h_e)
            offset = (li - (len(locks) - 1) / 2.0) * w
            ax.bar(x + offset, meds, w, yerr=[lo, hi], capsize=2,
                   label=LOCK_LABELS.get(lk, lk), color=LOCK_COLORS.get(lk, "#555"),
                   edgecolor="white", linewidth=0.4)
        ax.set_xticks(x)
        ax.set_xticklabels([sc_labels.get(s, s) for s in sc_order], fontsize=8.8)
        ax.set_ylabel(ylabel)
        ax.set_title(title)
        if logy:
            ax.set_yscale("log")

    grouped(axes[0, 0], "total_lock_ops_s", 1e-3, "Lock Throughput (k ops/s)", f"(a) Lock Throughput Under Random Envelopes (cs={cs_exp5}µs)")
    axes[0, 0].legend(ncol=2, frameon=True, loc="lower left", fontsize=8.0)

    grouped(axes[0, 1], "avg_bg_cpu_pct", 1.0, "Avg BG Worker CPU (%)", "(b) Background Worker Preservation (TTAS/FlexGuard = 0%)")

    grouped(axes[1, 0], "p99_wait_ns", 1e-3, "Lock Wait P99 (µs)", "(c) Lock Wait Tail Latency P99", logy=True)

    # (d) Envelope Pareto Scatter
    ax = axes[1, 1]
    agg = sub.groupby(["cond", "lock"])[["total_lock_ops_s", "avg_bg_cpu_pct"]].median().reset_index()
    for lk in locks:
        pts = agg[agg["lock"] == lk]
        if pts.empty:
            continue
        sz = 110 if lk in ("irqware_d", "irqware_c") else 65
        ax.scatter(pts["total_lock_ops_s"] / 1e3, pts["avg_bg_cpu_pct"],
                   s=sz, color=LOCK_COLORS[lk], marker=LOCK_MARKERS[lk],
                   edgecolors="black" if lk in ("irqware_d", "irqware_c") else "white",
                   linewidths=0.7, label=LOCK_LABELS[lk])
    mask = pareto_mask_max_max(agg["total_lock_ops_s"].to_numpy(), agg["avg_bg_cpu_pct"].to_numpy())
    front = agg[mask].sort_values("total_lock_ops_s")
    if len(front) >= 2:
        ax.plot(front["total_lock_ops_s"] / 1e3, front["avg_bg_cpu_pct"],
                color="#111111", linestyle="--", linewidth=1.6, label="Pareto Frontier")
    ax.set_xlabel("Lock Throughput (k ops/s)")
    ax.set_ylabel("Avg BG Worker CPU (%)")
    ax.set_title("(d) Random Envelope Pareto Space (Throughput vs BG CPU)")
    ax.legend(ncol=2, frameon=True, loc="best", fontsize=8.0)

    fig.suptitle(f"Fig 8. Exp 5 — Lock Comparison Under Aperiodic Random Envelopes (cs={cs_exp5}µs)", y=1.01)
    fig.tight_layout()
    out = fig_dir / "fig8_envelope_7locks.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig9_irqware_p_dynamics(df: pd.DataFrame, in_dir: Path, fig_dir: Path, meta: Dict) -> bool:
    """Gate 4 Showcase: Dimensionless IRQ Pressure P(t) dynamics & D vs C vs P 3-generation comparison."""
    p_rows = df[df["lock"] == "irqware_p"]
    if p_rows.empty:
        print("[skip] fig9_irqware_p_dynamics.png (no irqware_p rows)")
        return False

    fig, axes = plt.subplots(2, 2, figsize=(13.6, 9.2))
    pcrit = float(meta.get("pressure_pcrit", 0.25))

    # Pick richest dynamic trace for irqware_p (prefer Exp 4 step, else Exp 5 envbimodal/envmixed)
    trace_row = None
    for exp_cand, cond_cand in ((4, "step"), (5, "envbimodal"), (5, "envmixed"), (5, "envstorm")):
        cand = p_rows[(p_rows["exp"] == exp_cand) & (p_rows["cond"] == cond_cand)]
        if not cand.empty:
            trace_row = cand.iloc[0]
            break
    if trace_row is None:
        trace_row = p_rows.iloc[0]

    cp_p = in_dir / f"{trace_row['tag']}_ctrl_trace.csv"
    t_exp = int(trace_row["exp"])
    t_cond = str(trace_row["cond"])

    # (a) Dimensionless IRQ Pressure P(t) & Severity S(t) time-series
    ax = axes[0, 0]
    if cp_p.exists():
        cdf_p = pd.read_csv(cp_p)
        if "pressure_P" in cdf_p.columns:
            ax.plot(cdf_p["time_ms"], cdf_p["pressure_P"], color=LOCK_COLORS["irqware_p"],
                    linewidth=1.8, label="IRQ Pressure P(t) (dimensionless)")
            ax.axhline(pcrit, color="#c0392b", linestyle="--", linewidth=1.2, label=f"P_crit = {pcrit:.2f}")
            axr = ax.twinx()
            axr.plot(cdf_p["time_ms"], cdf_p["severity_S"], color="#8c2d04", linestyle=":",
                     linewidth=1.4, alpha=0.85, label="Severity S(t) = D_eff / C_park (right)")
            axr.axhline(1.0, color="#8c2d04", linestyle="-.", linewidth=0.9, alpha=0.5)
            axr.set_ylabel("Severity S(t) = D_eff / C_park", color="#8c2d04")
            axr.grid(False)
            h1, l1 = ax.get_legend_handles_labels()
            h2, l2 = axr.get_legend_handles_labels()
            ax.legend(h1 + h2, l1 + l2, loc="upper right", frameon=True, fontsize=8.0)
        ax.set_xlabel("Elapsed Measurement Time (ms)")
        ax.set_ylabel("Dimensionless IRQ Pressure P(t)")
        ax.set_title(f"(a) IRQware-P Physical Telemetry: P(t) & S(t) (Exp {t_exp} {t_cond})")

    # (b) Proactive Spin Budget Attenuation: D vs C vs P on same dynamic scenario
    ax = axes[0, 1]
    for lk, ls, lw in (("irqware_d", "--", 1.3), ("irqware_c", ":", 1.6), ("irqware_p", "-", 2.0)):
        cand = df[(df["exp"] == t_exp) & (df["cond"] == t_cond) & (df["lock"] == lk)]
        if cand.empty:
            continue
        cp = in_dir / f"{cand.iloc[0]['tag']}_ctrl_trace.csv"
        if not cp.exists():
            continue
        cdf = pd.read_csv(cp)
        ax.plot(cdf["time_ms"], cdf["tau_base_us"], color=LOCK_COLORS[lk], linestyle=ls,
                linewidth=lw, label=f"{LOCK_LABELS[lk]} normal budget (µs)")
    ax.set_xlabel("Elapsed Measurement Time (ms)")
    ax.set_ylabel("Normal Spin Budget τ_normal (µs)")
    ax.set_title(f"(b) Proactive Budget Attenuation: D vs C vs P (Exp {t_exp} {t_cond})")
    ax.legend(frameon=True, fontsize=8.5)

    # (c) 3-Generation Head-to-Head BG CPU Preservation across all common regimes
    ax = axes[1, 0]
    gen3 = df[df["lock"].isin(["irqware_d", "irqware_c", "irqware_p"]) & df["exp"].isin([2, 5])].copy()
    cond_order = [c for c in ("none", "short", "boundary", "heavy", "fifo99", "envmixed", "envbimodal", "envstorm")
                  if c in gen3["cond"].unique()]
    if cond_order:
        x = np.arange(len(cond_order))
        w = 0.25
        for li, lk in enumerate(("irqware_d", "irqware_c", "irqware_p")):
            meds, lo, hi = [], [], []
            for cond in cond_order:
                m, l_e, h_e = med_iqr(gen3[(gen3["cond"] == cond) & (gen3["lock"] == lk)]["avg_bg_cpu_pct"])
                meds.append(m)
                lo.append(l_e)
                hi.append(h_e)
            ax.bar(x + (li - 1) * w, meds, w, yerr=[lo, hi], capsize=2,
                   label=LOCK_LABELS[lk], color=LOCK_COLORS[lk])
        ax.set_xticks(x)
        ax.set_xticklabels([c.replace("env", "env\n") for c in cond_order], fontsize=8.2)
        ax.set_ylabel("Avg BG Worker CPU Preservation (%)")
        ax.set_title("(c) 3-Generation BG Preservation: D vs C vs P")
        ax.legend(frameon=True)

    # (d) 3-Generation Throughput Retention (% of TTAS) vs BG CPU across IRQ regimes
    ax = axes[1, 1]
    cmp_df = df[df["exp"].isin([2, 5]) & (df["cond"] != "none")].copy()
    if not cmp_df.empty:
        agg = cmp_df.groupby(["exp", "cond", "lock"])[["total_lock_ops_s", "avg_bg_cpu_pct"]].median().reset_index()
        max_l = agg.groupby(["exp", "cond"])["total_lock_ops_s"].transform("max")
        agg["rel_lock_pct"] = 100.0 * agg["total_lock_ops_s"] / np.maximum(max_l, 1e-6)
        for lk in ("ttas", "flexguard", "mutex", "irqware_d", "irqware_c", "irqware_p"):
            pts = agg[agg["lock"] == lk]
            if pts.empty:
                continue
            sz = 120 if lk == "irqware_p" else (90 if lk in ("irqware_d", "irqware_c") else 55)
            ax.scatter(pts["rel_lock_pct"], pts["avg_bg_cpu_pct"], s=sz,
                       color=LOCK_COLORS[lk], marker=LOCK_MARKERS[lk],
                       edgecolors="black" if lk.startswith("irqware") else "white",
                       linewidths=0.7, alpha=0.88, label=LOCK_LABELS[lk])
        ax.set_xlabel("Relative Lock Throughput (% of Regime Max)")
        ax.set_ylabel("Avg BG Worker CPU Preservation (%)")
        ax.set_title("(d) Gate 4 Pareto Space: IRQware-D vs C vs P")
        ax.set_xlim(35, 104)
        ax.legend(ncol=2, frameon=True, loc="lower left", fontsize=8.2)

    fig.suptitle("Fig 9. Gate 4 — IRQware-P Physical Pressure Dynamics & 3-Generation Comparison", y=1.01)
    fig.tight_layout()
    out = fig_dir / "fig9_irqware_p_dynamics.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig10_adversarial(df: pd.DataFrame, pc_df: Optional[pd.DataFrame], fig_dir: Path) -> bool:
    """Exp 6 Adversarial Red-Team Stress Suite: Expose failure boundaries honestly."""
    sub = df[df["exp"] == 6].copy()
    if sub.empty:
        print("[skip] fig10_adversarial_redteam.png (no Exp 6 rows)")
        return False

    conds = [c for c in ("advrss", "advlag", "advtiny", "advcs2") if c in sub["cond"].unique()]
    if not conds:
        conds = sorted(sub["cond"].dropna().unique().tolist())
    cond_labels = {
        "advrss": "All-4-Core RSS\n(rps=0xf, 16 flows)",
        "advlag": "3-7ms Surprise\n(<10ms Phase-Lag)",
        "advtiny": "Tiny 5µs Rain\n(False-Pos Trap)",
        "advcs2": "Ultra-Short CS\n(cs=2µs, Heavy)",
    }
    locks = [l for l in LOCK_ORDER if l in sub["lock"].unique()]

    fig, axes = plt.subplots(2, 2, figsize=(13.6, 9.0))
    x = np.arange(len(conds))
    w = 0.80 / max(1, len(locks))

    # (a) Throughput Retention (% of TTAS)
    ax = axes[0, 0]
    ttas_med = {c: float(sub[(sub["cond"] == c) & (sub["lock"] == "ttas")]["total_lock_ops_s"].median()) for c in conds}
    for li, lk in enumerate(locks):
        vals = []
        for c in conds:
            m = float(sub[(sub["cond"] == c) & (sub["lock"] == lk)]["total_lock_ops_s"].median())
            base = ttas_med.get(c, 1.0)
            vals.append(100.0 * m / base if base > 0 and not np.isnan(m) else 0.0)
        offset = (li - (len(locks) - 1) / 2.0) * w
        ax.bar(x + offset, vals, w, label=LOCK_LABELS[lk], color=LOCK_COLORS[lk], edgecolor="white", linewidth=0.4)
    ax.axhline(97.0, color="#c0392b", linestyle="--", linewidth=1.1, label="97% Retention Line")
    ax.set_xticks(x)
    ax.set_xticklabels([cond_labels.get(c, c) for c in conds], fontsize=8.5)
    ax.set_ylabel("Throughput Retention vs TTAS (%)")
    ax.set_title("(a) Adversarial Throughput Retention (Catches False-Positive Over-Parking)")
    ax.set_ylim(0, 112)
    ax.legend(ncol=3, frameon=True, loc="lower left", fontsize=7.8)

    # (b) BG CPU Preservation (%)
    ax = axes[0, 1]
    for li, lk in enumerate(locks):
        meds, lo, hi = [], [], []
        for c in conds:
            m, l_e, h_e = med_iqr(sub[(sub["cond"] == c) & (sub["lock"] == lk)]["avg_bg_cpu_pct"])
            meds.append(m)
            lo.append(l_e)
            hi.append(h_e)
        offset = (li - (len(locks) - 1) / 2.0) * w
        ax.bar(x + offset, meds, w, yerr=[lo, hi], capsize=2,
               label=LOCK_LABELS[lk], color=LOCK_COLORS[lk], edgecolor="white", linewidth=0.4)
    ax.set_xticks(x)
    ax.set_xticklabels([cond_labels.get(c, c) for c in conds], fontsize=8.5)
    ax.set_ylabel("Avg BG Worker CPU (%)")
    ax.set_title("(b) Background CPU Preservation Under Hostile Conditions")

    # (c) Wait Tail P99 Ratio vs TTAS (Honest Tail-Latency Tradeoff)
    ax = axes[1, 0]
    ttas_p99 = {c: float(sub[(sub["cond"] == c) & (sub["lock"] == "ttas")]["p99_wait_ns"].median()) for c in conds}
    for li, lk in enumerate(locks):
        vals = []
        for c in conds:
            m = float(sub[(sub["cond"] == c) & (sub["lock"] == lk)]["p99_wait_ns"].median())
            base = ttas_p99.get(c, 1.0)
            vals.append(m / base if base > 0 and not np.isnan(m) else 0.0)
        offset = (li - (len(locks) - 1) / 2.0) * w
        ax.bar(x + offset, vals, w, label=LOCK_LABELS[lk], color=LOCK_COLORS[lk], edgecolor="white", linewidth=0.4)
    ax.axhline(1.0, color="#333", linestyle="--", linewidth=1.0)
    ax.set_xticks(x)
    ax.set_xticklabels([cond_labels.get(c, c) for c in conds], fontsize=8.5)
    ax.set_ylabel("Wait P99 Ratio vs TTAS (1.0x = Same)")
    ax.set_title("(c) Wait Tail P99 Inflation Ratio vs TTAS (Lower = Better)")

    # (d) Jain's Fairness Index across CPU 0..3 from per_core.csv
    ax = axes[1, 1]
    if pc_df is not None and not pc_df.empty:
        sub_tags = set(sub["tag"].unique())
        pc_sub = pc_df[pc_df["tag"].isin(sub_tags)].copy()
        jain_rows = []
        for tag, grp in pc_sub.groupby("tag"):
            ops = grp["lock_ops_s"].to_numpy(dtype=float)
            denom = len(ops) * float(np.sum(ops ** 2))
            jfi = (float(np.sum(ops)) ** 2 / denom) if denom > 0 else 1.0
            jain_rows.append({"tag": tag, "jfi": jfi})
        jdf = sub[["tag", "cond", "lock"]].merge(pd.DataFrame(jain_rows), on="tag", how="left")
        for li, lk in enumerate(locks):
            vals = [float(jdf[(jdf["cond"] == c) & (jdf["lock"] == lk)]["jfi"].median()) for c in conds]
            offset = (li - (len(locks) - 1) / 2.0) * w
            ax.bar(x + offset, vals, w, label=LOCK_LABELS[lk], color=LOCK_COLORS[lk], edgecolor="white", linewidth=0.4)
        ax.set_xticks(x)
        ax.set_xticklabels([cond_labels.get(c, c) for c in conds], fontsize=8.5)
        ax.set_ylabel("Jain's Fairness Index (CPU 0..3, 1.0 = Ideal)")
        ax.set_ylim(0.75, 1.02)
        ax.set_title("(d) Multi-Core Fairness Across CPU 0..3 (Catches Starvation/Convoy)")
    else:
        ax.set_visible(False)

    fig.suptitle("Fig 10. Exp 6 — Adversarial Red-Team Torture Suite (Worst-Case Failure Boundaries)", y=1.01)
    fig.tight_layout()
    out = fig_dir / "fig10_adversarial_redteam.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def find_in_dirs(in_dirs: List[Path], filename: str) -> Optional[Path]:
    """Search input directories in reverse order (later dirs take priority)."""
    for d in reversed(in_dirs):
        p = d / filename
        if p.exists():
            return p
    return None


def plot_slide1_controlled(df: pd.DataFrame, fig_dir: Path, main_cs: int) -> bool:
    """Slide Fig 1: Controlled Environment (No Envelope Generator — Exp 2 fixed bursts + FIFO99)."""
    sub = df[df["exp"] == 2].copy()
    if sub.empty:
        sub = df[(df["exp"] == 3) & (df["cs_us"] == main_cs)].copy()
    if sub.empty:
        print("[skip] fig1_controlled.png (no Exp 2 controlled rows)")
        return False

    pref_conds = ["none", "short", "boundary", "heavy", "fifo99"]
    conds = [c for c in pref_conds if c in sub["cond"].unique()]
    if not conds:
        conds = ordered_conds(sub["cond"].dropna().unique().tolist())

    locks = [l for l in CORE_LOCKS if l in sub["lock"].unique()]
    if not locks:
        locks = [l for l in LOCK_ORDER if l in sub["lock"].unique()]
    if not locks:
        return False

    cond_lbls = {
        "none": "None\n(0% IRQ)",
        "short": "Short\n(D<C_park)",
        "boundary": "Boundary\n(D≈C_park)",
        "heavy": "Heavy\n(D>C_park)",
        "fifo99": "FIFO99\n(Mode A)",
    }

    fig, axes = plt.subplots(1, 3, figsize=(15.4, 4.8))
    x = np.arange(len(conds))
    w = 0.80 / max(1, len(locks))

    panels = [
        (axes[0], "total_lock_ops_s", 1e-3, "Lock Throughput (k ops/s)", "(a) Lock Throughput", False),
        (axes[1], "avg_bg_cpu_pct", 1.0, "Avg BG Worker CPU (%)", "(b) BG Preservation & FlexGuard Blind-Spot", False),
        (axes[2], "p99_wait_ns", 1e-3, "Lock Wait P99 (µs)", "(c) Lock Wait Tail Latency P99", True),
    ]

    for ax, col, scale, ylabel, title, logy in panels:
        for li, lk in enumerate(locks):
            meds, lo, hi = [], [], []
            for cond in conds:
                m, l_e, h_e = med_iqr(sub[(sub["cond"] == cond) & (sub["lock"] == lk)][col] * scale)
                meds.append(m)
                lo.append(l_e)
                hi.append(h_e)
            offset = (li - (len(locks) - 1) / 2.0) * w
            ax.bar(
                x + offset, meds, w, yerr=[lo, hi], capsize=2,
                label=LOCK_LABELS.get(lk, lk), color=LOCK_COLORS.get(lk, "#555"),
                edgecolor="white", linewidth=0.4,
            )
        ax.set_xticks(x)
        ax.set_xticklabels([cond_lbls.get(c, c.capitalize()) for c in conds], fontsize=8.8)
        ax.set_ylabel(ylabel)
        ax.set_title(title)
        if logy:
            ax.set_yscale("log")

    handles, labels = axes[0].get_legend_handles_labels()
    fig.legend(handles, labels, loc="upper center", bbox_to_anchor=(0.5, 0.99),
               ncol=len(locks), frameon=True, fontsize=9.0)
    fig.suptitle(
        f"Fig 1. Controlled Environment (No Generator, cs={main_cs}µs) — Mode B Inline SoftIRQ vs Mode A FIFO99",
        y=1.06, fontsize=12.0, fontweight="bold",
    )
    fig.tight_layout(rect=[0.0, 0.0, 1.0, 0.92])
    out = fig_dir / "fig1_controlled.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_slide2_envelope(df: pd.DataFrame, in_dirs: List[Path], fig_dir: Path) -> bool:
    """Slide Fig 2: Realistic Mock Environment (With Stochastic Envelope Generator — Exp 5)."""
    sub = df[df["exp"] == 5].copy()
    if sub.empty:
        print("[skip] fig2_envelope.png (no Exp 5 envelope rows)")
        return False

    sc_order = [s for s in ("envmixed", "envbimodal", "envstorm", "envmicro") if s in sub["cond"].unique()]
    if not sc_order:
        sc_order = sorted(sub["cond"].dropna().unique().tolist())
    sc_labels = {
        "envmixed": "Mixed\n(50-450ms)",
        "envbimodal": "Bimodal\n(75% Tiny+25% Heavy)",
        "envstorm": "Storms\n(150-700ms)",
        "envmicro": "Micro-Spikes\n(25-140ms)",
    }

    locks = [l for l in CORE_LOCKS if l in sub["lock"].unique()]
    if not locks:
        locks = [l for l in LOCK_ORDER if l in sub["lock"].unique()]
    cs_exp5 = int(sub["cs_us"].mode().iloc[0])

    fig = plt.figure(figsize=(13.8, 8.2))
    gs = GridSpec(2, 2, figure=fig, height_ratios=[1.05, 1.15], hspace=0.34, wspace=0.22)
    ax_top = fig.add_subplot(gs[0, :])
    ax_bl = fig.add_subplot(gs[1, 0])
    ax_br = fig.add_subplot(gs[1, 1])

    # Top: Ground-truth random envelope K(t) + CPU 0 SoftIRQ Pressure (%)
    trace_sc = "envbimodal" if "envbimodal" in sc_order else sc_order[0]
    sc_sub = sub[(sub["cond"] == trace_sc) & (sub["rep"] == 1)]
    if sc_sub.empty:
        sc_sub = sub[sub["cond"] == trace_sc]

    cdf_top = None
    for lk in ("irqware_p", "irqware_c", "irqware_d"):
        rows = sc_sub[sc_sub["lock"] == lk]
        if rows.empty:
            continue
        cp = find_in_dirs(in_dirs, f"{rows.iloc[0]['tag']}_ctrl_trace.csv")
        if cp is not None:
            cdf_top = pd.read_csv(cp)
            break

    env_loaded = False
    for lk in ("irqware_p", "irqware_c"):
        rows = sc_sub[sc_sub["lock"] == lk]
        if not rows.empty:
            ep = find_in_dirs(in_dirs, f"{rows.iloc[0]['tag']}_env_trace.csv")
            if ep is not None:
                edf = pd.read_csv(ep)
                if cdf_top is not None and not cdf_top.empty:
                    edf = edf[edf["time_ms"] <= float(cdf_top["time_ms"].max())]
                ax_top.fill_between(edf["time_ms"], 0, edf["k_sent"], color="#fdae6b", alpha=0.45,
                                    label="Envelope Generator Burst K(t) (pkts)")
                ax_top.plot(edf["time_ms"], edf["k_sent"], color="#d94801", linewidth=1.2)
                ax_top.set_ylabel("Envelope Burst K (pkts)", color="#d94801")
                env_loaded = True
                break

    ax_top_r = ax_top.twinx() if env_loaded else ax_top
    if cdf_top is not None and not cdf_top.empty:
        ax_top_r.plot(cdf_top["time_ms"], cdf_top["cpu0_irq_pressure"] * 100.0, color="#2c3e50",
                      linewidth=1.4, alpha=0.90, label="CPU 0 SoftIRQ Pressure (%)")
        ax_top_r.set_ylabel("CPU 0 SoftIRQ Pressure (%)", color="#2c3e50")
        if env_loaded:
            ax_top_r.grid(False)

    ax_top.set_xlabel("Elapsed Measurement Time (ms)")
    ax_top.set_title(f"(a) Seed-Matched Stochastic Envelope Waveform K(t) vs Kernel SoftIRQ ({trace_sc}, cs={cs_exp5}µs)")
    h1, l1 = ax_top.get_legend_handles_labels()
    h2, l2 = (ax_top_r.get_legend_handles_labels() if ax_top_r is not ax_top else ([], []))
    if h1 or h2:
        ax_top.legend(h1 + h2, l1 + l2, loc="upper right", frameon=True, fontsize=8.5)

    # Bottom: Lock Throughput & BG Preservation across all Exp 5 scenarios
    x = np.arange(len(sc_order))
    w = 0.80 / max(1, len(locks))
    for ax, col, scale, ylabel, title in (
        (ax_bl, "total_lock_ops_s", 1e-3, "Lock Throughput (k ops/s)", "(b) Lock Throughput Under Random Envelopes"),
        (ax_br, "avg_bg_cpu_pct", 1.0, "Avg BG Worker CPU (%)", "(c) BG Preservation (TTAS / FlexGuard = 0%)"),
    ):
        for li, lk in enumerate(locks):
            meds, lo, hi = [], [], []
            for sc in sc_order:
                m, l_e, h_e = med_iqr(sub[(sub["cond"] == sc) & (sub["lock"] == lk)][col] * scale)
                meds.append(m)
                lo.append(l_e)
                hi.append(h_e)
            offset = (li - (len(locks) - 1) / 2.0) * w
            ax.bar(
                x + offset, meds, w, yerr=[lo, hi], capsize=2,
                label=LOCK_LABELS.get(lk, lk), color=LOCK_COLORS.get(lk, "#555"),
                edgecolor="white", linewidth=0.4,
            )
        ax.set_xticks(x)
        ax.set_xticklabels([sc_labels.get(s, s) for s in sc_order], fontsize=8.8)
        ax.set_ylabel(ylabel)
        ax.set_title(title)
        ymax = ax.get_ylim()[1]
        if ymax > 0:
            ax.set_ylim(0, ymax * (1.26 if ax is ax_bl else 1.18))

    ax_bl.legend(ncol=3, frameon=True, loc="upper center", fontsize=8.0)
    fig.suptitle(
        f"Fig 2. Realistic Mock Environment (Stochastic Envelope Generator, cs={cs_exp5}µs)",
        y=0.99, fontsize=12.0, fontweight="bold",
    )
    out = fig_dir / "fig2_envelope.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_slide3_controlled_vs_envelope_pareto(df: pd.DataFrame, fig_dir: Path, main_cs: int) -> bool:
    """Slide Fig 3: Side-by-Side Pareto Space — Controlled (No Generator) vs Realistic Envelope (With Generator)."""
    ctrl_sub = df[df["exp"].isin([2, 3]) & (~df["cond"].isin(["none", "fifo99"]))].copy()
    if not ctrl_sub.empty and (ctrl_sub["cs_us"] == main_cs).any():
        ctrl_sub = ctrl_sub[ctrl_sub["cs_us"] == main_cs].copy()
    env_sub = df[df["exp"] == 5].copy()

    if ctrl_sub.empty and env_sub.empty:
        print("[skip] fig3_controlled_vs_envelope_pareto.png (no Exp 2/3 or Exp 5 rows)")
        return False

    def draw_pareto(ax, sub_df: pd.DataFrame, title: str) -> None:
        if sub_df.empty:
            ax.text(0.5, 0.5, "No data in input dir", ha="center", va="center", transform=ax.transAxes)
            ax.set_title(title)
            return
        agg = sub_df.groupby(["cond", "lock"])[["total_lock_ops_s", "avg_bg_cpu_pct"]].median().reset_index()
        max_l = agg.groupby("cond")["total_lock_ops_s"].transform("max")
        agg["rel_lock_pct"] = 100.0 * agg["total_lock_ops_s"] / np.maximum(max_l, 1e-6)

        locks = [l for l in CORE_LOCKS if l in agg["lock"].unique()]
        if not locks:
            locks = [l for l in LOCK_ORDER if l in agg["lock"].unique()]

        for lk in locks:
            pts = agg[agg["lock"] == lk]
            if pts.empty:
                continue
            is_ours = lk.startswith("irqware")
            sz = 130 if lk == "irqware_p" else (105 if is_ours else 65)
            ax.scatter(
                pts["rel_lock_pct"], pts["avg_bg_cpu_pct"], s=sz,
                color=LOCK_COLORS[lk], marker=LOCK_MARKERS[lk],
                edgecolors="black" if is_ours else "white",
                linewidths=0.8 if is_ours else 0.5, alpha=0.90,
                label=LOCK_LABELS[lk], zorder=4 if is_ours else 3,
            )

        mask = pareto_mask_max_max(agg["rel_lock_pct"].to_numpy(), agg["avg_bg_cpu_pct"].to_numpy())
        front = agg[mask].sort_values("rel_lock_pct")
        if len(front) >= 2:
            ax.plot(front["rel_lock_pct"], front["avg_bg_cpu_pct"],
                    color="#111111", linestyle="--", linewidth=1.7, label="Pareto Frontier", zorder=2)

        ax.set_xlabel("Relative Lock Throughput (% of Regime Max)")
        ax.set_ylabel("Avg BG Worker CPU Preservation (%)")
        ax.set_xlim(35, 105)
        ax.set_ylim(-2.5, max(55.0, float(agg["avg_bg_cpu_pct"].max()) + 6.0))
        ax.set_title(title)
        ax.legend(ncol=2, frameon=True, loc="upper right", fontsize=8.2)

    fig, axes = plt.subplots(1, 2, figsize=(13.4, 5.2))
    draw_pareto(axes[0], ctrl_sub, f"(a) Controlled Env — No Generator (Exp 2, cs={main_cs}µs)")
    draw_pareto(axes[1], env_sub, "(b) Realistic Mock Env — Random Envelope (Exp 5)")

    fig.suptitle(
        "Fig 3. Controlled vs Realistic Envelope — Unified Pareto Space (Upper-Right = Ideal)",
        y=1.02, fontsize=12.0, fontweight="bold",
    )
    fig.tight_layout()
    out = fig_dir / "fig3_controlled_vs_envelope_pareto.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_slide4_overhead_and_adaptation(
    df: pd.DataFrame, in_dirs: List[Path], fig_dir: Path, meta: Dict
) -> bool:
    """Slide Fig 4: Data/Control Plane Overhead (ns/µs) + Online Dynamic Adaptation (Exp 4 or Exp 5)."""
    ovh_path = find_in_dirs(in_dirs, "overhead.csv")

    # Prefer Exp 4 dynamic step trace; fallback to Exp 5
    trace_exp = None
    trace_cond = None
    sub4 = df[df["exp"] == 4].copy()
    if not sub4.empty:
        trace_exp, trace_cond = 4, "step"
        t_sub = sub4
    else:
        sub5 = df[df["exp"] == 5].copy()
        if not sub5.empty:
            trace_exp = 5
            trace_cond = "envbimodal" if "envbimodal" in sub5["cond"].unique() else str(sub5["cond"].iloc[0])
            t_sub = sub5[sub5["cond"] == trace_cond]
        else:
            t_sub = pd.DataFrame()

    if ovh_path is None and t_sub.empty:
        print("[skip] fig4_overhead_and_adaptation.png (no overhead.csv or Exp 4/5 trace)")
        return False

    fig, axes = plt.subplots(1, 2, figsize=(13.6, 4.9))

    # Left (a): Data Plane Lookup Overhead (ns) + Control Plane / C_park box
    ax = axes[0]
    if ovh_path is not None:
        odf = pd.read_csv(ovh_path)
        has_p = "irqware_p" in odf.columns
        dp = odf[odf["unit"] == "ns"].copy()
        cp = odf[odf["unit"] == "us"].copy()
        if not dp.empty:
            x = np.arange(len(dp))
            variants = [("irqware_d", "IRQware-D"), ("irqware_c", "IRQware-C")]
            if has_p:
                variants.append(("irqware_p", "IRQware-P"))
            w = 0.74 / len(variants)
            lbl_map = {
                "dataplane_no_irq": "No IRQ\n(0% load)",
                "dataplane_in_irq": "In IRQ\n(High-P Fast)",
                "dataplane_in_irq_mixed": "In IRQ\n(Mixed 4-Bin)",
            }
            for vi, (col_name, lbl) in enumerate(variants):
                offset = (vi - (len(variants) - 1) / 2.0) * w
                bars = ax.bar(x + offset, dp[col_name], w, label=lbl, color=LOCK_COLORS[col_name])
                for bar in bars:
                    h = bar.get_height()
                    ax.annotate(f"{h:.2f}", (bar.get_x() + bar.get_width() / 2, h),
                                ha="center", va="bottom", fontsize=7.8, xytext=(0, 2), textcoords="offset points")
            ax.set_xticks(x)
            ax.set_xticklabels([lbl_map.get(m, m) for m in dp["metric"]], fontsize=8.8)
            ax.set_ylabel("Data Plane Lookup Latency (ns)")
            ax.set_ylim(0, float(dp[[v[0] for v in variants]].max().max()) * 1.28)
            ax.set_title("(a) Ultra-Low Data/Control Plane Overhead")
            ax.legend(frameon=True, loc="upper left", fontsize=8.2)

        info_lines = [f"C_park ≈ {float(meta.get('cpark_used_us', 18.0)):.0f} µs"]
        if not cp.empty:
            r0 = cp.iloc[0]
            info_lines.append(f"Ctrl (10ms): D={float(r0['irqware_d']):.2f}µs, C={float(r0['irqware_c']):.2f}µs")
            if has_p:
                info_lines.append(f"  P={float(r0['irqware_p']):.2f}µs (<0.004% CPU)")
        ax.text(0.97, 0.95, "\n".join(info_lines), transform=ax.transAxes, ha="right", va="top",
                fontsize=8.2, bbox=dict(boxstyle="round,pad=0.35", facecolor="#f4f6f8", edgecolor="#888"))
    else:
        ax.text(0.5, 0.5, "overhead.csv not found", ha="center", va="center", transform=ax.transAxes)
        ax.set_title("(a) Data/Control Plane Overhead")

    # Right (b): Online Dynamic Adaptation (D vs C vs P budget & P(t))
    ax = axes[1]
    if not t_sub.empty:
        plotted = False
        ax_r = ax.twinx()
        p_plotted = False
        max_time_ms = 0.0
        max_tau_us = 0.0
        max_p_val = 0.0
        for lk, ls, lw in (("irqware_d", "--", 1.3), ("irqware_c", ":", 1.6), ("irqware_p", "-", 2.1)):
            rows = t_sub[t_sub["lock"] == lk]
            if rows.empty:
                continue
            cp = find_in_dirs(in_dirs, f"{rows.iloc[0]['tag']}_ctrl_trace.csv")
            if cp is None:
                continue
            cdf = pd.read_csv(cp)
            if not cdf.empty:
                max_time_ms = max(max_time_ms, float(cdf["time_ms"].max()))
                max_tau_us = max(max_tau_us, float(cdf["tau_base_us"].max()))
            lbl_tau = f"{LOCK_LABELS[lk]} τ_normal (µs)" if lk == "irqware_p" else f"{LOCK_LABELS[lk]} budget (µs)"
            ax.plot(cdf["time_ms"], cdf["tau_base_us"], color=LOCK_COLORS[lk], linestyle=ls,
                    linewidth=lw, label=lbl_tau)
            plotted = True
            if lk == "irqware_p" and "pressure_P" in cdf.columns:
                max_p_val = max(max_p_val, float(cdf["pressure_P"].max()))
                ax_r.plot(cdf["time_ms"], cdf["pressure_P"], color="#2c3e50", alpha=0.55,
                          linewidth=1.3, label="Pressure P(t) (right)")
                ax_r.set_ylabel("Dimensionless Pressure P(t)", color="#2c3e50")
                ax_r.grid(False)
                p_plotted = True
        if trace_exp == 4 and max_time_ms > 3000.0:
            ax.axvspan(3000, min(6000, max_time_ms), color="#fce8e6", alpha=0.55, label="Heavy Burst ON")
            if max_time_ms > 9000.0:
                ax.axvspan(9000, min(12000, max_time_ms), color="#fce8e6", alpha=0.55)
        if max_tau_us > 0:
            ax.set_ylim(0, max_tau_us * 1.28)
        if p_plotted and max_p_val > 0:
            ax_r.set_ylim(0, max_p_val * 1.28)
        if not p_plotted:
            ax_r.set_visible(False)
        ax.set_xlabel("Elapsed Measurement Time (ms)")
        ax.set_ylabel("Normal Spin Budget (µs)")
        ax.set_title(f"(b) Online Budget Adaptation (Exp {trace_exp} {trace_cond})")
        if plotted:
            h1, l1 = ax.get_legend_handles_labels()
            h2, l2 = (ax_r.get_legend_handles_labels() if p_plotted else ([], []))
            ax.legend(h1 + h2, l1 + l2, loc="upper right", frameon=True, fontsize=7.8)
    else:
        ax.text(0.5, 0.5, "No Exp 4/5 trace found", ha="center", va="center", transform=ax.transAxes)
        ax.set_title("(b) Online Dynamic Adaptation")

    fig.suptitle(
        "Fig 4. System Overhead (ns / µs) & Real-Time Online Adaptation (IRQware-D → C → P)",
        y=1.02, fontsize=12.0, fontweight="bold",
    )
    fig.tight_layout()
    out = fig_dir / "fig4_overhead_and_adaptation.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Generate presentation figures (default: 4 compact slides figures; --mode full for all 11)"
    )
    parser.add_argument(
        "--in_dir", nargs="+", default=["results/try04"],
        help="One or more sweep result directories (e.g. --in_dir results/try04 or results/try02 results/try03)",
    )
    parser.add_argument("--fig_dir", type=str, default="figures_slides")
    parser.add_argument(
        "--mode", choices=["slides", "full"], default="slides",
        help="slides: 4 compact figures (Controlled + Envelope + Pareto + Overhead); full: all legacy fig0..fig10 + CSVs",
    )
    args = parser.parse_args()

    in_dirs = [Path(d) for d in args.in_dir]
    fig_dir = Path(args.fig_dir)
    fig_dir.mkdir(parents=True, exist_ok=True)

    style_axes()

    meta: Dict = {}
    for d in in_dirs:
        mp = d / "sweep_config.json"
        if mp.exists():
            meta.update(json.loads(mp.read_text()))

    dfs = []
    for d in in_dirs:
        sp = d / "summary.csv"
        if sp.exists():
            dfs.append(pd.read_csv(sp))

    if not dfs:
        print(f"[warn] No summary.csv found in {[str(d) for d in in_dirs]}.")
        return 0

    df = pd.concat(dfs, ignore_index=True).drop_duplicates(subset=["tag"], keep="last")
    parsed = df["tag"].apply(parse_tag)
    df["exp"] = [p[0] for p in parsed]
    df["cond"] = [p[1] for p in parsed]
    df["rep"] = [p[3] for p in parsed]

    main_cs = detect_main_cs(df, meta)
    print(f"[plot] mode={args.mode} in_dir={[str(d) for d in in_dirs]} main_cs_us={main_cs}")

    generated = 0
    if args.mode == "slides":
        if plot_slide1_controlled(df, fig_dir, main_cs):
            generated += 1
        if plot_slide2_envelope(df, in_dirs, fig_dir):
            generated += 1
        if plot_slide3_controlled_vs_envelope_pareto(df, fig_dir, main_cs):
            generated += 1
        if plot_slide4_overhead_and_adaptation(df, in_dirs, fig_dir, meta):
            generated += 1
        print(f"\n[plot] Generated {generated} compact slide figure(s) in {fig_dir}/")
        return 0

    # Full legacy mode (all fig0..fig10 + CSVs, using the last in_dir for single-dir helpers)
    primary_dir = in_dirs[-1]
    if plot_fig0_overhead(primary_dir, fig_dir, meta):
        generated += 1

    pc_dfs = []
    for d in in_dirs:
        pp = d / "per_core.csv"
        if pp.exists():
            pc_dfs.append(pd.read_csv(pp))
    pc_df = pd.concat(pc_dfs, ignore_index=True) if pc_dfs else None

    valid = df.dropna(subset=["exp", "cond"])
    if not valid.empty:
        agg_cols = ["total_lock_ops_s", "total_bg_ops_s", "avg_bg_cpu_pct",
                    "p50_wait_ns", "p99_wait_ns", "cpu0_wall_p99_ns", "cpu0_softirq_cnt", "cpu0_E_D2_us2"]
        agg = valid.groupby(["exp", "cond", "cs_us", "lock"])[agg_cols].median().reset_index()
        agg.to_csv(fig_dir / "summary_medians.csv", index=False)
        print(f"[ok] {fig_dir / 'summary_medians.csv'}")

    if plot_fig1_mgf(df, primary_dir, fig_dir):
        generated += 1
    if plot_fig2_main_7locks(df, fig_dir, main_cs):
        generated += 1
    if plot_fig3_heatmap(df, fig_dir, meta):
        generated += 1
    if plot_fig4_dynamic_step(df, primary_dir, fig_dir, meta):
        generated += 1
    if plot_fig5_ablation(df, pc_df, fig_dir, main_cs):
        generated += 1
    if plot_fig6_pareto_frontier(df, fig_dir, main_cs):
        generated += 1
    if plot_fig7_envelope_timeseries(df, primary_dir, fig_dir, meta):
        generated += 1
    if plot_fig8_envelope_7locks(df, fig_dir):
        generated += 1
    if plot_fig9_irqware_p_dynamics(df, primary_dir, fig_dir, meta):
        generated += 1
    if plot_fig10_adversarial(df, pc_df, fig_dir):
        generated += 1

    print(f"\n[plot] Generated {generated} figure(s) in {fig_dir}/")
    return 0


if __name__ == "__main__":
    sys.exit(main())
