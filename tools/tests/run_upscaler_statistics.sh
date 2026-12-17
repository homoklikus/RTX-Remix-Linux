#!/usr/bin/env bash
# Statistical evaluation of the independent temporal upscaler (stage 5, section 2).
#
# Every preset is rendered RUNS times (default 10) with the same scene, camera path,
# frame count and frame-index-based random sequence. Each run is a new process, so the
# temporal history always starts empty at frame 1 (history reset); timing excludes the
# first WARMUP frames.
#
# Two time regimes:
#   fixed  RTX_FRAME_TIME_DELTA_MS=16.667: the runtime's frame time is a constant, so
#          time-dependent filters (NRD's timeDeltaBetweenFrames and adaptive accumulation,
#          auto exposure) see the same input in every run -> quality metrics comparable.
#   wall   the runtime measures real frame times (as in the old test): shows how much of
#          the run-to-run spread comes from timing.
# Reference for the static camera: converged path tracing at native resolution
# (DXVK_USE_DENOISER_REFERENCE_MODE=1, REF_FRAMES accumulated frames, no upscaler),
# plus a half-length accumulation to measure the noise left in the reference.
#
# Usage: tools/tests/run_upscaler_statistics.sh [OUT]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-$ROOT/.data/tmp/upscaler-statistics/$(date +%Y%m%d-%H%M%S)}"
RUNS="${RUNS:-10}"; FRAMES="${FRAMES:-160}"; WARMUP="${WARMUP:-40}"; SAVE_LAST="${SAVE_LAST:-16}"
REF_FRAMES="${REF_FRAMES:-2048}"
W="${WIDTH:-1280}"; H="${HEIGHT:-720}"
BIN="${OFFSCREEN_BIN:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"
if [[ -f "$OUT/binary.sha256" ]] && ! sha256sum -c --status "$OUT/binary.sha256" 2>/dev/null; then
  echo "binary differs from $OUT/binary.sha256; use a new output directory" >&2; exit 1
fi
sha256sum "$BIN" > "$OUT/binary.sha256"

# render <dir> <frames> <orbit deg/frame> <env...> -- <rtx.conf lines...>
# A run that already produced its image is kept (the script can resume). A run that fails
# (crash, timeout) is moved to <dir>.failed-<n>, recorded in failures.tsv with its exit code,
# and repeated, at most twice; the failure count is part of the result.
render() {
  local dir="$1"
  if [[ -s "$dir/out.png" ]]; then return 0; fi
  local attempt rc
  for attempt in 1 2 3; do
    rc=0
    render_once "$@" || rc=$?
    [[ "$rc" == 0 && -s "$dir/out.png" ]] && return 0
    printf "%s\t%s\t%s\t%s\n" "${dir#"$OUT"/}" "$attempt" "$rc" "$(date +%H:%M:%S)" >> "$OUT/failures.tsv"
    echo "render failed (rc=$rc, attempt $attempt): ${dir#"$OUT"/}"
    mv "$dir" "$dir.failed-$attempt"
  done
  return 1
}

render_once() {
  local dir="$1" frames="$2" orbit="$3"; shift 3
  local envs=()
  while [[ $# -gt 0 && "$1" != "--" ]]; do envs+=("$1"); shift; done
  [[ "${1:-}" == "--" ]] && shift
  mkdir -p "$dir/rtx-remix/logs" "$dir/rtx-remix/captures"
  cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$dir/rtx-remix/captures/" 2>/dev/null || true
  : > "$dir/rtx.conf"
  for opt in "$@"; do echo "$opt" >> "$dir/rtx.conf"; done
  (cd "$dir" && env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE=1 \
     LD_LIBRARY_PATH="$PYPLUG:$USDLIB" OFFSCREEN_CAMERA_ORBIT="$orbit" OFFSCREEN_SAVE_LAST="$SAVE_LAST" \
     "${envs[@]}" timeout 600 "$BIN" "$W" "$H" "$frames" "$dir/out.png" domyslna domyslne --warmup "$WARMUP" \
     > "$dir/stdout.log" 2>&1) || { local rc=$?; cp -p "$dir/rtx-remix/logs/remix-dxvk.log" "$dir/dxvk.log" 2>/dev/null || true; rm -f "$dir"/*.dxvk-cache; return "$rc"; }
  cp -p "$dir/rtx-remix/logs/remix-dxvk.log" "$dir/dxvk.log" 2>/dev/null || true
  rm -f "$dir"/*.dxvk-cache
}

COMMON=("rtx.graphicsPreset = 4" "rtx.dlssPreset = 2" "rtx.qualityDLSS = 2")
declare -A PRESET=(
  [native]="rtx.upscalerType = 0"
  [tue_ultraperf]="rtx.upscalerType = 4|rtx.xess.preset = 0"
  [tue_performance]="rtx.upscalerType = 4|rtx.xess.preset = 1"
  [tue_balanced]="rtx.upscalerType = 4|rtx.xess.preset = 2"
  [tue_quality]="rtx.upscalerType = 4|rtx.xess.preset = 3"
  [taau_half]="rtx.upscalerType = 3|rtx.resolutionScale = 0.5"
  [dlss_rr]="rtx.upscalerType = 1"
)
ORDER=(native tue_ultraperf tue_performance tue_balanced tue_quality taau_half dlss_rr)

echo "== reference (converged path tracing, $REF_FRAMES and $((REF_FRAMES / 2)) frames)"
for n in "$REF_FRAMES" "$((REF_FRAMES / 2))"; do
  render "$OUT/reference-$n" "$((n + 8))" 0 DXVK_USE_DENOISER_REFERENCE_MODE=1 \
    RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE="$n" RTX_FRAME_TIME_DELTA_MS=16.667 \
    -- "${COMMON[@]}" "rtx.upscalerType = 0"
done

for regime in fixed wall; do
  tenv=(); [[ "$regime" == fixed ]] && tenv=(RTX_FRAME_TIME_DELTA_MS=16.667)
  for motion in static orbit; do
    orbit=0; [[ "$motion" == orbit ]] && orbit=0.5
    for p in "${ORDER[@]}"; do
      IFS='|' read -ra conf <<< "${PRESET[$p]}"
      for r in $(seq 1 "$RUNS"); do
        render "$OUT/$regime/$motion/$p/run$r" "$FRAMES" "$orbit" "${tenv[@]}" -- "${COMMON[@]}" "${conf[@]}"
      done
      echo "$regime $motion $p done"
    done
  done
done
python3 "$ROOT/tools/tests/upscaler_statistics.py" "$OUT" | tee "$OUT/statistics.txt"
