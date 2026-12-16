#!/usr/bin/env bash
# Vulkan validation (VK_LAYER_KHRONOS_validation 1.4.309, .data/vulkan-validation)
# of the code paths added in stage 5:
#   - independent NRC (RTX_INTEGRATE_INDIRECT_MODE=2, training + inference + resolve);
#   - temporal upscaler in the XeSS slot (rtx.upscalerType = 4), Balanced and Quality;
#   - DLSS Frame Generation 4x in the windowed demo with generated-frame capture
#     (RTX_DLFG_CAPTURE_DIR) and the camera orbit.
# A run fails on any "Validation Error" / VUID in its logs. Synchronisation
# validation is not enabled (DXVK_ENABLE_VALIDATION_LAYER_EXTENDED_VALIDATION=0),
# as in run_offscreen_regression.sh.
#
# Usage: tools/tests/run_stage5_validation.sh [out dir]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-${RTX_TEST_RUN_DIR:+$RTX_TEST_RUN_DIR/stage5-validation}}"
OUT="${OUT:-$ROOT/.data/tmp/stage5-validation/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$OUT"
export VK_LAYER_PATH="${VK_LAYER_PATH:-$ROOT/.data/vulkan-validation}"
export DXVK_ENABLE_VALIDATION_LAYERS=1
export DXVK_ENABLE_VALIDATION_LAYER_EXTENDED_VALIDATION=0
Q="$ROOT/tools/tests/nrc_quick_render.sh"
fail=0

verdict() { # name log...
  local name="$1"; shift
  local n
  n=$(cat "$@" 2>/dev/null | grep -cE "Validation Error|VUID-")
  local loaded
  loaded=$(cat "$@" 2>/dev/null | grep -c "VK_LAYER_KHRONOS_validation")
  if [[ "$loaded" -eq 0 ]]; then
    echo "FAIL $name: validation layer not loaded"; fail=1
  elif [[ "$n" -ne 0 ]]; then
    echo "FAIL $name: $n validation messages"; fail=1
    cat "$@" | grep -E "Validation Error|VUID-" | sort | uniq -c | sort -rn | head -10
  else
    echo "PASS $name (layer loaded, 0 validation messages)"
  fi
}

MODE=2 timeout 300 "$Q" "$OUT" nrc 30 > /dev/null 2>&1
verdict "independent NRC" "$OUT/nrc.log" "$OUT/nrc.dxvk.log"

for preset in 2 3; do
  MODE=1 timeout 300 "$Q" "$OUT" "tue_p$preset" 30 "rtx.graphicsPreset = 4" "rtx.dlssPreset = 2" \
    "rtx.upscalerType = 4" "rtx.xess.preset = $preset" > /dev/null 2>&1
  verdict "temporal upscaler preset $preset" "$OUT/tue_p$preset.log" "$OUT/tue_p$preset.dxvk.log"
done

BIN="$ROOT/.data/native/dxvk-core/remix_windowed_render"
if [[ -n "${WAYLAND_DISPLAY:-}${DISPLAY:-}" ]]; then
  mkdir -p "$OUT/dlfg-capture"
  ( cd "$(dirname "$BIN")" && RTX_DLFG_CAPTURE_DIR="$OUT/dlfg-capture" RTX_DLFG_CAPTURE_FROM=10 RTX_DLFG_CAPTURE_COUNT=2 \
      timeout 300 "$BIN" 1280 720 30 --dlfg-frames 3 --orbit-step 0.05 ) > "$OUT/dlfg.log" 2>&1
  cp -p "$(dirname "$BIN")/rtx-remix/logs/remix-dxvk.log" "$OUT/dlfg.dxvk.log" 2>/dev/null || true
  verdict "DLSS FG 4x with capture" "$OUT/dlfg.log" "$OUT/dlfg.dxvk.log"
  ls "$OUT/dlfg-capture" | grep -c "^gen_" | sed 's/^/captured generated frames: /'
else
  echo "SKIP DLSS FG: no graphical session"
fi
exit $fail
