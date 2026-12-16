#!/usr/bin/env bash
set -euo pipefail

if [ $# -ne 2 ]; then
    echo "Usage: $0 <size> <seed>" >&2
    exit 1
fi

SIZE=$1
SEED=$2

SIZE_PAD=$(printf '%04d' "$SIZE")
SEED_PAD=$(printf '%02d' "$SEED")

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DOT_OUT="$SCRIPT_DIR/../generated_join_trees/tree-${SIZE_PAD}-${SEED_PAD}.dot"
JSON_OUT="$SCRIPT_DIR/../generated_queries_json/fk-tree-${SIZE_PAD}-${SEED_PAD}.json"

mkdir -p "$SCRIPT_DIR/../generated_join_trees"
mkdir -p "$SCRIPT_DIR/../generated_queries_json"

cd "$SCRIPT_DIR/build"
./graphgen fk-tree "$SIZE" "$SEED" "$SEED" --json --dot "$DOT_OUT" > "$JSON_OUT"

echo "Written: $JSON_OUT"
echo "Written: $DOT_OUT"
