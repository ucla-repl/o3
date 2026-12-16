#!/usr/bin/env bash
set -euo pipefail
#
# Usage: compile.sh <name> <build-location>
#
#   <name>            label for this build (rptplus, esp, vanilla, ...).
#                     Binaries go in benchmark/build_<name>/ so variants never
#                     overwrite each other.
#   <build-location>  the DuckDB build dir to link against -- where libduckdb
#                     and the duckdb binary live, e.g.
#                     <duckdb-repo>/build/release  (e.g. ../rpt+/build/release)
#
# The matching source headers (duckdb.hpp) are found automatically by walking up
# from the build location to the repo's src/include, so no repo arg is needed.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [ $# -lt 2 ]; then
    echo "Usage: $0 <name> <build-location>" >&2
    echo "  e.g. $0 rptplus ../rpt+/build/release" >&2
    exit 1
fi

NAME="$1"
BUILD_LOC="$2"
if [ ! -d "$BUILD_LOC" ]; then
    echo "ERROR: build location not found: $BUILD_LOC" >&2
    exit 1
fi
BUILD_LOC="$(cd "$BUILD_LOC" && pwd)"

# libduckdb lives in <build>/src for a normal DuckDB build; tolerate it sitting
# directly in the build location too.
if ls "$BUILD_LOC"/src/libduckdb* >/dev/null 2>&1; then
    LIB_DIR="$BUILD_LOC/src"
elif ls "$BUILD_LOC"/libduckdb* >/dev/null 2>&1; then
    LIB_DIR="$BUILD_LOC"
else
    echo "ERROR: no libduckdb found under $BUILD_LOC (or $BUILD_LOC/src)" >&2
    echo "Build that DuckDB variant first." >&2
    exit 1
fi

# Locate the matching headers by walking up to the repo's src/include.
INCLUDE_DIR=""
d="$BUILD_LOC"
for _ in 1 2 3 4 5; do
    d="$(dirname "$d")"
    if [ -f "$d/src/include/duckdb.hpp" ]; then
        INCLUDE_DIR="$d/src/include"
        break
    fi
done
if [ -z "$INCLUDE_DIR" ]; then
    echo "ERROR: could not locate duckdb.hpp (src/include) above $BUILD_LOC" >&2
    exit 1
fi

BUILD_DIR="$SCRIPT_DIR/build_$NAME"
mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"
cmake -DCMAKE_BUILD_TYPE=Release \
      -DDUCKDB_INCLUDE_DIR="$INCLUDE_DIR" \
      -DDUCKDB_LIB_DIR="$LIB_DIR" "$SCRIPT_DIR" -Wno-dev
make -j"$(nproc)"

echo ""
echo "Built ($NAME): $BUILD_DIR/run_benchmarks"
echo "               $BUILD_DIR/profile_query"
echo "      headers:   $INCLUDE_DIR"
echo "      libduckdb: $LIB_DIR"
