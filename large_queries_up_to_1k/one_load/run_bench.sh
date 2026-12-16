#!/usr/bin/env bash
# Run all one_load queries for a seed against that seed's shared n=5000 database.
# For each query the harness records 4 build-timing runs (Build() only, aborted
# right after Build) and 4 EXPLAIN-timing runs (full plan wall). Each query runs as
# its own process wrapped in `timeout` (a real SIGKILL — DuckDB's optimizer does not
# poll interrupts, so only killing the process reliably bounds a slow EXPLAIN);
# queries that exceed it are recorded as TIMEOUT and skipped.
#
# Usage (from large_queries_up_to_1k/):
#   one_load/run_bench.sh \
#       --db        generated_databases/n5000_00.duckdb \
#       --benchmark benchmark/build_rptplus/run_benchmarks \
#       --seed      0 \
#       --out       results/one_load/text/one_load_rptplus_s00.txt
#
#   --db                  path to the pre-loaded n=5000 database for this seed
#   --benchmark           path to the compiled run_benchmarks binary (per variant)
#   --seed                query seed; selects one_load/n*_SS/query.sql (default: 0)
#   --out                 results file (default: results/one_load/text/one_load_results_sSS.txt)
#   --max-size            only run queries with table count <= N (default: all)
#   --repeats             runs per phase (default: 4)
#   --timeout             per-query wall timeout in seconds (default: $BENCH_TIMEOUT or 60)
#   --disable-optimizers  comma-list forwarded to the harness (e.g. join_order)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$SCRIPT_DIR")"

DB=""
BENCHMARK_BIN=""
SEED=0
OUT=""
MAX_SIZE=99999
REPEATS=4
TIMEOUT="${BENCH_TIMEOUT:-60}"
DISABLE_OPT=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --db)                 DB="$2";            shift 2 ;;
        --benchmark)          BENCHMARK_BIN="$2"; shift 2 ;;
        --seed)               SEED="$2";          shift 2 ;;
        --out)                OUT="$2";           shift 2 ;;
        --max-size)           MAX_SIZE="$2";      shift 2 ;;
        --repeats)            REPEATS="$2";       shift 2 ;;
        --timeout)            TIMEOUT="$2";       shift 2 ;;
        --disable-optimizers) DISABLE_OPT="$2";   shift 2 ;;
        *) echo "Unknown arg: $1" >&2; exit 1 ;;
    esac
done

SEED_PAD=$(printf '%02d' "$SEED")
OUT="${OUT:-$ROOT/results/one_load/text/one_load_results_s${SEED_PAD}.txt}"

if [[ -z "$DB" || -z "$BENCHMARK_BIN" ]]; then
    echo "Usage: $0 --db <database.duckdb> --benchmark <run_benchmarks> [--seed N] [--out <results.txt>] [--max-size N] [--repeats N] [--timeout SECS] [--disable-optimizers LIST]" >&2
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

# Optional extra harness args (disable-optimizers) forwarded to every query.
EXTRA_ARGS=()
[[ -n "$DISABLE_OPT" ]] && EXTRA_ARGS+=(--disable-optimizers "$DISABLE_OPT")

# Sort numerically by the table count in the directory name (n010 < n100 < n1000)
# Filter by --max-size if specified
mapfile -t QUERIES < <(
    for q in "$SCRIPT_DIR"/n*_${SEED_PAD}/query.sql; do
        [[ -f "$q" ]] || continue
        size=$(basename "$(dirname "$q")" | sed 's/n0*\([0-9]*\)_.*/\1/')
        [[ "$size" -le "$MAX_SIZE" ]] && echo "$q"
    done | sort -t'n' -k2 -V
)

TOTAL=${#QUERIES[@]}
echo "==> Running $TOTAL queries"
echo "==> DB:         $DB"
echo "==> Benchmark:  $BENCHMARK_BIN"
echo "==> Repeats:    $REPEATS   Timeout: ${TIMEOUT}s   Disable-opt: ${DISABLE_OPT:-none}"
echo "==> Results ->  $OUT"
echo ""

mkdir -p "$(dirname "$OUT")"
{
    echo "# one_load benchmark: $(date)"
    echo "# benchmark: $BENCHMARK_BIN"
    echo "# db:        $DB"
    echo "# repeats=$REPEATS timeout=${TIMEOUT}s disable_optimizers=${DISABLE_OPT:-none}"
    echo ""
} > "$OUT"

for i in "${!QUERIES[@]}"; do
    q="${QUERIES[$i]}"
    label="$(basename "$(dirname "$q")")"
    echo "[$(( i + 1 ))/$TOTAL] $label"
    # `timeout` SIGKILLs the process (a slow EXPLAIN ignores softer signals); 124 means
    # it was killed for exceeding the limit — record a marker and continue.
    if timeout -k 5 "${TIMEOUT}s" "$BENCHMARK_BIN" "$DB" "$q" \
            --phase both --repeats "$REPEATS" "${EXTRA_ARGS[@]}" --out "$OUT"; then
        :
    else
        rc=$?
        if [[ $rc -eq 124 || $rc -eq 137 ]]; then
            printf '%-16s  metric=explain  TIMEOUT after %ss\n' "$label" "$TIMEOUT" >> "$OUT"
            echo "    -> TIMEOUT (${TIMEOUT}s)"
        else
            echo "    -> benchmark exited with code $rc" >&2
            exit $rc
        fi
    fi
done

echo ""
echo "==> Done. Results saved to $OUT"
