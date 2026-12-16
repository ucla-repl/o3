#!/usr/bin/env bash
set -euo pipefail
# Regenerate the full seed-0 query set (sizes 10..5000) used by the one-load
# pipeline, using the modified graphgen (with attribute-domain metadata).
#
# Usage:
#   generate_all.sh                 # default: sizes below, seed 0
#   generate_all.sh "10 20 30" "0 1"   # custom sizes / seeds (space-separated)

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

SIZES=${1:-"10 20 30 40 50 60 70 80 90 100 200 300 400 500 600 700 800 900 1000 2000 3000 4000 5000"}
SEEDS=${2:-"0"}

# Compile graphgen if missing or stale
SRC="$SCRIPT_DIR/graphgen.cpp"
BIN="$SCRIPT_DIR/build/graphgen"
if [ ! -f "$BIN" ] || [ "$SRC" -nt "$BIN" ]; then
    echo "Compiling graphgen ..."
    "$SCRIPT_DIR/compile.sh"
fi

TOTAL=0
for _ in $SIZES; do for _ in $SEEDS; do TOTAL=$((TOTAL + 1)); done; done
COUNT=0
ERRORS=0

for SIZE in $SIZES; do
    for SEED in $SEEDS; do
        COUNT=$((COUNT + 1))
        printf "[%4d/%d] size=%-5d seed=%d ... " "$COUNT" "$TOTAL" "$SIZE" "$SEED"
        if "$SCRIPT_DIR/generate.sh" "$SIZE" "$SEED" > /dev/null 2>&1; then
            echo "ok"
        else
            echo "FAILED"
            ERRORS=$((ERRORS + 1))
        fi
    done
done

echo ""
echo "Done: $COUNT queries, $ERRORS errors."
