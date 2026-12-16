#!/usr/bin/env python3
"""
Generate rewritten seed-0 queries (n=10..5000) that all reference tables from
the n=5000 seed-0 database, so only one DB load is needed.

Each query table is matched to the next available n=5000 table with the same
column count. Column references are rewritten by position (attr_idx 0, 1, 2...)
so r_i.a{domain} becomes the corresponding column of the assigned n=5000 table.

Output layout:
    one_load/
        setup.sql              <- n=5000 seed-0 setup (one-time DB load)
        n010_00/query.sql
        n020_00/query.sql
        ...
        n5000_00/query.sql

Usage (run from large_queries_up_to_1k/):
    python3 one_load/generate_one_load.py
"""

import argparse
import json
import os
import re
from collections import defaultdict

SCRIPT_DIR  = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT   = os.path.dirname(SCRIPT_DIR)
JSON_DIR    = os.path.join(REPO_ROOT, 'generated_queries_json')
SQL_DIR     = os.path.join(REPO_ROOT, 'generated_sql')
OUT_DIR     = SCRIPT_DIR
ROW_COUNT   = 1000

SIZES = [10, 20, 30, 40, 50, 60, 70, 80, 90, 100,
         200, 300, 400, 500, 600, 700, 800, 900,
         1000, 2000, 3000, 4000, 5000]


def load_json(size, seed=0):
    path = os.path.join(JSON_DIR, f'fk-tree-{size:04d}-{seed:02d}.json')
    return json.load(open(path))


def build_attr_map(data):
    """Return {table_name: [(col_name, domain), ...]} in attribute order."""
    attr_map = {}
    for r in data['relations']:
        domains = r['attribute_domains']
        seen = {}
        cols = []
        for d in domains:
            if domains.count(d) > 1:
                idx = seen.get(d, 0)
                cols.append((f'a{d}_{idx}', d))
                seen[d] = idx + 1
            else:
                cols.append((f'a{d}', d))
        attr_map[r['name']] = cols
    return attr_map


def build_pool(attr_map_5000):
    """Group n=5000 tables by column count. Returns {col_count: [table_name, ...]}."""
    pool = defaultdict(list)
    for tname, cols in attr_map_5000.items():
        pool[len(cols)].append(tname)
    # Sort each bucket so assignment is deterministic
    for k in pool:
        pool[k].sort(key=lambda t: int(t[1:]))  # sort r0 < r1 < ... < r4999
    return pool


def assign_tables(attr_map_query, pool):
    """
    Assign each query table to a n=5000 table with matching column count.
    Returns {query_table: n5000_table} and advances the pool cursors.
    Uses a copy of pool so the original is unchanged.
    """
    cursors = {k: 0 for k in pool}
    assignment = {}
    for tname, cols in attr_map_query.items():
        ncols = len(cols)
        if ncols not in pool or cursors[ncols] >= len(pool[ncols]):
            raise ValueError(f'No available n=5000 table with {ncols} columns for {tname}')
        assignment[tname] = pool[ncols][cursors[ncols]]
        cursors[ncols] += 1
    return assignment


def rewrite_query(query_sql, attr_map_query, attr_map_5000, assignment):
    """
    Rewrite query_sql replacing:
      - r_i.a{domain}  →  mapped_table.mapped_col  (column by position)
      - r_i             →  mapped_table             (in FROM/JOIN clauses)
    """
    sql = query_sql

    # Build full replacement map for table.col references (longest first to avoid partial matches)
    col_replacements = {}
    for qtable, qcols in attr_map_query.items():
        mapped_table = assignment[qtable]
        mapped_cols  = attr_map_5000[mapped_table]
        for idx, (qcol, _) in enumerate(qcols):
            mcol = mapped_cols[idx][0]
            col_replacements[f'{qtable}.{qcol}'] = f'{mapped_table}.{mcol}'

    # Replace table.col first (order by length desc to avoid partial replacements)
    for old, new in sorted(col_replacements.items(), key=lambda x: -len(x[0])):
        sql = sql.replace(old, new)

    # Replace standalone table names in FROM/JOIN (word-boundary safe)
    # Sort by table number desc so r10 is replaced before r1
    for qtable, mapped_table in sorted(assignment.items(),
                                       key=lambda x: -int(x[0][1:])):
        sql = re.sub(rf'\b{re.escape(qtable)}\b', mapped_table, sql)

    return sql


def gen_setup_sql(attr_map_5000):
    """Generate the n=5000 setup.sql (all 5000 tables, 1000 rows each)."""
    lines = ['-- One-time setup: all tables for n=5000 seed 0\n',
             'SELECT setseed(0.42);\n']
    for tname in sorted(attr_map_5000.keys(), key=lambda t: int(t[1:])):
        cols = attr_map_5000[tname]
        col_exprs = ',\n  '.join(
            f'(1 + (random() * {d - 1})::BIGINT)::INTEGER AS {cname}'
            for cname, d in cols
        )
        lines.append(
            f'CREATE OR REPLACE TABLE {tname} AS\n'
            f'SELECT\n  {col_exprs}\n'
            f'FROM range(1, {ROW_COUNT + 1}) t(v);\n'
        )
    return '\n'.join(lines)


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument('--seed', type=int, default=0,
                    help='Query seed: builds the n=5000 seed-S schema and rewrites '
                         'all sizes for that seed (default: 0)')
    args = ap.parse_args()
    seed = args.seed

    print(f'Loading n=5000 seed-{seed} JSON ...')
    data_5000     = load_json(5000, seed)
    attr_map_5000 = build_attr_map(data_5000)
    pool          = build_pool(attr_map_5000)

    print(f'n=5000 table pool: { {k: len(v) for k, v in sorted(pool.items())} }')

    # Write per-seed setup.sql (one-time DB load for this seed)
    setup_path = os.path.join(OUT_DIR, f'setup_{seed:02d}.sql')
    with open(setup_path, 'w') as f:
        f.write(gen_setup_sql(attr_map_5000))
    print(f'Wrote {setup_path}')

    # Process each size
    for size in SIZES:
        json_path = os.path.join(JSON_DIR, f'fk-tree-{size:04d}-{seed:02d}.json')
        sql_path  = os.path.join(SQL_DIR,  f'n{size:03d}_{seed:02d}', 'query.sql')

        if not os.path.exists(json_path):
            print(f'  SKIP n={size}: JSON not found')
            continue
        if not os.path.exists(sql_path):
            print(f'  SKIP n={size}: query.sql not found')
            continue

        data_n      = load_json(size, seed)
        attr_map_n  = build_attr_map(data_n)
        assignment  = assign_tables(attr_map_n, pool)
        query_sql   = open(sql_path).read()
        rewritten   = rewrite_query(query_sql, attr_map_n, attr_map_5000, assignment)

        out_dir = os.path.join(OUT_DIR, f'n{size:03d}_{seed:02d}')
        os.makedirs(out_dir, exist_ok=True)
        out_path = os.path.join(out_dir, 'query.sql')
        with open(out_path, 'w') as f:
            f.write(rewritten)

        print(f'  n={size:>4}: {len(attr_map_n)} tables → wrote {out_path}')

    print('\nDone.')


if __name__ == '__main__':
    main()
