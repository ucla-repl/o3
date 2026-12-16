#!/usr/bin/env bash
# Export tables r0..r(N-1) to per-table CSVs (with header) from a DuckDB database,
# or from a database freshly built out of a setup.sql.
#
# usage: export_csvs.sh -b DUCKDB_BIN (-d DB_FILE | -s SETUP_SQL) -o OUT_DIR -n NUM_TABLES
#
# examples (from processing_n1000_00/):
#   # the data the benchmarks actually query (recommended; opens the DB read-only):
#   ./export_csvs.sh -b ../../esp/duckdb/build/release/duckdb \
#       -d ../generated_databases/n5000_00.duckdb -o data -n 1000
#   # a fresh build from the per-size setup file (data will differ; see README;
#   # generated_sql/ is not stored -- create it first with graphgen/generate_all.sh
#   # and sql_synthesis/gen_all_sql.py):
#   ./export_csvs.sh -b ../../esp/duckdb/build/release/duckdb \
#       -s ../generated_sql/n1000_00/setup.sql -o data_fresh -n 1000
set -eu

BIN= DB= SETUP= OUT= N=
while getopts "b:d:s:o:n:" opt; do
  case $opt in
    b) BIN=$OPTARG ;;
    d) DB=$OPTARG ;;
    s) SETUP=$OPTARG ;;
    o) OUT=$OPTARG ;;
    n) N=$OPTARG ;;
    *) exit 1 ;;
  esac
done
if [ -z "$BIN" ] || [ -z "$OUT" ] || [ -z "$N" ] || { [ -z "$DB" ] && [ -z "$SETUP" ]; }; then
  echo "usage: $0 -b DUCKDB_BIN (-d DB_FILE | -s SETUP_SQL) -o OUT_DIR -n NUM_TABLES" >&2
  exit 1
fi

mkdir -p "$OUT"
ABS_OUT=$(cd "$OUT" && pwd)

copy_stmts() {
  i=0
  while [ "$i" -lt "$N" ]; do
    echo "COPY r$i TO '$ABS_OUT/r$i.csv' (FORMAT CSV, HEADER);"
    i=$((i + 1))
  done
}

if [ -n "$SETUP" ]; then
  DB="$ABS_OUT/build.duckdb"
  rm -f "$DB" "$DB.wal"
  echo "Building $DB from $SETUP ..."
  "$BIN" "$DB" <"$SETUP" >/dev/null
  echo "Exporting $N tables to $ABS_OUT/ ..."
  copy_stmts | "$BIN" "$DB" >/dev/null
else
  echo "Exporting $N tables from $DB (read-only) to $ABS_OUT/ ..."
  copy_stmts | "$BIN" -readonly "$DB" >/dev/null
fi

FILES=$(ls "$ABS_OUT"/r*.csv | wc -l | tr -d ' ')
LINES=$(wc -l <"$ABS_OUT/r0.csv" | tr -d ' ')
echo "Done: $FILES csv files in $ABS_OUT; r0.csv has $LINES lines (rows + header)."
