#!/usr/bin/env bash
# Builds the NRC network microbenchmark (fp32 baseline vs cooperative-matrix/Tensor Core variant):
# tools/native/nrc_mlp_bench.cpp + tools/native/nrc_mlp_bench/*.comp -> <build dir>/nrc_mlp_bench
# Usage: tools/native/build_nrc_mlp_bench.sh [build dir]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-$ROOT/.data/native/nrc-mlp-bench}"
mkdir -p "$OUT"
for s in fp32 coopmat; do
  # glslc (shaderc): the glslang 12 used for the runtime shaders has no GL_KHR_cooperative_matrix
  glslc --target-env=vulkan1.3 -O -mfmt=c -o "$OUT/nrc_mlp_bench_$s.inc" "$ROOT/tools/native/nrc_mlp_bench/nrc_mlp_bench_$s.comp"
  { printf 'static const uint32_t nrc_mlp_bench_%s[] =\n' "$s"; cat "$OUT/nrc_mlp_bench_$s.inc"; printf ';\n'; } > "$OUT/nrc_mlp_bench_$s.h"
done
g++ -std=c++17 -O2 -g -Wall -Wextra -I"$OUT" "$ROOT/tools/native/nrc_mlp_bench.cpp" -o "$OUT/nrc_mlp_bench" -lvulkan
echo "Gotowe: $OUT/nrc_mlp_bench"
