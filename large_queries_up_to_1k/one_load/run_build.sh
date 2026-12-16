#!/usr/bin/env bash
# Part 1 — Build() timing. Run one_load queries for a seed against that seed's shared
# n=5000 database and record ONLY the Build() time (--phase build). Each query runs Build()
# under PT_ABORT_AFTER_BUILD and aborts the instant the Build() time is captured, so this is
# cheap; the sweep ascends sizes up to --max-size.
#
# Meaningful only for the instrumented forks (RPT+, ESP) — the harness silently omits the
# build columns when the g_last_build_us symbol is absent (e.g. vanilla). Each query runs as
# its own process wrapped in `timeout` (a real SIGKILL — DuckDB's optimizer does not poll
# interrupts, so only killing the process reliably bounds a query that hangs in planning
# before ever reaching Build()). --timeout is a PER-REPEAT budget; the process cap is
# repeats × timeout, sized as a safety net against genuine hangs rather than a measurement
# cutoff. If all runs at a size still fail (TIMEOUT or error) — record a marker and ABORT
# the ascending sweep.
#
# Usage (from large_queries_up_to_1k/):
#   one_load/run_build.sh \
#       --db        generated_databases/n5000_00.duckdb \
#       --benchmark benchmark/build_rptplus/run_benchmarks \
#       --seed      0 \
#       --out       results/one_load/text/one_load_build_rptplus_s00.txt
#
#   --db          path to the pre-loaded n=5000 database for this seed
#   --benchmark   path to the compiled run_benchmarks binary (RPT+ or ESP)
#   --seed        query seed; selects one_load/n*_SS/query.sql (default: 0)
#   --out         results file (default: results/one_load/text/one_load_build_results_sSS.txt)
#   --max-size    only run queries with table count <= N (default: all)
#   --repeats     Build()-timing runs per query (default: 4)
#   --timeout     per-REPEAT wall budget in seconds; the process is killed after
#                 repeats × timeout (default: $BENCH_TIMEOUT or 1800)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$SCRIPT_DIR")"

DB=""
BENCHMARK_BIN=""
SEED=0
OUT=""
MAX_SIZE=99999
REPEATS=4
TIMEOUT="${BENCH_TIMEOUT:-1800}"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --db)         DB="$2";            shift 2 ;;
        --benchmark)  BENCHMARK_BIN="$2"; shift 2 ;;
        --seed)       SEED="$2";          shift 2 ;;
        --out)        OUT="$2";           shift 2 ;;
        --max-size)   MAX_SIZE="$2";      shift 2 ;;
        --repeats)    REPEATS="$2";       shift 2 ;;
        --timeout)    TIMEOUT="$2";       shift 2 ;;
        *) echo "Unknown arg: $1" >&2; exit 1 ;;
    esac
done

SEED_PAD=$(printf '%02d' "$SEED")
OUT="${OUT:-$ROOT/results/one_load/text/one_load_build_results_s${SEED_PAD}.txt}"

if [[ -z "$DB" || -z "$BENCHMARK_BIN" ]]; then
    echo "Usage: $0 --db <database.duckdb> --benchmark <run_benchmarks> [--seed N] [--out <results.txt>] [--max-size N] [--repeats N] [--timeout SECS]" >&2
    exit 1
fi

if [[ ! -f "$DB" ]]; then
    echo "Database not found: $DB" >&2
    echo "Run: python3 one_load/load_db.py --shell <duckdb> --seed $SEED" >&2
    exit 1
fi

if [[ ! -f "$BENCHMARK_BIN" ]]; then
    echo "Benchmark binary not found: $BENCHMARK_BIN" >&2
    echo "Run: benchmark/compile.sh <name> <duckdb-repo>/build/release" >&2
    exit 1
fi

# Sort numerically by the table count in the directory name (n010 < n100 < n1000) so the
# sweep ASCENDS; filter by --max-size if specified (default: all sizes). Ascending is what
# makes the all-fail abort a clean ceiling: everything below the first failing size has
# already succeeded.
mapfile -t QUERIES < <(
    for q in "$SCRIPT_DIR"/n*_${SEED_PAD}/query.sql; do
        [[ -f "$q" ]] || continue
        size=$(basename "$(dirname "$q")" | sed 's/n0*\([0-9]*\)_.*/\1/')
        [[ "$size" -le "$MAX_SIZE" ]] && echo "$q"
    done | sort -t'n' -k2 -V
)

PROC_TIMEOUT=$(( TIMEOUT * REPEATS ))

TOTAL=${#QUERIES[@]}
echo "==> Part 1 (Build timing): running up to $TOTAL queries"
echo "==> DB:         $DB"
echo "==> Benchmark:  $BENCHMARK_BIN"
echo "==> Repeats:    $REPEATS   Timeout: ${TIMEOUT}s/repeat (process cap ${PROC_TIMEOUT}s)"
echo "==> Results ->  $OUT"
echo ""

mkdir -p "$(dirname "$OUT")"
{
    echo "# one_load Build() timing (Part 1): $(date)"
    echo "# benchmark: $BENCHMARK_BIN"
    echo "# db:        $DB"
    echo "# phase=build repeats=$REPEATS timeout=${TIMEOUT}s/repeat (process cap ${PROC_TIMEOUT}s) max_size=$MAX_SIZE"
    echo ""
} > "$OUT"

for i in "${!QUERIES[@]}"; do
    q="${QUERIES[$i]}"
    label="$(basename "$(dirname "$q")")"
    echo "[$(( i + 1 ))/$TOTAL] $label"
    # `timeout` SIGKILLs the process (a query that hangs in planning before reaching Build()
    # ignores softer signals). A nonzero rc means every repeat at this size failed (124/137 =
    # killed at the limit; other = query error) — record a marker and STOP the ascending sweep.
    if timeout -k 5 "${PROC_TIMEOUT}s" "$BENCHMARK_BIN" "$DB" "$q" \
            --phase build --repeats "$REPEATS" --out "$OUT"; then
        :
    else
        rc=$?
        if [[ $rc -eq 124 || $rc -eq 137 ]]; then
            printf '%-16s  metric=build    TIMEOUT (>%ss/run, process cap %ss)\n' "$label" "$TIMEOUT" "$PROC_TIMEOUT" >> "$OUT"
            echo "    -> TIMEOUT (process cap ${PROC_TIMEOUT}s) — all runs failed; aborting sweep at size $label"
        else
            printf '%-16s  metric=build    FAIL rc=%s\n' "$label" "$rc" >> "$OUT"
            echo "    -> benchmark exited with code $rc — all runs failed; aborting sweep at size $label" >&2
        fi
        break
    fi
done

echo ""
echo "==> Done. Build() results saved to $OUT"
