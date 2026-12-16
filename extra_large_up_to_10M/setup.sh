#!/usr/bin/env bash
# =============================================================================
# setup.sh -- fetch the Adaptive LinDP baseline and build the comparison.
#
# This folder holds only our code (compare/). The baseline it is measured
# against, Adaptive LinDP (Birler et al., BTW 2025; AGPL-3.0), is not
# redistributed here; it is fetched at a pinned commit:
#
#   1. fetch Adaptive LinDP at ALINDP_COMMIT (shallow, by SHA) into ./adaptivelindp
#   2. apply adaptivelindp_portability.patch (two one-line fixes so that it
#      also builds with Apple clang)
#   3. with --build: compile compare/bench and compare/exec
#
# Usage:
#   ./setup.sh            # fetch + patch
#   ./setup.sh --build    # fetch + patch (if not done yet), then build
#
# The destination is fixed: compare/*.cpp include "../adaptivelindp/src/...".
# =============================================================================
set -euo pipefail

ALINDP_URL="${ALINDP_URL:-https://github.com/umbra-db/adaptivelindp-btw2025.git}"
ALINDP_COMMIT="5172cf8920cfa790145d28141324592f81cd9af7"
CXX="${CXX:-c++}"

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DEST="$HERE/adaptivelindp"

BUILD=0
for arg in "$@"; do
    case "$arg" in
        --build) BUILD=1 ;;
        -h|--help) sed -n '2,19p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "error: unknown argument '$arg' (try --help)." >&2; exit 1 ;;
    esac
done

if [ -e "$DEST" ]; then
    got="$(git -C "$DEST" rev-parse HEAD 2>/dev/null || true)"
    if [ "$got" != "$ALINDP_COMMIT" ]; then
        echo "error: '$DEST' exists but is not Adaptive LinDP @ $ALINDP_COMMIT; remove it and re-run." >&2
        exit 1
    fi
    echo "Adaptive LinDP already present in $DEST; skipping fetch."
else
    command -v git >/dev/null || { echo "error: git is required." >&2; exit 1; }
    echo "[1/2] Fetching Adaptive LinDP @ ${ALINDP_COMMIT:0:10} into $DEST"
    git init -q "$DEST"
    git -C "$DEST" remote add origin "$ALINDP_URL"
    git -C "$DEST" fetch -q --depth 1 origin "$ALINDP_COMMIT"
    git -C "$DEST" checkout -q --detach FETCH_HEAD
    got="$(git -C "$DEST" rev-parse HEAD)"
    if [ "$got" != "$ALINDP_COMMIT" ]; then
        echo "error: checked out $got, expected $ALINDP_COMMIT." >&2
        exit 1
    fi
    echo "[2/2] Applying adaptivelindp_portability.patch"
    git -C "$DEST" apply "$HERE/adaptivelindp_portability.patch"
fi

if [ "$BUILD" = 1 ]; then
    cd "$HERE"
    FLAGS=(-std=c++2c -O3 -march=native -DNDEBUG -w)
    echo "Building compare/bench"
    "$CXX" "${FLAGS[@]}" compare/bench.cpp \
        adaptivelindp/src/Benchmark.cpp adaptivelindp/src/BumpAlloc.cpp adaptivelindp/src/DP.cpp \
        adaptivelindp/src/LinDP.cpp adaptivelindp/src/QueryGraph.cpp adaptivelindp/src/IKKBZ.cpp \
        adaptivelindp/src/MDQ.cpp adaptivelindp/src/UnionFind.cpp \
        -o compare/bench
    echo "Building compare/exec"
    "$CXX" "${FLAGS[@]}" compare/exec.cpp \
        adaptivelindp/src/QueryGraph.cpp adaptivelindp/src/UnionFind.cpp \
        -o compare/exec
    echo "Done: compare/bench, compare/exec"
else
    echo "Done. Build with: ./setup.sh --build   (or see compare/README.md)"
fi
