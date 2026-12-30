#!/usr/bin/env bash
# Run from the repository root. No rendering, asset downloads or save files.
set -euo pipefail
export LC_ALL=C
root=${1:-"$(mktemp -d)"}
mkdir -p "$root"
echo "Measurements in $root"
for variant in local wide fine; do
    flags="-O2 -DNDEBUG"
    if [[ $variant == wide ]]; then flags+=" -DLW_WIDE_SWEEP"; fi
    if [[ $variant == fine ]]; then flags+=" -DLW_FINE_SWEEP"; fi
    cmake -S . -B "$root/build-$variant" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE="$flags"
    cmake --build "$root/build-$variant" --target LeWorldPhysics -j4
done
# Interleave processes to reduce drift. Pin with CPU=N if desired.
runner=()
if [[ -n ${CPU:-} ]]; then runner=(taskset -c "$CPU"); fi
for i in 1 2 3 4 5; do
    order="local fine wide"
    if ((i%2==0)); then order="wide fine local"; fi
    for v in $order; do
        "${runner[@]}" "$root/build-$v/LeWorldPhysics" | tee "$root/$v-$i.txt"
    done
done
python3 tools/physics_summary.py "$root" | tee "$root/summary.txt"
