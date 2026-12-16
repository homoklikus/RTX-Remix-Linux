#!/usr/bin/env bash
# Visual check of Kit overlays (grid, gizmo, selection) over HdRemix (needs a graphics session).
# Writes .data/tmp/toolkit-regression/overlay_ab.png: HdRemix with the depth AOV,
# HdRemix with HDREMIX_DEPTH_AOV=0, and HdStorm as the reference for how Kit's
# omni.hydra.pxr engine composites overlays for non-RTX Hydra delegates.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
OUT="${1:-$RTX_REMIX_DATA_DIR/tmp/toolkit-regression}"  # optional output dir (default kept for run_toolkit_regression.sh)
for mode in on off storm; do
  O="$OUT/overlay-$mode"
  mkdir -p "$O"
  if [[ $mode == off ]]; then export HDREMIX_DEPTH_AOV=0; else unset HDREMIX_DEPTH_AOV; fi
  backend=remix; [[ $mode == storm ]] && backend=storm
  RTX_VP_OUT="$O" timeout 300 "$ROOT/tools/run-toolkit.sh" --/app/renderer/backend=$backend \
    --/crashreporter/enabled=false --exec "\"$ROOT/tools/tests/hdremix_depth_overlay_test.py\"" > "$O.log" 2>&1
  echo "$mode rc=$? $(grep -a 'PROBE overlay' "$O.log" | tr '\n' ' ')"
done
unset HDREMIX_DEPTH_AOV
python3 - "$OUT" <<'PY'
import sys
from PIL import Image
out = sys.argv[1]
ims = [Image.open(f"{out}/overlay-{m}/overlay.png").convert("RGB").crop((0, 22, 800, 598)) for m in ("on", "off", "storm")]
w, h = ims[0].size
ab = Image.new("RGB", (w * 3 + 20, h), "white")
for i, im in enumerate(ims):
    ab.paste(im, (i * (w + 10), 0))
ab.save(f"{out}/overlay_ab.png")
PY
