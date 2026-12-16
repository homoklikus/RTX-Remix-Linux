#!/usr/bin/env bash
# Buduje renderer offscreen (tools/native/remix_offscreen_render.cpp).
#
# Linkuje to samo archiwum natywnego runtime co build_runtime_so.sh, wiec
# wynik korzysta z pelnego RTX Remix: DxvkDevice, RtxContext, scena, path
# tracing, publiczne API Remix.
#
# Uzycie: tools/native/build_offscreen_render.sh
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
SRC="${NATIVE_SRC_DIR:-$_ROOT/sources/dxvk-remix}"  # NATIVE_SRC_DIR: another checkout
OUT="${NATIVE_BUILD_DIR:-$_ROOT/.data/native/dxvk-core}"
OBJ="$OUT/obj"
USDLIB="$_ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$_ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
USDPKG="$_ROOT/.data/native/usd-plugins/usdg/usdg.so"
NGX_LIB="$SRC/submodules/dlss/lib/Linux_x86_64/libnvsdk_ngx.a"

INC=(
  -I"$SRC/src" -I"$SRC/src/d3d9" -I"$SRC/src/lssusd" -I"$SRC/src/util"
  -I"$SRC/src/dxvk" -I"$SRC/src/dxvk/rtx_render" -I"$SRC/src/dxvk/shaders"
  -I"$SRC/src/usd-plugins/usdg/include"
  -I"$SRC/include" -I"$SRC/include/platform" -I"$SRC/public/include"
  -I"$SRC/submodules" -I"$SRC/submodules/rtxdi/rtxdi-sdk/include"
  -I"$SRC/submodules/dlss/include" -I"$SRC/submodules/nrc/Include"
  -I"$SRC/submodules/nvapi" -I"$SRC/src/tracy"
  -I"$_ROOT/.data/src/OpenUSD-25.11" -I"$_ROOT/.data/src/oneTBB-2021.13.0/include"
  -I"$_ROOT/sources/nrd/Include" -I"$USD_CONFIG_INC"
  -I"$OUT" -I"${NATIVE_SHADERS_DIR:-$_ROOT/.data/native/dxvk-shaders}" -I"$_ROOT/.data/native/dxvk-fonts"
  -I"$_ROOT/.data/native/dxvk-mdl"
)
SAN_FLAGS=()
if [[ "${NATIVE_SANITIZE:-0}" != "0" && "${NATIVE_SANITIZE:-0}" != "false" && -n "${NATIVE_SANITIZE:-}" ]]; then
  _san="${NATIVE_SANITIZE}"
  if [[ "$_san" == "1" || "$_san" == "true" ]]; then
    _san="address"
  fi
  SAN_FLAGS=(-fsanitize="$_san" -fno-omit-frame-pointer -O1)
  if [[ "$_san" == *undefined* ]]; then
    SAN_FLAGS+=(-fno-sanitize-recover=all)
  fi
  unset _san
fi
CXXFLAGS=(-std=c++17 -fPIC -O2 -g -DNDEBUG -w -Wno-changes-meaning
          "${NATIVE_ARCH_FLAGS[@]}"
          "${SAN_FLAGS[@]}"
          -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}")

if [[ ! -f "$NGX_LIB" ]]; then
  echo "Brak biblioteki NGX SDK: $NGX_LIB" >&2
  exit 1
fi
mapfile -t USD_ARR < <(ls "$USDLIB"/libusd_*.so)

echo "== Linkowanie renderera offscreen"
g++ "${CXXFLAGS[@]}" "$_ROOT/tools/native/remix_offscreen_render.cpp" \
  "$OUT/libdxvk_native.a" "$NGX_LIB" -o "$OUT/remix_offscreen_render" \
  "${USD_ARR[@]}" "$USDPKG" -Wl,-rpath,"$(native_rel_rpath "$OUT" "$(dirname "$USDPKG")")" -L"$USDLIB" -ltbb -L"$PYPLUG" -lpython3.12 \
  -Wl,-rpath,"$(native_rel_rpath "$OUT" "$USDLIB"):$(native_rel_rpath "$OUT" "$PYPLUG")" \
  -lpthread -ldl -lvulkan -lz

if [[ -x "$_ROOT/tools/native/install_ai_runtime_libs.sh" ]]; then
  "$_ROOT/tools/native/install_ai_runtime_libs.sh" "$OUT"
fi
echo "Gotowe: $OUT/remix_offscreen_render"
