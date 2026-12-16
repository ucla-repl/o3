#!/usr/bin/env bash
set -euo pipefail
#
# reproduce_experiment.sh -- one-command vanilla / RPT+ / ESP large-join
# scaling experiment across seeds 0-10.
#
# End to end:
#   1. check the three DuckDB variant release builds exist
#   2. compile the benchmark harness against each variant
#   3. for every seed: (re)generate queries + load the shared n=5000 database
#   4. benchmark every seed in two passes, each ascending sizes up to the cap
#      (default 1000 tables) and stopping a variant once all runs at a size fail:
#        4a Build() timing  — rpt+ and esp only
#        4b EXPLAIN timing  — vanilla, rpt+, esp
#   5. plot the four comparison figures (aggregated over seeds, mean + spread)
#
# Console output is tee'd to logs/reproduce_<timestamp>.log.
#
# Usage (from large_queries_up_to_1k/):
#   ./reproduce_experiment.sh [--regen] [--force] [--max-size N]
#     --regen      rebuild each seed's queries from graphgen (needed only for
#                  seeds > 10; seeds 0-10 are committed under one_load/). Overwrites
#                  one_load/ and recreates the gitignored generated_* folders.
#     --force      rebuild each n=5000 database even if it already exists
#     --max-size N  only benchmark queries with table count <= N (default: 1000)
#
# Parameters (env overrides; defaults assume sibling folders of large_queries_up_to_1k):
#   RPT_REPO       RPT+ repo             (default: $WORKSPACE/rpt+)
#   ESP_REPO       ESP DuckDB tree       (default: $WORKSPACE/esp/duckdb, created by esp/setup.sh)
#   VANILLA_REPO   stock DuckDB repo     (default: $WORKSPACE/duckdb1.3)
#   DUCKDB_BUILD   build subdir          (default: build/release)
#   SEEDS          seeds to run          (default: "0 1 2 3 4 5 6 7 8 9 10")
#   THREADS        DuckDB threads        (default: 1)
#   BENCH_TIMEOUT  per-REPEAT wall budget, s (default: 1800; a safety net against
#                  hangs — each benchmark process is killed after repeats × this)
#
# Prerequisites: the three trees built in release mode, with the RPT+ baseline
# instrumented (g_last_build_us + PT_ABORT_AFTER_BUILD; the ESP tree already is)
# -- see README "Build instrumentation". Rebuild each with `make release` first.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORKSPACE="$(dirname "$ROOT")"

# Variant repo locations (parameters; siblings of large_queries_up_to_1k by default).
RPT_REPO="${RPT_REPO:-$WORKSPACE/rpt+}"
ESP_REPO="${ESP_REPO:-$WORKSPACE/esp/duckdb}"
VANILLA_REPO="${VANILLA_REPO:-$WORKSPACE/duckdb1.3}"

DUCKDB_BUILD="${DUCKDB_BUILD:-build/release}"
RPT_BUILD="$RPT_REPO/$DUCKDB_BUILD"              # RPT+ build location
ESP_BUILD="$ESP_REPO/$DUCKDB_BUILD"              # ESP build location
VANILLA_BUILD="$VANILLA_REPO/$DUCKDB_BUILD"      # vanilla build location
RPT_DUCKDB="$RPT_BUILD/duckdb"                   # CLI used to load the DBs

SEEDS="${SEEDS:-0 1 2 3 4 5 6 7 8 9 10}"
export THREADS="${THREADS:-1}"
export BENCH_TIMEOUT="${BENCH_TIMEOUT:-1800}"

REGEN=0
FORCE=""
MAX_SIZE=1000
args=("$@")
for ((i=0; i<${#args[@]}; i++)); do
    case "${args[$i]}" in
        --regen)      REGEN=1 ;;
        --force)      FORCE="--force" ;;
        --max-size)   MAX_SIZE="${args[$((i+1))]}"; i=$((i+1)) ;;
        *) echo "Unknown arg: ${args[$i]}" >&2; exit 1 ;;
    esac
done

# Tee everything to a timestamped log.
mkdir -p "$ROOT/logs" "$ROOT/results/one_load/text" "$ROOT/results/one_load/images"
LOG="$ROOT/logs/reproduce_$(date +%Y%m%d_%H%M%S).log"
exec > >(tee -a "$LOG") 2>&1
echo "Log: $LOG"

RPT_BIN="$ROOT/benchmark/build_rptplus/run_benchmarks"
ESP_BIN="$ROOT/benchmark/build_esp/run_benchmarks"
VANILLA_BIN="$ROOT/benchmark/build_vanilla/run_benchmarks"

step() { echo ""; echo "==================== $* ===================="; }
db_for()  { printf '%s/generated_databases/n5000_%02d.duckdb' "$ROOT" "$1"; }
# Part 1 (Build) and Part 2 (EXPLAIN) write to separate file sets, keyed by variant + seed.
build_out_for()   { printf '%s/results/one_load/text/one_load_build_%s_s%02d.txt' "$ROOT" "$1" "$2"; }
explain_out_for() { printf '%s/results/one_load/text/one_load_explain_%s_s%02d.txt' "$ROOT" "$1" "$2"; }

echo "Seeds: $SEEDS   Regen: $REGEN   Force: ${FORCE:-no}   Threads: $THREADS   Timeout: ${BENCH_TIMEOUT}s/repeat"
echo "Max size: $MAX_SIZE"

# ── Step 1: verify the three DuckDB variant release builds exist ─────────────
step "1/5  Checking DuckDB variant builds ($DUCKDB_BUILD)"
missing=0
for build in "$RPT_BUILD" "$ESP_BUILD" "$VANILLA_BUILD"; do
    if [ ! -d "$build/src" ] && ! ls "$build"/libduckdb* >/dev/null 2>&1; then
        echo "MISSING build: $build" >&2
        echo "  -> build that variant (e.g. make release), or set its *_REPO / DUCKDB_BUILD." >&2
        missing=1
    else
        echo "ok: $build"
    fi
done
[ "$missing" -eq 0 ] || { echo "Build the variant(s) above, then re-run." >&2; exit 1; }

# ── Step 2: compile the benchmark harness against each variant ───────────────
step "2/5  Compiling benchmark harness (rptplus, esp, vanilla)"
"$ROOT/benchmark/compile.sh" rptplus "$RPT_BUILD"
"$ROOT/benchmark/compile.sh" esp     "$ESP_BUILD"
"$ROOT/benchmark/compile.sh" vanilla "$VANILLA_BUILD"

# ── Step 3: per-seed setup — (re)generate queries + load the n=5000 database ──
step "3/5  Setup for seeds: $SEEDS"
for SEED in $SEEDS; do
    SEED_PAD=$(printf '%02d' "$SEED")
    DB="$(db_for "$SEED")"
    if [ "$REGEN" -eq 1 ]; then
        echo "-- seed $SEED: regenerating queries (graphgen -> SQL -> one-load)"
        "$ROOT/graphgen/generate_all.sh" "" "$SEED"
        python3 "$ROOT/sql_synthesis/gen_all_sql.py" \
            "$ROOT"/generated_queries_json/fk-tree-*-"${SEED_PAD}".json
        python3 "$ROOT/one_load/generate_one_load.py" --seed "$SEED"
    else
        echo "-- seed $SEED: using committed queries (pass --regen to rebuild; needed for seeds > 10)"
    fi
    echo "-- seed $SEED: loading n=5000 database"
    python3 "$ROOT/one_load/load_db.py" --shell "$RPT_DUCKDB" --seed "$SEED" --db "$DB" $FORCE
done

# ── Step 4: benchmark in two passes, for every seed ──────────────────────────
# Both passes ascend sizes up to MAX_SIZE and abort a variant once all runs at a
# size fail.
MAXOPT=(--max-size "$MAX_SIZE")

step "4a/5  Part 1 — Build() timing (rpt+, esp; up to $MAX_SIZE, abort on first all-fail size)"
for SEED in $SEEDS; do
    DB="$(db_for "$SEED")"
    echo "-- seed $SEED: rpt+ (build)"
    "$ROOT/one_load/run_build.sh" --db "$DB" --benchmark "$RPT_BIN" \
        --seed "$SEED" "${MAXOPT[@]}" --out "$(build_out_for rptplus "$SEED")"
    echo "-- seed $SEED: esp (build)"
    "$ROOT/one_load/run_build.sh" --db "$DB" --benchmark "$ESP_BIN" \
        --seed "$SEED" "${MAXOPT[@]}" --out "$(build_out_for esp "$SEED")"
done

step "4b/5  Part 2 — EXPLAIN timing (vanilla, rpt+, esp; up to $MAX_SIZE)"
for SEED in $SEEDS; do
    DB="$(db_for "$SEED")"
    echo "-- seed $SEED: vanilla (explain)"
    "$ROOT/one_load/run_explain.sh" --db "$DB" --benchmark "$VANILLA_BIN" \
        --seed "$SEED" "${MAXOPT[@]}" --out "$(explain_out_for vanilla "$SEED")"
    echo "-- seed $SEED: rpt+ (explain)"
    "$ROOT/one_load/run_explain.sh" --db "$DB" --benchmark "$RPT_BIN" \
        --seed "$SEED" "${MAXOPT[@]}" --out "$(explain_out_for rptplus "$SEED")"
    echo "-- seed $SEED: esp (explain)"
    "$ROOT/one_load/run_explain.sh" --db "$DB" --benchmark "$ESP_BIN" \
        --seed "$SEED" "${MAXOPT[@]}" --out "$(explain_out_for esp "$SEED")"
done

# ── Step 5: plot the four comparison figures (aggregated over seeds) ──────────
step "5/5  Plotting figures (mean + spread over seeds)"
TXT="$ROOT/results/one_load/text"
IMG="$ROOT/results/one_load/images"
for mode in explain build speedup_explain speedup_build; do
    case "$mode" in
        explain|speedup_explain)   # Part 2 files, all three variants
            SERIES=(--series "vanilla=$TXT/one_load_explain_vanilla_s*.txt"
                    --series "rpt+=$TXT/one_load_explain_rptplus_s*.txt"
                    --series "esp=$TXT/one_load_explain_esp_s*.txt")
            BASE=(--baseline vanilla) ;;
        build|speedup_build)       # Part 1 files, rpt+ and esp only
            SERIES=(--series "rpt+=$TXT/one_load_build_rptplus_s*.txt"
                    --series "esp=$TXT/one_load_build_esp_s*.txt")
            BASE=(--baseline rpt+) ;;
    esac
    python3 "$ROOT/plot/plot_scaling.py" "${SERIES[@]}" "${BASE[@]}" \
        --mode "$mode" --out "$IMG/one_load_${mode}.png"
done

echo ""
echo "==> Done (seeds: $SEEDS)."
echo "    build:    results/one_load/text/one_load_build_{rptplus,esp}_sSS.txt"
echo "    explain:  results/one_load/text/one_load_explain_{vanilla,rptplus,esp}_sSS.txt"
echo "    figures:  results/one_load/images/one_load_{explain,build,speedup_explain,speedup_build}.png"
echo "    log:      $LOG"
