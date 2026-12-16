#!/usr/bin/env bash
# Image quality and cost of the upscalers in the Remix renderer (offscreen test
# scene, 1280x720 output), in particular the independent Linux temporal
# upscaler that runs in the XeSS slot (rtx.upscalerType = 4).
#
# For every upscaler: static camera and orbiting camera (0.5 deg/frame),
# final image + last 8 frames, median frame time. Reference: no upscaling
# (native resolution, rtx.upscalerType = 0). Metrics: tools/tests/upscaler_metrics.py.
#
# Usage: tools/tests/run_upscaler_evaluation.sh [out dir]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-$ROOT/.data/tmp/upscaler-eval/$(date +%Y%m%d-%H%M%S)}"
FRAMES="${FRAMES:-160}"
mkdir -p "$OUT"
Q="$ROOT/tools/tests/nrc_quick_render.sh"
export WIDTH="${WIDTH:-1280}" HEIGHT="${HEIGHT:-720}" MODE=1

run() { # name upscalerType orbit [extra conf...]
  local name="$1" type="$2" orbit="$3"; shift 3
  echo "== $name"
  OFFSCREEN_SAVE_LAST=8 OFFSCREEN_CAMERA_ORBIT="$orbit" "$Q" "$OUT" "$name" "$FRAMES" \
    "rtx.graphicsPreset = 4" "rtx.dlssPreset = 2" "rtx.upscalerType = $type" "rtx.xess.preset = 2" "rtx.qualityDLSS = 2" "$@"
}

for motion in static orbit; do
  orbit=0
  [[ "$motion" == orbit ]] && orbit=0.5
  run "native_$motion" 0 "$orbit"
  run "tue_$motion" 4 "$orbit"
  run "taau_$motion" 3 "$orbit" "rtx.resolutionScale = 0.5"
  run "dlss_$motion" 1 "$orbit"
done
# Other presets of the independent upscaler (static camera).
run tue_quality_static 4 0 "rtx.xess.preset = 3"
run tue_ultraperf_static 4 0 "rtx.xess.preset = 0"

python3 "$ROOT/tools/tests/upscaler_metrics.py" "$OUT" | tee "$OUT/metrics.txt"
