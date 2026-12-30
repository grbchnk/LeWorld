#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/mingw
work=$(mktemp -d)
echo "Temporary objects: $work"
compiler=${CXX:-x86_64-w64-mingw32-g++-posix}
windres=${WINDRES:-x86_64-w64-mingw32-windres}
"$windres" --preprocessor=${CC:-x86_64-w64-mingw32-gcc-posix} --preprocessor-arg=-E --preprocessor-arg=-xc \
  -I src src/leworld.rc -O coff -o "$work/lw.res"
for f in src/*.cpp; do
    "$compiler" -std=c++20 -O2 -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN \
        -DENTASIS_USE_SHARED -Ithird_party/entasis/include -Isrc -c "$f" -o "$work/$(basename "$f" .cpp).o"
done
cp third_party/entasis/entasis.dll build/mingw/entasis.dll
"$compiler" -municode -mwindows -static -s -Wl,--stack,4194304 "$work"/*.o "$work/lw.res" build/mingw/entasis.dll \
    -ld3d11 -ldxgi -ld3dcompiler -lwindowscodecs -lole32 -luuid -lgdi32 -lpsapi -o "$work/LeWorld.exe"
cp "$work/LeWorld.exe" build/mingw/LeWorld.exe

