#!/usr/bin/env bash
# Stage 6 memory study: a renderer-independent reproducer of the per-device-lifecycle memory
# growth. The lifecycle test (create device, render, destroy, repeat) is captured with
# GFXReconstruct; gfxrecon-replay then repeats exactly the recorded Vulkan calls without Remix,
# DXVK, NGX or any other project code. The replay's resident memory is sampled every 0.2 s; the
# growth per cycle is compared between captures of CYCLES_A and CYCLES_B cycles.
# Usage: tools/diag/gfxr_lifecycle_repro.sh <out> [cycles_a] [cycles_b]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; A="${2:-5}"; B="${3:-20}"
GFXR="$ROOT/.data/tools/gfxreconstruct"
BIN="${LIFECYCLE_BIN:-$ROOT/.data/native/dxvk-core/runtime_lifecycle_tests}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"; sha256sum "$BIN" > "$OUT/binary.sha256"
sample() { # pid file
  local pid="$1" f="$2"; : > "$f"
  while kill -0 "$pid" 2>/dev/null; do
    awk -v t="$(date +%s.%N)" '/^VmRSS/ {print t "\t" $2}' "/proc/$pid/status" 2>/dev/null >> "$f"
    sleep 0.2
  done
}
for n in "$A" "$B"; do
  w="$OUT/capture-$n"; mkdir -p "$w/rtx-remix/logs"; : > "$w/rtx.conf"
  echo "== capture $n cycles $(date +%T)"
  (cd "$w" && exec env LD_LIBRARY_PATH="$GFXR/lib:$PYPLUG:$USDLIB" RTX_OPENXR=0 LIFECYCLE_MEMORY_DETAIL=1 \
     VK_LAYER_PATH="$GFXR/share/vulkan/explicit_layer.d" VK_INSTANCE_LAYERS=VK_LAYER_LUNARG_gfxreconstruct \
     GFXRECON_CAPTURE_FILE="$w/lifecycle.gfxr" GFXRECON_CAPTURE_FILE_TIMESTAMP=false GFXRECON_LOG_LEVEL=warning \
     timeout 3600 "$BIN" --scenario cycles --cycles "$n" --with-context --rss-limit-kb 0 > "$w/out.log" 2>&1)
  echo "capture rc=$? size $(du -h "$w/lifecycle.gfxr" 2>/dev/null | cut -f1)"
  grep -h "SUMMARY" "$w/out.log" | head -1
  echo "== replay $n cycles $(date +%T)"
  "$GFXR/bin/gfxrecon-replay" --log-level warning "$w/lifecycle.gfxr" > "$w/replay.log" 2>&1 &
  pid=$!
  sample "$pid" "$w/replay-rss.tsv"
  wait "$pid"; echo "replay rc=$? samples $(wc -l < "$w/replay-rss.tsv")"
  "$GFXR/bin/gfxrecon-info" "$w/lifecycle.gfxr" > "$w/info.txt" 2>&1
done
python3 - "$OUT" "$A" "$B" <<'PY'
import os, sys
out, a, b = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
def rss(n):
    rows = [l.split() for l in open(os.path.join(out, f"capture-{n}", "replay-rss.tsv")) if l.strip()]
    v = [int(r[1]) for r in rows]
    return (max(v), v[-1], len(v)) if v else (0, 0, 0)
ra, rb = rss(a), rss(b)
print(f"replay {a} cycles: peak {ra[0]} kB, last {ra[1]} kB ({ra[2]} samples)")
print(f"replay {b} cycles: peak {rb[0]} kB, last {rb[1]} kB ({rb[2]} samples)")
if ra[0] and rb[0]:
    print(f"growth per extra cycle (peak): {(rb[0] - ra[0]) / (b - a):.0f} kB, (last sample): {(rb[1] - ra[1]) / (b - a):.0f} kB")
PY
