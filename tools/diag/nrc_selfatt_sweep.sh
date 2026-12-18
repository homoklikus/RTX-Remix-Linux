#!/usr/bin/env bash
# Stage 6, NRC self-training attenuation: sweep of rtx.neuralRadianceCache.selfTrainingAttenuation
# 0.0-1.0 with identical frame time (RTX_FRAME_TIME_DELTA_MS), fixed seeds (frame-index random
# sequence of the path tracer, constant NRC seed), configuration and render sequence; RUNS repeats
# per value. Quality against two converged path-traced references per scene: with the renderer's
# bounce limit (rtx.pathMaxBounces = 4, from the scene study) and with 15 bounces (made here), to
# tell bias against the truncated reference from bias against near-complete light transport
# (self-training adds energy of bounces beyond the limit).
# Usage: tools/diag/nrc_selfatt_sweep.sh <out> <scene study dir (B-<scene>-ref.png)> [backend]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; STUDY="$2"; BACKEND="${3:-fp32}"
BIN="${OFFSCREEN_BIN:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
RUNS="${RUNS:-3}"; FRAMES="${FRAMES:-240}"; REF_FRAMES="${REF_FRAMES:-2048}"
VALUES=(${VALUES:-0.0 0.25 0.5 0.6 0.7 0.75 0.8 0.9 1.0})
SCENES=(${SCENES:-default manylights interior})
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"; sha256sum "$BIN" > "$OUT/binary.sha256"
render() { # name scene "conf|conf" frames [env...]
  local name="$1" scene="$2" conf="$3" frames="$4"; shift 4
  [[ -s "$OUT/$name.png" ]] && return 0
  local w="$OUT/work/$name"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
  cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null
  # graphics preset Custom: other presets override rtx.pathMaxBounces from rtx.conf
  echo "rtx.graphicsPreset = 4" > "$w/rtx.conf"; if [[ -n "$conf" ]]; then IFS='|' read -ra l <<< "$conf"; printf "%s\n" "${l[@]}" >> "$w/rtx.conf"; fi
  local sc=""; [[ "$scene" != default ]] && sc="$scene"
  (cd "$w" && exec env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_FRAME_TIME_DELTA_MS=16.667 OFFSCREEN_SCENE="$sc" \
     RTX_NRC_LINUX_BACKEND="$BACKEND" LD_LIBRARY_PATH="$PYPLUG:$USDLIB" "$@" \
     timeout 1200 "$BIN" 1280 720 "$frames" "$OUT/$name.png" domyslna domyslne > "$w/stdout.log" 2>&1)
  local rc=$?; cp -p "$w/rtx-remix/logs/remix-dxvk.log" "$w/dxvk.log" 2>/dev/null
  rm -rf "${w:?}/rtx-remix"; rm -f "${w:?}"/*.dxvk-cache
  echo "$name rc=$rc"
}
for scene in "${SCENES[@]}"; do
  render "ref4-$scene" "$scene" "rtx.pathMaxBounces = 4" "$((REF_FRAMES + 8))" \
    RTX_INTEGRATE_INDIRECT_MODE=1 DXVK_USE_DENOISER_REFERENCE_MODE=1 RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE="$REF_FRAMES"
  render "ref15-$scene" "$scene" "rtx.pathMaxBounces = 15" "$((REF_FRAMES + 8))" \
    RTX_INTEGRATE_INDIRECT_MODE=1 DXVK_USE_DENOISER_REFERENCE_MODE=1 RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE="$REF_FRAMES"
  render "is15-$scene" "$scene" "rtx.pathMaxBounces = 15" "$FRAMES" RTX_INTEGRATE_INDIRECT_MODE=0
  render "is4-$scene" "$scene" "" "$FRAMES" RTX_INTEGRATE_INDIRECT_MODE=0
  for v in "${VALUES[@]}"; do for r in $(seq 1 "$RUNS"); do
    render "nrc-$scene-att$v-run$r" "$scene" "rtx.neuralRadianceCache.selfTrainingAttenuation = $v" "$FRAMES" RTX_INTEGRATE_INDIRECT_MODE=2
  done; done
done
python3 - "$OUT" "$STUDY" "$RUNS" <<'PY' | tee "$OUT/summary.txt"
import os, sys
import numpy as np
from PIL import Image
out, study, runs = sys.argv[1], sys.argv[2], int(sys.argv[3])
L = lambda p: np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)
for scene in ("default", "manylights", "interior"):
    r4p, r15p = os.path.join(out, f"ref4-{scene}.png"), os.path.join(out, f"ref15-{scene}.png")
    if not (os.path.exists(r4p) and os.path.exists(r15p)):
        continue
    R4, R15 = L(r4p), L(r15p)
    print(f"== {scene}: reference 15 vs 4 bounces: PSNR {psnr(R15, R4):.2f} dB, mean difference {(R15 - R4).mean():+.3f}")
    for name in ("is4", "is15"):
        p = os.path.join(out, f"{name}-{scene}.png")
        if os.path.exists(p):
            A = L(p); print(f"   {name:<12} vs ref4 {psnr(A, R4):6.2f} dB bias {(A - R4).mean():+.3f} | vs ref15 {psnr(A, R15):6.2f} dB bias {(A - R15).mean():+.3f}")
    vals = sorted({f.split("-att")[1].split("-run")[0] for f in os.listdir(out) if f.startswith(f"nrc-{scene}-att") and f.endswith(".png")}, key=float)
    for v in vals:
        ims = [L(os.path.join(out, f"nrc-{scene}-att{v}-run{r}.png")) for r in range(1, runs + 1) if os.path.exists(os.path.join(out, f"nrc-{scene}-att{v}-run{r}.png"))]
        if not ims: continue
        p4 = [psnr(a, R4) for a in ims]; p15 = [psnr(a, R15) for a in ims]
        b4 = np.mean([(a - R4).mean() for a in ims]); b15 = np.mean([(a - R15).mean() for a in ims])
        print(f"   att {v:<5} vs ref4 {np.mean(p4):6.2f}±{np.std(p4):.2f} dB bias {b4:+.3f} | vs ref15 {np.mean(p15):6.2f}±{np.std(p15):.2f} dB bias {b15:+.3f}  (n={len(ims)})")
PY
