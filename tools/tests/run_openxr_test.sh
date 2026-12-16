#!/usr/bin/env bash
# OpenXR extension negotiation of the native runtime (dxvk_openxr_linux.cpp).
#
# SIMULATION ONLY: uses Monado 25.1.0 (built in .data/tools/monado-25.1.0,
# in-process runtime, BSL-1.0) with its simulated head-mounted display
# (SIMULATED_ENABLE=1) and its null compositor (XRT_COMPOSITOR_NULL=1: only
# extension negotiation is tested, nothing is presented to a headset), and the
# Khronos OpenXR loader 1.1.65 built in
# .data/tools/openxr-sdk-1.1.65. No physical headset is involved; a run on a
# real device (Monado with hardware, SteamVR) has not been done.
#
# Checks, on remix_offscreen_render:
#   1. no runtime configured   -> query skipped, no OpenXR instance;
#   2. RTX_OPENXR=0 with runtime -> query skipped;
#   3. simulated HMD           -> runtime and system reported, instance and
#      device extension lists received and requested, render without errors;
#   4. RTX_OPENXR=1, no runtime -> reported, render continues without VR extensions.
#
# Usage: tools/tests/run_openxr_test.sh [out dir]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-${RTX_TEST_RUN_DIR:+$RTX_TEST_RUN_DIR/openxr}}"
OUT="${OUT:-$ROOT/.data/tmp/openxr-test/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$OUT"
LOADER="$ROOT/.data/tools/openxr-sdk-1.1.65/install/lib"
MANIFEST="$ROOT/.data/tools/monado-25.1.0/install/share/openxr/1/openxr_monado.json"
Q="$ROOT/tools/tests/nrc_quick_render.sh"
[[ -f "$LOADER/libopenxr_loader.so.1" && -f "$MANIFEST" ]] || { echo "FAIL: OpenXR loader or Monado missing"; exit 1; }

fail=0
check() { # name log expected-regex [forbidden-regex]
  local name="$1" log="$2" want="$3" forbid="${4:-}"
  local ok=1
  grep -Eq "$want" "$log" || ok=0
  [[ -n "$forbid" ]] && grep -Eq "$forbid" "$log" && ok=0
  grep -q " err: " "$log" && ok=0
  if (( ok )); then echo "PASS $name"; else echo "FAIL $name"; fail=1; fi
}
run() { # name env...
  local name="$1"; shift
  env -u XR_RUNTIME_JSON XDG_CONFIG_HOME="$OUT/empty-config" "$@" MODE=0 timeout 100 "$Q" "$OUT" "$name" 20 > /dev/null 2>&1
  grep -i "openxr" "$OUT/$name.dxvk.log" > "$OUT/$name.openxr.txt" || true
}
mkdir -p "$OUT/empty-config"

run none
check "no runtime configured: query skipped" "$OUT/none.dxvk.log" "OpenXR: no runtime configured" "OpenXR: runtime "

run disabled XR_RUNTIME_JSON="$MANIFEST" RTX_OPENXR=0 RTX_OPENXR_LOADER="$LOADER/libopenxr_loader.so.1"
check "RTX_OPENXR=0: query skipped" "$OUT/disabled.dxvk.log" "OpenXR" "OpenXR: runtime "

run simulated XR_RUNTIME_JSON="$MANIFEST" SIMULATED_ENABLE=1 XRT_COMPOSITOR_NULL=1 RTX_OPENXR_LOADER="$LOADER/libopenxr_loader.so.1"
check "simulated HMD: runtime + system" "$OUT/simulated.dxvk.log" "OpenXR: runtime Monado"
check "simulated HMD: instance extensions" "$OUT/simulated.dxvk.log" "OpenXR: runtime requires Vulkan instance extensions: "
check "simulated HMD: device extensions" "$OUT/simulated.dxvk.log" "OpenXR: runtime requires Vulkan device extensions: "

# Forced query with no runtime available (no manifest anywhere, RTX_OPENXR=1):
# the loader finds no runtime; this must be reported and the render must go on.
# (Monado itself cannot serve "runtime without HMD": with no hardware it falls
# back to its simulated HMD even with SIMULATED_ENABLE=0.)
run forced-noruntime RTX_OPENXR=1 RTX_OPENXR_LOADER="$LOADER/libopenxr_loader.so.1"
check "forced query, no runtime: reported, render continues" "$OUT/forced-noruntime.dxvk.log" "OpenXR: the runtime could not be loaded|OpenXR: xrCreateInstance failed" "OpenXR: runtime requires"
[[ -s "$OUT/forced-noruntime.png" ]] && echo "PASS forced query, no runtime: image written" || { echo "FAIL forced query, no runtime: no image"; fail=1; }

for f in "$OUT"/*.openxr.txt; do echo "== $(basename "$f")"; sed 's/^\[[^]]*\] //' "$f"; done
exit $fail
