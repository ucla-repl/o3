# probe_common.sh — shared path/size helpers. SOURCED, not executed.
# Provides: SIZES, query_for, db_for.
# The sourcing script must define SCRIPT_DIR (this dir) and ROOT (its parent) first.

# Sizes on disk, descending (see one_load/generate_one_load.py SIZES).
SIZES=(5000 4000 3000 2000 1000 900 800 700 600 500 400 300 200 100 90 80 70 60 50 40 30 20 10)

query_for() { printf '%s/n%03d_%02d/query.sql' "$SCRIPT_DIR" "$1" "$2"; }
db_for()    { printf '%s/generated_databases/n5000_%02d.duckdb' "$ROOT" "$1"; }
