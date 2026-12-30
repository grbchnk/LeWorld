#!/usr/bin/env bash
# Run from the new project root. Optionally give the old project's root as $2.
# The tests use the same solver and non-rendering source files for both builds.
set -euo pipefail
export LC_ALL=C
out=${1:-$(mktemp -d)}
mkdir -p "$out"
out=$(realpath "$out")
base=$(realpath "${2:-.}")
echo "Output directory $out"
ep=$PWD/third_party/entasis
cxx=${CXX:-g++}
common=(-std=gnu++20 -O2 -DNDEBUG -I"$ep/include")
objects=()
for f in rigid loads mass edit world generator biomes construction trees scene volume_lod visibility mesh; do
    cmp -s "src/$f.cpp" "$base/src/$f.cpp" || { echo "Changed dependency $f"; exit 1; }
    objects+=("$out/$f.o")
    "$cxx" "${common[@]}" -Isrc -c src/$f.cpp -o "$out/$f.o" &
    if ((${#objects[@]}%4==0)); then wait; fi
done
wait
for mode in original paced; do
    src=$PWD/src
    flags=()
    if [[ "$mode" == original ]]; then src=$base/src; flags=(-DLW_ORIGINAL); fi
    cmd=("$cxx" "${common[@]}" "${flags[@]}" -I"$src" -Itools)
    "${cmd[@]}" -c tools/peaks.cpp -o "$out/main-$mode.o"
    sed -e '1i#include "trace-ticks.hpp"' -e 's/redraw=true;drain();/&recordTick(*this,open);/' "$src/physics.cpp" >"$out/trace-$mode.cpp"
    for prefix in "" trace-; do
        file=$src/physics.cpp
        if [[ -n "$prefix" ]]; then file=$out/trace-$mode.cpp; fi
        "${cmd[@]}" "$file" "$out/main-$mode.o" "${objects[@]}" -L"$ep" -Wl,-rpath,"$ep" -lentasis -o "$out/$prefix$mode"
    done
done
runner=()
if [[ -n ${CPU:-} ]]; then runner=(taskset -c "$CPU"); fi
for i in 1 2 3 4 5; do
    order="original paced"
    if ((i%2==0)); then order="paced original"; fi
    for mode in $order; do
        "${runner[@]}" "$out/$mode" "$mode" >"$out/$mode-$i.csv" 2>"$out/$mode-$i.log"
        cmp "$out/original-1.log" "$out/$mode-$i.log"
    done
done
for mode in original paced; do
    LW_TRACE_PATH="$out/$mode.bin" "${runner[@]}" "$out/trace-$mode" "$mode" >/dev/null
    test -s "$out/$mode.bin"
done
cmp "$out/original.bin" "$out/paced.bin"
(cd "$out"; sha256sum original.bin paced.bin) | tee "$out/trace.sha256"
python3 tools/peak-summary.py "$out" | tee "$out/summary.txt"

