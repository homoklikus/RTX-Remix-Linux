#!/usr/bin/env bash
# Compiles the compute shaders of the independent Linux NRC implementation
# (sources/dxvk-remix/src/dxvk/rtx_render/nrc_linux/*.comp) to SPIR-V headers
# in <out>/nrc_linux/, included by rtx_nrc_linux.cpp.
#
# Usage: tools/native/build_nrc_linux_shaders.sh <output directory>
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
SRC_DIR="$ROOT/sources/dxvk-remix/src/dxvk/rtx_render/nrc_linux"
OUT="${1:?output directory}/nrc_linux"

command -v glslangValidator >/dev/null || { echo "glslangValidator not found in PATH" >&2; exit 2; }
mkdir -p "$OUT"
for f in "$SRC_DIR"/*.comp; do
  name="$(basename "$f" .comp)"
  header="$OUT/$name.h"
  # Rebuild when the shader or the shared header is newer than the output.
  if [[ ! -f "$header" || "$f" -nt "$header" || "$SRC_DIR/nrc_linux_common.glsl" -nt "$header" ]]; then
    glslangValidator --quiet -V --target-env vulkan1.2 --vn "$name" -o "$header.tmp" "$f"
    mv "$header.tmp" "$header"
  fi
done
