#!/usr/bin/env python3
"""Plot speedup/slowdown of each engine variant relative to DuckDB 1.3.

speedup = duckdb1.3 / variant
  > 1  -> variant is faster than DuckDB 1.3 (speedup)
  < 1  -> variant is slower than DuckDB 1.3 (slowdown)

The y-axis uses a log scale so that 2x faster and 2x slower are symmetric.

Processes every subfolder of results/ containing a comparison.csv
(produced by make_comparison.py). Every folder gets the runtime scatter
vs rpt_plus as scatter.png. Folders with few enough queries also get the
per-query plot as speedup.png; larger folders get the sorted speedup
curve as percentile_speed.png instead.
"""

import csv
from pathlib import Path

import numpy as np
import matplotlib.pyplot as plt
from matplotlib.ticker import (
    FixedLocator, FixedFormatter, LogFormatterSciNotation,
)

RESULTS_DIR = Path(__file__).resolve().parent

BASELINE = "duckdb1.3"
VARIANTS = ["rpt_plus", "esp"]
COLORS = {
    "rpt_plus": "black",
    "esp": "tab:blue",
}
# rpt_plus is the target we want to match -> distinct "+" marker.
MARKERS = {"rpt_plus": "+"}

# Cyclic queries fall outside the scope of study: their points are drawn in
# grey and their x-tick is annotated "(cyclic)".
CYCLIC_QUERIES = {"q05"}
CYCLIC_COLOR = "grey"

# Above this many queries, the per-query plot is unreadable -> plot the
# sorted speedup curve (percentile_speed.png) instead of speedup.png.
PER_QUERY_MAX = 150

MISSING = {"", "SKIP", "TIMEOUT"}


def to_float(v):
    if v is None or v in MISSING:
        return np.nan
    try:
        return float(v)
    except ValueError:
        return np.nan


def load(path):
    queries, base, cols = [], [], {v: [] for v in VARIANTS}
    with path.open() as f:
        for r in csv.DictReader(f):
            queries.append(r["query"])
            base.append(to_float(r.get(BASELINE, "")))
            for v in VARIANTS:
                cols[v].append(to_float(r.get(v, "")))
    base = np.array(base)
    runtimes = {v: np.array(cols[v]) for v in VARIANTS}
    speedups = {}
    for v in VARIANTS:
        var = runtimes[v]
        with np.errstate(divide="ignore", invalid="ignore"):
            s = base / var
        # keep only rows where both baseline and variant are valid
        valid = np.isfinite(s) & (var > 0)
        speedups[v] = (s, valid)
    return queries, speedups, runtimes


class PlainDecadeFormatter(LogFormatterSciNotation):
    """Log-tick formatter that renders every decade as a plain decimal
    number (0.001, 0.01, 0.1, 1, 10, ...) instead of 10^n."""

    def __call__(self, x, pos=None):
        if x <= 0:
            return ""
        exp = int(np.round(np.log10(x)))
        if abs(np.log10(x) - exp) > 1e-6:
            return super().__call__(x, pos)
        if exp >= 0:
            return f"{int(round(x))}"
        return f"{x:.{-exp}f}"


def log_ticks(ax):
    """Symmetric log y-ticks labelled as fast/slow factors."""
    ticks = [0.25, 0.5, 1, 2, 4]
    labels = ["4x slower", "2x slower", "1x (parity)", "2x faster", "4x faster"]
    ax.yaxis.set_major_locator(FixedLocator(ticks))
    ax.yaxis.set_major_formatter(FixedFormatter(labels))


def plot_per_query(name, queries, speedups, out):
    present = [v for v in VARIANTS if np.any(speedups[v][1])]
    n = len(queries)
    x = np.arange(n)
    cyclic = np.array([q in CYCLIC_QUERIES for q in queries])

    fig, ax = plt.subplots(figsize=(max(12, n * 0.13), 5.5))
    for v in present:
        s, valid = speedups[v]
        marker = MARKERS.get(v, "o")
        for mask, color, label in (
            (valid & ~cyclic, COLORS[v], f"DuckDB1.3 / {v}"),
        ):
            if not np.any(mask):
                continue
            ax.scatter(
                x[mask], s[mask], s=20 if marker == "+" else 14,
                alpha=0.9 if marker == "+" else 0.8,
                color=color, marker=marker,
                linewidths=1.4 if marker == "+" else 0,
                label=label, zorder=4 if marker == "+" else 3,
            )
    ax.axhline(1.0, color="red", linestyle="--", linewidth=1, zorder=2)
    ax.set_yscale("log")
    log_ticks(ax)
    step = max(1, n // 60)
    tick_idx = range(0, n, step)
    ax.set_xticks(x[::step])
    ax.set_xticklabels(
        [("(cyclic) " if cyclic[i] else "") + queries[i] for i in tick_idx],
        rotation=90, fontsize=7,
    )
    for tick_label, i in zip(ax.get_xticklabels(), tick_idx):
        if cyclic[i]:
            tick_label.set_color(CYCLIC_COLOR)
    ax.set_xlabel(f"{name} query")
    ax.set_ylabel("speedup  (DuckDB1.3 / variant)")
    ax.set_title(f"{name}: speedup over DuckDB 1.3  (above red = faster)")
    ax.legend()
    ax.grid(axis="y", which="major", linestyle=":", alpha=0.4)
    fig.tight_layout()
    fig.savefig(out, dpi=150)
    plt.close(fig)
    print(f"Saved {out}")


def plot_percentile(name, speedups, out):
    """Sorted speedup curve over DuckDB 1.3 (per-query, sorted ascending)."""
    present = [v for v in VARIANTS if np.any(speedups[v][1])]

    fig, ax1 = plt.subplots(figsize=(5.5, 5))
    for v in present:
        s, valid = speedups[v]
        sv = np.sort(s[valid])
        frac = np.linspace(0, 100, sv.size)
        ax1.plot(frac, sv, color=COLORS[v], label=v, linewidth=1.5)
    ax1.axhline(1.0, color="red", linestyle="--", linewidth=1)
    ax1.set_yscale("log")
    log_ticks(ax1)
    ax1.set_xlabel("percentile of queries")
    ax1.set_ylabel("speedup (DuckDB1.3 / variant)")
    ax1.set_title(f"{name}: sorted speedup curve")
    ax1.legend()
    ax1.grid(which="major", linestyle=":", alpha=0.4)

    fig.tight_layout()
    fig.savefig(out, dpi=150)
    plt.close(fig)
    print(f"Saved {out}")


def plot_scatter(name, queries, speedups, runtimes, out):
    """Runtime scatter: x = rpt_plus runtime, y = variant runtime (per query).
    Points below the diagonal -> variant is faster than rpt_plus."""
    cyclic = np.array([q in CYCLIC_QUERIES for q in queries])

    ref = "rpt_plus"
    rref = runtimes[ref]
    # A variant can be scattered against rpt_plus wherever both have a valid
    # runtime; this does not depend on any baseline (duckdb1.3 is irrelevant).
    others = [
        v for v in VARIANTS
        if v != ref and np.any(np.isfinite(rref) & np.isfinite(runtimes[v])
                               & (rref > 0) & (runtimes[v] > 0))
    ]
    if not others:
        return
    fig, axes = plt.subplots(1, len(others),
                             figsize=(5.5 * len(others), 5))
    axes = np.atleast_1d(axes)

    for ax, v in zip(axes, others):
        rv = runtimes[v]
        ok = np.isfinite(rref) & np.isfinite(rv) & (rref > 0) & (rv > 0)
        x, y = rref[ok], rv[ok]
        # cyclic queries are excluded from the plot and the stat
        for mask, color in ((ok & ~cyclic, COLORS[v]),):
            if np.any(mask):
                ax.scatter(rref[mask], rv[mask], s=4, alpha=0.3,
                           color=color, zorder=3)
        lo = min(x.min(), y.min())
        hi = max(x.max(), y.max())
        ax.plot([lo, hi], [lo, hi], color="red", linestyle="--",
                linewidth=1, zorder=2)
        ax.set_xscale("log")
        ax.set_yscale("log")
        ax.set_xlim(lo, hi)
        ax.set_ylim(lo, hi)
        ax.set_aspect("equal")
        ax.set_xlabel(f"{ref} runtime (s)")
        ax.set_ylabel(f"{v} runtime (s)")
        keep = ok & ~cyclic
        faster = 100 * np.mean(rv[keep] < rref[keep])
        ax.set_title(f"{name}: {ref} vs {v}\n"
                     f"({faster:.0f}% below diag = {v} faster)")
        ax.grid(which="both", linestyle=":", alpha=0.3)

    fig.tight_layout()
    fig.savefig(out, dpi=150)
    plt.close(fig)
    print(f"Saved {out}")


def plot_scatter_combined(datasets, out):
    """One figure, three side-by-side runtime scatters (one per dataset).
    x = rpt_plus runtime, y = esp runtime. Below the diagonal -> esp faster."""
    ref, v = "rpt_plus", "esp"
    fig, axes = plt.subplots(1, len(datasets),
                             figsize=(5.5 * len(datasets), 5))
    axes = np.atleast_1d(axes)

    for ax, (name, queries, speedups, runtimes) in zip(axes, datasets):
        cyclic = np.array([q in CYCLIC_QUERIES for q in queries])
        rref, rv = runtimes[ref], runtimes[v]
        ok = np.isfinite(rref) & np.isfinite(rv) & (rref > 0) & (rv > 0)
        x, y = rref[ok], rv[ok]
        pt_alpha = 0.8 if name in ("tpch100_4runs", "job_4runs") else 0.3
        pt_size = 28 if name in ("tpch100_4runs", "job_4runs") else 4
        for mask, color in ((ok & ~cyclic, COLORS[v]),):
            if np.any(mask):
                ax.scatter(rref[mask], rv[mask], s=pt_size, alpha=pt_alpha,
                           color=color, zorder=3)
        lo = min(x.min(), y.min())
        hi = max(x.max(), y.max())
        # Pad both bounds for JOB so the annotated 07c outlier (which
        # otherwise sits exactly at max) and the low corner points are not
        # flush against the edges.
        lo_lim = lo / 1.6 if name == "job_4runs" else lo
        hi_lim = hi * 1.6 if name == "job_4runs" else hi
        # TPCH: extend the upper bound so the 0.1 x-tick is visible.
        if name == "tpch100_4runs":
            hi_lim = max(hi, 0.12)
        # SQLStorm: extend the upper bound so the 10 x-tick is visible.
        if name == "sqlstormDBA_4runs":
            hi_lim = max(hi, 12)
        ax.plot([lo_lim, hi_lim], [lo_lim, hi_lim], color="red",
                linestyle="--", linewidth=1, zorder=2)
        ax.set_xscale("log")
        ax.set_yscale("log")
        ax.set_xlim(lo_lim, hi_lim)
        ax.set_ylim(lo_lim, hi_lim)
        ax.set_aspect("equal")
        ax.tick_params(axis="both", which="major", labelsize=14)
        # Label decades as plain decimals (0.001, 0.01, ...) on both axes.
        ax.xaxis.set_major_formatter(PlainDecadeFormatter())
        ax.yaxis.set_major_formatter(PlainDecadeFormatter())
        # TPCH: explicit ticks at 0.5, 1, 2, 4, 6 on both axes.
        if name == "tpch100_4runs":
            tpch_ticks = [0.5, 1, 2, 4, 6]
            tpch_labels = ["0.5", "1", "2", "4", "6"]
            for axis in (ax.xaxis, ax.yaxis):
                axis.set_major_locator(FixedLocator(tpch_ticks))
                axis.set_major_formatter(FixedFormatter(tpch_labels))
                axis.set_minor_locator(FixedLocator([]))
        keep = ok & ~cyclic
        faster = 100 * np.mean(rv[keep] < rref[keep])
        ax.set_title(DISPLAY_NAMES.get(name, name), fontsize=18)
        ax.grid(False)

        # # Highlight JOB query 07c with an annotated arrow.
        # if name == "job_4runs" and "07c" in queries:
        #     i = queries.index("07c")
        #     if ok[i]:
        #         px, py = rref[i], rv[i]
        #         ax.annotate(
        #             "07c",
        #             xy=(px, py), xytext=(px * 0.40, py * 0.70),
        #             fontsize=19, ha="center", va="center",
        #             arrowprops=dict(arrowstyle="->", color="black", lw=1.5,
        #                             shrinkB=12),
        #             zorder=5,
        #         )

        # # Highlight JOB query 05b with an annotated arrow.
        # if name == "job_4runs" and "05b" in queries:
        #     i = queries.index("05b")
        #     if ok[i]:
        #         px, py = rref[i], rv[i]
        #         ax.annotate(
        #             "05b",
        #             xy=(px, py), xytext=(px * 2.2, py * 1.6),
        #             fontsize=19, ha="center", va="center",
        #             arrowprops=dict(arrowstyle="->", color="black", lw=1.5,
        #                             shrinkB=12),
        #             zorder=5,
        #         )

    fig.supxlabel("RPT+ runtime (s)", fontsize=18)
    fig.supylabel("ESP runtime (s)", fontsize=18, x=0.08)
    # fig.tight_layout(w_pad=0.2)
    fig.tight_layout()
    fig.subplots_adjust(wspace=-0.25)
    fig.savefig(out, dpi=150, bbox_inches="tight", pad_inches=0.05)
    plt.close(fig)
    print(f"Saved {out}")


def summarize(name, speedups):
    print(f"\n== {name} ==")
    for v in VARIANTS:
        s, valid = speedups[v]
        sv = s[valid]
        if sv.size == 0:
            print(f"  {v:10s}: (no data)")
            continue
        geo = np.exp(np.mean(np.log(sv)))
        print(f"  {v:10s}: n={sv.size:5d}  geomean={geo:.3f}x  "
              f"median={np.median(sv):.3f}x  faster={100*np.mean(sv>1):.0f}%")


# Left-to-right order of the combined scatter panels.
COMBINED_ORDER = ["tpch100_4runs", "job_4runs", "sqlstormDBA_4runs"]
# Clean per-panel titles for the combined figure.
DISPLAY_NAMES = {
    "tpch100_4runs": "TPCH-100",
    "job_4runs": "JOB",
    "sqlstormDBA_4runs": "SQLStorm-DBA",
}


def main():
    folders = {
        f.name: f for f in RESULTS_DIR.iterdir()
        if f.is_dir() and (f / "comparison.csv").exists()
    }
    # Process TPCH, JOB, SQLStorm first (COMBINED_ORDER); anything else after,
    # alphabetically. Summaries and individual plots follow the same order.
    order = [n for n in COMBINED_ORDER if n in folders] + \
            sorted(n for n in folders if n not in COMBINED_ORDER)

    found = bool(folders)
    collected = {}
    for name in order:
        folder = folders[name]
        path = folder / "comparison.csv"
        queries, speedups, runtimes = load(path)
        collected[name] = (name, queries, speedups, runtimes)
        summarize(name, speedups)
        # The per-query / percentile plots are speedups over the DuckDB 1.3
        # baseline; skip them for folders that have no baseline column.
        if any(np.any(speedups[v][1]) for v in VARIANTS):
            if len(queries) <= PER_QUERY_MAX:
                plot_per_query(name, queries, speedups, folder / "speedup.png")
            else:
                plot_percentile(name, speedups, folder / "percentile_speed.png")
        plot_scatter(name, queries, speedups, runtimes,
                     folder / "scatter.png")

    # Combined figure: the three datasets side by side, [1, 2, 3].
    datasets = [collected[n] for n in order]
    if len(datasets) >= 2:
        plot_scatter_combined(datasets, RESULTS_DIR / "scatter_combined.pdf")

    if not found:
        print("No comparison.csv found in any subfolder — "
              "run make_comparison.py first.")


if __name__ == "__main__":
    main()
