#!/usr/bin/env bash
# Builds the RTX IO GPU decompression probe (VK_NV_memory_decompression vs the CPU decoder).
#   tools/native/build_rtxio_gpu_probe.sh && .data/native/rtxio-tools/bin/rtxio_gpu_decompress_probe [file]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
SRC="$ROOT/sources/dxvk-remix/src/dxvk"
GDEFLATE_OUT="$ROOT/.data/native/gdeflate"
OUT="$ROOT/.data/native/rtxio-tools/bin"
mkdir -p "$OUT"
[[ -f "$GDEFLATE_OUT/libgdeflate.a" ]] || "$ROOT/tools/native/build_gdeflate.sh"
g++ -std=c++17 -O2 -Wall \
  -I"$SRC" -I"$ROOT/.data/src/DirectStorage/GDeflate/3rdparty/libdeflate" \
  "$ROOT/tools/native/rtxio_gpu_decompress_probe.cpp" "$SRC/rtx_render/rtx_io_gdeflate_linux.cpp" \
  "$GDEFLATE_OUT/libgdeflate.a" -lvulkan -lpthread -o "$OUT/rtxio_gpu_decompress_probe"
echo "Gotowe: $OUT/rtxio_gpu_decompress_probe"
