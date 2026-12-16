#!/usr/bin/env bash
# Part 2 — EXPLAIN timing. Run one_load queries for a seed against that seed's shared n=5000
# database and record ONLY the full EXPLAIN wall time (--phase explain), ascending by size up
# to --max-size.
#
# Each query runs as its own process wrapped in `timeout` (a real SIGKILL — DuckDB's optimizer
# does not poll interrupts, so only killing the process reliably bounds a slow EXPLAIN).
# --timeout is a PER-REPEAT budget; the process cap is repeats × timeout, sized as a safety
# net against genuine hangs rather than a measurement cutoff. The harness is all-or-nothing
# per size: it either completes every repeat (rc 0, each run recorded in runs=[...]) or the
# whole process fails (a query error returns nonzero; a timeout SIGKILLs it). So a nonzero rc
# means ALL runs at that size failed — we record a marker and ABORT the ascending sweep for
# this variant (its ceiling has been reached). Sizes below always succeed.
#
# Usage (from large_queries_up_to_1k/):
#   one_load/run_explain.sh \
#       --db        generated_databases/n5000_00.duckdb \
#       --benchmark benchmark/build_vanilla/run_benchmarks \
#       --seed      0 \
#       --max-size  400 \
#       --out       results/one_load/text/one_load_explain_vanilla_s00.txt
#
#   --db                  path to the pre-loaded n=5000 database for this seed
#   --benchmark           path to the compiled run_benchmarks binary (per variant)
#   --seed                query seed; selects one_load/n*_SS/query.sql (default: 0)
#   --out                 results file (default: results/one_load/text/one_load_explain_results_sSS.txt)
#   --max-size            skip queries with table count > N (default: all)
#   --repeats             EXPLAIN-timing runs per query (default: 4)
#   --timeout             per-REPEAT wall budget in seconds; the process is killed after
#                         repeats × timeout (default: $BENCH_TIMEOUT or 1800)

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
        --db)                 DB="$2";            shift 2 ;;
        --benchmark)          BENCHMARK_BIN="$2"; shift 2 ;;
        --seed)               SEED="$2";          shift 2 ;;
        --out)                OUT="$2";           shift 2 ;;
        --max-size)           MAX_SIZE="$2";      shift 2 ;;
        --repeats)            REPEATS="$2";       shift 2 ;;
        --timeout)            TIMEOUT="$2";       shift 2 ;;
        *) echo "Unknown arg: $1" >&2; exit 1 ;;
    esac
done

SEED_PAD=$(printf '%02d' "$SEED")
OUT="${OUT:-$ROOT/results/one_load/text/one_load_explain_results_s${SEED_PAD}.txt}"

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

# Sort numerically by the table count in the directory name (n010 < n100 < n1000) so the sweep
# ASCENDS; filter by --max-size. Ascending is what makes the all-fail abort a clean
# per-variant ceiling: everything below the first failing size has already succeeded.
mapfile -t QUERIES < <(
    for q in "$SCRIPT_DIR"/n*_${SEED_PAD}/query.sql; do
        [[ -f "$q" ]] || continue
        size=$(basename "$(dirname "$q")" | sed 's/n0*\([0-9]*\)_.*/\1/')
        [[ "$size" -le "$MAX_SIZE" ]] && echo "$q"
    done | sort -t'n' -k2 -V
)

PROC_TIMEOUT=$(( TIMEOUT * REPEATS ))

TOTAL=${#QUERIES[@]}
echo "==> Part 2 (EXPLAIN timing): running up to $TOTAL queries"
echo "==> DB:         $DB"
echo "==> Benchmark:  $BENCHMARK_BIN"
echo "==> Repeats:    $REPEATS   Timeout: ${TIMEOUT}s/repeat (process cap ${PROC_TIMEOUT}s)   Cap: ${MAX_SIZE}"
echo "==> Results ->  $OUT"
echo ""

mkdir -p "$(dirname "$OUT")"
{
    echo "# one_load EXPLAIN timing (Part 2): $(date)"
    echo "# benchmark: $BENCHMARK_BIN"
    echo "# db:        $DB"
    echo "# phase=explain repeats=$REPEATS timeout=${TIMEOUT}s/repeat (process cap ${PROC_TIMEOUT}s) max_size=$MAX_SIZE"
    echo ""
} > "$OUT"

for i in "${!QUERIES[@]}"; do
    q="${QUERIES[$i]}"
    label="$(basename "$(dirname "$q")")"
    echo "[$(( i + 1 ))/$TOTAL] $label"
    # `timeout` SIGKILLs the process (a slow EXPLAIN ignores softer signals). A nonzero rc means
    # every repeat at this size failed (124/137 = killed at the limit; other = query error), i.e.
    # this variant can no longer plan this size — record a marker and STOP the ascending sweep.
    if timeout -k 5 "${PROC_TIMEOUT}s" "$BENCHMARK_BIN" "$DB" "$q" \
            --phase explain --repeats "$REPEATS" --out "$OUT"; then
        :
    else
        rc=$?
        if [[ $rc -eq 124 || $rc -eq 137 ]]; then
            printf '%-16s  metric=explain  TIMEOUT (>%ss/run, process cap %ss)\n' "$label" "$TIMEOUT" "$PROC_TIMEOUT" >> "$OUT"
            echo "    -> TIMEOUT (process cap ${PROC_TIMEOUT}s) — all runs failed; aborting sweep at size $label"
        else
            printf '%-16s  metric=explain  FAIL rc=%s\n' "$label" "$rc" >> "$OUT"
            echo "    -> benchmark exited with code $rc — all runs failed; aborting sweep at size $label" >&2
        fi
        break
    fi
done

echo ""
echo "==> Done. EXPLAIN results saved to $OUT"
