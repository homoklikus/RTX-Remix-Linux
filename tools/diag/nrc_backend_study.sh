#!/usr/bin/env bash
# Stage 6 NRC study: Tensor Core NRC vs fp32 NRC vs Importance Sampling, ReSTIR GI and SHaRC in the
# full Remix renderer. Integrators: is (mode 0), restir (1), nrc_fp32 (2, RTX_NRC_LINUX_BACKEND=fp32),
# nrc_tensor (2, RTX_NRC_LINUX_BACKEND=tensor), sharc (3). Needs a binary with the Importance
# Sampled preset fix (before it, mode 0 under a graphics preset silently ran SHaRC).
# Part A (cost): 720p/1080p/1440p/2160p x scenes default, manylights, interior, bounces8; FRAMES
#   frames; median/p95 frame time, NRC GPU split (RTX_NRC_LINUX_PROFILE=1 for both NRC backends),
#   peak process VRAM (nvidia-smi, every 0.5 s).
# Part B (quality, 720p): final frame vs the converged path-traced references of
#   REF_DIR (B-<scene>-ref.png from tools/diag/nrc_scene_study.sh): PSNR, SSIM, MAE, bias;
#   convergence (frames 30/60/120/240) and temporal stability (mean absolute change between the
#   last 8 frames, static camera); OFFSCREEN_UNORM_TARGET=1 so saved intermediate frames are
#   encoded once. Resumable: rows already in results.tsv with rc 0 are skipped.
# Usage: tools/diag/nrc_backend_study.sh <out> <ref dir> [A|B|AB]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; REF_DIR="$2"; PARTS="${3:-AB}"
BIN="${OFFSCREEN_BIN:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
FRAMES="${FRAMES:-240}"
SCENES=(${STUDY_SCENES:-default manylights interior bounces8})
QSCENES=(${STUDY_QUALITY_SCENES:-default manylights interior bounces8 dynamic})
INTEGRATORS=(${STUDY_INTEGRATORS:-is restir nrc_fp32 nrc_tensor sharc})
RESOLUTIONS=(${STUDY_RESOLUTIONS:-1280x720 1920x1080 2560x1440 3840x2160})
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"; R="$OUT/results.tsv"
[[ -f "$R" ]] || printf "part\tscene\tintegrator\tresolution\trc\tmedian_ms\tp95_ms\tvram_peak_mib\tnrc_total_ms\tnrc_infer_ms\tnrc_build_ms\tnrc_train_ms\tnrc_adam_ms\tbackend\tseconds\n" > "$R"
sha256sum "$BIN" > "$OUT/binary.sha256"
nvidia-smi --query-gpu=name,driver_version --format=csv,noheader > "$OUT/gpu.txt" 2>/dev/null

integrator_env() { case "$1" in
  is) echo RTX_INTEGRATE_INDIRECT_MODE=0 ;; restir) echo RTX_INTEGRATE_INDIRECT_MODE=1 ;;
  nrc_fp32) printf "RTX_INTEGRATE_INDIRECT_MODE=2\nRTX_NRC_LINUX_BACKEND=fp32\nRTX_NRC_LINUX_PROFILE=1\n" ;;
  nrc_tensor) printf "RTX_INTEGRATE_INDIRECT_MODE=2\nRTX_NRC_LINUX_BACKEND=tensor\nRTX_NRC_LINUX_PROFILE=1\n" ;;
  sharc) echo RTX_INTEGRATE_INDIRECT_MODE=3 ;; esac; }
scene_env() { case "$1" in
  manylights) echo OFFSCREEN_SCENE=manylights ;; interior|bounces8) echo OFFSCREEN_SCENE=interior ;;
  dynamic) echo OFFSCREEN_GEOMETRY_MOVE_FRAME=120 ;; esac; }
# Graphics preset Custom (4): every other preset overrides rtx.pathMaxBounces and similar settings
# from rtx.conf (measured: interior and bounces8 gave identical images under the Auto preset).
scene_conf() { echo "rtx.graphicsPreset = ${STUDY_PRESET:-4}"; if [[ "$1" == bounces8 ]]; then echo "rtx.pathMaxBounces = 8"; fi; }
done_row() { awk -F'\t' -v p="$1" -v s="$2" -v m="$3" -v r="$4" '$1==p && $2==s && $3==m && $4==r && $5==0 {f=1} END{exit !f}' "$R"; }
render() { # name scene integrator WxH frames [extra env...]
  local name="$1" scene="$2" integ="$3" res="$4" frames="$5"; shift 5
  local w="$OUT/work/$name"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
  cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null
  scene_conf "$scene" > "$w/rtx.conf"
  local -a envs=(RTX_ENABLE_ASYNC_COMPILATION=0 RTX_FRAME_TIME_DELTA_MS=16.667 OFFSCREEN_BENCHMARK_TRACE=1 LD_LIBRARY_PATH="$PYPLUG:$USDLIB")
  local e
  while read -r e; do [[ -n "$e" ]] && envs+=("$e"); done < <(integrator_env "$integ"; scene_env "$scene")
  envs+=("$@")
  (cd "$w" && exec env "${envs[@]}" timeout 1200 "$BIN" "${res%x*}" "${res#*x}" "$frames" "$OUT/$name.png" domyslna domyslne > "$w/stdout.log" 2>&1) &
  local pid=$! peak=0 m
  while kill -0 "$pid" 2>/dev/null; do
    # graphics (Vulkan) processes are listed only by "nvidia-smi -q -d PIDS", not by --query-compute-apps
    # the renderer is the child of timeout (pid)
    m=$(nvidia-smi -q -d PIDS 2>/dev/null | awk -v p=" $pid $(pgrep -P "$pid" | tr '\n' ' ')" '/Process ID/ {cur=$NF} /Used GPU Memory/ && index(p, " " cur " ") {print $(NF-1); exit}')
    [[ -n "$m" && "$m" -gt "$peak" ]] && peak=$m
    sleep 0.5
  done
  wait "$pid"; local rc=$?
  cp -p "$w/rtx-remix/logs/remix-dxvk.log" "$w/dxvk.log" 2>/dev/null
  rm -rf "${w:?}/rtx-remix"; rm -f "${w:?}"/*.dxvk-cache
  echo "$peak" > "$w/vram_peak"
  return $rc
}
nrc_split() {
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
print("\t".join([g("total"), g("inference"), g("records"), g("training"), g("optimizer")]), end="")
PY
}
backend_of() { grep -h -o "backend: [A-Za-z0-9 ]*" "$1" 2>/dev/null | head -1 | sed 's/backend: //; s/ (cooperative.*//; s/ /_/g'; }

if [[ "$PARTS" == *A* ]]; then
  for res in "${RESOLUTIONS[@]}"; do for scene in "${SCENES[@]}"; do for integ in "${INTEGRATORS[@]}"; do
    done_row A "$scene" "$integ" "$res" && continue
    name="A-$scene-$integ-$res"; t0=$SECONDS
    render "$name" "$scene" "$integ" "$res" "$FRAMES"; rc=$?
    w="$OUT/work/$name"
    j=$(grep -h BENCHMARK_JSON "$w/stdout.log" | tail -1)
    med=$(sed -nE 's/.*"median_ms":([0-9.]+).*/\1/p' <<< "$j"); p95=$(sed -nE 's/.*"p95_ms":([0-9.]+).*/\1/p' <<< "$j")
    split="-	-	-	-	-"; be="-"
    [[ "$integ" == nrc_* ]] && { split=$(nrc_split "$w/dxvk.log"); be=$(backend_of "$w/dxvk.log"); }
    printf "A\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n" "$scene" "$integ" "$res" "$rc" "${med:--}" "${p95:--}" "$(cat "$w/vram_peak")" "$split" "${be:--}" "$((SECONDS - t0))" >> "$R"
    echo "A $scene $integ $res rc=$rc median ${med:--} ms vram $(cat "$w/vram_peak") MiB ${be}"
  done; done; done
fi
if [[ "$PARTS" == *B* ]]; then
  res=1280x720
  # References made here with the same preset and the same output encoding (UNORM target) as
  # the measured renders, unless REF_DIR already holds them.
  for scene in "${QSCENES[@]}"; do
    [[ -s "$REF_DIR/B-$scene-ref.png" ]] && continue
    renv=(DXVK_USE_DENOISER_REFERENCE_MODE=1 RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE="${REF_FRAMES:-2048}" OFFSCREEN_UNORM_TARGET=1)
    [[ "$scene" == dynamic ]] && renv+=(OFFSCREEN_GEOMETRY_MOVE_FRAME=0)
    # mode 1 (ReSTIR GI) is only the path tracer of the reference accumulation
    STUDY_REF=1 render "B-$scene-refrun" "${scene/dynamic/default}" restir "$res" "$(( ${REF_FRAMES:-2048} + 8 ))" "${renv[@]}"
    mkdir -p "$REF_DIR"; cp -p "$OUT/B-$scene-refrun.png" "$REF_DIR/B-$scene-ref.png"
    echo "B reference $scene"
  done
  for scene in "${QSCENES[@]}"; do for integ in "${INTEGRATORS[@]}"; do
    done_row B "$scene" "$integ" "$res" && continue
    name="B-$scene-$integ"; t0=$SECONDS
    render "$name" "$scene" "$integ" "$res" "$FRAMES" OFFSCREEN_UNORM_TARGET=1 OFFSCREEN_SAVE_EVERY=30 OFFSCREEN_SAVE_LAST=8; rc=$?
    be="-"; [[ "$integ" == nrc_* ]] && be=$(backend_of "$OUT/work/$name/dxvk.log")
    printf "B\t%s\t%s\t%s\t%s\t-\t-\t%s\t-\t-\t-\t-\t-\t%s\t%s\n" "$scene" "$integ" "$res" "$rc" "$(cat "$OUT/work/$name/vram_peak")" "${be:--}" "$((SECONDS - t0))" >> "$R"
    echo "B $scene $integ rc=$rc"
  done; done
  python3 - "$OUT" "$REF_DIR" <<'PY' > "$OUT/quality.txt" 2>&1
import glob, json, os, re, sys
import numpy as np
from PIL import Image
from skimage.metrics import structural_similarity
out, refdir = sys.argv[1:3]
L = lambda p: np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)
res = {}
print("scene       integrator  PSNR    SSIM    MAE    bias   | PSNR@30  @60   @120  @210 | temporal MAD (last 8 frames)")
for scene in ("default", "manylights", "interior", "bounces8", "dynamic"):
    rp = os.path.join(refdir, f"B-{scene}-ref.png")
    if not os.path.exists(rp): continue
    R = L(rp)
    for integ in ("is", "restir", "nrc_fp32", "nrc_tensor", "sharc"):
        p = os.path.join(out, f"B-{scene}-{integ}.png")
        if not os.path.exists(p): continue
        A = L(p)
        frames = {int(re.search(r"_f(\d{4})\.png$", f).group(1)): f for f in glob.glob(os.path.join(out, f"B-{scene}-{integ}_f[0-9][0-9][0-9][0-9].png"))}
        conv = {n: psnr(L(frames[n]), R) for n in (30, 60, 120, 210) if n in frames}
        last = sorted(n for n in frames if n > 230)
        mad = float(np.mean([np.abs(L(frames[a]) - L(frames[b])).mean() for a, b in zip(last, last[1:])])) if len(last) > 1 else float("nan")
        q = {"psnr": psnr(A, R), "ssim": float(structural_similarity(A, R, channel_axis=2, data_range=255)),
             "mae": float(np.abs(A - R).mean()), "bias": float((A - R).mean()), "conv": conv, "temporal_mad": mad}
        res.setdefault(scene, {})[integ] = q
        c = " ".join(f"{conv.get(n, float('nan')):6.2f}" for n in (30, 60, 120, 210))
        print(f"{scene:<11} {integ:<10} {q['psnr']:6.2f} {q['ssim']:.4f} {q['mae']:6.3f} {q['bias']:+6.3f} | {c} | {mad:.3f}")
json.dump(res, open(os.path.join(out, "quality.json"), "w"), indent=1)
PY
  cat "$OUT/quality.txt"
fi
echo "done $(date +%T)"
