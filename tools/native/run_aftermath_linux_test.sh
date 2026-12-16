#!/usr/bin/env bash
# Linux Aftermath integration test (tools/native/tests/aftermath_linux_test.cpp).
# Runs without any Aftermath library: checks clean failure, the dump writers and
# that a device comes up when Aftermath is requested. No GPU fault is provoked.
# The in-Kit check (library already loaded by omni.gpu_foundation) is part of
# tools/tests/run_aftermath_kit_check.sh.
set -uo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
source "$_ROOT/tools/env.sh"
[[ -f "$_ROOT/.data/deps/aftermath-headers/include/GFSDK_Aftermath_GpuCrashDump.h" ]] || { echo "SKIP: Aftermath headers missing (.data/deps/aftermath-headers)"; exit 0; }

SRC="$_ROOT/sources/dxvk-remix"
OUT="${NATIVE_BUILD_DIR:-$_ROOT/.data/native/dxvk-core}"
USDLIB="$_ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$_ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
USDPKG="$_ROOT/.data/native/usd-plugins/usdg/usdg.so"
NGX_LIB="$SRC/submodules/dlss/lib/Linux_x86_64/libnvsdk_ngx.a"
BIN="$OUT/aftermath_linux_test"
RUN="${RTX_TEST_RUN_DIR:+$RTX_TEST_RUN_DIR/aftermath-linux}"; RUN="${RUN:-$RTX_REMIX_DATA_DIR/tmp/aftermath-test/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$RUN"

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
EXTRA_DEFS=()
if [[ -f "$_ROOT/.data/deps/aftermath-headers/include/GFSDK_Aftermath_GpuCrashDump.h" ]]; then
  INC+=(-I"$_ROOT/.data/deps/aftermath-headers/include"); EXTRA_DEFS+=(-DDXVK_AFTERMATH_LINUX)
fi
# Same defines as the archive (build_dxvk_native.sh): RtxIo's layout depends on them.
CXXFLAGS=(-std=c++17 -fPIC -O2 -g -DNDEBUG -DNOMINMAX -D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR
  -DWITH_GDEFLATE_CPU -DWITH_RTXIO "${EXTRA_DEFS[@]}" -w -Wno-changes-meaning "${NATIVE_ARCH_FLAGS[@]}"
  -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}")
mapfile -t USD_ARR < <(ls "$USDLIB"/libusd_*.so)

echo "== Build: $BIN"
g++ "${CXXFLAGS[@]}" "$_ROOT/tools/native/tests/aftermath_linux_test.cpp" \
  "$OUT/libdxvk_native.a" "$NGX_LIB" -o "$BIN" \
  "${USD_ARR[@]}" "$USDPKG" -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$(dirname "$USDPKG")")" -L"$USDLIB" -ltbb -L"$PYPLUG" -lpython3.12 \
  -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$USDLIB"):$(native_rel_rpath "$(dirname "$BIN")" "$PYPLUG")" \
  -lpthread -ldl -lvulkan -lz || exit 1
"$_ROOT/tools/native/install_ai_runtime_libs.sh" "$OUT" >/dev/null 2>&1 || true

echo "== Run"
env -u RTX_AFTERMATH_LIB "$BIN" "$RUN" 2>&1 | tee "$RUN/aftermath_linux_test.log" | grep -vE "^[0-9:. ]*(info|debug|trace):"
exit "${PIPESTATUS[0]}"
