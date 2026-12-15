#!/usr/bin/env bash
# Buduje natywny delegat Hydra HdRemix.so dla Linuksa (OpenUSD 25.11 / Kit 110.1.1)
# na bazie archiwum libdxvk_native.a.
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"

SRC="$RTX_REMIX_SOURCES_DIR/dxvk-remix"
HDSRC="$SRC/src/hdremix-linux"
OUT="${NATIVE_BUILD_DIR:-$RTX_REMIX_DATA_DIR/native/dxvk-core}"
PLUGIN_OUT="${HDREMIX_PLUGIN_OUT:-$RTX_REMIX_DATA_DIR/native/hdremix}"
USDLIB="$(ls -d "$RTX_REMIX_BUILD_DIR"/linux-x86_64/release/extscache/omni.usd.libs-*/bin 2>/dev/null | head -1)"
PYPLUG="$(ls -d "$RTX_REMIX_DATA_DIR"/packman/chk/kit-kernel/*/kernel/plugins 2>/dev/null | head -1)"
USDPKG="$RTX_REMIX_DATA_DIR/native/usd-plugins/usdg/usdg.so"
NGX_LIB="$SRC/submodules/dlss/lib/Linux_x86_64/libnvsdk_ngx.a"

if [[ ! -d "$USDLIB" ]]; then
  echo "Brak bibliotek USD w $USDLIB" >&2
  exit 1
fi
if [[ ! -f "$OUT/libdxvk_native.a" ]]; then
  echo "Brak $OUT/libdxvk_native.a (uruchom tools/native/build_dxvk_native.sh)" >&2
  exit 1
fi

SAN_FLAGS=()
if [[ "${NATIVE_SANITIZE:-0}" != "0" && "${NATIVE_SANITIZE:-0}" != "false" && -n "${NATIVE_SANITIZE:-}" ]]; then
  _san="$NATIVE_SANITIZE"
  if [[ "$_san" == "1" || "$_san" == "true" ]]; then _san="address"; fi
  SAN_FLAGS=(-fsanitize="$_san" -fno-omit-frame-pointer -O1)
  if [[ "$_san" == *undefined* ]]; then SAN_FLAGS+=(-fno-sanitize-recover=all); fi
  unset _san
fi

INC=(
  -I"$HDSRC"
  -I"$SRC/src" -I"$SRC/src/d3d9" -I"$SRC/src/lssusd" -I"$SRC/src/util"
  -I"$SRC/src/dxvk" -I"$SRC/src/dxvk/rtx_render" -I"$SRC/src/dxvk/shaders"
  -I"$SRC/src/usd-plugins/usdg/include"
  -I"$SRC/include" -I"$SRC/include/platform" -I"$SRC/public/include"
  -I"$SRC/submodules" -I"$SRC/submodules/rtxdi/rtxdi-sdk/include"
  -I"$SRC/submodules/dlss/include" -I"$SRC/submodules/nrc/Include"
  -I"$SRC/submodules/dlss/NVIDIAImageScaling/samples/third_party/stb"
  -I"$SRC/submodules/nvapi" -I"$SRC/src/tracy"
  -I"$_ROOT/.data/src/OpenUSD-25.11"
  -I"$_ROOT/.data/src/oneTBB-2021.13.0/include"
  -I"$_ROOT/sources/nrd/Include" -I/tmp/usdinc
  -I"$OUT" -I"$RTX_REMIX_DATA_DIR/native/dxvk-shaders"
  -I"$RTX_REMIX_DATA_DIR/native/dxvk-fonts" -I"$RTX_REMIX_DATA_DIR/native/dxvk-mdl"
)
CXXFLAGS=(-std=c++17 -fPIC -O2 -g -DNDEBUG -w -Wno-changes-meaning
  -mavx2 -mavx512f -mavx512bw -mavx512vl -msse3 -mssse3 -msse4.1
  -mbmi -mbmi2 -mlzcnt -mpopcnt
  "${SAN_FLAGS[@]}"
  -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}")

mkdir -p "$PLUGIN_OUT"
mapfile -t USD_ARR < <(ls "$USDLIB"/libusd_*.so)

echo "== Budowa HdRemix.so"
g++ "${CXXFLAGS[@]}" -shared \
  "$HDSRC/hdremixRenderDelegate.cpp" \
  "$HDSRC/hdremixRuntime.cpp" \
  "$HDSRC/hdremixPlugin.cpp" \
  "$OUT/libdxvk_native.a" "$NGX_LIB" -o "$PLUGIN_OUT/HdRemix.so" \
  "${USD_ARR[@]}" "$USDPKG" \
  -L"$USDLIB" -ltbb -L"$PYPLUG" -lpython3.12 \
  -Wl,-rpath,"$USDLIB" -Wl,-rpath,"$PYPLUG" \
  -lpthread -ldl -lvulkan -lz
cp "$HDSRC/plugInfo.json" "$PLUGIN_OUT/plugInfo.json"
if [[ -x "$_ROOT/tools/native/install_ai_runtime_libs.sh" ]]; then
  "$_ROOT/tools/native/install_ai_runtime_libs.sh" "$PLUGIN_OUT"
fi
echo "Gotowe: $PLUGIN_OUT/HdRemix.so"
