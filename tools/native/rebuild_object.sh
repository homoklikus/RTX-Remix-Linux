#!/usr/bin/env bash
# Rekompiluje pojedynczy plik natywnego runtime i podmienia obiekt w archiwum.
#
# Uzycie: tools/native/rebuild_object.sh src/dxvk/dxvk_adapter.cpp
#
# Flagi sa identyczne jak w build_dxvk_native.sh, dzieki czemu obiekt jest
# ABI-zgodny z reszta archiwum. Skrypt sluzy do szybkiej iteracji; pelny
# build (build_dxvk_native.sh) pozostaje zrodlem prawdy.
set -euo pipefail

_SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
ROOT="$(cd "$_SCRIPT_DIR/../.." && pwd -P)"
SRC="$ROOT/sources/dxvk-remix"
OUT="${NATIVE_BUILD_DIR:-$ROOT/.data/native/dxvk-core}"
OBJ="$OUT/obj"
SHADERS="$ROOT/.data/native/dxvk-shaders"

FILE="${1:?podaj sciezke pliku wzgledem sources/dxvk-remix}"
OBJFILE="$OBJ/$(echo "$FILE" | tr '/' '_').o"

INC=(
  -I"$SRC/src"
  -I"$SRC/src/d3d9"
  -I"$SRC/src/lssusd"
  -I"$SRC/src/util"
  -I"$SRC/src/dxvk"
  -I"$SRC/src/dxvk/rtx_render"
  -I"$SRC/src/dxvk/shaders"
  -I"$SRC/src/usd-plugins/usdg/include"
  -I"$SRC/include"
  -I"$SRC/include/platform"
  -I"$SRC/public/include"
  -I"$SRC/submodules"
  -I"$SRC/submodules/rtxdi/rtxdi-sdk/include"
  -I"$SRC/submodules/dlss/include"
  -I"$SRC/submodules/nrc/Include"
  -I"$SRC/submodules/nvapi"
  -I"$SRC/src/tracy"
  -I"$ROOT/.data/src/OpenUSD-25.11"
  -I"$ROOT/.data/src/oneTBB-2021.13.0/include"
  -I"$ROOT/sources/nrd/Include"
  -I"$USD_CONFIG_INC"
  -I"$OUT"
  -I"$SHADERS"
  -I"$ROOT/.data/native/dxvk-fonts"
  -I"$ROOT/.data/native/dxvk-mdl"
)
DEFS=(-DNOMINMAX -D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR -DNDEBUG)
# Beta extensions as upstream meson.build (VK_NV_present_metering); NATIVE_BETA=0 builds without them.
[[ "${NATIVE_BETA:-1}" == 1 ]] && DEFS+=(-DVK_ENABLE_BETA_EXTENSIONS)
# Jak w build_dxvk_native.sh: RTX IO GDeflate na CPU.
INC+=(-I"$ROOT/.data/src/DirectStorage/GDeflate/3rdparty/libdeflate")
DEFS+=(-DWITH_GDEFLATE_CPU)
# RTX IO loader (rtx.io.enabled): Linux backend rtx_io_linux.cpp, GPU
# decompression through VK_NV_memory_decompression, CPU decoding otherwise.
DEFS+=(-DWITH_RTXIO)
# Crash reports (util_sentry_linux.cpp): sentry-native 0.15.3, breakpad backend,
# no network transport; built by build_sentry_native.sh.
SENTRY_OUT="$ROOT/.data/native/sentry-native"
if [[ ! -f "$SENTRY_OUT/lib/libsentry.a" ]]; then
  "$_SCRIPT_DIR/build_sentry_native.sh"
fi
INC+=(-I"$SENTRY_OUT/include")
DEFS+=(-DSENTRY_API=)
# OpenXR (dxvk_openxr_linux.cpp): headers of the Khronos OpenXR SDK 1.1.65
# (Apache-2.0); the loader is opened at run time (libopenxr_loader.so.1).
OPENXR_INC="$ROOT/.data/tools/openxr-sdk-1.1.65/include"
if [[ -f "$OPENXR_INC/openxr/openxr_platform.h" ]]; then
  INC+=(-I"$OPENXR_INC")
  DEFS+=(-DDXVK_OPENXR_LINUX)
else
  echo "UWAGA: brak naglowkow OpenXR ($OPENXR_INC) - dostawca rozszerzen OpenXR pominiety" >&2
  OPENXR_MISSING=1
fi
# Aftermath na Linuksie: oficjalne naglowki rtx-remix-aftermath (packman,
# .data/deps/aftermath-headers). Biblioteka nie jest dolaczana; runtime uzywa
# kopii juz zaladowanej w procesie (Kit) albo wskazanej w RTX_AFTERMATH_LIB.
AFTERMATH_INC="$ROOT/.data/deps/aftermath-headers/include"
if [[ -f "$AFTERMATH_INC/GFSDK_Aftermath_GpuCrashDump.h" ]]; then
  INC+=(-I"$AFTERMATH_INC")
  DEFS+=(-DDXVK_AFTERMATH_LINUX)
fi
SIMD=("${NATIVE_ARCH_FLAGS[@]}")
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
# Independent NRC (rtx_nrc_linux.cpp): compute shaders -> SPIR-V headers in $OUT/nrc_linux.
"$_SCRIPT_DIR/build_nrc_linux_shaders.sh" "$OUT"

CXXFLAGS=(-std=c++17 -fPIC -O2 -g -w -Wno-changes-meaning "${SAN_FLAGS[@]}" -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}" "${DEFS[@]}" "${SIMD[@]}")

cd "$SRC"
if [[ "$FILE" == *.c ]]; then
  gcc -std=c11 -fPIC -O2 -w "${SAN_FLAGS[@]}" "${INC[@]}" -c "$FILE" -o "$OBJFILE"
else
  g++ "${CXXFLAGS[@]}" -c "$FILE" -o "$OBJFILE"
fi

ar r "$OUT/libdxvk_native.a" "$OBJFILE"
echo "zaktualizowano: $OBJFILE"
