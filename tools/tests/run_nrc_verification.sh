#!/usr/bin/env bash
# Verification of the independent Linux NRC (stage 5, section 5) against the other indirect
# lighting modes, with a converged path-traced reference.
#
# Modes (RTX_INTEGRATE_INDIRECT_MODE): is (0, importance sampling), restir_gi (1), nrc (2),
# sharc (3), plus two NRC ablations that show the network is trained and its output used:
#   nrc_notrain  rtx.neuralRadianceCache.trainCache = False (network never trained)
#   nrc_noquery  rtx.neuralRadianceCache.resolveAddNrcQueriedRadiance = False (predictions unused)
# Scenarios (fixed frame time 16.667 ms, no upscaler, default denoiser):
#   static    FRAMES frames, every SAVE_EVERY-th frame saved -> convergence curve
#   light     lighting set switched at frame SWITCH (OFFSCREEN_LIGHT_SWITCH_FRAME)
#   geometry  box moved at frame SWITCH (OFFSCREEN_GEOMETRY_MOVE_FRAME)
#   orbit     camera orbit 0.5 deg/frame (no converged reference: timing and stability)
# References: path tracing reference mode, REF_FRAMES accumulated frames, for the default
# scene, the switched lighting and the moved box. NRC runs write RTX_NRC_LINUX_TRACE
# (loss, records, iterations, parameter change). Peak GPU memory of the process is sampled
# with nvidia-smi every 0.5 s.
#
# Usage: tools/tests/run_nrc_verification.sh <out>   (env: RUNS, FRAMES, SWITCH, MODES, SCENARIOS)
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"
RUNS="${RUNS:-3}"; FRAMES="${FRAMES:-240}"; SWITCH="${SWITCH:-120}"; SAVE_EVERY="${SAVE_EVERY:-10}"
REF_FRAMES="${REF_FRAMES:-1024}"; W="${WIDTH:-1280}"; H="${HEIGHT:-720}"
MODES=(${MODES:-is restir_gi nrc sharc nrc_notrain nrc_noquery})
SCENARIOS=(${SCENARIOS:-static light geometry orbit})
BIN="${OFFSCREEN_BIN:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"
sha256sum "$BIN" > "$OUT/binary.sha256"
COMMON=("rtx.graphicsPreset = 4" "rtx.dlssPreset = 2" "rtx.upscalerType = 0")

# render <dir> <frames> <env...> -- <rtx.conf lines...>; skipped when <dir>/out.png exists
render() {
  local dir="$1" frames="$2"; shift 2
  [[ -s "$dir/out.png" ]] && return 0
  local envs=()
  while [[ $# -gt 0 && "$1" != "--" ]]; do envs+=("$1"); shift; done
  [[ "${1:-}" == "--" ]] && shift
  mkdir -p "$dir/rtx-remix/logs" "$dir/rtx-remix/captures"
  cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$dir/rtx-remix/captures/" 2>/dev/null || true
  : > "$dir/rtx.conf"; for opt in "$@"; do echo "$opt" >> "$dir/rtx.conf"; done
  # OFFSCREEN_UNORM_TARGET=1: every saved frame and the final image are encoded once, the same
  # way (see remix_offscreen_render.cpp), so the convergence curve is consistent.
  (cd "$dir" && exec env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_FRAME_TIME_DELTA_MS=16.667 OFFSCREEN_UNORM_TARGET=1 \
     LD_LIBRARY_PATH="$PYPLUG:$USDLIB" "${envs[@]}" timeout 900 "$BIN" "$W" "$H" "$frames" "$dir/out.png" \
     domyslna domyslne --warmup 20 > "$dir/stdout.log" 2>&1) &
  local pid=$! peak=0 m
  while kill -0 "$pid" 2>/dev/null; do
    for c in $(pgrep -P "$pid" 2>/dev/null) $(pgrep -f "$dir/out.png" 2>/dev/null); do
      m=$(nvidia-smi --query-compute-apps=pid,used_memory --format=csv,noheader,nounits 2>/dev/null \
          | awk -F', ' -v p="$c" '$1==p {print $2}')
      [[ -n "$m" && "$m" -gt "$peak" ]] && peak=$m
    done
    sleep 0.5
  done
  wait "$pid"; local rc=$?
  echo "$peak" > "$dir/vram_peak_mib.txt"
  echo "$rc" > "$dir/rc.txt"
  cp -p "$dir/rtx-remix/logs/remix-dxvk.log" "$dir/dxvk.log" 2>/dev/null || true
  rm -f "$dir"/*.dxvk-cache
  [[ "$rc" == 0 ]] || echo "render failed rc=$rc: ${dir#"$OUT"/}"
}

mode_of() { case "$1" in is) echo 0;; restir_gi) echo 1;; nrc|nrc_notrain|nrc_noquery) echo 2;; sharc) echo 3;; esac; }
conf_of() {
  case "$1" in
    nrc_notrain) echo "rtx.neuralRadianceCache.trainCache = False";;
    nrc_noquery) echo "rtx.neuralRadianceCache.resolveAddNrcQueriedRadiance = False";;
  esac
}

echo "== references ($REF_FRAMES frames)"
REFENV=(DXVK_USE_DENOISER_REFERENCE_MODE=1 RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE="$REF_FRAMES" RTX_INTEGRATE_INDIRECT_MODE=0)
render "$OUT/reference/static" "$((REF_FRAMES + 8))" "${REFENV[@]}" -- "${COMMON[@]}"
render "$OUT/reference/static-half" "$((REF_FRAMES / 2 + 8))" DXVK_USE_DENOISER_REFERENCE_MODE=1 \
  RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE="$((REF_FRAMES / 2))" RTX_INTEGRATE_INDIRECT_MODE=0 -- "${COMMON[@]}"
render "$OUT/reference/light" "$((REF_FRAMES + 8))" "${REFENV[@]}" OFFSCREEN_LIGHT_SWITCH_FRAME=0 -- "${COMMON[@]}"
render "$OUT/reference/geometry" "$((REF_FRAMES + 8))" "${REFENV[@]}" OFFSCREEN_GEOMETRY_MOVE_FRAME=0 -- "${COMMON[@]}"

for sc in "${SCENARIOS[@]}"; do
  scenv=(OFFSCREEN_SAVE_EVERY="$SAVE_EVERY")
  case "$sc" in
    light) scenv+=(OFFSCREEN_LIGHT_SWITCH_FRAME="$SWITCH") ;;
    geometry) scenv+=(OFFSCREEN_GEOMETRY_MOVE_FRAME="$SWITCH") ;;
    orbit) scenv=(OFFSCREEN_CAMERA_ORBIT=0.5 OFFSCREEN_SAVE_LAST=16) ;;
  esac
  for m in "${MODES[@]}"; do
    extra=(); c="$(conf_of "$m")"; [[ -n "$c" ]] && extra=("$c")
    for r in $(seq 1 "$RUNS"); do
      d="$OUT/$sc/$m/run$r"
      # The trace reads the network parameters back every 8 frames (about 0.5 s each), so
      # frame times of traced runs are not performance figures: NRC_TRACE=0 for timing runs.
      tenv=(); [[ "$m" == nrc* && "${NRC_TRACE:-1}" == 1 ]] && tenv=(RTX_NRC_LINUX_TRACE="$d/nrc_trace.tsv")
      render "$d" "$FRAMES" RTX_INTEGRATE_INDIRECT_MODE="$(mode_of "$m")" "${scenv[@]}" "${tenv[@]}" -- "${COMMON[@]}" "${extra[@]}"
    done
    echo "$sc $m done"
  done
done
python3 "$ROOT/tools/tests/nrc_verification_report.py" "$OUT" "$SWITCH" | tee "$OUT/report.txt"
