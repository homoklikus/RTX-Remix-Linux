#!/usr/bin/env bash
# Evaluation of the independent Linux NRC inside the full Remix renderer
# (offscreen test scene, RTX 5090). Produces images, per-frame timings and a
# metrics JSON (tools/tests/nrc_metrics.py):
#   - final image vs Importance Sampled (reference integrator) and ReSTIR GI
#     for the default and the alternative camera / lighting;
#   - contribution of the cache: NRC with training vs with training frozen at
#     initialisation (trainCache = False);
#   - temporal stability: mean change between the last 8 consecutive frames of a
#     static camera, NRC vs ReSTIR GI vs Importance Sampled;
#   - convergence: 30 vs 240 frames;
#   - GPU memory reported by the runtime and frame time (median).
#
# Usage: tools/tests/run_nrc_evaluation.sh [out dir]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-$ROOT/.data/tmp/nrc-linux/eval-$(date +%Y%m%d-%H%M%S)}"
FRAMES="${FRAMES:-240}"
mkdir -p "$OUT"
Q="$ROOT/tools/tests/nrc_quick_render.sh"
export WIDTH="${WIDTH:-1280}" HEIGHT="${HEIGHT:-720}"

run() { # name mode frames [conf...]
  local name="$1" mode="$2" frames="$3"; shift 3
  echo "== $name (mode $mode, $frames frames)"
  MODE="$mode" OFFSCREEN_SAVE_LAST="${SAVE_LAST:-0}" "$Q" "$OUT" "$name" "$frames" "$@"
}

SAVE_LAST=8 run importance 0 "$FRAMES"
SAVE_LAST=8 run restir 1 "$FRAMES"
SAVE_LAST=8 run nrc 2 "$FRAMES"
run nrc_frozen 2 "$FRAMES" "rtx.neuralRadianceCache.trainCache = False"
run nrc_f30 2 30
run nrc_nrcresolver 2 "$FRAMES" "rtx.neuralRadianceCache.enableNrcResolver = True"

# Alternative camera and lighting: the renderer takes them as positional arguments.
alt() { # name mode camera light
  local name="$1" mode="$2" cam="$3" light="$4"
  local work="$OUT/work-$name"
  mkdir -p "$work/rtx-remix/logs" "$work/rtx-remix/captures"
  cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$work/rtx-remix/captures/" 2>/dev/null || true
  (cd "$work" && RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE="$mode" \
    LD_LIBRARY_PATH="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins:$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin" \
    "$ROOT/.data/native/dxvk-core/remix_offscreen_render" "$WIDTH" "$HEIGHT" "$FRAMES" "$OUT/$name.png" "$cam" "$light" > "$OUT/$name.log" 2>&1)
  cp -p "$work/rtx-remix/logs/remix-dxvk.log" "$OUT/$name.dxvk.log" 2>/dev/null || true
  echo "== $name done"
}
alt importance_cam 0 alternatywna domyslne
alt nrc_cam 2 alternatywna domyslne
alt importance_light 0 domyslna alternatywne
alt nrc_light 2 domyslna alternatywne

python3 "$ROOT/tools/tests/nrc_metrics.py" "$OUT" | tee "$OUT/metrics.txt"
