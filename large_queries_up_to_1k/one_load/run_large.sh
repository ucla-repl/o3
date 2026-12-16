#!/usr/bin/env bash
# Optional experiment: run ONE particular large query ONCE and time its full
# EXECUTION under a chosen variant — vanilla (duckdb1.3), rpt+, or esp.
#
# The main experiment (run_bench.sh) times PLANNING only (build-abort + EXPLAIN)
# and sweeps every size. This is a one-off, complementary probe: you pick a
# single large size and actually run the query to completion, timing the whole
# execution wall (plan + run) for one variant. Useful for spot-checking how a
# real plan behaves at a chosen large size — which the size-swept, plan-only
# main run never measures.
#
# Timing is the benchmark's own real query time (its "exec run 1: N ms" line,
# excluding process start-up and the ~0.2 s DB open), not process wall-clock.
# By default the query runs to completion with no timeout (large executions can
# take minutes); pass --timeout to bound it with a real SIGKILL (DuckDB's
# optimizer/executor does not poll interrupts).
#
# Usage (from large_queries_up_to_1k/):
#   one_load/run_large.sh --size N [--variant V] [--seed S] [--db <database.duckdb>]
#                         [--benchmark <run_benchmarks>] [--out <file>]
#                         [--repeats N] [--timeout SECS] [--phase P]
#
#   --size N        table count of the query to run (required; must exist on disk)
#   --variant V     vanilla|duckdb1.3 | rpt+|rptplus | esp (default: esp)
#                   selects which fork's binary to run
#   --seed S        query seed; selects one_load/nNNNN_SS/query.sql (default: 0)
#   --db            pre-loaded n=5000 database (default: seed's n5000_SS.duckdb)
#   --benchmark     explicit run_benchmarks binary (default: the variant's build)
#   --out           results file to append the timing line to (default: under
#                   results/one_load/large/); always also prints to stdout
#   --repeats N     runs to time (default: 1 — "once")
#   --timeout SECS  per-run wall cap, real SIGKILL; 0 = run to completion (default: 0)
#   --phase P       run_benchmarks phase: exec|explain|both (default: exec)
# Env: LARGE_TIMEOUT (same as --timeout, default 0), PROBE_HARD_MARGIN (SIGKILL
#      slack above --timeout, default 30s)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$SCRIPT_DIR")"
source "$SCRIPT_DIR/probe_common.sh"     # query_for, db_for, SIZES

VARIANT=esp
BIN=""              # empty => derive from --variant
SIZE=""
SEED=0
DB=""
OUT=""
REPEATS=1
TIMEOUT="${LARGE_TIMEOUT:-0}"
PHASE=exec

while [[ $# -gt 0 ]]; do
    case "$1" in
        --size)      SIZE="$2"; shift 2 ;;
        --variant)   VARIANT="$2"; shift 2 ;;
        --seed)      SEED="$2"; shift 2 ;;
        --db)        DB="$2"; shift 2 ;;
        --benchmark) BIN="$2"; shift 2 ;;
        --out)       OUT="$2"; shift 2 ;;
        --repeats)   REPEATS="$2"; shift 2 ;;
        --timeout)   TIMEOUT="$2"; shift 2 ;;
        --phase)     PHASE="$2"; shift 2 ;;
        *) echo "Unknown arg: $1" >&2; exit 1 ;;
    esac
done

# Resolve the variant -> build dir + label; the variants differ only by which
# fork's binary they run.
case "$VARIANT" in
    vanilla|duckdb1.3) VARIANT=vanilla;  BUILD=build_vanilla ;;
    rpt+|rptplus)      VARIANT=rptplus;  BUILD=build_rptplus ;;
    esp)               VARIANT=esp;      BUILD=build_esp ;;
    *) echo "Unknown --variant: $VARIANT (want vanilla|duckdb1.3|rpt+|rptplus|esp)" >&2; exit 1 ;;
esac
BIN="${BIN:-$ROOT/benchmark/$BUILD/run_benchmarks}"

if [[ -z "$SIZE" ]]; then
    echo "Usage: $0 --size N [--variant vanilla|rpt+|esp] [--seed S] [--db <db>] [--benchmark <bin>] [--out <file>] [--repeats N] [--timeout SECS] [--phase exec|explain|both]" >&2
    echo "  --size is required (the table count of the query to run)." >&2
    exit 1
fi
if ! [[ "$SIZE" =~ ^[0-9]+$ ]]; then
    echo "--size must be a positive integer, got: $SIZE" >&2
    exit 1
fi

SEED_PAD=$(printf '%02d' "$SEED")
DB="${DB:-$(db_for "$SEED")}"
Q="$(query_for "$SIZE" "$SEED")"
OUT="${OUT:-$ROOT/results/one_load/large/large_${VARIANT}_s${SEED_PAD}_n${SIZE}.txt}"

if [[ ! -x "$BIN" ]]; then
    echo "Benchmark binary not found: $BIN" >&2
    echo "Build it first: benchmark/compile.sh $VARIANT <repo>/build/release" >&2
    exit 1
fi
if [[ ! -f "$DB" ]]; then
    echo "Database not found: $DB" >&2
    echo "Run: python3 one_load/load_db.py --shell <duckdb> --seed $SEED" >&2
    exit 1
fi
if [[ ! -f "$Q" ]]; then
    echo "Query not found: $Q" >&2
    echo "No size-$SIZE query for seed $SEED. Available sizes: ${SIZES[*]}" >&2
    exit 1
fi

mkdir -p "$(dirname "$OUT")"
{
    echo "# large single-query run ($VARIANT): $(date)"
    echo "# benchmark: $BIN"
    echo "# db: $DB"
    echo "# variant=$VARIANT size=$SIZE seed=$SEED phase=$PHASE repeats=$REPEATS timeout=${TIMEOUT}s"
    echo ""
} >> "$OUT"

echo "==> single large-query run"
echo "==> Variant:    $VARIANT"
echo "==> Query:      $Q  (size=$SIZE seed=$SEED)"
echo "==> DB:         $DB"
echo "==> Benchmark:  $BIN"
echo "==> Phase:      $PHASE   Repeats: $REPEATS   Timeout: ${TIMEOUT}s (0 = none)"
echo "==> Results ->  $OUT"
echo ""

# --phase exec runs the query for real (not EXPLAIN); the harness prints
# "exec run i: N ms" to stdout and appends a `metric=exec avg=...` line to --out.
CMD=("$BIN" "$DB" "$Q" --phase "$PHASE" --repeats "$REPEATS" --out "$OUT")

rc=0
if [[ "$TIMEOUT" -gt 0 ]]; then
    hard=$(( TIMEOUT + ${PROBE_HARD_MARGIN:-30} ))   # SIGKILL slack above the budget
    outp=$(timeout -k 5 "${hard}s" "${CMD[@]}") || rc=$?
else
    outp=$("${CMD[@]}") || rc=$?
fi
printf '%s\n' "$outp"

if [[ $rc -ne 0 ]]; then
    if [[ $rc -eq 124 || $rc -eq 137 ]]; then
        printf 'n%s_%s        metric=%-7s  TIMEOUT after %ss\n' "$SIZE" "$SEED_PAD" "$PHASE" "$TIMEOUT" >> "$OUT"
        echo ""
        echo "==> TIMEOUT: killed after ${TIMEOUT}s (+SIGKILL margin). See $OUT" >&2
        exit 124
    fi
    echo "==> benchmark exited with code $rc" >&2
    exit $rc
fi

# Report the benchmark's own real query time (first timing run), matching how the
# probes judge feasibility — this is the number to cite, not process wall-clock.
real_ms=$(printf '%s\n' "$outp" | awk '/ run 1:/ {print $(NF-1); exit}')
echo ""
if [[ -n "$real_ms" ]]; then
    real_s=$(awk "BEGIN{printf \"%.2f\", $real_ms/1000}")
    echo "==> Done. $VARIANT ${PHASE} run 1 real query time: ${real_ms} ms (${real_s}s)."
else
    echo "==> Done. (Could not parse a timing line; see output above.)"
fi
echo "    Full timing line appended to: $OUT"
