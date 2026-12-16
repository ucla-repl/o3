#!/usr/bin/env python3
"""
gen_all_sql.py
Batch-generate per-size SQL from Neumann & Radke query-graph JSON by running
json_to_sql.py over each JSON. This is pure SQL synthesis -- it does NOT load
any DuckDB database (the one-load pipeline loads a single n=5000 DB separately
via one_load/load_db.py).

For each query JSON it writes:
    generated_sql/n{size}_{instance}/setup.sql   (per-size schema + data)
    generated_sql/n{size}_{instance}/query.sql   (the join query)

The one-load pipeline (one_load/generate_one_load.py) consumes the per-size
query.sql files and the n=5000 JSON, so this step must run before it whenever
the queries are regenerated from scratch.

Usage (from large_queries_up_to_1k/):
    # every JSON in generated_queries_json/ (created by graphgen/generate_all.sh)
    python3 sql_synthesis/gen_all_sql.py

    # specific JSONs
    python3 sql_synthesis/gen_all_sql.py generated_queries_json/fk-tree-0010-00.json
"""

import argparse
import glob
import os
import re
import subprocess
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT  = os.path.dirname(SCRIPT_DIR)            # large_queries_up_to_1k/
JSON_DIR   = os.path.join(REPO_ROOT, 'generated_queries_json')
SQL_ROOT   = os.path.join(REPO_ROOT, 'generated_sql')


def parse_query_name(path):
    """Extract (size_str, instance_str) from a filename like fk-tree-0050-03."""
    name = os.path.basename(path)
    m = re.search(r'fk-tree-(\d+)-(\d+)', name)
    if not m:
        raise ValueError(f'Cannot parse size/instance from filename: {name!r}')
    return m.group(1), m.group(2)


def sql_dir_for(size_str, inst_str):
    """Return the generated_sql/ output dir derived from size/instance strings."""
    tag = f'n{int(size_str):03d}_{inst_str}'
    return os.path.join(SQL_ROOT, tag), tag


def generate_sql(query_json, sql_dir):
    """Run json_to_sql.py to produce setup.sql and query.sql in sql_dir."""
    result = subprocess.run(
        [sys.executable, os.path.join(SCRIPT_DIR, 'json_to_sql.py'),
         query_json, sql_dir],
        capture_output=True, text=True,
    )
    if result.returncode != 0:
        raise RuntimeError(f'json_to_sql.py failed:\n{result.stderr}')
    return result.stdout.strip()


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument('query_jsons', nargs='*', metavar='query.json',
                    help='JSON file(s) to convert (default: all in generated_queries_json/)')
    args = ap.parse_args()

    jsons = args.query_jsons or sorted(glob.glob(os.path.join(JSON_DIR, 'fk-tree-*.json')))
    if not jsons:
        sys.exit(f'No query JSON found in {JSON_DIR}')

    print(f'Queries: {len(jsons)}')
    print()

    errors = []
    for qj in jsons:
        try:
            size_str, inst_str = parse_query_name(qj)
            sql_dir, tag       = sql_dir_for(size_str, inst_str)
            print(f'  {tag}  generating SQL ...', end='', flush=True)
            generate_sql(qj, sql_dir)
            print(' done', flush=True)
        except Exception as e:
            print(f'  ERROR ({os.path.basename(qj)}): {e}')
            errors.append((qj, e))

    print()
    if errors:
        print(f'{len(errors)} error(s).')
        sys.exit(1)
    print(f'Wrote SQL for {len(jsons)} queries under {SQL_ROOT}')


if __name__ == '__main__':
    main()
