#!/usr/bin/env bash
# Determinism of the main rendering configurations before and after the RTXDI
# reprojection-confidence fix (stage 5). RUNS independent processes per configuration,
# constant frame time (RTX_FRAME_TIME_DELTA_MS) and the frame-index-based random sequence;
# every run starts with empty temporal history. Output: results.tsv (binary, config, run,
# rc, sha256, seconds) and per-run images/logs.
# Configurations: DLSS-RR, DLSS-SR + NRD, NRD at native resolution, no denoiser, TAA-U,
# the independent temporal upscaler, the independent NRC (integrator mode 2), ReSTIR GI,
# unequal and equal RTXDI spatial/disocclusion sample counts, and an orbiting camera.
# Usage: tools/diag/rtxdi_fix_determinism.sh <out> <runs> <name=binary>...
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; RUNS="$2"; shift 2
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"; R="$OUT/results.tsv"
[[ -f "$R" ]] || printf "binary\tconfig\trun\trc\tsha256\tseconds\n" > "$R"
P="rtx.graphicsPreset = 4"; D="rtx.dlssPreset = 2"
declare -A CONF=(
  [rr]="$P|$D|rtx.upscalerType = 1|rtx.enableRayReconstruction = True"
  [dlsssr_nrd]="$P|$D|rtx.upscalerType = 1|rtx.enableRayReconstruction = False"
  [nrd_native]="$P|$D|rtx.upscalerType = 0"
  [nodenoise]="$P|$D|rtx.upscalerType = 0|rtx.useDenoiser = False"
  [taau]="$P|$D|rtx.upscalerType = 3|rtx.resolutionScale = 0.5"
  [tue]="$P|$D|rtx.upscalerType = 4|rtx.xess.preset = 2"
  [nrd_di_equal]="$P|$D|rtx.upscalerType = 0|rtx.di.spatialSamples = 2|rtx.di.disocclusionSamples = 2"
  [nrd_di_1_4]="$P|$D|rtx.upscalerType = 0|rtx.di.spatialSamples = 1|rtx.di.disocclusionSamples = 4"
  [nrd_orbit]="$P|$D|rtx.upscalerType = 0"
  [rr_orbit]="$P|$D|rtx.upscalerType = 1|rtx.enableRayReconstruction = True"
)
declare -A MODE=([rr]=1 [dlsssr_nrd]=1 [nrd_native]=1 [nodenoise]=1 [taau]=1 [tue]=1 [nrd_di_equal]=1 [nrd_di_1_4]=1 [nrd_orbit]=1 [rr_orbit]=1)
CONFIGS=(${DIAG_CONFIGS:-rr dlsssr_nrd nrd_native nodenoise taau tue nrd_di_equal nrd_di_1_4 nrd_orbit rr_orbit nrc restir_gi})
for spec in "$@"; do
  name="${spec%%=*}"; bin="${spec#*=}"
  sha256sum "$bin" > "$OUT/binary-$name.sha256"
  for cfg in "${CONFIGS[@]}"; do
    case "$cfg" in
      nrc) conf="$P|$D|rtx.upscalerType = 1|rtx.enableRayReconstruction = True"; mode=2 ;;
      restir_gi) conf="$P|$D|rtx.upscalerType = 0"; mode=1 ;;
      *) conf="${CONF[$cfg]}"; mode="${MODE[$cfg]}" ;;
    esac
    orbit=0; [[ "$cfg" == *orbit* ]] && orbit=0.5
    for r in $(seq 1 "$RUNS"); do
      w="$OUT/$name/$cfg/run$r"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
      cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null
      IFS='|' read -ra lines <<< "$conf"; printf "%s\n" "${lines[@]}" > "$w/rtx.conf"
      t0=$SECONDS; rc=0
      (cd "$w" && env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE="$mode" RTX_FRAME_TIME_DELTA_MS=16.667 \
         OFFSCREEN_CAMERA_ORBIT="$orbit" LD_LIBRARY_PATH="$PYPLUG:$USDLIB" \
         timeout 300 "$bin" 640 360 40 "$w/out.png" domyslna domyslne > "$w/stdout.log" 2>&1) || rc=$?
      cp -p "$w/rtx-remix/logs/remix-dxvk.log" "$w/dxvk.log" 2>/dev/null; rm -rf "$w/rtx-remix" "$w"/*.dxvk-cache
      sha="-"; [[ -s "$w/out.png" ]] && sha=$(sha256sum "$w/out.png" | awk '{print $1}')
      printf "%s\t%s\t%s\t%s\t%s\t%s\n" "$name" "$cfg" "$r" "$rc" "$sha" "$((SECONDS - t0))" >> "$R"
    done
    echo "$name $cfg: $(awk -F'\t' -v n="$name" -v c="$cfg" '$1==n && $2==c && $4==0 {print $5}' "$R" | sort -u | wc -l) distinct of $RUNS"
  done
done
