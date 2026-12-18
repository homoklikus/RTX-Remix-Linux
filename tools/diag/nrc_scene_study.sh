#!/usr/bin/env bash
# NRC study (stage 5, section 7): the independent Linux NRC compared with Importance Sampling,
# ReSTIR GI and SHaRC on several scenes and resolutions, in the full Remix renderer.
#   scenes:  default (sun + sky), manylights (OFFSCREEN_SCENE=manylights, 64 sphere lights),
#            interior (closed room, 4 lamps), bounces8 (interior with rtx.pathMaxBounces = 8),
#            dynamic (default scene, geometry moves at frame DYN_FRAME),
#            lightswitch (default scene, sun/sky change at frame DYN_FRAME)
#   modes:   0 IS, 1 ReSTIR GI, 2 NRC, 3 SHaRC (RTX_INTEGRATE_INDIRECT_MODE)
# Part A (timing): every static scene/mode at 720p, 1080p, 1440p and 2160p, FRAMES frames, median
#   frame time (BENCHMARK_JSON); NRC runs also log the GPU split into inference, training-record
#   build, training and optimiser (RTX_NRC_LINUX_PROFILE=1, timestamp queries only).
# Part B (quality, 720p): converged path-traced reference per scene (reference mode, REF_FRAMES
#   accumulated frames; for dynamic/lightswitch the state after the change) and the final frame
#   of every mode compared with it (PSNR, SSIM, mean absolute error, bias). For dynamic and
#   lightswitch every 4th frame is saved: error vs frames since the change.
# Results: results.tsv, part B metrics in quality.json/quality.txt; resumable (skips done rows).
# Usage: tools/diag/nrc_scene_study.sh <out> [A|B|AB]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; PARTS="${2:-AB}"
BIN="${OFFSCREEN_BIN:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
FRAMES="${FRAMES:-240}"; REF_FRAMES="${REF_FRAMES:-2048}"; DYN_FRAME="${DYN_FRAME:-120}"
SCENES=(${STUDY_SCENES:-default manylights interior bounces8 dynamic lightswitch})
MODES=(${STUDY_MODES:-0 1 2 3})
RESOLUTIONS=(${STUDY_RESOLUTIONS:-1280x720 1920x1080 2560x1440 3840x2160})
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"; R="$OUT/results.tsv"
[[ -f "$R" ]] || printf "part\tscene\tmode\tresolution\trc\tmedian_ms\tp95_ms\tnrc_total_ms\tnrc_infer_ms\tnrc_build_ms\tnrc_train_ms\tnrc_adam_ms\tseconds\n" > "$R"
sha256sum "$BIN" > "$OUT/binary.sha256"
nvidia-smi --query-gpu=name,driver_version,vbios_version --format=csv,noheader > "$OUT/gpu.txt" 2>/dev/null

scene_env() { # scene -> env assignments (one per line)
  case "$1" in
    manylights) echo OFFSCREEN_SCENE=manylights ;;
    interior|bounces8) echo OFFSCREEN_SCENE=interior ;;
    dynamic) echo "OFFSCREEN_GEOMETRY_MOVE_FRAME=$DYN_FRAME" ;;
    lightswitch) echo "OFFSCREEN_LIGHT_SWITCH_FRAME=$DYN_FRAME" ;;
  esac
}
scene_conf() { if [[ "$1" == bounces8 ]]; then echo "rtx.pathMaxBounces = 8"; fi; }
done_row() { awk -F'\t' -v p="$1" -v s="$2" -v m="$3" -v r="$4" '$1==p && $2==s && $3==m && $4==r && $5==0 {f=1} END{exit !f}' "$R"; }

render() { # name scene mode WxH frames outpng [extra env...]
  local name="$1" scene="$2" mode="$3" res="$4" frames="$5" png="$6"; shift 6
  local w="$OUT/work/$name"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
  cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null
  scene_conf "$scene" > "$w/rtx.conf"
  local -a envs=(RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE="$mode" RTX_FRAME_TIME_DELTA_MS=16.667
                 OFFSCREEN_BENCHMARK_TRACE=1 LD_LIBRARY_PATH="$PYPLUG:$USDLIB")
  local e; while read -r e; do [[ -n "$e" ]] && envs+=("$e"); done < <(scene_env "$scene")
  envs+=("$@")
  local rc=0
  (cd "$w" && exec env "${envs[@]}" timeout 1200 "$BIN" "${res%x*}" "${res#*x}" "$frames" "$png" domyslna domyslne > "$w/stdout.log" 2>&1) || rc=$?
  cp -p "$w/rtx-remix/logs/remix-dxvk.log" "$w/dxvk.log" 2>/dev/null
  rm -rf "${w:?}/rtx-remix"; rm -f "${w:?}"/*.dxvk-cache
  return $rc
}
nrc_split() { # dxvk.log -> total infer build train adam (last profile line)
  local l; l=$(grep -h "GPU ms/frame: total" "$1" 2>/dev/null | tail -1)
  if [[ -z "$l" ]]; then printf -- "-\t-\t-\t-\t-"; return; fi
  python3 - "$l" <<'PY'
import re, sys
l = sys.argv[1]
def g(*keys):
    for k in keys:
        m = re.search(k + r"\s+([0-9.]+)", l)
        if m: return m.group(1)
    return "-"
print("\t".join([g("total"), g("inference"), g("build", "records"), g("training"), g("optimizer", "adam", "Adam")]), end="")
PY
}

if [[ "$PARTS" == *A* ]]; then
  for res in "${RESOLUTIONS[@]}"; do for scene in "${SCENES[@]}"; do
    [[ "$scene" == dynamic || "$scene" == lightswitch ]] && continue   # same cost as default
    for mode in "${MODES[@]}"; do
      done_row A "$scene" "$mode" "$res" && continue
      name="A-$scene-m$mode-$res"; t0=$SECONDS; extra=()
      [[ "$mode" == 2 ]] && extra=(RTX_NRC_LINUX_PROFILE=1)
      render "$name" "$scene" "$mode" "$res" "$FRAMES" "$OUT/$name.png" "${extra[@]}"; rc=$?
      j=$(grep -h BENCHMARK_JSON "$OUT/work/$name/stdout.log" | tail -1)
      med=$(sed -nE 's/.*"median_ms":([0-9.]+).*/\1/p' <<< "$j"); p95=$(sed -nE 's/.*"p95_ms":([0-9.]+).*/\1/p' <<< "$j")
      split="-	-	-	-	-"; [[ "$mode" == 2 ]] && split=$(nrc_split "$OUT/work/$name/dxvk.log")
      printf "A\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n" "$scene" "$mode" "$res" "$rc" "${med:--}" "${p95:--}" "$split" "$((SECONDS - t0))" >> "$R"
      echo "A $scene mode $mode $res rc=$rc median ${med:--} ms"
    done
  done; done
fi

if [[ "$PARTS" == *B* ]]; then
  res=1280x720
  for scene in "${SCENES[@]}"; do
    ref="$OUT/B-$scene-ref.png"
    if ! done_row B "$scene" ref "$res"; then
      t0=$SECONDS; renv=(DXVK_USE_DENOISER_REFERENCE_MODE=1 RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE="$REF_FRAMES")
      # reference of the state after the change: changed from the first frame
      case "$scene" in dynamic) renv+=(OFFSCREEN_GEOMETRY_MOVE_FRAME=0) ;; lightswitch) renv+=(OFFSCREEN_LIGHT_SWITCH_FRAME=0) ;; esac
      render "B-$scene-ref" "$scene" 1 "$res" "$((REF_FRAMES + 8))" "$ref" "${renv[@]}"; rc=$?
      printf "B\t%s\tref\t%s\t%s\t-\t-\t-\t-\t-\t-\t-\t%s\n" "$scene" "$res" "$rc" "$((SECONDS - t0))" >> "$R"
      echo "B $scene reference rc=$rc"
    fi
    for mode in "${MODES[@]}"; do
      done_row B "$scene" "$mode" "$res" && continue
      t0=$SECONDS; extra=()
      [[ "$scene" == dynamic || "$scene" == lightswitch ]] && extra=(OFFSCREEN_SAVE_EVERY=4)
      render "B-$scene-m$mode" "$scene" "$mode" "$res" "$FRAMES" "$OUT/B-$scene-m$mode.png" "${extra[@]}"; rc=$?
      printf "B\t%s\t%s\t%s\t%s\t-\t-\t-\t-\t-\t-\t-\t%s\n" "$scene" "$mode" "$res" "$rc" "$((SECONDS - t0))" >> "$R"
      echo "B $scene mode $mode rc=$rc"
    done
  done
  python3 "$ROOT/tools/diag/nrc_scene_study_metrics.py" "$OUT" > "$OUT/quality.txt" 2>&1
fi
echo "done $(date +%T)"
