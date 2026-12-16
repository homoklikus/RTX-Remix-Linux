#!/usr/bin/env bash
# Compiles the compute shaders of the independent Linux components to SPIR-V
# headers included by the C++ code:
#   rtx_render/nrc_linux/*.comp -> <out>/nrc_linux/*.h  (rtx_nrc_linux.cpp, NRC)
#   rtx_render/tue_linux/*.comp -> <out>/tue_linux/*.h  (rtx_xess_linux.cpp, temporal upscaler)
#
# Usage: tools/native/build_nrc_linux_shaders.sh <output directory>
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
RENDER="$ROOT/sources/dxvk-remix/src/dxvk/rtx_render"
OUT_ROOT="${1:?output directory}"

command -v glslangValidator >/dev/null || { echo "glslangValidator not found in PATH" >&2; exit 2; }
for dir in nrc_linux tue_linux; do
  src="$RENDER/$dir"
  [[ -d "$src" ]] || continue
  out="$OUT_ROOT/$dir"
  mkdir -p "$out"
  for f in "$src"/*.comp; do
    name="$(basename "$f" .comp)"
    header="$out/$name.h"
    stale=0
    [[ -f "$header" && "$f" -ot "$header" ]] || stale=1
    for dep in "$src"/*.glsl "$src"/*.h; do
      [[ -e "$dep" && "$dep" -nt "$header" ]] && stale=1
    done
    if (( stale )); then
      glslangValidator --quiet -V --target-env vulkan1.2 --vn "$name" -o "$header.tmp" "$f"
      mv "$header.tmp" "$header"
    fi
  done
done
