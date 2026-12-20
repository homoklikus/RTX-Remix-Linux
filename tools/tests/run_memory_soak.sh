#!/usr/bin/env bash
# Multi-hour Toolkit memory soak (stage 7, section 2): one Toolkit session with HdRemix running
# tools/tests/memory_soak_cycle.py (phases work / reopen / switch, see there). Samples the Kit
# process's GPU memory (nvidia-smi, read-only) every 30 s next to the SOAK lines of the script,
# and summarises growth per phase (tools/diag/memory_soak_stats.py).
# Usage: tools/tests/run_memory_soak.sh <out dir> [project.usda]
#   env RTX_SOAK_WORK_MIN, RTX_SOAK_REOPEN_MIN, RTX_SOAK_SWITCH_MIN, RTX_SOAK_REOPEN_PERIOD_S
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
rtx_import_session_env || echo "WARNING: no graphical session"
OUT="$1"
PROJECT="${2:-$RTX_REMIX_DATA_DIR/tmp/remaster/game/rtx-remix/mods/MyRemaster/MyRemaster.usda}"
mkdir -p "$OUT"
{ nvidia-smi --query-gpu=name,driver_version --format=csv,noheader; git -C "$ROOT/sources/dxvk-remix" rev-parse --short HEAD;
  sha256sum "$RTX_REMIX_DATA_DIR/native/hdremix/HdRemix.so"; env | grep -E '^RTX_SOAK|^RTX_HDREMIX' ; } > "$OUT/environment.txt"
RTX_PROJECT_PATH="$PROJECT" RTX_VP_OUT="$OUT/vp" "$ROOT/tools/run-toolkit.sh" --headless --/app/renderer/backend=remix \
  --/crashreporter/enabled=false ${SOAK_EXTRA_ARGS:-} --exec "\"$ROOT/tools/tests/memory_soak_cycle.py\"" > "$OUT/kit.log" 2>&1 &
launcher=$!
echo "t,kit_pid,gpu_mib" > "$OUT/gpu.csv"
t0=$SECONDS; kpid=""
while kill -0 "$launcher" 2>/dev/null; do
  [[ -z "$kpid" ]] && kpid="$(pgrep -n -f 'kit/kit .*memory_soak_cycle.py' 2>/dev/null)"
  if [[ -n "$kpid" ]]; then
    g="$(nvidia-smi -q -d PIDS 2>/dev/null | awk -v p="$kpid" '/Process ID/ {cur=$NF} /Used GPU Memory/ && cur==p {print $(NF-1); exit}')"
    echo "$((SECONDS - t0)),$kpid,${g:-}" >> "$OUT/gpu.csv"
  fi
  sleep 30
done
wait "$launcher"; rc=$?
echo "rc=$rc seconds=$((SECONDS - t0))" | tee "$OUT/rc.txt"
grep '^SOAK' "$OUT/kit.log" > "$OUT/soak.txt"
python3 "$ROOT/tools/diag/memory_soak_stats.py" "$OUT" | tee "$OUT/summary.txt"
