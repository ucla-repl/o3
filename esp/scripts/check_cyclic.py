#!/usr/bin/env python3
"""
Check how many SQLStorm queries are alpha-cyclic using QueryGraph.is_alpha_acyclic().

Depends on a Python `QueryGraph` prototype (`src/queryGraph.py`) that is not part of
this artifact. Must be run from the directory that contains that `src/` package so that
the import below resolves:

    cd path/to/query_graph_prototype
    python3 path/to/scripts/check_cyclic.py \
        --queries path/to/sqlstorm_data/valid_duckdb_queries \
        --out     path/to/results/cyclic_queries.txt
"""

import argparse
import os
import sys

# src/ lives in the cwd; insert it so the import resolves
# regardless of where this script file lives.
sys.path.insert(0, os.getcwd())

from src.queryGraph import QueryGraph


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--queries', required=True,
                    help='Directory containing .sql query files')
    ap.add_argument('--out', default='cyclic_queries.txt',
                    help='Output file listing cyclic query filenames (default: cyclic_queries.txt)')
    args = ap.parse_args()

    sql_files = sorted(
        f for f in os.listdir(args.queries) if f.endswith('.sql')
    )
    total = len(sql_files)
    print(f'Checking {total} queries in {args.queries}')

    acyclic = []
    cyclic  = []
    errors  = []

    for i, fname in enumerate(sql_files, 1):
        if i % 500 == 0:
            print(f'  {i}/{total} ...', flush=True)

        path = os.path.join(args.queries, fname)
        with open(path) as f:
            sql = f.read()

        try:
            qg = QueryGraph(sql=sql)
            if qg.is_alpha_acyclic():
                acyclic.append(fname)
            else:
                cyclic.append(fname)
        except Exception as e:
            errors.append((fname, str(e)))

    print(f'\nResults:')
    print(f'  Acyclic:       {len(acyclic):>6} / {total}  ({100*len(acyclic)/total:.1f}%)')
    print(f'  Cyclic:        {len(cyclic):>6} / {total}  ({100*len(cyclic)/total:.1f}%)')
    print(f'  Parse errors:  {len(errors):>6} / {total}  ({100*len(errors)/total:.1f}%)')

    with open(args.out, 'w') as f:
        f.write(f'# Cyclic queries ({len(cyclic)} of {total})\n')
        for fname in cyclic:
            f.write(fname + '\n')
    print(f'\nCyclic list saved to: {args.out}')

    errors_out = args.out.replace('.txt', '_errors.txt')
    if errors:
        with open(errors_out, 'w') as f:
            f.write(f'# Parse errors ({len(errors)} of {total})\n')
            for fname, msg in errors:
                f.write(f'{fname}: {msg}\n')
        print(f'Error list saved to:  {errors_out}')


if __name__ == '__main__':
    main()
