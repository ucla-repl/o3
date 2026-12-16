#!/usr/bin/env python3
"""
split_sqlstorm_by_success.py

Compare the three SQLStorm benchmark result files (vanilla DuckDB, RPT+, ESP)
and split the valid query set into two directories:

    succeed_all_three/   queries that succeeded on ALL three systems
    fail_at_least_one/   queries that timed out or errored on >= 1 system

A query "succeeds" on a system if the benchmark recorded a timing for it
(a "Timings for <q>:" line). "SKIP:" lines (and any query never reported) count
as a failure on that system.

Both output directories are created alongside the valid-queries directory by
default, holding copies of the .sql files. A membership matrix is also written
(sqlstorm_success_matrix.csv) with one row per valid query.

Usage (from the repo root):
    python3 scripts/split_sqlstorm_by_success.py \
        --valid-dir sqlstorm_data/valid_duckdb_queries \
        --vanilla   results/sqlstorm_vanilla_new.txt \
        --rpt       results/sqlstorm_rpt_new.txt \
        --esp       results/sqlstorm_esp_new.txt

All paths have the defaults shown above, so it can be run with no arguments.
"""

import argparse
import csv
import os
import re
import shutil
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT  = os.path.dirname(SCRIPT_DIR)

TIMING_RE = re.compile(r'^Timings for (\S+\.sql):')
SKIP_RE   = re.compile(r'^SKIP:\s*(\S+\.sql):')


def parse_result_file(path):
    """Return (succeeded, skipped) sets of query filenames from a result file."""
    succeeded, skipped = set(), set()
    with open(path) as f:
        for line in f:
            m = TIMING_RE.match(line)
            if m:
                succeeded.add(m.group(1))
                continue
            m = SKIP_RE.match(line)
            if m:
                skipped.add(m.group(1))
    return succeeded, skipped


def copy_into(queries, valid_dir, out_dir):
    """Fresh-create out_dir and copy each query's .sql file from valid_dir."""
    if os.path.exists(out_dir):
        shutil.rmtree(out_dir)
    os.makedirs(out_dir)
    missing = 0
    for q in sorted(queries):
        src = os.path.join(valid_dir, q)
        if os.path.exists(src):
            shutil.copy2(src, os.path.join(out_dir, q))
        else:
            missing += 1
    return missing


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument('--valid-dir',
                    default=os.path.join(REPO_ROOT, 'sqlstorm_data', 'valid_duckdb_queries'),
                    help='Directory of the valid DuckDB queries (the universe)')
    ap.add_argument('--vanilla', default=os.path.join(REPO_ROOT, 'results', 'sqlstorm_vanilla_new.txt'))
    ap.add_argument('--rpt',     default=os.path.join(REPO_ROOT, 'results', 'sqlstorm_rpt_new.txt'))
    ap.add_argument('--esp',     default=os.path.join(REPO_ROOT, 'results', 'sqlstorm_esp_new.txt'))
    ap.add_argument('--succeed-name', default='succeed_all_three',
                    help='Output dir name for queries passing on all three systems')
    ap.add_argument('--fail-name', default='fail_at_least_one',
                    help='Output dir name for queries failing on >= 1 system')
    ap.add_argument('--matrix', default=None,
                    help='Membership CSV path (default: <valid-dir>/../sqlstorm_success_matrix.csv)')
    args = ap.parse_args()

    # Universe = the valid query files actually present on disk.
    if not os.path.isdir(args.valid_dir):
        sys.exit(f'Valid-queries dir not found: {args.valid_dir}')
    universe = {f for f in os.listdir(args.valid_dir) if f.endswith('.sql')}
    if not universe:
        sys.exit(f'No .sql files in {args.valid_dir}')

    systems = {'vanilla': args.vanilla, 'rpt': args.rpt, 'esp': args.esp}
    succeeded = {}
    for name, path in systems.items():
        if not os.path.isfile(path):
            sys.exit(f'Result file not found for {name}: {path}')
        succ, skip = parse_result_file(path)
        succeeded[name] = succ
        processed = len(succ) + len(skip)
        warn = '  <-- fewer than the valid set; run may be INCOMPLETE' \
               if processed < len(universe) else ''
        print(f'{name:8s}: {len(succ):6d} succeeded, {len(skip):6d} skipped, '
              f'{processed:6d}/{len(universe)} processed{warn}')

    # Restrict to the universe so stray entries can't leak in.
    v = succeeded['vanilla'] & universe
    r = succeeded['rpt']     & universe
    j = succeeded['esp']     & universe
    all_three = v & r & j
    fail_any  = universe - all_three

    print()
    print(f'valid queries       : {len(universe)}')
    print(f'succeed on all three: {len(all_three)}')
    print(f'fail on >= 1 system : {len(fail_any)}')

    # Write the two directories.
    out_root     = os.path.dirname(os.path.abspath(args.valid_dir))
    succeed_dir  = os.path.join(out_root, args.succeed_name)
    fail_dir     = os.path.join(out_root, args.fail_name)
    m1 = copy_into(all_three, args.valid_dir, succeed_dir)
    m2 = copy_into(fail_any,  args.valid_dir, fail_dir)
    print()
    print(f'wrote {len(all_three) - m1:6d} files -> {succeed_dir}')
    print(f'wrote {len(fail_any) - m2:6d} files -> {fail_dir}')
    if m1 or m2:
        print(f'WARNING: {m1 + m2} query file(s) referenced but missing from {args.valid_dir}')

    # Membership matrix.
    matrix_path = args.matrix or os.path.join(out_root, 'sqlstorm_success_matrix.csv')
    with open(matrix_path, 'w', newline='') as f:
        w = csv.writer(f)
        w.writerow(['query', 'vanilla', 'rpt', 'esp', 'all_three'])
        for q in sorted(universe):
            iv, ir, ij = int(q in v), int(q in r), int(q in j)
            w.writerow([q, iv, ir, ij, int(q in all_three)])
    print(f'wrote membership matrix -> {matrix_path}')


if __name__ == '__main__':
    main()
