#!/usr/bin/env python3
"""
Compare the output of a single SQLstorm query across three systems:
  - bench-esp  (./build/bench-esp/duckdb)
  - bench-orig (./build/bench-orig/duckdb)
  - release    (~/duckdb/build/release/duckdb)

Usage (run from the root of the DuckDB tree, i.e. esp/duckdb after ./setup.sh):
    python3 scripts/correctness_check_1query.py <query_id> [dataset]

Examples:
    python scripts/correctness_check_1query.py 1014
    python scripts/correctness_check_1query.py 1014 stackoverflow
    python scripts/correctness_check_1query.py 1014 tpch
"""

import subprocess, sys
from pathlib import Path

# ---------------------------------------------------------------------------
# Config
# ---------------------------------------------------------------------------
REPO        = Path(__file__).parent.parent
BIN_ESP     = REPO / "build/bench-esp/duckdb"
BIN_ORIG    = REPO / "build/bench-orig/duckdb"
BIN_RELEASE = Path.home() / "duckdb/build/release/duckdb"

SQLSTORM = Path.home() / "sqlstorm"

DB_FOR_DATASET = {
    "stackoverflow": REPO / "stackoverflow.duckdb",
    "tpch":          REPO / "duckdb_benchmark_data/tpch_sf1.duckdb",
    "job":           REPO / "imdb.duckdb",
    "tpcds":         REPO / "tpcds.duckdb",
}

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

def find_query(query_id: str, dataset: str | None) -> tuple[Path, str]:
    """Return (sql_file, dataset_name). Searches v1.0 first, then v0.0."""
    candidates = []
    for version in ("v1.0", "v0.0"):
        datasets = [dataset] if dataset else ["stackoverflow", "tpch", "job", "tpcds"]
        for ds in datasets:
            p = SQLSTORM / version / ds / "queries" / f"{query_id}.sql"
            if p.exists():
                candidates.append((p, ds))
    if not candidates:
        sys.exit(f"ERROR: query {query_id!r} not found in {SQLSTORM}. "
                 f"Searched datasets: {dataset or 'all'}")
    if len(candidates) > 1:
        print(f"WARNING: found query {query_id} in multiple datasets, using first match.")
        for p, ds in candidates:
            print(f"  {p}")
    return candidates[0]


def run_cli(binary: Path, db: Path, sql: str, label: str) -> str | None:
    r = subprocess.run(
        [str(binary), str(db), "-csv", "-c", sql],
        capture_output=True, text=True, timeout=120,
    )
    if r.returncode != 0:
        print(f"[{label}] ERROR:\n{r.stderr.strip()}")
        return None
    return r.stdout

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)

    query_id = sys.argv[1]
    dataset_hint = sys.argv[2] if len(sys.argv) > 2 else None

    sql_file, dataset = find_query(query_id, dataset_hint)
    db = DB_FOR_DATASET.get(dataset)
    if db is None:
        sys.exit(f"ERROR: no DB configured for dataset '{dataset}'")
    if not db.exists():
        sys.exit(f"ERROR: database not found: {db}\nLoad it first.")

    sql = sql_file.read_text()
    print(f"Query : {query_id}  ({sql_file.relative_to(SQLSTORM)})")
    print(f"DB    : {db}")
    print()

    out_esp     = run_cli(BIN_ESP,     db, sql, "bench-esp")
    out_orig    = run_cli(BIN_ORIG,    db, sql, "bench-orig")
    out_release = run_cli(BIN_RELEASE, db, sql, "release")

    print("=== bench-esp ===")
    print(out_esp or "(no output)")
    print("=== bench-orig ===")
    print(out_orig or "(no output)")
    print("=== release ===")
    print(out_release or "(no output)")

    print("=== Comparison ===")
    results = {"bench-esp": out_esp, "bench-orig": out_orig, "release": out_release}
    failed = [k for k, v in results.items() if v is None]
    if failed:
        print(f"SKIPPED (errors): {failed}")

    ref_label, ref = next(((k, v) for k, v in results.items() if v is not None), (None, None))
    if ref is None:
        print("All three failed — nothing to compare.")
        sys.exit(1)

    all_match = True
    for label, out in results.items():
        if label == ref_label or out is None:
            continue
        match = ref == out
        status = "MATCH" if match else "MISMATCH"
        print(f"  {ref_label} vs {label}: {status}")
        if not match:
            all_match = False

    if all_match and len(failed) == 0:
        print("All three match.")
    elif not all_match:
        sys.exit(1)


if __name__ == "__main__":
    main()
