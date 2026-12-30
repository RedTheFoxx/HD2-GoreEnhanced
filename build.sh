#!/bin/bash
# build.sh [shaders]: builds build/HD2.GoreEnhanced.asi with zig, after the offline tests.
# "shaders" recompiles shaders/blood.hlsl first (needs wine and d3dcompiler_47.dll).
set -e
cd "$(dirname "$0")"
ZIG=${ZIG:-$(command -v zig || ls "$HOME"/.local/share/uv/tools/ziglang/lib/python3*/site-packages/ziglang/zig 2>/dev/null | head -1)}
[ -x "$ZIG" ] || { echo "zig is required (https://ziglang.org), or set ZIG=/path/to/zig" >&2; exit 1; }
mkdir -p build
if [ "$1" = shaders ]; then
  "$ZIG" c++ -target x86-windows-gnu -O1 -s -o build/compile_shaders.exe tools/compile_shaders.cpp
  wine build/compile_shaders.exe shaders/blood.hlsl src/shaders.inc
fi
"$ZIG" c++ -std=c++17 -O2 -msse4.1 -Wall -Wextra -Wno-missing-field-initializers -o build/test_sim tests/test_sim.cpp
build/test_sim
"$ZIG" c++ -target x86-windows-gnu -shared -std=c++17 -O2 -msse2 -mfpmath=sse -s -mstackrealign -fno-rtti -fno-exceptions \
  -Wall -Wextra -Wno-missing-field-initializers -Wno-cast-function-type -Wno-unknown-pragmas \
  -o build/HD2.GoreEnhanced.asi src/plugin.cpp src/render.cpp src/core.cpp $GORE_FLAGS -ladvapi32 -luser32 -ldxguid
ls -l build/HD2.GoreEnhanced.asi
