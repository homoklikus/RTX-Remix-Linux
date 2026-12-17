#!/usr/bin/env bash
# Interleaved start-up crash loop (stage 5): run i of every configuration before run i+1, so
# that slow drifts (GPU temperature, other load, time of day) affect all configurations alike.
# Same scene, resolution and frame count for every configuration. Resumable.
# Usage: tools/diag/crash_loop_interleaved.sh <out> <runs> <config...>
#   env LOOP_WIDTH/LOOP_HEIGHT/LOOP_FRAMES, OFFSCREEN_BIN (see offscreen_startup_crash_loop.sh)
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; RUNS="$2"; shift 2
for i in $(seq 1 "$RUNS"); do
  "$ROOT/tools/diag/offscreen_startup_crash_loop.sh" "$OUT" "$i" "$@" > /dev/null 2>&1
  if (( i % 50 == 0 )); then
    echo "$(date +%T) run $i: $(awk -F'\t' 'NR>1 && $3!=0 {f[$1]++} END{for (k in f) printf "%s=%d ", k, f[k]}' "$OUT/results.tsv")"
  fi
done
python3 "$ROOT/tools/diag/crash_loop_stats.py" "$OUT/results.tsv" | tee "$OUT/statistics.txt"
