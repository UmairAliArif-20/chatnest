#!/usr/bin/env python3
"""
Phase 6: Performance Evaluation
Measures execution time, speedup, and efficiency on 1, 2, 4, and 8 OpenMP threads
across three input sizes: Small (1,000 chunks / 16 MB), Medium (3,000 chunks / 48 MB),
and Large (6,000 chunks / 96 MB).
"""

import csv
import json
import re
import subprocess
from pathlib import Path
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

ROOT = Path(__file__).resolve().parent.parent
BIN = ROOT / "engine/benchmark_engine"
INTERMEDIATE = ROOT.parent  # artifacts/file_generation/ttl=63d/intermediate

INPUT_SIZES = [
    ("Small (1,000 chunks / 16 MB)", 1000),
    ("Medium (3,000 chunks / 48 MB)", 3000),
    ("Large (6,000 chunks / 96 MB)", 6000),
]
THREADS = [1, 2, 4, 8]
REPEATS = 3


def run_once(chunks, threads):
    out = subprocess.check_output([str(BIN), str(chunks), str(threads)], text=True).strip()
    m = re.search(r"time_ms=([0-9.]+)", out)
    return float(m.group(1))


def main():
    rows = []
    for label, n_chunks in INPUT_SIZES:
        t1 = None
        for p in THREADS:
            times = [run_once(n_chunks, p) for _ in range(REPEATS)]
            avg_ms = sum(times) / len(times)
            if p == 1:
                t1 = avg_ms
            speedup = t1 / avg_ms
            efficiency = (speedup / p) * 100.0
            rows.append({
                "input_label": label,
                "chunks": n_chunks,
                "threads": p,
                "time_ms": round(avg_ms, 2),
                "speedup": round(speedup, 2),
                "efficiency_pct": round(efficiency, 1),
            })
            print(f"{label:32s} | p={p} | T={avg_ms:7.2f} ms | S={speedup:5.2f}x | E={efficiency:5.1f}%")

    # Save JSON and CSV
    (ROOT / "benchmarks/benchmark_results.json").write_text(json.dumps(rows, indent=2))
    with open(ROOT / "benchmarks/benchmark_results.csv", "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=["input_label", "chunks", "threads", "time_ms", "speedup", "efficiency_pct"])
        w.writeheader()
        w.writerows(rows)

    # Plot styling
    plt.rcParams.update({
        "font.size": 10,
        "axes.edgecolor": "#cbd5e1",
        "axes.grid": True,
        "grid.alpha": 0.35,
        "grid.linestyle": "--",
    })
    colors = ["#1e3a5f", "#0f766e", "#d97706"]
    markers = ["o", "s", "^"]

    # Chart 1: Execution Time vs Threads
    fig, ax = plt.subplots(figsize=(6.8, 3.6), dpi=220, constrained_layout=True)
    for (label, n_chunks), col, mk in zip(INPUT_SIZES, colors, markers):
        sub = [r for r in rows if r["chunks"] == n_chunks]
        ax.plot([r["threads"] for r in sub], [r["time_ms"] for r in sub],
                marker=mk, linewidth=2.2, color=col, label=label)
    ax.set_title("ChatNest Parallel Engine: Execution Time vs. OpenMP Threads", fontweight="bold", color="#1e3a5f")
    ax.set_xlabel("Number of OpenMP Threads (p)")
    ax.set_ylabel("Average Execution Time (ms)")
    ax.set_xticks(THREADS)
    ax.legend(frameon=True, loc="upper right", fontsize=9)
    fig.savefig(INTERMEDIATE / "chart_exec_time.png", bbox_inches="tight")
    fig.savefig(ROOT / "benchmarks/chart_exec_time.png", bbox_inches="tight")
    plt.close(fig)

    # Chart 2: Speedup vs Threads
    fig, ax = plt.subplots(figsize=(6.8, 3.6), dpi=220, constrained_layout=True)
    for (label, n_chunks), col, mk in zip(INPUT_SIZES, colors, markers):
        sub = [r for r in rows if r["chunks"] == n_chunks]
        ax.plot([r["threads"] for r in sub], [r["speedup"] for r in sub],
                marker=mk, linewidth=2.2, color=col, label=label)
    ax.plot(THREADS, [1, 2, 2, 2], linestyle=":", linewidth=1.8, color="#64748b", label="2-Core Hardware Ceiling (2.0x)")
    ax.set_title("ChatNest Parallel Engine: Speedup (T1 / Tp) vs. OpenMP Threads", fontweight="bold", color="#1e3a5f")
    ax.set_xlabel("Number of OpenMP Threads (p)")
    ax.set_ylabel("Speedup (x)")
    ax.set_xticks(THREADS)
    ax.legend(frameon=True, loc="lower right", fontsize=9)
    fig.savefig(INTERMEDIATE / "chart_speedup.png", bbox_inches="tight")
    fig.savefig(ROOT / "benchmarks/chart_speedup.png", bbox_inches="tight")
    plt.close(fig)

    # Chart 3: Efficiency vs Threads
    fig, ax = plt.subplots(figsize=(6.8, 3.6), dpi=220, constrained_layout=True)
    for (label, n_chunks), col, mk in zip(INPUT_SIZES, colors, markers):
        sub = [r for r in rows if r["chunks"] == n_chunks]
        ax.plot([r["threads"] for r in sub], [r["efficiency_pct"] for r in sub],
                marker=mk, linewidth=2.2, color=col, label=label)
    ax.set_title("ChatNest Parallel Engine: Parallel Efficiency vs. OpenMP Threads", fontweight="bold", color="#1e3a5f")
    ax.set_xlabel("Number of OpenMP Threads (p)")
    ax.set_ylabel("Efficiency (%)")
    ax.set_xticks(THREADS)
    ax.set_ylim(0, 115)
    ax.legend(frameon=True, loc="upper right", fontsize=9)
    fig.savefig(INTERMEDIATE / "chart_efficiency.png", bbox_inches="tight")
    fig.savefig(ROOT / "benchmarks/chart_efficiency.png", bbox_inches="tight")
    plt.close(fig)


if __name__ == "__main__":
    main()
