#!/bin/bash
# Large-scale row-heavy Yannakakis executor runs for this server.
# Sequential (each point ~57 GiB of values; two won't coexist in 116 GB).
# Resumable: a completed shape writes <csv>.done and is skipped on re-run.
# Usage: nohup compare/run_exec_server.sh > compare/exec_server.log 2>&1 &
#        tail -f compare/exec_server.log        # CSV flushed per point
cd "$(dirname "$0")/.."
mkdir -p compare/results_exec
H='type,n,rows,values,gen_s,plan_s,exec_s,ns_per_value,count,overflow'
run(){
  local shape=$1; local out="compare/results_exec/exec_server_${shape}.csv"
  [ -f "$out.done" ] && { echo "skip $shape (done)"; return; }
  echo "=== $shape  $(date +%T) ==="
  echo "$H" > "$out"
  EXEC_MEM_GIB=70 taskset -c 0 compare/exec "$@" >> "$out" && touch "$out.done"
}
run chain  16200000 1900
run star   16200000 1900
run clique 16200000 3800
run tree   4400000  7000
echo "DONE $(date +%T)"
