#!/usr/bin/env bash
# =============================================================================
# setup.sh -- assemble the ESP DuckDB tree.
#
# This folder holds only the code written for ESP. The system it is built into
# (RPT+, which is itself built on DuckDB v1.3.0) is fetched at a pinned commit:
#
#   1. fetch RPT+ at RPT_PLUS_COMMIT (shallow, by SHA) into <dest>
#   2. copy the ESP planner sources (src/), our scripts (scripts/), the tree-dump
#      helpers and load_stackoverflow.sql into <dest>
#   3. apply rpt_plus.patch (our edits to seven RPT+ files)
#
# Usage:
#   ./setup.sh [dest]          # dest defaults to ./duckdb (next to this script)
#
# Then build as usual for DuckDB, from <dest>:
#   GEN=ninja BUILD_TPCH=1 make release      # -> <dest>/build/release/duckdb
#
# Refuses to overwrite an existing <dest>.
# =============================================================================
set -euo pipefail

RPT_PLUS_URL="${RPT_PLUS_URL:-https://github.com/embryo-labs/dynamic-predicate-transfer.git}"
RPT_PLUS_COMMIT="e5a5633f31ee55769394dd0d916851a44a8e0e09"

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DEST="${1:-$HERE/duckdb}"

if [ -e "$DEST" ]; then
    echo "error: '$DEST' already exists; remove it or pass another destination." >&2
    exit 1
fi
command -v git >/dev/null || { echo "error: git is required." >&2; exit 1; }

echo "[1/3] Fetching RPT+ @ ${RPT_PLUS_COMMIT:0:10} into $DEST"
git init -q "$DEST"
git -C "$DEST" remote add origin "$RPT_PLUS_URL"
git -C "$DEST" fetch -q --depth 1 origin "$RPT_PLUS_COMMIT"
git -C "$DEST" checkout -q --detach FETCH_HEAD
got="$(git -C "$DEST" rev-parse HEAD)"
if [ "$got" != "$RPT_PLUS_COMMIT" ]; then
    echo "error: checked out $got, expected $RPT_PLUS_COMMIT." >&2
    exit 1
fi

echo "[2/3] Copying the ESP sources and scripts"
cp -R "$HERE/src/." "$DEST/src/"
cp "$HERE"/scripts/*.py "$DEST/scripts/"
cp "$HERE/dump_trees.sh" "$HERE/dump_sqlstorm_trees.sh" "$HERE/load_stackoverflow.sql" "$DEST/"

echo "[3/3] Applying rpt_plus.patch"
git -C "$DEST" apply "$HERE/rpt_plus.patch"

echo
echo "Done. Build with:"
echo "    cd '$DEST' && GEN=ninja BUILD_TPCH=1 make release"
echo "The DuckDB shell is then at '$DEST/build/release/duckdb'."
