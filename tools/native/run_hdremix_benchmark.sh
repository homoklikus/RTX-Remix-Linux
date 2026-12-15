#!/usr/bin/env bash
# Buduje i uruchamia samodzielny benchmark HdRemix (CPU readback vs GPU
# external-memory interop). Uzycie:
#   tools/native/run_hdremix_benchmark.sh build
#   tools/native/run_hdremix_benchmark.sh run --mode gpu --width 1920 ...
set -euo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
source "$_ROOT/tools/env.sh"

SRC="$RTX_REMIX_SOURCES_DIR/dxvk-remix"
HDSRC="$SRC/src/hdremix-linux"
OUT="${NATIVE_BUILD_DIR:-$RTX_REMIX_DATA_DIR/native/dxvk-core}"
BIN="${HDREMIX_BENCHMARK_BIN:-$OUT/hdremix_benchmark}"
USDLIB="$(ls -d "$RTX_REMIX_BUILD_DIR"/linux-x86_64/release/extscache/omni.usd.libs-*/bin 2>/dev/null | head -1)"
PYPLUG="$(ls -d "$RTX_REMIX_DATA_DIR"/packman/chk/kit-kernel/*/kernel/plugins 2>/dev/null | head -1)"
USDPKG="$RTX_REMIX_DATA_DIR/native/usd-plugins/usdg/usdg.so"
NGX_LIB="$SRC/submodules/dlss/lib/Linux_x86_64/libnvsdk_ngx.a"

build() {
  if [[ -z "$USDLIB" || ! -d "$USDLIB" ]]; then
    echo "Brak bibliotek USD w $USDLIB" >&2; exit 1
  fi
  if [[ ! -f "$OUT/libdxvk_native.a" ]]; then
    echo "Brak $OUT/libdxvk_native.a" >&2; exit 1
  fi
  local INC=(
    -I"$HDSRC"
    -I"$SRC/src" -I"$SRC/src/d3d9" -I"$SRC/src/lssusd" -I"$SRC/src/util"
    -I"$SRC/src/dxvk" -I"$SRC/src/dxvk/rtx_render" -I"$SRC/src/dxvk/shaders"
    -I"$SRC/src/usd-plugins/usdg/include"
    -I"$SRC/include" -I"$SRC/include/platform" -I"$SRC/public/include"
    -I"$SRC/submodules" -I"$SRC/submodules/rtxdi/rtxdi-sdk/include"
    -I"$SRC/submodules/dlss/include" -I"$SRC/submodules/nrc/Include"
    -I"$SRC/submodules/dlss/NVIDIAImageScaling/samples/third_party/stb"
    -I"$SRC/submodules/nvapi" -I"$SRC/src/tracy"
    -I"$_ROOT/.data/src/OpenUSD-25.11" -I"$_ROOT/.data/src/oneTBB-2021.13.0/include"
    -I"$_ROOT/sources/nrd/Include" -I"$USD_CONFIG_INC"
    -I"$OUT" -I"$RTX_REMIX_DATA_DIR/native/dxvk-shaders"
    -I"$RTX_REMIX_DATA_DIR/native/dxvk-fonts" -I"$RTX_REMIX_DATA_DIR/native/dxvk-mdl"
  )
  local CXXFLAGS=(
    -std=c++17 -fPIC -O2 -g -DNDEBUG -w -Wno-changes-meaning
    "${NATIVE_ARCH_FLAGS[@]}"
    -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}"
  )
  mapfile -t USD_ARR < <(ls "$USDLIB"/libusd_*.so)
  echo "== Budowa benchmarku HdRemix: $BIN"
  g++ "${CXXFLAGS[@]}" \
    "$HDSRC/hdremixRuntime.cpp" \
    "$HDSRC/hdremixMaterialParams.cpp" \
    "$_ROOT/tools/native/tests/hdremix_benchmark_test.cpp" \
    "$OUT/libdxvk_native.a" "$NGX_LIB" \
    "${USD_ARR[@]}" "$USDPKG" -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$(dirname "$USDPKG")")" \
    -o "$BIN" \
    -L"$USDLIB" -L"$PYPLUG" -ltbb -lpython3.12 -lX11 -lGL -lz -ldl -lpthread -lvulkan \
    -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$USDLIB"):$(native_rel_rpath "$(dirname "$BIN")" "$PYPLUG")"
  if [[ -x "$_ROOT/tools/native/install_ai_runtime_libs.sh" ]]; then
    "$_ROOT/tools/native/install_ai_runtime_libs.sh" "$OUT"
  fi
  echo "Gotowe: $BIN"
}

if [[ "${1:-}" == "build" ]]; then
  build
  exit 0
fi
if [[ ! -x "$BIN" ]]; then
  build
fi
exec "$BIN" "$@"
