#!/usr/bin/env bash
# Buduje i uruchamia testy cyklu zycia natywnego RTX Remix Runtime.
#
# Uzycie:
#   tools/native/run_runtime_lifecycle_tests.sh
#   NATIVE_SANITIZE=address,undefined tools/native/run_runtime_lifecycle_tests.sh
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
BIN="$OUT/runtime_lifecycle_tests"
CYCLES="${LIFECYCLE_CYCLES:-100}"
ACTIVE_ITERS="${LIFECYCLE_ACTIVE_ITERS:-5}"
VALIDATION="${VALIDATION:-1}"
SCENARIO_TIMEOUT="${SCENARIO_TIMEOUT:-900}"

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

echo "== Budowa testow cyklu zycia: $BIN"
g++ "${CXXFLAGS[@]}" "$_ROOT/tools/native/tests/runtime_lifecycle_tests.cpp" \
  "$OUT/libdxvk_native.a" "$NGX_LIB" -o "$BIN" \
  "${USD_ARR[@]}" "$USDPKG" -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$(dirname "$USDPKG")")" -L"$USDLIB" -ltbb -L"$PYPLUG" -lpython3.12 \
  -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$USDLIB"):$(native_rel_rpath "$(dirname "$BIN")" "$PYPLUG")" \
  -lpthread -ldl -lvulkan -lz

if [[ -x "$_ROOT/tools/native/install_ai_runtime_libs.sh" ]]; then
  "$_ROOT/tools/native/install_ai_runtime_libs.sh" "$OUT"
fi

# Srodowisko testow: pelna diagnostyka i opcjonalne warstwy walidacji.
if [[ "$VALIDATION" == "1" ]]; then
  export VK_LAYER_PATH="${VK_LAYER_PATH:-$_ROOT/.data/vulkan-validation}"
  export DXVK_ENABLE_VALIDATION_LAYERS="${DXVK_ENABLE_VALIDATION_LAYERS:-1}"
fi
RSS_LIMIT_KB="${LIFECYCLE_RSS_LIMIT_KB:-65536}"
if [[ -n "${SAN_FLAGS[*]:-}" ]]; then
  RSS_LIMIT_KB="${LIFECYCLE_RSS_LIMIT_KB:-0}"
  export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=1:halt_on_error=1}"
  # Relative path without spaces (project path contains spaces; LSAN_OPTIONS
  # tokenization splits on spaces). Copied into each scenario workdir.
  export LSAN_OPTIONS="${LSAN_OPTIONS:-exitcode=23}:suppressions=lsan.supp"
  export UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1:print_stacktrace=1}"
fi

WORKROOT="${RTX_TEST_RUN_DIR:-$RTX_REMIX_DATA_DIR/tmp/test-runs/$(date +%Y%m%d-%H%M%S)}/lifecycle"
if [[ -n "${NATIVE_SANITIZE:-}" && "${NATIVE_SANITIZE}" != "0" && "${NATIVE_SANITIZE}" != "false" ]]; then
  WORKROOT="${WORKROOT}-san-$(echo "$NATIVE_SANITIZE" | tr ', ' '__')"
fi
if [[ "$VALIDATION" != "1" ]]; then
  WORKROOT="${WORKROOT}-novalidation"
fi
mkdir -p "$WORKROOT"

fails=0
run_scenario() {
  local name="$1"
  local expected_shutdowns="$2"
  shift 2
  local dir="$WORKROOT/$name"
  mkdir -p "$dir/rtx-remix/logs"
  if [[ -f "$_ROOT/tools/native/tests/lsan.supp" ]]; then
    cp "$_ROOT/tools/native/tests/lsan.supp" "$dir/lsan.supp"
  fi
  local out="$dir/output.log"
  local rc=0
  echo "== Scenariusz: $name"
  if [[ -n "${LIFECYCLE_EXTRA_ENV:-}" ]]; then
    # shellcheck disable=SC2086
    (cd "$dir" && "$_ROOT/tools/native/run_with_backtrace.sh" "$SCENARIO_TIMEOUT" "$dir/scenario" "$out" -- \
      env $LIFECYCLE_EXTRA_ENV "$BIN" "$@") || rc=$?
  else
    (cd "$dir" && "$_ROOT/tools/native/run_with_backtrace.sh" "$SCENARIO_TIMEOUT" "$dir/scenario" "$out" -- \
      "$BIN" "$@") || rc=$?
  fi
  local dxvkLog="$dir/rtx-remix/logs/remix-dxvk.log"
  echo "   katalog: $dir, rc=$rc"
  grep -E "SCENARIO|SUMMARY|RESOURCE (baseline|final)|FAIL|FATAL" "$out" | tail -20 || true

  if [[ "$rc" != "0" ]]; then
    echo "FAIL $name: proces zakonczyl sie rc=$rc"
    tail -40 "$out" || true
    [[ -f "$dxvkLog" ]] && tail -40 "$dxvkLog" || true
    fails=$((fails + 1))
    return
  fi

  if grep -q "common device objects were not disposed of" "$out" "$dxvkLog" 2>/dev/null; then
    echo "FAIL $name: wykryto niezamkniete CommonDeviceObject"
    grep -n "common device objects were not disposed of" "$out" "$dxvkLog" 2>/dev/null || true
    fails=$((fails + 1))
  fi

  if grep -qE "Validation Error|VUID-" "$out" "$dxvkLog" 2>/dev/null; then
    echo "FAIL $name: blad walidacji Vulkan"
    grep -nE "Validation Error|VUID-" "$out" "$dxvkLog" 2>/dev/null | head -40 || true
    fails=$((fails + 1))
  fi

  local shutdowns=0
  if [[ -f "$dxvkLog" ]]; then
    shutdowns="$(grep -cE "Shutting down the native RTX runtime|Zamykanie natywnego runtime RTX" "$dxvkLog" || true)"
  fi
  if [[ "$shutdowns" != "$expected_shutdowns" ]]; then
    echo "FAIL $name: liczba teardownow=$shutdowns, oczekiwana=$expected_shutdowns"
    fails=$((fails + 1))
  else
    echo "OK $name: teardowny=$shutdowns/$expected_shutdowns"
  fi
}

# 100 cykli + warmup; prewarming wylaczony, aby test skupial sie na cyklu
# zycia device/workerow/zasobow ( aktywny prewarming testuje active-workers).
# Cykle: prewarming wylaczony tylko dla tego scenariusza (aktywny prewarming
# testuje scenariusz active-workers). run_scenario przyjmuje opcjonalne env.
LIFECYCLE_CYCLES_ENV="RTX_ASYNC_SHADER_PREWARMING=${LIFECYCLE_CYCLES_PREWARM:-0}"

# Cykle (warmup + CYCLES), z wylaczonym prewarmingiem.
LIFECYCLE_EXTRA_ENV="$LIFECYCLE_CYCLES_ENV" \
  run_scenario cycles "$((CYCLES + 1))" --scenario cycles --cycles "$CYCLES" --with-context --rss-limit-kb "$RSS_LIMIT_KB"
unset LIFECYCLE_EXTRA_ENV

# Aktywne watki robocze + RtxContext/zasoby GPU, zamykanie w trakcie pracy.
LIFECYCLE_EXTRA_ENV="RTX_ASYNC_SHADER_PREWARMING=1" \
  run_scenario active-workers "$ACTIVE_ITERS" --scenario active-workers --cycles "$ACTIVE_ITERS"
unset LIFECYCLE_EXTRA_ENV

# Rownolegle i wielokrotne zamykanie + kolejne urzadzenie po zniszczeniu.
run_scenario concurrent-shutdown 2 --scenario concurrent-shutdown

if [[ "$fails" != "0" ]]; then
  echo "WYNIK: FAIL ($fails)"
  exit 1
fi
echo "WYNIK: OK"
