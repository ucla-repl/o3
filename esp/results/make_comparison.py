#!/usr/bin/env python3
"""Generate a comparison.csv for every subfolder of results/ that contains
timing .txt files named <prefix>_<variant>.txt (prefix and variant are
auto-discovered, no folder names hardcoded)."""

import argparse
import csv
import re
from pathlib import Path
from statistics import geometric_mean, median

# Aggregation over a query's timing values. geomean drops the first (warmup)
# value; median keeps all values since it is robust to the warmup outlier.
AGGREGATORS = {
    "geomean": lambda values: geometric_mean(values[1:]),
    "median": median,
}
# Set by main() from the --agg flag; defaults to median.
aggregate = AGGREGATORS["median"]

RESULTS_DIR = Path(__file__).resolve().parent

# Filename variant suffix -> canonical column label. Longer suffixes are
# matched first so "esp_no_join_order" wins over "esp".
SUFFIX_TO_LABEL = {
    "vanilla": "duckdb1.3",
    "rpt_plus": "rpt_plus",
    "esp": "esp",
}
# Optional trailing run-count marker (e.g. "_6runs") stripped before matching.
RUNS_SUFFIX_RE = re.compile(r"_\d+runs$")
# Column order in the output CSV.
LABEL_ORDER = ["duckdb1.3", "rpt_plus", "esp"]

# Query id can be numeric (42), tpch-style (q01) or job-style (01a).
TIMING_RE = re.compile(r"Timings for (\S+?)\.sql:\s*\[([^\]]+)\]")
SKIP_RE = re.compile(r"SKIP \(error\):\s*(\S+?)\.sql")
TIMEOUT_RE = re.compile(r"TIMEOUT:\s*(\S+?)\.sql")


def parse(path: Path) -> dict[str, str]:
    results: dict[str, str] = {}
    if not path.exists() or path.stat().st_size == 0:
        return results
    with path.open() as f:
        for line in f:
            line = line.strip()
            if m := TIMING_RE.search(line):
                qid = m.group(1)
                values = [float(v) for v in m.group(2).split(",") if v.strip()]
                results[qid] = repr(aggregate(values))
            elif m := SKIP_RE.search(line):
                results[m.group(1)] = "SKIP"
            elif m := TIMEOUT_RE.search(line):
                results[m.group(1)] = "TIMEOUT"
    return results


def classify(txt_files: list[Path]) -> dict[str, Path]:
    """Map canonical variant label -> file, based on the filename suffix."""
    suffixes = sorted(SUFFIX_TO_LABEL, key=len, reverse=True)
    label_to_file: dict[str, Path] = {}
    for path in txt_files:
        stem = RUNS_SUFFIX_RE.sub("", path.stem)
        for suffix in suffixes:
            if stem.endswith(f"_{suffix}") or stem == suffix:
                label = SUFFIX_TO_LABEL[suffix]
                if label in label_to_file:
                    print(f"  WARNING: {path.name} and "
                          f"{label_to_file[label].name} both map to '{label}'; "
                          f"keeping the first")
                else:
                    label_to_file[label] = path
                break
        else:
            print(f"  WARNING: {path.name} matches no known variant, skipped")
    return label_to_file


def build(folder: Path) -> None:
    txt_files = sorted(folder.glob("*.txt"))
    if not txt_files:
        return
    print(f"{folder.name}:")
    label_to_file = classify(txt_files)
    if not label_to_file:
        return
    labels = [l for l in LABEL_ORDER if l in label_to_file]
    per_source = {label: parse(label_to_file[label]) for label in labels}

    queries = {q for r in per_source.values() for q in r}
    try:
        all_queries = sorted(queries, key=int)
    except ValueError:
        all_queries = sorted(queries)

    out_path = folder / "comparison.csv"
    with out_path.open("w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["query"] + labels)
        for q in all_queries:
            writer.writerow([q] + [per_source[l].get(q, "") for l in labels])

    print(f"  Wrote {len(all_queries)} rows to {out_path}")


def main() -> None:
    global aggregate
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--agg", choices=AGGREGATORS, default="median",
        help="aggregation over per-query runs (default: median; "
             "median keeps all values, geomean drops the warmup value)")
    args = parser.parse_args()
    aggregate = AGGREGATORS[args.agg]

    for folder in sorted(RESULTS_DIR.iterdir()):
        if folder.is_dir():
            build(folder)


if __name__ == "__main__":
    main()
