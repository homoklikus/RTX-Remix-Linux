#!/usr/bin/env bash
# Buduje i uruchamia izolowany test natywnego delegata HdRemix.so:
# rejestracja pluginu USD, render sceny, 5 cykli delegata/runtime oraz
# zapytanie o pozycję świata i picking przez eksportowane API C.
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
source "$_ROOT/tools/env.sh"

SRC="$_ROOT/sources/dxvk-remix"
PLUGIN_DIR="${HDREMIX_PLUGIN_OUT:-$RTX_REMIX_DATA_DIR/native/hdremix}"
SCENE="${HDREMIX_TEST_SCENE:-$_ROOT/tools/native/tests/hdremix_test_scene.usda}"
OUT_DIR="$_ROOT/.data/native/tests/hdremix"
BIN="$OUT_DIR/hdremix_plugin_test"
PNG="$OUT_DIR/plugin_test.png"
CYCLES="${HDREMIX_TEST_CYCLES:-5}"
FRAMES="${HDREMIX_TEST_FRAMES:-2}"
WIDTH="${HDREMIX_TEST_WIDTH:-320}"
HEIGHT="${HDREMIX_TEST_HEIGHT:-180}"
USDLIB="$(ls -d "$RTX_REMIX_BUILD_DIR"/linux-x86_64/release/extscache/omni.usd.libs-*/bin 2>/dev/null | head -1)"
PYPLUG="$(ls -d "$RTX_REMIX_DATA_DIR"/packman/chk/kit-kernel/*/kernel/plugins 2>/dev/null | head -1)"
USDPKG="$RTX_REMIX_DATA_DIR/native/usd-plugins/usdg/usdg.so"

if [[ -x "$_ROOT/tools/native/install_ai_runtime_libs.sh" ]]; then
  "$_ROOT/tools/native/install_ai_runtime_libs.sh" "$PLUGIN_DIR"
fi
if [[ ! -f "$PLUGIN_DIR/HdRemix.so" ]]; then
  echo "Brak $PLUGIN_DIR/HdRemix.so (uruchom tools/native/build_hdremix_plugin.sh)" >&2
  exit 1
fi
if [[ ! -d "$USDLIB" ]]; then
  echo "Brak bibliotek USD w $USDLIB" >&2
  exit 1
fi

mkdir -p "$OUT_DIR"
mapfile -t USD_ARR < <(ls "$USDLIB"/libusd_*.so)

echo "== Budowa testu HdRemix: $BIN"
g++ -std=c++17 -O2 -g -I"$_ROOT/.data/src/OpenUSD-25.11" -I"$_ROOT/.data/src/oneTBB-2021.13.0/include" -I"$USD_CONFIG_INC" \
  "$_ROOT/tools/native/tests/hdremix_plugin_test.cpp" \
  -o "$BIN" "${USD_ARR[@]}" -L"$(dirname "$USDPKG")" -l:usdg.so -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$(dirname "$USDPKG")")" \
  -L"$USDLIB" -L"$PYPLUG" -lpython3.12 \
  -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$USDLIB"):$(native_rel_rpath "$(dirname "$BIN")" "$PYPLUG")" \
  -ltbb -lz -ldl -lpthread

export LD_LIBRARY_PATH="$USDLIB:$PYPLUG${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export VK_ICD_FILENAMES="${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/nvidia_icd.json}"
export PXR_PLUGINPATH_NAME="$RTX_REMIX_DATA_DIR/native/usd-plugins/usdg${PXR_PLUGINPATH_NAME:+:$PXR_PLUGINPATH_NAME}"

echo "== Uruchomienie testu HdRemix (cykle=$CYCLES)"
LOG="$OUT_DIR/plugin_test.log"
set +e
"$_ROOT/tools/native/run_with_backtrace.sh" 180 "$OUT_DIR/plugin_test" "$LOG" -- \
  "$BIN" "$PLUGIN_DIR" "$SCENE" "$PNG" \
  "$FRAMES" "$WIDTH" "$HEIGHT" "$CYCLES" 1
rc=$?
set -e
cat "$LOG"
if [[ "$rc" != "0" ]]; then
  echo "FAIL: hdremix_plugin_test rc=$rc" >&2
  exit "$rc"
fi
if ! grep -q "PROBE queries OK" "$LOG"; then
  echo "FAIL: brak potwierdzenia zapytań świata/pickingu" >&2
  exit 1
fi
if ! grep -q "PROBE errors_clean=1" "$LOG"; then
  echo "FAIL: USD zgłosił błędy" >&2
  exit 1
fi
echo "WYNIK: OK"
