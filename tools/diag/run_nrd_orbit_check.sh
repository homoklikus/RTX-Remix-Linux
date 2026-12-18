#!/usr/bin/env bash
# Stage 7 regression check of the nrd_orbit configuration against reference-stage7-nrdorbit-v1.
# The NRD orbit output depends on the GPU state (renders started above about 47 C were up to 9 dB
# further from the reference mean, docs/etap-7.md section 3), so the batch criterion is only valid
# for renders started at a GPU temperature <= 47 C. The script waits (read-only nvidia-smi, at most
# WAIT_MAX seconds, default 900) until the GPU is that cool, renders 20 times and checks each render
# and the batch median. Nothing about the GPU or the driver is changed.
# Usage: tools/diag/run_nrd_orbit_check.sh <out dir> [binary]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; BIN="${2:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
REF="${NRD_ORBIT_REF:-$ROOT/.data/native/reference-stage7-nrdorbit-v1}"
WAIT_MAX="${WAIT_MAX:-900}"; LIMIT=47
mkdir -p "$OUT"
waited=0
while :; do
  t=$(nvidia-smi --query-gpu=temperature.gpu --format=csv,noheader 2>/dev/null | head -1)
  [[ -n "$t" && "$t" -le "$LIMIT" ]] && break
  (( waited >= WAIT_MAX )) && { echo "GPU temperature ${t} C above ${LIMIT} C after ${WAIT_MAX} s: batch criterion not valid" | tee "$OUT/gpu-wait.txt"; break; }
  sleep 15; waited=$((waited + 15))
done
echo "GPU ${t} C after waiting ${waited} s" | tee -a "$OUT/gpu-wait.txt"
"$ROOT/tools/diag/nrd_orbit_reference.sh" "$OUT" 20 cur="$BIN" > "$OUT/render.log" 2>&1
args=()
for r in $(seq 1 20); do [[ -s "$OUT/cur/run$r/out.png" ]] && args+=(nrd_orbit "$OUT/cur/run$r/out.png"); done
failed=$(awk -F'\t' 'NR>1 && $3!=0' "$OUT/results.tsv" | wc -l)
echo "renders with output: $(( ${#args[@]} / 2 )) of 20, failed processes: $failed" | tee "$OUT/summary.txt"
python3 "$ROOT/tools/diag/check_nrd_reference.py" "$REF" "${args[@]}" | tee -a "$OUT/summary.txt"
rc=${PIPESTATUS[0]}
(( failed > 0 )) && echo "note: $failed render process(es) failed; see results.tsv and stdout.log" | tee -a "$OUT/summary.txt"
exit "$rc"
