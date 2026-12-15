#!/usr/bin/env bash
# Buduje natywna aplikacje demo WSI (Wayland/X11) renderujaca scene RTX Remix
# w oknie Linuksa przez VkSurface + VkSwapchain (vk::Presenter).
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
source "$_ROOT/tools/env.sh"

SRC="$_ROOT/sources/dxvk-remix"
OUT="${NATIVE_BUILD_DIR:-$RTX_REMIX_DATA_DIR/native/dxvk-core}"
USDLIB="$(ls -d "$RTX_REMIX_BUILD_DIR"/linux-x86_64/release/extscache/omni.usd.libs-*/bin 2>/dev/null | head -1)"
PYPLUG="$(ls -d "$RTX_REMIX_DATA_DIR"/packman/chk/kit-kernel/*/kernel/plugins 2>/dev/null | head -1)"
USDPKG="$RTX_REMIX_DATA_DIR/native/usd-plugins/usdg/usdg.so"
NGX_LIB="$SRC/submodules/dlss/lib/Linux_x86_64/libnvsdk_ngx.a"

if [[ -z "$USDLIB" || ! -d "$USDLIB" ]]; then
  echo "Brak bibliotek USD w $USDLIB" >&2
  exit 1
fi
if [[ ! -f "$OUT/libdxvk_native.a" ]]; then
  echo "Brak $OUT/libdxvk_native.a (uruchom tools/native/build_dxvk_native.sh)" >&2
  exit 1
fi

INC=(
  -I"$_ROOT/tools/native"
  -I"$SRC/src" -I"$SRC/src/d3d9" -I"$SRC/src/lssusd" -I"$SRC/src/util"
  -I"$SRC/src/dxvk" -I"$SRC/src/dxvk/rtx_render" -I"$SRC/src/dxvk/shaders"
  -I"$SRC/src/usd-plugins/usdg/include"
  -I"$SRC/include" -I"$SRC/include/platform" -I"$SRC/public/include"
  -I"$SRC/submodules" -I"$SRC/submodules/rtxdi/rtxdi-sdk/include"
  -I"$SRC/submodules/dlss/include" -I"$SRC/submodules/nrc/Include"
  -I"$SRC/submodules/nvapi" -I"$SRC/src/tracy"
  -I"$_ROOT/.data/src/OpenUSD-25.11" -I"$_ROOT/.data/src/oneTBB-2021.13.0/include"
  -I"$_ROOT/sources/nrd/Include" -I"$USD_CONFIG_INC"
  -I"$OUT" -I"$RTX_REMIX_DATA_DIR/native/dxvk-shaders"
  -I"$RTX_REMIX_DATA_DIR/native/dxvk-fonts" -I"$RTX_REMIX_DATA_DIR/native/dxvk-mdl"
)
CXXFLAGS=(-std=c++17 -fPIC -O2 -g -DNDEBUG -w -Wno-changes-meaning
  "${NATIVE_ARCH_FLAGS[@]}"
  -DRTXWSI_HAVE_WAYLAND=1 -DRTXWSI_HAVE_X11=1
  -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}")

mapfile -t USD_ARR < <(ls "$USDLIB"/libusd_*.so)

echo "== Budowa demo WSI (Wayland/X11): $OUT/remix_windowed_render"
# Protokol xdg-shell jest kodem C (const na poziomie pliku ma w C++ linkowanie
# wewnetrzne, co uniemozliwialoby zlinkowanie xdg_wm_base_interface).
XDG_OBJ="$OUT/obj/xdg-shell-protocol.o"
mkdir -p "$OUT/obj"
gcc -O2 -fPIC -c "$_ROOT/tools/native/wsi/xdg-shell-protocol.c" -o "$XDG_OBJ"
g++ "${CXXFLAGS[@]}" \
  "$_ROOT/tools/native/remix_windowed_render.cpp" \
  "$_ROOT/tools/native/linux_window.cpp" \
  "$XDG_OBJ" \
  "$OUT/libdxvk_native.a" "$NGX_LIB" \
  -o "$OUT/remix_windowed_render" \
  "${USD_ARR[@]}" "$USDPKG" -Wl,-rpath,"$(native_rel_rpath "$OUT" "$(dirname "$USDPKG")")" \
  -L"$USDLIB" -ltbb -L"$PYPLUG" -lpython3.12 \
  -Wl,-rpath,"$(native_rel_rpath "$OUT" "$USDLIB"):$(native_rel_rpath "$OUT" "$PYPLUG")" \
  -lwayland-client -lX11 -lxkbcommon \
  -lpthread -ldl -lvulkan -lz

"$_ROOT/tools/native/install_ai_runtime_libs.sh" "$OUT"
echo "Gotowe: $OUT/remix_windowed_render"
