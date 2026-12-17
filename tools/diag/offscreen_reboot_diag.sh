#!/usr/bin/env bash
# Diagnostics of the offscreen reference difference (stage 5, section 1).
# Runs one fixed matrix of offscreen renders with frozen binaries, so that the
# same matrix can be repeated after a reboot without rebuilding anything:
#   base       20 identical main renders per binary (as run_offscreen_regression.sh)
#   raw        1 render with raw buffer dumps after frames 1, 2, 10 and 40
#   view-<n>   debug views (intermediate buffers on the output: G-buffer, noisy and
#              denoised radiance, ReSTIR GI stages, DLSS-RR inputs, composite, tonemap)
#   feat-<x>   stages switched off one at a time (upscaler, ray reconstruction,
#              integrator, bounces, post effects, white material, single frame)
#   env-<x>    process environment (ASLR off, malloc perturbation, no driver shader
#              cache, larger environment block); stage-5 binary only, 3 runs each
# Usage: tools/diag/offscreen_reboot_diag.sh <frozen dir> <output dir> [binary names...]
# The frozen dir holds bin/remix_offscreen_render.<name>; default names: stage5 stage4.
# Nothing here touches references, the build or the user's settings.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
FROZEN="$1"; OUT="$2"; shift 2
NAMES=("$@"); [[ ${#NAMES[@]} -eq 0 ]] && NAMES=(stage5 stage4)
BASE_RUNS="${DIAG_BASE_RUNS:-20}"
mkdir -p "$OUT"
RESULTS="$OUT/results.tsv"
[[ -f "$RESULTS" ]] || printf "binary\tcase\trun\trc\tsha256\tseconds\n" > "$RESULTS"

USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
export RTX_ENABLE_ASYNC_COMPILATION=0
export VK_ICD_FILENAMES="${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/nvidia_icd.json}"
export LD_LIBRARY_PATH="$PYPLUG:$USDLIB${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

# render <binary> <case> <run> <frames> [env assignments...] [-- prefix command...]
render() {
  local name="$1" case="$2" run="$3" frames="$4"; shift 4
  local envs=() prefix=()
  local confs=()
  while [[ $# -gt 0 ]]; do
    if [[ "$1" == "--" ]]; then shift; prefix=("$@"); break; fi
    if [[ "$1" == conf:* ]]; then confs+=("${1#conf:}"); else envs+=("$1"); fi
    shift
  done
  local bin="$FROZEN/bin/remix_offscreen_render.$name"
  local work="$OUT/$name/$case/run$run"
  mkdir -p "$work/rtx-remix/logs" "$work/rtx-remix/captures"
  cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$work/rtx-remix/captures/" 2>/dev/null
  : > "$work/rtx.conf"
  local c; for c in "${confs[@]}"; do echo "$c" >> "$work/rtx.conf"; done
  local png="$work/out.png" t0=$SECONDS rc=0
  (cd "$work" && env RTX_INTEGRATE_INDIRECT_MODE=1 "${envs[@]}" "${prefix[@]}" \
     timeout 300 "$bin" 640 360 "$frames" "$png" domyslna domyslne > "$work/stdout.log" 2>&1) || rc=$?
  local sha="-"; [[ -s "$png" ]] && sha=$(sha256sum "$png" | awk '{print $1}')
  printf "%s\t%s\t%s\t%s\t%s\t%s\n" "$name" "$case" "$run" "$rc" "$sha" "$((SECONDS - t0))" >> "$RESULTS"
  # Keep the logs, drop the per-run shader/state caches only.
  rm -f "$work"/*.dxvk-cache
}

VIEWS=(23 16 271 21 32 42 100 101 106 107 120 121 124 125 130 131 132 133 150 157 161
       301 302 303 310 200 201 202 260)

PHASES="${DIAG_PHASES:-base raw views feat featd rawmin env}"
has() { [[ " $PHASES " == *" $1 "* ]]; }
for name in "${NAMES[@]}"; do
  has base && for i in $(seq 1 "$BASE_RUNS"); do render "$name" base "$i" 40; done
  mkdir -p "$OUT/$name/raw-dumps"
  has raw && render "$name" raw 1 40 OFFSCREEN_DUMP_RAW_DIR="$OUT/$name/raw-dumps" OFFSCREEN_DUMP_RAW_FRAMES=1,2,10,40
  [[ "${DIAG_SMOKE:-0}" == 1 ]] && continue
  # Debug views (index through DXVK_RTX_DEBUG_VIEW_INDEX), default settings otherwise.
  has views && for v in "${VIEWS[@]}"; do
    for r in 1 2; do render "$name" "view-$v" "$r" 40 DXVK_RTX_DEBUG_VIEW_INDEX="$v"; done
  done
  # One stage changed at a time. The automatic graphics preset overrides several of these
  # options, so they go through rtx.conf with the Custom preset; NRD and other
  # time-dependent filters get a constant frame time so the runs are comparable.
  T=RTX_FRAME_TIME_DELTA_MS=16.667
  P="conf:rtx.graphicsPreset = 4"
  has feat && for r in 1 2; do
    render "$name" feat-custom "$r" 40 "$T" "$P"
    render "$name" feat-noupscaler "$r" 40 "$T" "$P" "conf:rtx.upscalerType = 0"
    render "$name" feat-taau "$r" 40 "$T" "$P" "conf:rtx.upscalerType = 3"
    render "$name" feat-norr "$r" 40 "$T" "$P" "conf:rtx.enableRayReconstruction = False"
    render "$name" feat-is "$r" 40 "$T" RTX_INTEGRATE_INDIRECT_MODE=0
    render "$name" feat-bounce1 "$r" 40 "$T" "$P" "conf:rtx.pathMaxBounces = 1" "conf:rtx.pathMinBounces = 1"
    render "$name" feat-nopostfx "$r" 40 "$T" "$P" "conf:rtx.postfx.enable = False"
    render "$name" feat-white "$r" 40 "$T" RTX_USE_WHITE_MATERIAL_MODE=1
    render "$name" feat-frame1 "$r" 1 "$T"
    render "$name" feat-nodenoise "$r" 40 "$T" "$P" "conf:rtx.upscalerType = 0" "conf:rtx.useDenoiser = False"
    render "$name" feat-nodenoise1 "$r" 1 "$T" "$P" "conf:rtx.upscalerType = 0" "conf:rtx.useDenoiser = False"
    render "$name" feat-accumulate64 "$r" 72 "$T" "$P" "conf:rtx.upscalerType = 0" \
      DXVK_USE_DENOISER_REFERENCE_MODE=1 RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE=64
    render "$name" feat-minimal "$r" 1 "$T" "$P" "conf:rtx.upscalerType = 0" "conf:rtx.useDenoiser = False" \
      "conf:rtx.pathMaxBounces = 1" "conf:rtx.pathMinBounces = 1" "conf:rtx.postfx.enable = False" RTX_INTEGRATE_INDIRECT_MODE=0
  done
  # Same with rtx.dlssPreset = Custom: with the default DLSS preset "On" the runtime sets
  # the upscaler back to DLSS (RtxOptions::updateUpscalerFromDlssPreset), so the feat-*
  # cases above that change the upscaler or the denoiser still render with DLSS-RR.
  D="conf:rtx.dlssPreset = 2"
  has featd && for r in 1 2; do
    render "$name" featd-custom "$r" 40 "$T" "$P" "$D"
    render "$name" featd-noupscaler "$r" 40 "$T" "$P" "$D" "conf:rtx.upscalerType = 0"
    render "$name" featd-taau "$r" 40 "$T" "$P" "$D" "conf:rtx.upscalerType = 3"
    render "$name" featd-dlsssr "$r" 40 "$T" "$P" "$D" "conf:rtx.upscalerType = 1" "conf:rtx.enableRayReconstruction = False"
    render "$name" featd-nodenoise "$r" 40 "$T" "$P" "$D" "conf:rtx.upscalerType = 0" "conf:rtx.useDenoiser = False"
    render "$name" featd-nodenoise1 "$r" 1 "$T" "$P" "$D" "conf:rtx.upscalerType = 0" "conf:rtx.useDenoiser = False"
    render "$name" featd-accumulate64 "$r" 72 "$T" "$P" "$D" "conf:rtx.upscalerType = 0" \
      DXVK_USE_DENOISER_REFERENCE_MODE=1 RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE=64
    render "$name" featd-minimal "$r" 1 "$T" "$P" "$D" "conf:rtx.upscalerType = 0" "conf:rtx.useDenoiser = False" \
      "conf:rtx.pathMaxBounces = 1" "conf:rtx.pathMinBounces = 1" "conf:rtx.postfx.enable = False" RTX_INTEGRATE_INDIRECT_MODE=0
    render "$name" featd-nrd-wallclock "$r" 40 "$P" "$D" "conf:rtx.upscalerType = 0"
  done
  # Raw buffers of the simplest configurations (frame-1 non-determinism, see featd-minimal).
  has rawmin && for r in 1 2; do
    mkdir -p "$OUT/$name/raw-minimal-$r" "$OUT/$name/raw-nodenoise-$r"
    render "$name" rawmin-minimal "$r" 1 "$T" "$P" "$D" "conf:rtx.upscalerType = 0" "conf:rtx.useDenoiser = False" \
      "conf:rtx.pathMaxBounces = 1" "conf:rtx.pathMinBounces = 1" "conf:rtx.postfx.enable = False" RTX_INTEGRATE_INDIRECT_MODE=0 \
      OFFSCREEN_DUMP_RAW_DIR="$OUT/$name/raw-minimal-$r" OFFSCREEN_DUMP_RAW_FRAMES=1
    render "$name" rawmin-nodenoise "$r" 40 "$T" "$P" "$D" "conf:rtx.upscalerType = 0" "conf:rtx.useDenoiser = False" \
      OFFSCREEN_DUMP_RAW_DIR="$OUT/$name/raw-nodenoise-$r" OFFSCREEN_DUMP_RAW_FRAMES=1,2,40
  done
done

if [[ " ${NAMES[*]} " == *" stage5 "* && "${DIAG_SMOKE:-0}" != 1 ]] && has env; then
  big=$(head -c 49152 /dev/zero | tr '\0' 'x')
  for i in 1 2 3; do
    render stage5 env-noaslr "$i" 40 -- setarch "$(uname -m)" -R
    render stage5 env-perturb165 "$i" 40 MALLOC_PERTURB_=165
    render stage5 env-perturb90 "$i" 40 MALLOC_PERTURB_=90
    render stage5 env-noshadercache "$i" 40 __GL_SHADER_DISK_CACHE=0 CUDA_CACHE_DISABLE=1
    render stage5 env-bigenv "$i" 40 DIAG_PADDING="$big"
  done
fi
echo "DIAG_DONE $OUT"
