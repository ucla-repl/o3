#!/usr/bin/env bash
# Algorithm-level ground truth on a row-scaled small instance: build the size's
# database with FEWER rows per table (so the join result is small enough for DuckDB
# to actually enumerate), then require three independent answers to agree:
#   A. yannakakis_count (C++, --tree-from-query)
#   B. DuckDB executing query.sql directly
#   C. verify_count.py (Python)
#
# usage: ground_truth_small.sh <size_id> <rows_per_table> [duckdb_bin]
#   e.g. ./ground_truth_small.sh n010_00 300
#        ./ground_truth_small.sh n020_00 100
# Full-size rows (1000/table) are infeasible for B: even n010_00 joins to ~3e11 rows.
set -eu

SIZE=${1:?usage: $0 <size_id e.g. n010_00> <rows_per_table> [duckdb_bin]}
ROWS=${2:?usage: $0 <size_id e.g. n010_00> <rows_per_table> [duckdb_bin]}
HERE=$(cd "$(dirname "$0")" && pwd)
BIN=${3:-$HERE/../../esp/duckdb/build/release/duckdb}
SQLDIR="$HERE/../generated_sql/$SIZE"

[ -f "$SQLDIR/setup.sql" ] || { echo "no such size: $SQLDIR" >&2; exit 1; }
[ -x "$HERE/yannakakis_count" ] || {
  echo "compile first: clang++ -O2 -std=c++17 -o yannakakis_count yannakakis_count.cpp" >&2
  exit 1
}

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

sed "s/range(1, 1001)/range(1, $((ROWS + 1)))/" "$SQLDIR/setup.sql" >"$WORK/setup_small.sql"
NTAB=$(grep -c 'CREATE OR REPLACE TABLE' "$WORK/setup_small.sql")
echo "Building $SIZE with $ROWS rows/table ($NTAB tables) ..."
"$BIN" "$WORK/gt.duckdb" <"$WORK/setup_small.sql" >/dev/null
"$HERE/export_csvs.sh" -b "$BIN" -d "$WORK/gt.duckdb" -o "$WORK/csv" -n "$NTAB" >/dev/null

A=$("$HERE/yannakakis_count" "$SQLDIR/query.sql" --tree-from-query "$WORK/csv" | grep '^COUNT=')
B="COUNT=$("$BIN" -readonly -noheader -csv "$WORK/gt.duckdb" <"$SQLDIR/query.sql" | tr -d '[:space:]')"
C=$(python3 "$HERE/verify_count.py" "$SQLDIR/query.sql" --tree-from-query "$WORK/csv" | grep '^COUNT=')

echo "  cpp    $A"
echo "  duckdb $B"
echo "  python $C"
if [ "$A" != "$B" ] || [ "$A" != "$C" ]; then
  echo "MISMATCH on $SIZE (rows=$ROWS)" >&2
  exit 1
fi
VAL=${A#COUNT=}
if [ "$VAL" = "0" ]; then
  echo "WARNING: count is 0 — a 0==0 match is weak; rerun with more rows/table."
fi
echo "OK: $SIZE rows=$ROWS count=$VAL (three independent methods agree)"
