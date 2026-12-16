#!/usr/bin/env python3
"""
Plot a speedup distribution graph comparing one or more systems against a baseline.

Usage (single system):
    python3 scripts/plot_speedup.py --baseline vanilla.txt --systems rpt_plus.txt

Usage (multiple systems):
    python3 scripts/plot_speedup.py --baseline vanilla.txt \
        --systems rpt_plus.txt esp.txt \
        --labels "RPT+" "ESP" \
        --out speedup.png

Input format (output of run_benchmark.py):
    Timings for q01.sql: [2.345, 2.234, 2.267]
    Timings for q02.sql: [1.234, 1.256, 1.245]
    ...
"""

import argparse
import os
import re
import sys
import matplotlib.pyplot as plt
import matplotlib.ticker as ticker
import numpy as np

COLORS = ['steelblue', 'darkorange', 'seagreen', 'mediumpurple']
LABEL_PCTS = [0.02, 0.05, 0.1, 0.25, 0.5, 0.75, 0.85, 0.9, 0.97]


def parse_results(path):
    """Parse run_benchmark.py output. Returns {query_name: median_timing}."""
    timings = {}
    with open(path) as f:
        for line in f:
            m = re.match(r'Timings for (.+?): \[(.+?)\]', line.strip())
            if m:
                name = m.group(1).replace('.sql', '')
                vals = [float(x.strip()) for x in m.group(2).split(',')]
                timings[name] = float(np.median(vals))
    return timings


def compute_speedups(baseline, system):
    """Return sorted (percentiles, speedups) for queries present in both dicts."""
    common = sorted(q for q in set(baseline) & set(system)
                    if baseline[q] > 0 and system[q] > 0)
    if not common:
        return [], []
    speedups = sorted(baseline[q] / system[q] for q in common)
    n = len(speedups)
    pcts = [(i + 1) / n for i in range(n)]
    return pcts, speedups


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    here = os.path.dirname(os.path.abspath(__file__))
    results = os.path.join(here, '..', 'results')
    ap.add_argument('--baseline', default=os.path.join(results, 'sqlstorm_vanilla.txt'),
                    help='Timing results file for the baseline (e.g. vanilla DuckDB)')
    ap.add_argument('--systems', nargs='+',
                    default=[os.path.join(results, 'sqlstorm_rpt_plus.txt'),
                             os.path.join(results, 'sqlstorm_esp.txt'),
                             os.path.join(results, 'sqlstorm_esp_no_join_order.txt')],
                    help='One or more timing result files to compare against the baseline')
    ap.add_argument('--labels', nargs='+',
                    default=['RPT+', 'ESP', 'ESP (no join order)'],
                    help='Labels for each system file (defaults to filenames)')
    ap.add_argument('--out', default='speedup_distribution.png',
                    help='Output image path (default: speedup_distribution.png)')
    ap.add_argument('--title', default='Speedup Distribution',
                    help='Plot title')
    args = ap.parse_args()

    if args.labels and len(args.labels) != len(args.systems):
        sys.exit(f'--labels count ({len(args.labels)}) must match --systems count ({len(args.systems)})')

    labels = args.labels or [os.path.splitext(os.path.basename(p))[0] for p in args.systems]
    baseline = parse_results(args.baseline)
    annotate = len(args.systems) == 1

    fig, ax = plt.subplots(figsize=(8, 5))
    ax.axhline(y=1.0, color='crimson', linestyle='--', linewidth=1.5,
               label='Baseline', zorder=2)

    for path, label, color in zip(args.systems, labels, COLORS):
        system = parse_results(path)
        pcts, speedups = compute_speedups(baseline, system)
        if not speedups:
            print(f'WARNING: no matching queries for {label}, skipping.')
            continue

        n = len(speedups)
        print(f'{label}:')
        print(f'  Queries:           {n}')
        print(f'  Speedup range:     {min(speedups):.3f}x – {max(speedups):.3f}x')
        print(f'  Median speedup:    {np.median(speedups):.3f}x')
        print(f'  Faster than base:  {sum(s > 1.0 for s in speedups)}/{n}')

        ax.plot(pcts, speedups, color=color, linewidth=2, label=label, zorder=3)

        if annotate:
            for lp in LABEL_PCTS:
                idx = min(int(lp * n), n - 1)
                spd = speedups[idx]
                pct = pcts[idx]
                ax.annotate(
                    f'{spd:.2f}x',
                    xy=(pct, spd),
                    xytext=(pct - 0.03, spd * 4.0),
                    fontsize=8,
                    ha='center',
                    arrowprops=dict(arrowstyle='->', color='black', lw=0.8),
                    zorder=5,
                )

    ax.set_yscale('log', base=2)
    ax.yaxis.set_major_formatter(ticker.FuncFormatter(
        lambda y, _: f'$2^{{{int(np.log2(y))}}}$'
        if y > 0 and abs(np.log2(y) - round(np.log2(y))) < 1e-9
        else f'{y:.2f}'
    ))
    ax.set_xlabel('Query Percentile')
    ax.set_ylabel('Speedup')
    ax.set_title(args.title)
    ax.set_xlim(0, 1)
    ax.legend()
    ax.grid(True, which='both', linestyle=':', alpha=0.5)

    plt.tight_layout()
    plt.savefig(args.out, dpi=150)
    print(f'Saved: {args.out}')


if __name__ == '__main__':
    main()
