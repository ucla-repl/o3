#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$SCRIPT_DIR/build"
g++ -O2 -std=c++17 -o "$SCRIPT_DIR/build/graphgen" "$SCRIPT_DIR/graphgen.cpp"
echo "Built: $SCRIPT_DIR/build/graphgen"
