#!/usr/bin/env python3
"""
Filter SQLStorm query files that:
  1. Contain LEFT JOIN, RIGHT JOIN, or any OUTER JOIN
  2. Succeeded (no timeout, no error) in all three prior benchmark runs

Usage:
    python3 scripts/filter_join_queries.py \
        --queries  sqlstorm_data/valid_duckdb_queries \
        --vanilla  /path/to/sqlstorm_vanilla.txt \
        --rpt      /path/to/sqlstorm_rpt_plus.txt \
        --esp      /path/to/sqlstorm_esp.txt \
        --out      results/outer_join_queries_clean.txt
"""

import argparse
import os
import re

PATTERNS = re.compile(
    r'\b(LEFT\s+(?:OUTER\s+)?JOIN|RIGHT\s+(?:OUTER\s+)?JOIN|FULL\s+(?:OUTER\s+)?JOIN)',
    re.IGNORECASE
)


def parse_succeeded(path):
    """Return set of filenames that succeeded (have a Timings for line) in a run_benchmark.py output file."""
    succeeded = set()
    with open(path) as f:
        for line in f:
            m = re.match(r'Timings for (.+?):', line)
            if m:
                succeeded.add(m.group(1).strip())
    return succeeded


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--queries',  required=True, help='Directory of .sql query files')
    ap.add_argument('--vanilla',  required=True, help='run_benchmark.py output for vanilla DuckDB')
    ap.add_argument('--rpt',      required=True, help='run_benchmark.py output for RPT+')
    ap.add_argument('--esp',      required=True, help='run_benchmark.py output for ESP')
    ap.add_argument('--out',      required=True, help='Output file: one matching filename per line')
    args = ap.parse_args()

    # Parse succeeded sets from existing benchmark results
    vanilla_ok = parse_succeeded(args.vanilla)
    rpt_ok     = parse_succeeded(args.rpt)
    esp_ok     = parse_succeeded(args.esp)

    all_ok = vanilla_ok & rpt_ok & esp_ok

    print(f'Succeeded in vanilla:       {len(vanilla_ok)}')
    print(f'Succeeded in rpt+:          {len(rpt_ok)}')
    print(f'Succeeded in esp:           {len(esp_ok)}')
    print(f'Succeeded in all three:     {len(all_ok)}')

    # Apply JOIN regex filter on queries that succeeded in all three
    all_files = sorted(f for f in os.listdir(args.queries) if f.endswith('.sql'))
    matches = []

    for fname in all_files:
        if fname not in all_ok:
            continue
        path = os.path.join(args.queries, fname)
        with open(path) as f:
            sql = f.read()
        if PATTERNS.search(sql):
            matches.append(fname)

    print(f'After JOIN type filter:     {len(matches)}')

    with open(args.out, 'w') as f:
        for fname in matches:
            f.write(fname + '\n')
    print(f'Saved to: {args.out}')


if __name__ == '__main__':
    main()
