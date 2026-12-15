#!/usr/bin/env bash
# Buduje i weryfikuje natywna biblioteke runtime dxvk-remix.
#
# 1. Waski runtime (.so): loader Vulkan + sonda urzadzenia; linkowany z
#    -Wl,--no-undefined i testowany przez dlopen(RTLD_NOW).
# 2. Pelne archiwum: linkowanie z OpenUSD/TBB/Python i klasyfikacja brakujacych
#    symboli (raport do .data/native/dxvk-core/link-report.txt).
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
SRC="$_ROOT/sources/dxvk-remix"
OBJ="$_ROOT/.data/native/dxvk-core/obj"
OUT="${NATIVE_BUILD_DIR:-$_ROOT/.data/native/dxvk-core}"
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
USDLIB="$_ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$_ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
NGX_LIB="$SRC/submodules/dlss/lib/Linux_x86_64/libnvsdk_ngx.a"

INC=(
  -I"$SRC/src" -I"$SRC/src/d3d9" -I"$SRC/src/util" -I"$SRC/src/dxvk"
  -I"$SRC/src/dxvk/rtx_render" -I"$SRC/src/dxvk/shaders" -I"$SRC/src/spirv"
  -I"$SRC/include" -I"$SRC/include/platform" -I"$SRC/public/include"
  -I"$SRC/submodules" -I"$SRC/submodules/rtxdi/rtxdi-sdk/include"
  -I"$SRC/submodules/dlss/include" -I"$SRC/submodules/nrc/Include"
  -I"$SRC/submodules/nvapi" -I"$SRC/src/tracy"
  -I"$_ROOT/.data/src/OpenUSD-25.11" -I"$_ROOT/.data/src/oneTBB-2021.13.0/include"
  -I"$_ROOT/sources/nrd/Include" -I"$USD_CONFIG_INC"
  -I"$OUT" -I"$_ROOT/.data/native/dxvk-shaders" -I"$_ROOT/.data/native/dxvk-fonts"
)
CXXFLAGS=(-std=c++17 -fPIC -O2 -DNDEBUG -w -Wno-changes-meaning "${SAN_FLAGS[@]}"
          -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}")

echo "== Waski runtime (loader Vulkan + sonda urzadzenia)"
g++ "${CXXFLAGS[@]}" -shared "$_ROOT/tools/native/remix_native_runtime.cpp" \
  "$OBJ/src_vulkan_vulkan_loader.cpp.o" "$OBJ/src_vulkan_vulkan_names.cpp.o" \
  -o "$OUT/libruntime_probe.so" -Wl,--no-undefined -lvulkan -lpthread -ldl

echo "== Klasyfikacja brakujacych symboli pelnego runtime"
mapfile -t USD_ARR < <(ls "$USDLIB"/libusd_*.so)
g++ "${CXXFLAGS[@]}" -shared "$_ROOT/tools/native/remix_device_probe.cpp" \
  "$OUT/libdxvk_native.a" "$NGX_LIB" -o "$OUT/libdxvk_native_full.so" -Wl,--no-undefined \
  "${USD_ARR[@]}" "$_ROOT/.data/native/usd-plugins/usdg/usdg.so" -Wl,-rpath,"$(native_rel_rpath "$OUT" "$(dirname "$_ROOT/.data/native/usd-plugins/usdg/usdg.so")")" -L"$USDLIB" -ltbb -L"$PYPLUG" -lpython3.12 \
  -Wl,-rpath,"$(native_rel_rpath "$OUT" "$USDLIB"):$(native_rel_rpath "$OUT" "$PYPLUG")" -lpthread -ldl -lvulkan \
  > "$OUT/link-report.txt" 2>&1 || true

grep "undefined reference" "$OUT/link-report.txt" 2>/dev/null \
  | sed 's/.*undefined reference to //' | c++filt \
  | sed -E 's/\(.*//' | sed -E 's/^(dxvk::[A-Za-z_0-9:]+).*/\1/' \
  | sort | uniq -c | sort -rn > "$OUT/link-missing.txt" || true

echo "Brakujace symbole (grupowo):"
head -20 "$OUT/link-missing.txt" 2>/dev/null || echo "  brak"

gcc "$_ROOT/tools/native/dlopen_test.c" -o "$_ROOT/.data/native/dlopen_test" -ldl
echo "== dlopen(RTLD_NOW)"
"$_ROOT/.data/native/dlopen_test" "$OUT/libruntime_probe.so" || true
