#!/usr/bin/env python3
"""
Plot variant scaling as query size (number of tables) grows, aggregating over
all seed files for each variant (mean + spread).

Modes:
  --mode explain          Full EXPLAIN wall time (ms)
  --mode build            Build() function time (us)
  --mode speedup_explain  Speedup over the --baseline series, EXPLAIN time
  --mode speedup_build    Speedup over the --baseline series, Build() time

Series are named and each maps to a glob over that variant's per-seed result
files; all runs across all matched files are pooled per size.

Usage:
    python3 plot/plot_scaling.py \
        --series "vanilla=results/one_load/text/one_load_vanilla_s*.txt" \
        --series "rpt+=results/one_load/text/one_load_rptplus_s*.txt" \
        --series "esp=results/one_load/text/one_load_esp_s*.txt" \
        --baseline vanilla --mode speedup_explain \
        --out results/one_load/images/one_load_speedup_explain.png

Input line format (output of run_benchmarks --phase both):
    n010_00   metric=explain  avg=  17.01 ms  runs=[16.8, 17.2, ...]  build_avg=  36.3 us  build_runs=[35, 37, ...]
Lines containing TIMEOUT are ignored.
"""

import argparse
import glob
import re
import sys
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

COLORS = {"vanilla": "gray", "rpt+": "crimson", "esp": "steelblue"}

LABEL_RE = re.compile(r"^n(\d+)_\d+")
RUNS_RE = re.compile(r"(?<!build_)runs=\[([^\]]*)\]")
BUILD_RUNS_RE = re.compile(r"build_runs=\[([^\]]*)\]")


def _floats(csv):
    return [float(x) for x in csv.split(",") if x.strip() != ""]


def parse_files(pattern, raw_mode):
    """Pool all runs across every file matching `pattern`, keyed by table count.

    Returns {size: [values...]}: EXPLAIN wall ms for raw_mode 'explain',
    Build() us for raw_mode 'build'.
    """
    data = {}
    files = sorted(glob.glob(pattern))
    if not files:
        print(f"warning: no files match {pattern}", file=sys.stderr)
    for path in files:
        with open(path) as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#") or "TIMEOUT" in line:
                    continue
                m = LABEL_RE.match(line)
                if not m:
                    continue
                size = int(m.group(1))
                if raw_mode == "explain":
                    # Only rows whose timing metric is EXPLAIN (skip exec probe rows).
                    if "metric=exec" in line:
                        continue
                    mm = RUNS_RE.search(line)
                    vals = _floats(mm.group(1)) if mm else []
                else:  # build
                    mm = BUILD_RUNS_RE.search(line)
                    vals = _floats(mm.group(1)) if mm else []
                if vals:
                    data.setdefault(size, []).extend(vals)
    return data


def agg(data):
    """{size: [vals]} -> (sizes[], mean[], std[]) sorted by size."""
    sizes = sorted(data)
    mean = np.array([np.mean(data[s]) for s in sizes])
    std = np.array([np.std(data[s]) for s in sizes])
    return np.array(sizes), mean, std


def color_for(name, idx):
    return COLORS.get(name, f"C{idx}")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--series", action="append", default=[], required=True,
                    metavar="NAME=GLOB", help="variant name and glob over its seed files (repeatable)")
    ap.add_argument("--baseline", default=None, help="series name used as the 1.0 speedup reference")
    ap.add_argument("--mode", required=True,
                    choices=["explain", "build", "speedup_explain", "speedup_build"])
    ap.add_argument("--out", default=None)
    ap.add_argument("--title", default=None)
    args = ap.parse_args()

    raw_mode = args.mode.replace("speedup_", "")
    unit = "ms" if raw_mode == "explain" else "µs"
    metric_label = "Full EXPLAIN Time" if raw_mode == "explain" else "Time to Build Predicate Transfer Plan"

    # name -> {size: [vals]}
    series = {}
    order = []
    for spec in args.series:
        if "=" not in spec:
            sys.exit(f"--series expects NAME=GLOB, got: {spec}")
        name, pattern = spec.split("=", 1)
        series[name] = parse_files(pattern, raw_mode)
        order.append(name)

    if not any(series.values()):
        sys.exit("No data parsed from any --series glob.")

    baseline = args.baseline or order[0]
    out = args.out or f"scaling_{args.mode}.png"

    # Even categorical x-axis over the union of sizes present in any series.
    all_sizes = sorted({s for d in series.values() for s in d})
    xpos = {s: i for i, s in enumerate(all_sizes)}

    fig, ax = plt.subplots(figsize=(11, 5))

    if args.mode.startswith("speedup_"):
        base = series.get(baseline, {})
        b_sizes, b_mean, b_std = agg(base) if base else (np.array([]), np.array([]), np.array([]))
        b_lookup = {s: (m, sd) for s, m, sd in zip(b_sizes, b_mean, b_std)}
        ax.axhline(y=1.0, color="black", linestyle="--", linewidth=1.3,
                   label=f"{baseline} (baseline)", zorder=2)
        print(f"Speedup over {baseline} — {metric_label}")
        for idx, name in enumerate(order):
            if name == baseline:
                continue
            s_sizes, s_mean, s_std = agg(series[name])
            xs, ys, yerr = [], [], []
            for s, m, sd in zip(s_sizes, s_mean, s_std):
                if s not in b_lookup or m == 0:
                    continue
                bm, bsd = b_lookup[s]
                ratio = bm / m
                rel = np.sqrt((bsd / bm) ** 2 + (sd / m) ** 2) if bm and m else 0.0
                xs.append(xpos[s]); ys.append(ratio); yerr.append(ratio * rel)
            if xs:
                ax.errorbar(xs, ys, yerr=yerr, color=color_for(name, idx), linewidth=2,
                            marker="o", markersize=5, capsize=3, label=name)
        ax.set_ylabel(f"Speedup ({baseline} time / variant time)")
        title = args.title or f"Speedup over {baseline} — {metric_label}"
    else:
        ax.set_yscale("log")
        print(f"{metric_label}  (unit: {unit})")
        for idx, name in enumerate(order):
            s_sizes, s_mean, s_std = agg(series[name])
            if len(s_sizes) == 0:
                continue
            xs = [xpos[s] for s in s_sizes]
            ax.errorbar(xs, s_mean, yerr=s_std, color=color_for(name, idx), linewidth=2,
                        marker="o", markersize=5, capsize=3, label=name)
        ax.set_ylabel(f"Time ({unit}, log scale)")
        title = args.title or f"{metric_label} vs query size"

    ax.set_xticks(range(len(all_sizes)))
    ax.set_xticklabels(all_sizes, rotation=45, ha="right")
    ax.set_xlabel("Query Size (number of tables)")
    # ax.set_title(title)
    ax.legend()
    ax.grid(True, linestyle=":", alpha=0.4)
    plt.tight_layout()
    plt.savefig(out, dpi=150)
    print(f"\nSaved: {out}")


if __name__ == "__main__":
    main()
