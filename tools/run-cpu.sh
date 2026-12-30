#!/usr/bin/env bash
# Run from the optimized project root, e.g. bash tools/run-cpu.sh ../original
set -euo pipefail
out=$(mktemp -d)
echo "Results directory $out"
common=(edit world generator biomes construction trees scene volume_lod visibility mesh)
build_cpu() {
 local name=$1 source=$2
 local compiler=(g++ -pthread -O2 -std=c++20 "-I$source/src")
 mkdir -p "$out/$name"
 local objs=()
 for unit in "${common[@]}"; do
  "${compiler[@]}" -c "$source/src/$unit.cpp" -o "$out/$name/$unit.o"
  objs+=("$out/$name/$unit.o")
 done
 local extra=()
 if [ "$name" = base ]; then extra+=(-DBASELINE); fi
 for binary in flight compare compatibility; do
  "${compiler[@]}" "${extra[@]}" "tools/$binary.cpp" "${objs[@]}" -o "$out/$name/$binary"
 done
 "${compiler[@]}" "$source/tools/check.cpp" "${objs[@]}" -o "$out/$name/quick"
 "$out/$name/quick" | tee "$out/$name/quick.txt"
 if [ "$name" = v2 ]; then
  "${compiler[@]}" tools/regression.cpp src/tests.cpp src/lod_tests.cpp src/volume_tests.cpp "${objs[@]}" -o "$out/v2/test"
  "$out/v2/test" | tee "$out/v2/test.txt"
  "${compiler[@]}" tools/lods.cpp src/lod_tests.cpp "${objs[@]}" -o "$out/v2/lods"
  "$out/v2/lods" | tee "$out/v2/lods.txt"
  "${compiler[@]}" tools/rebase.cpp "${objs[@]}" -o "$out/v2/rebase"
  "$out/v2/rebase" | tee "$out/v2/rebase.txt"
  "${compiler[@]}" tools/reuse.cpp "${objs[@]}" -o "$out/v2/reuse"
  "$out/v2/reuse" | tee "$out/v2/reuse.txt"
 fi
}
build_cpu v2 .
if [ "$#" -ge 2 ]; then
 build_cpu base "$1"
 build_cpu work "$2"
 for name in base work v2; do "$out/$name/compatibility" --write "$out/$name.lw2"; done
 for a in base work v2; do for b in base work v2; do
  if [ "$a" != "$b" ]; then "$out/$a/compatibility" --read "$out/$b.lw2"; fi
 done; done
 for name in work v2; do
  source_dir=.
  if [ "$name" = work ]; then source_dir="$2"; fi
  g++ -pthread -O2 -std=c++20 -I"$source_dir/src" tools/budget.cpp "$out/$name/"*.o -o "$out/$name/budget"
  "$out/$name/budget" | tee "$out/$name/budget.txt"
 done
 bash tools/bench-v2.sh "$out" "$out/measurements"
 python3 tools/summary-v2.py "$out/measurements" | tee "$out/measurements/summary.txt"
 g++ -pthread -O2 -std=c++20 -Isrc tools/refill-bench.cpp "$out/v2/"*.o -o "$out/v2/refill-bench"
 taskset -c 0 "$out/v2/refill-bench" | tee "$out/measurements/refill-bench.txt"
 exit 0
fi
if [ "$#" -ge 1 ]; then
 build_cpu base "$1"
 for name in base v2; do "$out/$name/compatibility" --write "$out/$name.lw2"; done
 "$out/base/compatibility" --read "$out/v2.lw2"
 "$out/v2/compatibility" --read "$out/base.lw2"
 for i in 1 2 3 4 5; do
  order="base v2"; if (( i % 2 == 0 )); then order="v2 base"; fi
  for name in $order; do "$out/$name/compare" | tee "$out/$name/compare-$i.txt"; done
 done
 for i in 1 2 3; do
  order="base v2"; if (( i % 2 == 0 )); then order="v2 base"; fi
  for name in $order; do
   "$out/$name/flight" | tee "$out/$name/flight-$i.txt"
   if taskset -c 0,1 true 2>/dev/null; then
    taskset -c 0,1 "$out/$name/flight" | tee "$out/$name/flight-dual-$i.txt"
    taskset -c 0 "$out/$name/flight" | tee "$out/$name/flight-single-$i.txt"
   fi
  done
 done
else
 "$out/v2/compare"
 "$out/v2/flight"
fi
