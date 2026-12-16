#!/usr/bin/env python3
"""
Check correctness of three DuckDB binaries against a filtered list of SQLStorm queries.

Runs all three binaries on each query, compares results in memory, and only writes
mismatches to disk. Output file stays small regardless of query count.

Usage:
    python3 scripts/run_correctness.py \
        --vanilla  /path/to/vanilla/duckdb \
        --rpt      /path/to/rpt_plus/duckdb \
        --esp      /path/to/esp/duckdb \
        --database sqlstorm_data/stackoverflow.duckdb \
        --queries  sqlstorm_data/valid_duckdb_queries \
        --filter   results/outer_join_queries.txt \
        --out      results/correctness_mismatches.txt \
        --timeout  10
"""

import argparse
import os
import subprocess


def run_query(shell, database, sql_path, timeout):
    """Return sorted output rows, or an error string."""
    cmd = [shell, database, '-csv', '-noheader', '-c', f'.read {sql_path}']
    try:
        res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                             timeout=timeout)
    except subprocess.TimeoutExpired:
        return 'TIMEOUT'

    stderr = res.stderr.decode('utf-8', errors='replace').strip()
    stdout = res.stdout.decode('utf-8', errors='replace').strip()

    if res.returncode != 0 or 'Error' in stderr:
        return f'ERROR: {stderr[:200]}'

    return sorted(line for line in stdout.splitlines() if line.strip())


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--vanilla',  required=True, help='Vanilla DuckDB binary')
    ap.add_argument('--rpt',      required=True, help='RPT+ binary')
    ap.add_argument('--esp',      required=True, help='ESP binary')
    ap.add_argument('--database', required=True, help='Path to .duckdb database file')
    ap.add_argument('--queries',  required=True, help='Directory of .sql query files')
    ap.add_argument('--filter',   required=True, help='Filtered query list from filter_join_queries.py')
    ap.add_argument('--out',      required=True, help='Output file for mismatches only')
    ap.add_argument('--timeout',  type=float, default=10.0)
    args = ap.parse_args()

    binaries = {
        'vanilla': args.vanilla,
        'rpt+':    args.rpt,
        'esp':     args.esp,
    }

    with open(args.filter) as f:
        query_files = [l.strip() for l in f if l.strip() and not l.startswith('#')]

    total      = len(query_files)
    n_match    = 0
    n_mismatch = 0
    n_all_err  = 0
    n_partial  = 0

    print(f'Checking {total} queries across 3 binaries ...')

    with open(args.out, 'w') as out:
        out.write('# Mismatches: queries where successful binaries returned different results\n\n')

        for i, fname in enumerate(query_files, 1):
            if i % 500 == 0:
                print(f'  {i}/{total}  match={n_match} mismatch={n_mismatch} '
                      f'all_err={n_all_err} partial={n_partial}', flush=True)

            sql_path = os.path.join(args.queries, fname)
            results  = {name: run_query(shell, args.database, sql_path, args.timeout)
                        for name, shell in binaries.items()}

            # Separate successes (list) from failures (string)
            successes = {k: v for k, v in results.items() if isinstance(v, list)}
            failures  = {k: v for k, v in results.items() if isinstance(v, str)}

            if len(successes) == 0:
                n_all_err += 1
                print(f'[{i:>6}/{total}] {fname}: ALL_ERROR  '
                      f'({", ".join(f"{k}={v}" for k,v in failures.items())})', flush=True)
                continue

            if len(successes) == 1:
                n_partial += 1
                only = list(successes.keys())[0]
                errs = ", ".join(f"{k}={v}" for k, v in failures.items())
                print(f'[{i:>6}/{total}] {fname}: PARTIAL  ({only} ok; {errs})', flush=True)
                continue

            # Compare all successful results against each other
            unique = set(tuple(v) for v in successes.values())
            if len(unique) == 1:
                n_match += 1
                # Show which binaries matched (and any that errored)
                matched = "+".join(successes.keys())
                err_note = f"  [{', '.join(f'{k}={v}' for k,v in failures.items())}]" if failures else ""
                print(f'[{i:>6}/{total}] {fname}: MATCH  ({matched}){err_note}', flush=True)
            else:
                n_mismatch += 1
                # Show which pairs agreed
                groups = {}
                for k, v in successes.items():
                    key = tuple(v)
                    groups.setdefault(key, []).append(k)
                group_str = " | ".join("+".join(g) for g in groups.values())
                print(f'[{i:>6}/{total}] {fname}: MISMATCH  groups: [{group_str}]', flush=True)
                out.write(f'=== {fname} ===\n')
                for name, res in results.items():
                    if isinstance(res, list):
                        out.write(f'  [{name}] {len(res)} rows:\n')
                        for row in res:
                            out.write(f'    {row}\n')
                    else:
                        out.write(f'  [{name}] {res}\n')
                out.write('\n')
                out.flush()

    print(f'\nDone.')
    print(f'  Match (all agree):        {n_match}')
    print(f'  Mismatch:                 {n_mismatch}')
    print(f'  All errored/timed out:    {n_all_err}')
    print(f'  Only 1 binary succeeded:  {n_partial}')
    print(f'  Total:                    {total}')
    print(f'  Mismatches saved to: {args.out}')


if __name__ == '__main__':
    main()
