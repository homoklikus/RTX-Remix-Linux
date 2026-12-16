#!/usr/bin/env bash
# Buduje i uruchamia testy odczytu paczek RTX IO (.pkg) przez natywny runtime
# (AssetDataManager + dekompresja GDeflate 1.0 na CPU).
#
# Uzycie:
#   tools/native/run_asset_package_tests.sh
#   NATIVE_SANITIZE=address,undefined tools/native/run_asset_package_tests.sh
#
# Wymaga wczesniejszego zbudowania archiwum libdxvk_native.a w katalogu
# NATIVE_BUILD_DIR (domyslnie .data/native/dxvk-core) tym samym zestawem flag
# sanitizerow (NATIVE_SANITIZE).
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
# shellcheck source=/dev/null
source "$_ROOT/tools/env.sh"

SRC="$_ROOT/sources/dxvk-remix"
OUT="${NATIVE_BUILD_DIR:-$_ROOT/.data/native/dxvk-core}"
USDLIB="$_ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$_ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
USDPKG="$_ROOT/.data/native/usd-plugins/usdg/usdg.so"
NGX_LIB="$SRC/submodules/dlss/lib/Linux_x86_64/libnvsdk_ngx.a"
BIN="$OUT/asset_package_tests"

SAN_FLAGS=()
if [[ "${NATIVE_SANITIZE:-0}" != "0" && "${NATIVE_SANITIZE:-0}" != "false" && -n "${NATIVE_SANITIZE:-}" ]]; then
  _san="$NATIVE_SANITIZE"
  if [[ "$_san" == "1" || "$_san" == "true" ]]; then _san="address"; fi
  SAN_FLAGS=(-fsanitize="$_san" -fno-omit-frame-pointer -O1)
  if [[ "$_san" == *undefined* ]]; then SAN_FLAGS+=(-fno-sanitize-recover=all); fi
  unset _san
fi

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
  -I"$OUT" -I"$_ROOT/.data/native/dxvk-shaders" -I"$_ROOT/.data/native/dxvk-fonts"
  -I"$_ROOT/.data/native/dxvk-mdl"
)
CXXFLAGS=(-std=c++17 -fPIC -O2 -g -DNDEBUG -w -Wno-changes-meaning
  "${NATIVE_ARCH_FLAGS[@]}"
  "${SAN_FLAGS[@]}"
  -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}")

mapfile -t USD_ARR < <(ls "$USDLIB"/libusd_*.so)

echo "== Budowa testow paczek: $BIN"
g++ "${CXXFLAGS[@]}" "$_ROOT/tools/native/tests/asset_package_tests.cpp" \
  "$OUT/libdxvk_native.a" "$NGX_LIB" -o "$BIN" \
  "${USD_ARR[@]}" "$USDPKG" -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$(dirname "$USDPKG")")" -L"$USDLIB" -ltbb -L"$PYPLUG" -lpython3.12 \
  -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$USDLIB"):$(native_rel_rpath "$(dirname "$BIN")" "$PYPLUG")" \
  -lpthread -ldl -lvulkan -lz

# Dane: paczka zbudowana natywnym packagerem i wzorzec rozpakowany ekstraktorem
# Windows (tools/tests/rtxio_roundtrip_test.sh; bez Wine wzorcem jest wynik
# natywnego ekstraktora sprawdzony wzgledem danych wejsciowych).
WORK="${RTXIO_ROUNDTRIP_DIR:-${RTX_TEST_RUN_DIR:-$RTX_REMIX_DATA_DIR/tmp/test-runs/$(date +%Y%m%d-%H%M%S)}/rtxio-roundtrip}"
if [[ ! -f "$WORK/lin/mod.pkg" ]]; then
  RTXIO_ROUNDTRIP_DIR="$WORK" RTXIO_TEST_BIG="${RTXIO_TEST_BIG:-1}" "$_ROOT/tools/tests/rtxio_roundtrip_test.sh"
fi
REF="$WORK/out-win-win"; [[ -d "$REF" ]] || REF="$WORK/out-lin-lin"

# Uszkodzona kopia: zmienione bajty w danych skompresowanych kazdego bloba.
BAD="$WORK/bad-$(date +%H%M%S)"; mkdir -p "$BAD"
python3 - "$WORK/lin/mod.pkg" "$BAD/mod.pkg" <<'PY'
import struct, sys
d = bytearray(open(sys.argv[1], "rb").read())
_, _, dic = struct.unpack_from("<IIQ", d, 0)
nres, nblob = struct.unpack_from("<HH", d, dic)
o = dic + 4 + 20 * nres
for i in range(nblob):
    q, size, _ = struct.unpack_from("<QII", d, o + 16 * i)
    off = q & ((1 << 40) - 1)
    for k in range(off + 8 + size // 2, off + size, max(1, size // 16)):
        d[k] ^= 0xA5
open(sys.argv[2], "wb").write(d)
PY

echo "== Uruchomienie: $BIN"
"$BIN" "$WORK/lin" "$REF" "$BAD"
