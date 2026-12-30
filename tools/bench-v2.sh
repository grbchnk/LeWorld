#!/usr/bin/env bash
# Run after run-cpu.sh builds the three trees, with the output folder as argument.
# Directory names used in logs: base = original, work = v1, v2 = v2.
set -euo pipefail
bin=${1:?directory containing base, work, v2}
out=${2:?directory for results}
mkdir -p "$out"
orders=("base work v2" "work v2 base" "v2 base work" "v2 work base" "work base v2" "base v2 work")
for i in 1 2 3 4 5 6; do
 for name in ${orders[$((i-1))]}; do
  echo "single $i $name"
  taskset -c 0 "$bin/$name/flight" > "$out/$name-single-$i.txt"
 done
 if ((i<=3)); then
  for name in ${orders[$((i-1))]}; do
   echo "compare, dual, all $i $name"
   "$bin/$name/compare" > "$out/$name-compare-$i.txt"
   taskset -c 0,1 "$bin/$name/flight" > "$out/$name-dual-$i.txt"
   "$bin/$name/flight" > "$out/$name-all-$i.txt"
  done
 fi
done
