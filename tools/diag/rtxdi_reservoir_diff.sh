#!/usr/bin/env bash
# Stage 6 RTXDI study: where does the initial-sampling nondeterminism start? Minimal configuration
# (Custom preset, Importance Sampled indirect, 1 bounce, no denoiser, no temporal/spatial reuse),
# RUNS independent renders of 2 frames; after frame 1 and 2 the RTXDI reservoir buffer and the ray
# tracing outputs are dumped raw (OFFSCREEN_DUMP_RAW_*). Variants switch off one ingredient of
# the initial sampling at a time. Output: per variant, the number of distinct reservoir buffers
# and direct-light images, and which reservoir entries / pixels differ between runs.
# REUSE=1 keeps RTXDI temporal and spatial reuse on (the stage-5 configuration in which the
# nondeterminism was seen); FRAMES (default 2) sets how many frames are rendered, DUMP_FRAMES
# (default all) which are dumped, VARIANTS (default all) which variants run.
# Usage: tools/diag/rtxdi_reservoir_diff.sh <out> [binary]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; BIN="${2:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"; RUNS="${RUNS:-8}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
BASE="rtx.graphicsPreset = 4|rtx.upscalerType = 0|rtx.useDenoiser = False|rtx.pathMaxBounces = 1|rtx.pathMinBounces = 1|rtx.postfx.enable = False"
[ "${REUSE:-0}" = 1 ] || BASE="$BASE|rtx.di.enableTemporalReuse = False|rtx.di.enableSpatialReuse = False"
FRAMES="${FRAMES:-2}"; DUMPF="${DUMP_FRAMES:-$(seq -s, 1 "$FRAMES")}"
declare -A VAR=(
  [minimal]=""
  [novisibility]="rtx.di.enableInitialVisibility = False"
  [nobestlight]="rtx.di.enableBestLightSampling = False"
  [nojitter]="rtx.di.enableBestLightJitter = False"
  [onesample]="rtx.di.initialSampleCount = 1"
)
mkdir -p "$OUT"; sha256sum "$BIN" > "$OUT/binary.sha256"
for v in ${VARIANTS:-minimal novisibility nobestlight nojitter onesample}; do
  for r in $(seq 1 "$RUNS"); do
    w="$OUT/$v/run$r"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures" "$w/raw"
    cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null
    IFS='|' read -ra l <<< "$BASE${VAR[$v]:+|${VAR[$v]}}"; printf "%s\n" "${l[@]}" > "$w/rtx.conf"
    (cd "$w" && exec env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE=0 RTX_FRAME_TIME_DELTA_MS=16.667 \
       OFFSCREEN_DUMP_RAW_DIR="$w/raw" OFFSCREEN_DUMP_RAW_FRAMES="$DUMPF" LD_LIBRARY_PATH="$PYPLUG:$USDLIB" \
       timeout 300 "$BIN" 640 360 "$FRAMES" "$w/out.png" domyslna domyslne > "$w/stdout.log" 2>&1)
    echo "$v run $r rc=$?"
    rm -rf "${w:?}/rtx-remix"; rm -f "${w:?}"/*.dxvk-cache
  done
done
python3 - "$OUT" "$RUNS" "$FRAMES" <<'PY' | tee "$OUT/summary.txt"
import glob, hashlib, os, sys
import numpy as np
out, runs, frames = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
def h(p): return hashlib.sha256(open(p, "rb").read()).hexdigest()[:12] if os.path.exists(p) else None
for v in sorted(os.listdir(out)):
    d = os.path.join(out, v)
    if not os.path.isdir(d) or not v[0].isalpha(): continue
    print(f"== {v}")
    for frame in range(1, frames + 1):
        for name in ("m_rtxdiReservoirBuffer", "m_primaryDirectDiffuseRadiance", "m_primaryDirectSpecularRadiance", "m_finalOutput"):
            files = [os.path.join(d, f"run{r}", "raw", f"f{frame:03d}_{name}.raw") for r in range(1, runs + 1)]
            files = [f for f in files if os.path.exists(f)]
            if not files: continue
            hashes = [h(f) for f in files]
            line = f"  f{frame} {name:<34} distinct {len(set(hashes))} of {len(files)}"
            if len(set(hashes)) > 1:
                a = np.fromfile(files[0], dtype=np.uint8)
                diff = np.zeros(a.size, bool)
                for f in files[1:]:
                    b = np.fromfile(f, dtype=np.uint8)
                    if b.size == a.size: diff |= a != b
                idx = np.nonzero(diff)[0]
                line += f", bytes differing {idx.size} (first at byte {idx[0] if idx.size else -1}, last {idx[-1] if idx.size else -1})"
                if name == "m_rtxdiReservoirBuffer" and idx.size:
                    # reservoir entries of 32 bytes; report how many entries and their spread
                    ent = np.unique(idx // 32)
                    line += f", entries {ent.size}, first entries {ent[:8].tolist()}"
            print(line)
PY
