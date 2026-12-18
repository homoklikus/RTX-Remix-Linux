#!/usr/bin/env bash
# Builds the GPU test of the independent Linux NRC implementation:
# tools/native/nrc_linux_test.cpp + sources/dxvk-remix/src/dxvk/rtx_render/rtx_nrc_linux.cpp.
# Plain Vulkan, no DXVK; output: <build dir>/nrc_linux_test.
#
# Usage: tools/native/build_nrc_linux_test.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
# shellcheck source=/dev/null
source "$ROOT/tools/native/native_flags.sh"
SRC="${NATIVE_SRC_DIR:-$ROOT/sources/dxvk-remix}"  # NATIVE_SRC_DIR: another checkout (e.g. a bisect worktree)
OUT="${NATIVE_BUILD_DIR:-$ROOT/.data/native/dxvk-core}"

"$ROOT/tools/native/build_nrc_linux_shaders.sh" "$OUT"
g++ -std=c++17 -O2 -g "${NATIVE_PORT_WARN_FLAGS[@]}" ${NATIVE_SANITIZE_FLAGS:-} \
  -D'__declspec(x)=' -I"$SRC/submodules/nrc/Include" -I"$OUT" -I"$SRC/src/dxvk/rtx_render" \
  "$ROOT/tools/native/nrc_linux_test.cpp" "$SRC/src/dxvk/rtx_render/rtx_nrc_linux.cpp" \
  -o "$OUT/nrc_linux_test" -lvulkan -ldl -lpthread
echo "Gotowe: $OUT/nrc_linux_test"
