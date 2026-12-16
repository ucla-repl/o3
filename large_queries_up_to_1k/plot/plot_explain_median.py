#!/usr/bin/env python3
"""Plot median EXPLAIN time (ms) vs number of relations for DuckDB, ESP and RPT+."""

import re
import statistics
import matplotlib.pyplot as plt
from matplotlib.ticker import NullLocator

TEXT = "results/one_load/text"
SERIES = {
    "DuckDB": f"{TEXT}/one_load_explain_vanilla_s00.txt",
    "RPT+": f"{TEXT}/one_load_explain_rptplus_s00.txt",
    "ESP": f"{TEXT}/one_load_explain_esp_s00.txt"
}

# SERIES = {
#     "RPT+": f"{TEXT}/one_load_explain_rptplus_s00.txt",
#     "ESP": f"{TEXT}/one_load_explain_esp_s00.txt"
# }

COLORS = {"DuckDB": "tab:green", "ESP": "tab:blue", "RPT+": "tab:orange"}
MARKERS = {"DuckDB": "^", "ESP": "o", "RPT+": "s"}

LINE = re.compile(r"^n(\d+)_\d+\s.*\sruns=\[([^\]]*)\]")


def load(path):
    xs, ys = [], []
    with open(path) as f:
        for line in f:
            m = LINE.match(line)
            if not m:
                continue
            xs.append(int(m.group(1)))
            ys.append(statistics.median(float(v) for v in m.group(2).split(",")))
    return xs, ys


fig, ax = plt.subplots(figsize=(6, 4))
curves = {}
for label, path in SERIES.items():
    xs, ys = load(path)
    curves[label] = dict(zip(xs, ys))
    ax.plot(xs, ys, marker=MARKERS[label], ms=4, label=label, color=COLORS[label])

ax.set_xscale("log")
ax.set_yscale("log")
ax.set_xlim(right=1500)  # headroom for the gap label at the rightmost point
ax.set_xticks([10, 100, 1000], ["10", "100", "1k"])
ax.xaxis.set_minor_locator(NullLocator())

# Annotate the RPT+ / ESP gap at the largest query size.
x = max(set(curves["ESP"]) & set(curves["RPT+"]))
lo, hi = curves["ESP"][x], curves["RPT+"][x]
ax.annotate("", xy=(x, hi), xytext=(x, lo),
            arrowprops=dict(arrowstyle="<->", color="0.3", lw=1.2))
ax.annotate(rf"${hi / lo:.0f}\times$", xy=(x+10, (lo * hi) ** 0.5),
            xytext=(1, 0), textcoords="offset points",
            ha="left", va="center", fontsize=11, color="0.2")
ONE_MINUTE_MS = 60_000
ax.axhline(ONE_MINUTE_MS, color="red", ls=":", lw=1.2)
ax.annotate("1 minute", xy=(ax.get_xlim()[0], ONE_MINUTE_MS),
            xytext=(4, 3), textcoords="offset points",
            ha="left", va="bottom", fontsize=9, color="red")

ax.set_xlabel("Number of relations")
ax.set_ylabel("Query optimization (EXPLAIN) time (ms)")
# ax.grid(True, which="both", alpha=0.2, lw=0.2)
ax.grid(False)
ax.legend()
fig.tight_layout()
fig.savefig("results/one_load/images/explain_median.pdf")
print("wrote results/one_load/images/explain_median.pdf")
