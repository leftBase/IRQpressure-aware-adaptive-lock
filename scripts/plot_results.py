#!/usr/bin/env python3
"""
Gate 3 Publication Figure Generator (SPEC v5: fig0 .. fig5).

Generates up to 6 publication-quality PNG figures (plus summary CSV tables) from
`results/gate3/` produced by `scripts/run_sweeps.py`. Gracefully skips any figure
whose experiment rows are absent (so it works seamlessly with `--preset quick` too).

Usage:
  python3 scripts/plot_results.py --in_dir results/gate3 --fig_dir figures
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
import numpy as np
import pandas as pd

LOCK_ORDER = ["ttas", "backoff", "mutex", "adaptive", "flexguard", "irqware_d", "irqware_c"]
LOCK_LABELS = {
    "ttas": "TTAS",
    "backoff": "Backoff",
    "mutex": "Mutex",
    "adaptive": "Adaptive",
    "flexguard": "FlexGuard",
    "irqware_d": "IRQware-D",
    "irqware_c": "IRQware-C",
}
LOCK_COLORS = {
    "ttas": "#4c566a",
    "backoff": "#81a1c1",
    "mutex": "#d08770",
    "adaptive": "#ebcb8b",
    "flexguard": "#b48ead",
    "irqware_d": "#2b8cbe",
    "irqware_c": "#d95f02",
}

TAG_RE = re.compile(r"^exp(?P<exp>\d+)_(?P<cond>[a-z0-9]+)_cs(?P<cs>\d+)_(?P<lock>[a-z0-9_]+)_r(?P<rep>\d+)$")


def parse_tag(tag: str) -> Tuple[Optional[int], Optional[str], Optional[int], Optional[int]]:
    m = TAG_RE.match(str(tag))
    if not m:
        return None, None, None, None
    return int(m.group("exp")), m.group("cond"), int(m.group("cs")), int(m.group("rep"))


def med_iqr(series: pd.Series) -> Tuple[float, float, float]:
    vals = pd.to_numeric(series, errors="coerce").dropna().to_numpy()
    if len(vals) == 0:
        return 0.0, 0.0, 0.0
    med = float(np.median(vals))
    q25, q75 = np.percentile(vals, [25, 75])
    return med, max(0.0, med - float(q25)), max(0.0, float(q75) - med)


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


def plot_fig0_overhead(in_dir: Path, fig_dir: Path, meta: Dict) -> bool:
    ovh_path = in_dir / "overhead.csv"
    if not ovh_path.exists():
        print("[skip] fig0_overhead_table.png (missing overhead.csv)")
        return False

    df = pd.read_csv(ovh_path)
    df.to_csv(fig_dir / "fig0_overhead_table.csv", index=False)

    dp = df[df["unit"] == "ns"].copy()
    cp = df[df["unit"] == "us"].copy()

    fig, axes = plt.subplots(1, 2, figsize=(10.5, 4.0))

    # Left: Data Plane ns
    ax = axes[0]
    if not dp.empty:
        x = np.arange(len(dp))
        w = 0.34
        b1 = ax.bar(x - w / 2, dp["irqware_d"], w, label="IRQware-D (Discrete)", color=LOCK_COLORS["irqware_d"])
        b2 = ax.bar(x + w / 2, dp["irqware_c"], w, label="IRQware-C (Continuous)", color=LOCK_COLORS["irqware_c"])
        ax.set_xticks(x)
        ax.set_xticklabels(["No IRQ\n(0% load)", "In IRQ\n(active SoftIRQ)"][:len(dp)])
        ax.set_ylabel("Fast-Path Lookup Latency (ns)")
        ax.set_title("Data Plane Budget Lookup (10M iters)")
        ax.legend(frameon=True)
        for bars in (b1, b2):
            for bar in bars:
                h = bar.get_height()
                ax.annotate(f"{h:.2f} ns", (bar.get_x() + bar.get_width() / 2, h),
                            ha="center", va="bottom", fontsize=8.5, xytext=(0, 3), textcoords="offset points")

    # Right: Control Plane us + C_park summary
    ax = axes[1]
    if not cp.empty:
        row = cp.iloc[0]
        vals = [float(row["irqware_d"]), float(row["irqware_c"])]
        bars = ax.bar(["Discrete\n(8-grid CDF)", "Continuous\n(O(M log M), M=128)"], vals,
                      width=0.45, color=[LOCK_COLORS["irqware_d"], LOCK_COLORS["irqware_c"]])
        ax.set_ylabel("CDF Solver Time (µs / 10 ms tick)")
        ax.set_title("Control Plane Solver Overhead (CPU 4)")
        for bar in bars:
            h = bar.get_height()
            ax.annotate(f"{h:.3f} µs", (bar.get_x() + bar.get_width() / 2, h),
                        ha="center", va="bottom", fontsize=9, xytext=(0, 3), textcoords="offset points")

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

    fig, axes = plt.subplots(1, 2, figsize=(11.2, 4.3))

    # Left: Theoretical lambda * c * E[D^2] vs Empirical Var(wall_hold) on CPU 0
    theo_vals, emp_vals, soft_pcts = [], [], []
    cdf_data: Dict[str, np.ndarray] = {}

    for c in conds:
        crows = sub[sub["cond"] == c]
        # Approximate duration from softirq_cnt & rate (default 5s or 2s)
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

    # Right: Empirical Tail CCDF (1 - CDF) of CPU 0 wall_hold_ns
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
    ax.set_title("Empirical Hold-Time Tail (TTAS, cs=20µs)")
    ax.legend(frameon=True)

    fig.suptitle("Fig 1. MGF Variance Proof — Paced vs Burst at Equal Average Load", y=1.02)
    fig.tight_layout()
    out = fig_dir / "fig1_mgf_variance.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig2_main_7locks(df: pd.DataFrame, fig_dir: Path) -> bool:
    sub = df[df["exp"] == 2].copy()
    if sub.empty:
        print("[skip] fig2_main_7locks.png (no Exp 2 rows)")
        return False

    conds = [c for c in ("none", "short", "boundary", "heavy") if c in sub["cond"].unique()]
    locks = [l for l in LOCK_ORDER if l in sub["lock"].unique()]
    if not conds or not locks:
        return False

    fig, axes = plt.subplots(2, 2, figsize=(13.0, 8.6))
    x = np.arange(len(conds))
    w = 0.80 / max(1, len(locks))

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

    grouped_bars(axes[0, 0], "total_lock_ops_s", 1e-3, "Lock Throughput (k ops/s)", "(a) Lock Throughput (cs=20µs)")
    axes[0, 0].legend(ncol=2, frameon=True, loc="best")

    grouped_bars(axes[0, 1], "avg_bg_cpu_pct", 1.0, "Avg BG Worker CPU (%)", "(b) Background Worker Preservation (B1..B3)")

    grouped_bars(axes[1, 0], "p99_wait_ns", 1e-3, "Lock Wait P99 (µs)", "(c) Lock Wait Tail Latency P99", logy=True)

    # (d) Mode A (fifo99) vs Mode B (heavy) FlexGuard Blind-Spot Contrast
    ax = axes[1, 1]
    contrast_locks = [l for l in ("ttas", "flexguard", "irqware_d", "irqware_c") if l in sub["lock"].unique()]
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

    fig.suptitle("Fig 2. Main 7-Lock Comparison across SoftIRQ Regimes (cs_us = 20)", y=1.01)
    fig.tight_layout()
    out = fig_dir / "fig2_main_7locks.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig3_heatmap(df: pd.DataFrame, fig_dir: Path) -> bool:
    # Combine Exp 3 (cs=5, 80) + deduplicated Exp 2 (cs=20)
    sub = df[df["exp"].isin([2, 3]) & df["cond"].isin(["none", "short", "boundary", "heavy"])].copy()
    cs_list = [c for c in (5, 20, 80) if c in sub["cs_us"].unique()]
    conds = [c for c in ("none", "short", "boundary", "heavy") if c in sub["cond"].unique()]
    core_locks = [l for l in ("ttas", "mutex", "flexguard", "irqware_d", "irqware_c") if l in sub["lock"].unique()]
    if len(cs_list) < 2 or len(conds) < 2 or not core_locks:
        print("[skip] fig3_heatmap_2d.png (need Exp 3 + Exp 2 rows)")
        return False

    # Winner metric per cell: normalized lock throughput + normalized BG preservation (Pareto score)
    # At mode=none, pure lock throughput dominates; under IRQ, balanced (0.65*norm_lock + 0.35*norm_bg).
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
                score = norm_l if cond == "none" else (0.65 * norm_l + 0.35 * norm_b)
                if score > best_score:
                    best_score = score
                    best_lock = str(lk)
            winner_idx[ri, ci] = core_locks.index(best_lock)
            w_row = agg.loc[best_lock]
            cell_text[ri][ci] = (
                f"{LOCK_LABELS.get(best_lock, best_lock)}\n"
                f"{w_row['total_lock_ops_s']/1e3:.1f}k | BG {w_row['avg_bg_cpu_pct']:.1f}%"
            )

    fig, axes = plt.subplots(1, 2, figsize=(12.5, 4.6), gridspec_kw={"width_ratios": [1.35, 1.0]})

    # Left: 2D Winner Heatmap
    ax = axes[0]
    from matplotlib.colors import ListedColormap
    cmap = ListedColormap([LOCK_COLORS[l] for l in core_locks])
    ax.imshow(winner_idx, cmap=cmap, vmin=0, vmax=len(core_locks) - 1, aspect="auto", alpha=0.82)
    ax.set_xticks(np.arange(len(conds)))
    ax.set_xticklabels([c.capitalize() for c in conds])
    ax.set_yticks(np.arange(len(cs_list)))
    ax.set_yticklabels([f"cs = {c} µs" for c in cs_list])
    ax.set_title("(a) 2D Regime Winner Map (Pareto Score)")
    ax.grid(False)
    for ri in range(len(cs_list)):
        for ci in range(len(conds)):
            ax.text(ci, ri, cell_text[ri][ci], ha="center", va="center",
                    fontsize=8.5, fontweight="bold", color="white",
                    bbox=dict(boxstyle="round,pad=0.22", facecolor="black", alpha=0.35, edgecolor="none"))

    # Right: Zero-IRQ Overhead vs TTAS across cs_us
    ax = axes[1]
    none_sub = sub[sub["cond"] == "none"]
    ovh_d, ovh_c = [], []
    for cs in cs_list:
        t_med = float(none_sub[(none_sub["cs_us"] == cs) & (none_sub["lock"] == "ttas")]["total_lock_ops_s"].median())
        d_med = float(none_sub[(none_sub["cs_us"] == cs) & (none_sub["lock"] == "irqware_d")]["total_lock_ops_s"].median())
        c_med = float(none_sub[(none_sub["cs_us"] == cs) & (none_sub["lock"] == "irqware_c")]["total_lock_ops_s"].median())
        ovh_d.append(100.0 * (t_med - d_med) / t_med if t_med > 0 and not np.isnan(d_med) else 0.0)
        ovh_c.append(100.0 * (t_med - c_med) / t_med if t_med > 0 and not np.isnan(c_med) else 0.0)

    x = np.arange(len(cs_list))
    w = 0.34
    ax.bar(x - w / 2, ovh_d, w, label="IRQware-D", color=LOCK_COLORS["irqware_d"])
    ax.bar(x + w / 2, ovh_c, w, label="IRQware-C", color=LOCK_COLORS["irqware_c"])
    ax.axhline(3.0, color="#c0392b", linestyle="--", linewidth=1.2, label="3.0% Target Limit")
    ax.axhline(0.0, color="#333", linewidth=0.8)
    ax.set_xticks(x)
    ax.set_xticklabels([f"cs={c}µs" for c in cs_list])
    ax.set_ylabel("Zero-IRQ Throughput Overhead vs TTAS (%)")
    ax.set_title("(b) Zero-IRQ Overhead Check (Lower = Better)")
    ax.legend(frameon=True)

    fig.suptitle("Fig 3. 2D Break-even Heatmap & Zero-IRQ Overhead Across CS Lengths", y=1.02)
    fig.tight_layout()
    out = fig_dir / "fig3_heatmap_2d.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig4_dynamic_step(df: pd.DataFrame, in_dir: Path, fig_dir: Path) -> bool:
    sub = df[df["exp"] == 4].copy()
    if sub.empty:
        print("[skip] fig4_dynamic_step.png (no Exp 4 rows)")
        return False

    fig, axes = plt.subplots(3, 1, figsize=(11.0, 8.2), sharex=True)

    # Shaded Heavy Burst windows: [3..6s] and [9..12s]
    for ax in axes:
        ax.axvspan(3000, 6000, color="#fce8e6", alpha=0.55, label="Heavy Burst ON" if ax is axes[0] else None)
        ax.axvspan(9000, 12000, color="#fce8e6", alpha=0.55)

    # Row 1 & 2: ctrl_trace.csv for irqware_d and irqware_c (rep 1)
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
                      linewidth=1.2, alpha=0.8, label="Mean SoftIRQ D (µs)")
            ax0r.set_ylabel("Mean SoftIRQ D (µs)", color="#d95f02")
            ax0r.grid(False)
        axes[1].plot(cdf["time_ms"], cdf["tau_base_us"], color=col, linestyle="--", alpha=0.65,
                     label=f"{LOCK_LABELS[lk]} tau_base (µs)")
        axes[1].plot(cdf["time_ms"], cdf["in_irq_budget_or_exp_us"], color=col, linewidth=2.0,
                     label=f"{LOCK_LABELS[lk]} in-IRQ budget / exp_D (µs)")

    axes[0].set_ylabel("IRQ Pressure (%)")
    axes[0].set_title("(a) CPU 0 SoftIRQ Telemetry (10 ms Control Plane)")
    axes[0].legend(loc="upper left", frameon=True)

    axes[1].set_ylabel("Budget / Expected IRQ (µs)")
    axes[1].set_title("(b) Online Policy Adaptation: Binary Cliff (D) vs Smooth EWMA Decay (C)")
    axes[1].legend(ncol=2, loc="upper right", frameon=True)

    # Row 3: Rolling 250ms Lock Wait P99 from samples.csv
    for lk in ("ttas", "flexguard", "irqware_d", "irqware_c"):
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

    fig.suptitle("Fig 4. Exp 4 — Dynamic ON/OFF Step Adaptation (12 s, 3 s Toggle)", y=1.01)
    fig.tight_layout()
    out = fig_dir / "fig4_dynamic_step.png"
    fig.savefig(out, bbox_inches="tight")
    plt.close(fig)
    print(f"[ok] {out}")
    return True


def plot_fig5_ablation(df: pd.DataFrame, pc_df: Optional[pd.DataFrame], fig_dir: Path) -> bool:
    sub = df[df["exp"].isin([2, 3]) & df["lock"].isin(["irqware_d", "irqware_c"])].copy()
    if sub.empty:
        print("[skip] fig5_discrete_vs_continuous.png (no irqware_d/c Exp 2/3 rows)")
        return False

    conds = [c for c in ("none", "short", "boundary", "heavy") if c in sub["cond"].unique()]
    cs_list = [c for c in (5, 20, 80) if c in sub["cs_us"].unique()]
    if not conds:
        return False

    fig, axes = plt.subplots(2, 2, figsize=(12.2, 8.0))

    # Top row: across conditions at cs=20 (or first available cs)
    cs_main = 20 if 20 in cs_list else cs_list[0]
    s20 = sub[sub["cs_us"] == cs_main]
    x = np.arange(len(conds))
    w = 0.35

    for ax, col, scale, ylabel, title in (
        (axes[0, 0], "total_lock_ops_s", 1e-3, "Lock Throughput (k ops/s)", f"(a) Lock Throughput @ cs={cs_main}µs"),
        (axes[0, 1], "avg_bg_cpu_pct", 1.0, "Avg BG Worker CPU (%)", f"(b) BG CPU Preservation @ cs={cs_main}µs"),
    ):
        for li, lk in enumerate(("irqware_d", "irqware_c")):
            meds, lo, hi = [], [], []
            for cond in conds:
                m, l_e, h_e = med_iqr(s20[(s20["cond"] == cond) & (s20["lock"] == lk)][col] * scale)
                meds.append(m)
                lo.append(l_e)
                hi.append(h_e)
            ax.bar(x + (li - 0.5) * w, meds, w, yerr=[lo, hi], capsize=2,
                   label=LOCK_LABELS[lk], color=LOCK_COLORS[lk])
        ax.set_xticks(x)
        ax.set_xticklabels([c.capitalize() for c in conds])
        ax.set_ylabel(ylabel)
        ax.set_title(title)
        ax.legend(frameon=True)

    # Bottom-left: Wait P99 across cs_us at Boundary (fallback to Heavy)
    target_cond = "boundary" if "boundary" in conds else conds[-1]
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
    ax.set_xticklabels([f"cs={c}µs" for c in cs_list])
    ax.set_ylabel("Lock Wait P99 (µs)")
    ax.set_title(f"(c) Wait P99 Across CS Lengths ({target_cond.capitalize()} IRQ)")
    ax.legend(frameon=True)

    # Bottom-right: Waiter vol_csw (L1..L3 parks) from per_core.csv
    ax = axes[1, 1]
    if pc_df is not None and not pc_df.empty:
        waiters = pc_df[pc_df["core"].isin([1, 2, 3])].groupby("tag")["vol_csw"].sum().reset_index()
        merged = s20.merge(waiters, on="tag", how="left")
        for li, lk in enumerate(("irqware_d", "irqware_c")):
            meds, lo, hi = [], [], []
            for cond in conds:
                m, l_e, h_e = med_iqr(merged[(merged["cond"] == cond) & (merged["lock"] == lk)]["vol_csw"])
                meds.append(m)
                lo.append(l_e)
                hi.append(h_e)
            ax.bar(x + (li - 0.5) * w, meds, w, yerr=[lo, hi], capsize=2,
                   label=LOCK_LABELS[lk], color=LOCK_COLORS[lk])
        ax.set_xticks(x)
        ax.set_xticklabels([c.capitalize() for c in conds])
        ax.set_ylabel("Total Waiter Parks (L1..L3 vol_csw)")
        ax.set_title(f"(d) Voluntary Parks (L1..L3) @ cs={cs_main}µs")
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


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate Gate 3 publication figures (fig0..fig5)")
    parser.add_argument("--in_dir", type=str, default="results/gate3")
    parser.add_argument("--fig_dir", type=str, default="figures")
    args = parser.parse_args()

    in_dir = Path(args.in_dir)
    fig_dir = Path(args.fig_dir)
    fig_dir.mkdir(parents=True, exist_ok=True)

    style_axes()

    meta_path = in_dir / "sweep_config.json"
    meta = json.loads(meta_path.read_text()) if meta_path.exists() else {}

    generated = 0
    if plot_fig0_overhead(in_dir, fig_dir, meta):
        generated += 1

    summary_path = in_dir / "summary.csv"
    if not summary_path.exists():
        print(f"[warn] {summary_path} not found; skipping fig1..fig5.")
        return 0

    df = pd.read_csv(summary_path)
    parsed = df["tag"].apply(parse_tag)
    df["exp"] = [p[0] for p in parsed]
    df["cond"] = [p[1] for p in parsed]
    df["rep"] = [p[3] for p in parsed]

    pc_path = in_dir / "per_core.csv"
    pc_df = pd.read_csv(pc_path) if pc_path.exists() else None

    # Save aggregated median summary table for quick inspection / paper tables
    valid = df.dropna(subset=["exp", "cond"])
    if not valid.empty:
        agg_cols = ["total_lock_ops_s", "total_bg_ops_s", "avg_bg_cpu_pct",
                    "p50_wait_ns", "p99_wait_ns", "cpu0_wall_p99_ns", "cpu0_softirq_cnt", "cpu0_E_D2_us2"]
        agg = valid.groupby(["exp", "cond", "cs_us", "lock"])[agg_cols].median().reset_index()
        agg.to_csv(fig_dir / "summary_medians.csv", index=False)
        print(f"[ok] {fig_dir / 'summary_medians.csv'}")

    if plot_fig1_mgf(df, in_dir, fig_dir):
        generated += 1
    if plot_fig2_main_7locks(df, fig_dir):
        generated += 1
    if plot_fig3_heatmap(df, fig_dir):
        generated += 1
    if plot_fig4_dynamic_step(df, in_dir, fig_dir):
        generated += 1
    if plot_fig5_ablation(df, pc_df, fig_dir):
        generated += 1

    print(f"\n[plot] Generated {generated} figure(s) in {fig_dir}/")
    return 0


if __name__ == "__main__":
    sys.exit(main())
