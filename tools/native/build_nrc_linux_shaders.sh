#!/usr/bin/env bash
# Compiles the compute shaders of the independent Linux components to SPIR-V
# headers included by the C++ code:
#   rtx_render/nrc_linux/*.comp -> <out>/nrc_linux/*.h  (rtx_nrc_linux.cpp, NRC)
#   rtx_render/tue_linux/*.comp -> <out>/tue_linux/*.h  (rtx_xess_linux.cpp, temporal upscaler)
#
# Usage: tools/native/build_nrc_linux_shaders.sh <output directory>
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
RENDER="${NATIVE_SRC_DIR:-$ROOT/sources/dxvk-remix}/src/dxvk/rtx_render"  # NATIVE_SRC_DIR: another checkout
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
      if grep -q "nrc_linux_cm_common.glsl" "$f"; then
        # cooperative-matrix shaders (GL_KHR_cooperative_matrix): glslc, which knows the extension;
        # the glslang used for the other shaders does not
        command -v glslc >/dev/null || { echo "glslc not found in PATH (needed for $name)" >&2; exit 2; }
        glslc --target-env=vulkan1.3 -O -mfmt=c -o "$header.inc" "$f"
        { printf 'static const uint32_t %s[] =\n' "$name"; cat "$header.inc"; printf ';\n'; } > "$header.tmp"
        rm -f "$header.inc"
      else
        glslangValidator --quiet -V --target-env vulkan1.2 --vn "$name" -o "$header.tmp" "$f"
      fi
      mv "$header.tmp" "$header"
    fi
  done
done
