#!/usr/bin/env python3
"""
Load a one-load setup_SS.sql (n=5000 schema for seed SS) into a single DuckDB
database file. Runs CREATE TABLE statements in batches and prints progress.

Usage (from large_queries_up_to_1k/):
    python3 one_load/load_db.py \
        --shell  ../rpt+/build/release/duckdb \
        --seed   0 \
        [--db generated_databases/n5000_00.duckdb] [--force]

    --shell   path to DuckDB binary to use for loading
    --seed    query seed; selects setup_SS.sql and the default DB name (default: 0)
    --db      output database path (default: generated_databases/n5000_SS.duckdb)
    --force   overwrite existing database
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT  = os.path.dirname(SCRIPT_DIR)
BATCH_SIZE = 250   # tables per DuckDB invocation


def split_statements(path):
    """Return [setseed_stmt, table_stmt1, table_stmt2, ...]."""
    text = open(path).read()
    # Split on CREATE OR REPLACE TABLE boundaries
    parts = re.split(r'(?=CREATE OR REPLACE TABLE)', text)
    statements = []
    for p in parts:
        p = p.strip()
        if p:
            statements.append(p)
    return statements


def run_batch(shell, db_path, stmts):
    """Write stmts to a temp file and run with DuckDB CLI."""
    with tempfile.NamedTemporaryFile(mode='w', suffix='.sql', delete=False) as f:
        f.write('\n'.join(stmts))
        tmp = f.name
    try:
        res = subprocess.run(
            [shell, db_path, '-f', tmp],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE
        )
        stderr = res.stderr.decode('utf-8', errors='replace').strip()
        if res.returncode != 0 or ('Error' in stderr and 'Warning' not in stderr):
            print(f'\nError in batch:\n{stderr}', file=sys.stderr)
            sys.exit(1)
    finally:
        os.unlink(tmp)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--shell',  required=True, help='DuckDB binary path')
    ap.add_argument('--seed',   type=int, default=0,
                    help='Query seed; selects setup_SS.sql and the default DB name (default: 0)')
    ap.add_argument('--db',     default=None,
                    help='Output .duckdb path (default: generated_databases/n5000_SS.duckdb)')
    ap.add_argument('--force',  action='store_true', help='Overwrite existing database')
    args = ap.parse_args()

    setup_sql = os.path.join(SCRIPT_DIR, f'setup_{args.seed:02d}.sql')
    if not os.path.exists(setup_sql):
        sys.exit(f'Setup SQL not found: {setup_sql}\n'
                 f'Run: python3 one_load/generate_one_load.py --seed {args.seed}')

    db = args.db or os.path.join(REPO_ROOT, 'generated_databases',
                                 f'n5000_{args.seed:02d}.duckdb')

    if os.path.exists(db) and not args.force:
        print(f'Database already exists: {db}')
        print('Use --force to overwrite.')
        sys.exit(0)

    if os.path.exists(db):
        os.remove(db)
        wal = db + '.wal'
        if os.path.exists(wal):
            os.remove(wal)

    # generated_databases/ is gitignored, so it does not exist on a fresh checkout.
    os.makedirs(os.path.dirname(os.path.abspath(db)), exist_ok=True)

    print(f'Loading n=5000 seed-{args.seed} database into {db}')

    stmts = split_statements(setup_sql)
    # First statement is setseed, rest are CREATE TABLE
    setseed = stmts[0]
    tables  = stmts[1:]
    total   = len(tables)
    print(f'Total tables: {total}  (batch size: {BATCH_SIZE})')

    # First batch includes setseed
    loaded = 0
    while loaded < total:
        batch = tables[loaded:loaded + BATCH_SIZE]
        prefix = [setseed] if loaded == 0 else []
        run_batch(args.shell, db, prefix + batch)
        loaded += len(batch)
        pct = 100 * loaded / total
        print(f'  {loaded:>5}/{total}  ({pct:.0f}%)', flush=True)

    size_mb = os.path.getsize(db) / 1024 / 1024
    print(f'\nDone. Database: {db} ({size_mb:.1f} MB)')


if __name__ == '__main__':
    main()
