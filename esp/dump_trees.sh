#!/usr/bin/env bash
set -e

DUCKDB=./build/debug/duckdb
OUT=./trees
TPCH_OUT="$OUT/tpch"
JOB_OUT="$OUT/JOB"
mkdir -p "$TPCH_OUT" "$JOB_OUT"

# Strip leading "q" and any leading zeros, then prepend "Q".
# q09       -> Q9
# 01a / 10c -> Q1a / Q10c
to_label() {
    local n=${1#q}
    n=$(echo "$n" | sed 's/^0*//')
    echo "Q${n}"
}

# --- TPC-H ---
TPCH_DB=./tpch_sf.1.db
for q in benchmark/tpch_plan_cost/queries/q*.sql; do
    label=$(to_label "$(basename "$q" .sql)")
    echo "TPC-H $label"
    RPT_DUMP_NAME="$TPCH_OUT/$label" \
        "$DUCKDB" "$TPCH_DB" -c "EXPLAIN $(cat "$q")" >/dev/null
done

# --- JOB ---
JOB_DB=./job.db
if [ ! -f "$JOB_DB" ]; then
    echo "Setting up $JOB_DB ..."
    "$DUCKDB" "$JOB_DB" < benchmark/imdb_plan_cost/init/schema.sql
    "$DUCKDB" "$JOB_DB" < benchmark/imdb_plan_cost/init/load.sql
fi
for q in benchmark/imdb_plan_cost/queries/*.sql; do
    label=$(to_label "$(basename "$q" .sql)")
    echo "JOB $label"
    RPT_DUMP_NAME="$JOB_OUT/$label" \
        "$DUCKDB" "$JOB_DB" -c "EXPLAIN $(cat "$q")" >/dev/null
done

echo "Done. TPC-H -> $TPCH_OUT, JOB -> $JOB_OUT"
