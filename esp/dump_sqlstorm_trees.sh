#!/usr/bin/env bash
set -e

DUCKDB=./build/debug/duckdb
DB="${SQLSTORM_DB:-./sqlstorm_workspace/stackoverflow_math.db}"
QDIR="${SQLSTORM_QDIR:-./sqlstorm_workspace/SQLStorm/v1.0/stackoverflow/queries}"
OUT=./trees/sqlstorm
mkdir -p "$OUT"

QUERIES=(32224 27662 8635 26758 14257 22588 23227 20439 3472 33350)

for q in "${QUERIES[@]}"; do
    label="Q${q}"
    echo "SQLStorm $label"
    # RPT_DUMP_NAME="$OUT/$label" \
    #     "$DUCKDB" "$DB" -c "EXPLAIN ANALYSE $(cat "$QDIR/${q}.sql") LIMIT 10" >/dev/null 2>"$OUT/${label}.stderr" || \
    #     echo "  (failed — see $OUT/${label}.stderr)"
    RPT_DUMP_NAME="$OUT/$label" \
        "$DUCKDB" "$DB" -c "EXPLAIN $(sed 's/;[[:space:]]*$//' "$QDIR/${q}.sql")" >"$OUT/${label}.stderr" 2>&1 || \
        echo "  (failed — see $OUT/${label}.stderr)"
done

echo "Done. Trees -> $OUT"