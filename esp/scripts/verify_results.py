#!/usr/bin/env python3
"""
Verify that bench-esp, bench-orig, and Python DuckDB produce identical results
for all JOB (IMDB) and TPC-H SF1 queries.

Usage:
    python3 scripts/verify_results.py [--bench JOB|TPCH] [--query 01a]

Both benchmarks share on-disk databases so data is loaded only once.
IMDB:  imdb.duckdb          (created here if missing)
TPC-H: duckdb_benchmark_data/tpch_sf1.duckdb  (already exists)
"""

import argparse
import csv
import io
import subprocess
import sys
from pathlib import Path

import duckdb

# ---------------------------------------------------------------------------
# Paths
# ---------------------------------------------------------------------------
ROOT       = Path(__file__).parent.parent
BENCH_ESP  = ROOT / "build/bench-esp/duckdb"
BENCH_ORIG = ROOT / "build/bench-orig/duckdb"
IMDB_DB    = ROOT / "imdb.duckdb"
TPCH_DB    = ROOT / "duckdb_benchmark_data/tpch_sf1.duckdb"
IMDB_LOAD  = ROOT / "benchmark/imdb/init/load.sql"
JOB_QUERIES  = sorted((ROOT / "benchmark/imdb_plan_cost/queries").glob("*.sql"))
TPCH_QUERIES = sorted((ROOT / "extension/tpch/dbgen/queries").glob("q*.sql"))

ENGINES = {
    "esp":    BENCH_ESP,
    "orig":   BENCH_ORIG,
}

# ---------------------------------------------------------------------------
# Database setup
# ---------------------------------------------------------------------------

def ensure_imdb_db():
    if IMDB_DB.exists():
        return
    print("Creating imdb.duckdb (downloading parquets from GitHub)...")
    load_sql = IMDB_LOAD.read_text()
    con = duckdb.connect(str(IMDB_DB))
    con.execute("INSTALL httpfs; LOAD httpfs")
    con.execute(load_sql)
    con.close()
    print(f"Created {IMDB_DB}")

# ---------------------------------------------------------------------------
# Query runners
# ---------------------------------------------------------------------------

def run_cli(binary: Path, db: Path, sql: str, timeout: int = 300) -> list[tuple]:
    """Run sql against db via CLI binary, return rows as tuples of strings."""
    result = subprocess.run(
        [str(binary), str(db), "-csv", "-noheader", "-c", sql],
        capture_output=True, text=True, timeout=timeout,
    )
    if result.returncode != 0:
        raise RuntimeError(result.stderr.strip() or result.stdout.strip())
    rows = list(csv.reader(io.StringIO(result.stdout.strip())))
    return [tuple(r) for r in rows if r]


def run_python(db: Path, sql: str) -> list[tuple]:
    """Run sql via Python DuckDB (opens read-only, closes immediately)."""
    con = duckdb.connect(str(db), read_only=True)
    try:
        rows = con.execute(sql).fetchall()
    finally:
        con.close()
    return [tuple(str(v) for v in row) for row in rows]


def normalize(rows: list[tuple]) -> list[tuple]:
    """Sort rows for order-independent comparison."""
    return sorted(rows)

# ---------------------------------------------------------------------------
# Comparison
# ---------------------------------------------------------------------------

def compare_query(name: str, db: Path, sql: str):
    results = {}
    errors  = {}

    # Run each engine sequentially to avoid file lock conflicts
    for eng, binary in ENGINES.items():
        try:
            results[eng] = normalize(run_cli(binary, db, sql))
        except Exception as e:
            errors[eng] = str(e)

    try:
        results["python"] = [tuple(s.replace('None', 'NULL') for s in t) for t in normalize(run_python(db, sql))]
    except Exception as e:
        errors["python"] = str(e)

    if errors:
        for eng, msg in errors.items():
            print(f"  FAIL [{name}] {eng}: {msg[:120]}")
        return False

    ref_eng  = "python"
    ref_rows = results[ref_eng]
    all_ok   = True

    for eng, rows in results.items():
        if eng == ref_eng:
            continue
        if rows == ref_rows:
            continue
        all_ok = False
        # Find first differing row
        for i, (r, g) in enumerate(zip(ref_rows, rows)):
            if r != g:
                print(f"  MISMATCH [{name}] python vs {eng} at row {i}:")
                print(f"    python: {r}")
                print(f"    {eng}:  {g}")
                break
        else:
            print(f"  MISMATCH [{name}] python vs {eng}: row counts {len(ref_rows)} vs {len(rows)}")

    return all_ok


def run_suite(label: str, db: Path, queries: list[Path], filter_query: str | None):
    passed = failed = 0
    for qfile in queries:
        name = qfile.stem
        if filter_query and name != filter_query:
            continue
        sql = qfile.read_text().strip()
        ok  = compare_query(name, db, sql)
        if ok:
            print(f"  OK  [{label}] {name}")
            passed += 1
        else:
            failed += 1
    return passed, failed

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bench",  choices=["JOB", "TPCH", "ALL"], default="ALL")
    parser.add_argument("--query",  help="Run only this query (e.g. 01a or q07)")
    args = parser.parse_args()

    total_pass = total_fail = 0

    if args.bench in ("JOB", "ALL"):
        ensure_imdb_db()
        print(f"\n=== JOB (IMDB) — {len(JOB_QUERIES)} queries ===")
        p, f = run_suite("JOB", IMDB_DB, JOB_QUERIES, args.query)
        total_pass += p; total_fail += f

    if args.bench in ("TPCH", "ALL"):
        print(f"\n=== TPC-H SF1 — {len(TPCH_QUERIES)} queries ===")
        p, f = run_suite("TPCH", TPCH_DB, TPCH_QUERIES, args.query)
        total_pass += p; total_fail += f

    print(f"\n{'='*50}")
    print(f"Results: {total_pass} passed, {total_fail} failed")
    sys.exit(0 if total_fail == 0 else 1)


if __name__ == "__main__":
    main()
