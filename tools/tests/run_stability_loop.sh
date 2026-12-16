#!/usr/bin/env bash
# Driver/runtime stability loop: N independent Toolkit runs with HdRemix.
#
#   tools/tests/run_stability_loop.sh [runs] [project.usda]
#
# Each run starts the Toolkit (backend remix, headless) with
# tools/tests/stability_cycle.py: open the project, render, switch Storm <->
# HdRemix, close and reopen; every third run quits while the runtime is still
# loading and compiling, every fifth switches back with only a few frames of
# rendering. Per run it records the exit status, duration, the peak VRAM of
# the Kit process (nvidia-smi), descriptors/RSS/threads printed by the cycle,
# and on a crash the faulting stack from systemd-coredump; a run that exceeds
# RUN_TIMEOUT gets an all-thread backtrace (gdb) before it is killed.
# Create <results>/PAUSE to pause between runs (GPU measurements meanwhile).
# Results: .data/tmp/stability/run-<time>/{runs.csv,summary.txt,NNN.log}
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
RUNS="${1:-300}"
PROJECT="${2:-$RTX_REMIX_DATA_DIR/tmp/remaster/game/rtx-remix/mods/MyRemaster/MyRemaster.usda}"
RES="${STABILITY_OUT:-$RTX_REMIX_DATA_DIR/tmp/stability/run-$(date +%Y%m%d-%H%M%S)}"
TIMEOUT="${RUN_TIMEOUT:-300}"
mkdir -p "$RES"

uid="$(id -u)"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
[[ -z "${WAYLAND_DISPLAY:-}" && -S "$XDG_RUNTIME_DIR/wayland-0" ]] && export WAYLAND_DISPLAY=wayland-0
if [[ -z "${DISPLAY:-}" ]]; then
  xw="$(pgrep -a Xwayland | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"
  [[ -n "$xw" ]] && export DISPLAY="$xw"
fi
[[ -z "${XAUTHORITY:-}" ]] && XAUTHORITY="$(ls "$XDG_RUNTIME_DIR"/xauth_* 2>/dev/null | head -1)" && export XAUTHORITY

echo "run,variant,rc,signal,seconds,peak_vram_mib,fds_start,fds_end,rss_start_kb,rss_end_kb,threads_start,threads_end,probe_fail,note" > "$RES/runs.csv"
{
  echo "# stability loop $(date -Iseconds), $RUNS runs, project $PROJECT"
  echo "# driver $(nvidia-smi --query-gpu=driver_version,name --format=csv,noheader 2>/dev/null)"
  echo "# dxvk-remix $(git -C "$ROOT/sources/dxvk-remix" rev-parse --short HEAD), project $(git -C "$ROOT" rev-parse --short HEAD)"
} > "$RES/summary.txt"

ok=0; crashed=0; hung=0; failed=0
for ((i = 1; i <= RUNS; i++)); do
  while [[ -f "$RES/PAUSE" ]]; do sleep 5; done
  variant=0
  (( i % 3 == 0 )) && variant=1
  (( i % 5 == 0 && variant == 0 )) && variant=2
  log="$RES/$(printf '%03d' "$i").log"
  start=$SECONDS
  RTX_PROJECT_PATH="$PROJECT" RTX_STABILITY_VARIANT="$variant" RTX_VP_OUT="$RES/vp" \
    "$ROOT/tools/run-toolkit.sh" --headless --/app/renderer/backend=remix --/crashreporter/enabled=false \
    --exec "\"$ROOT/tools/tests/stability_cycle.py\"" > "$log" 2>&1 &
  launcher=$!
  peak=0; kpid=""; note=""
  while kill -0 "$launcher" 2>/dev/null; do
    [[ -z "$kpid" ]] && kpid="$(pgrep -n -f "kit/kit .*stability_cycle.py" 2>/dev/null)"
    if [[ -n "$kpid" ]]; then
      v="$(nvidia-smi --query-compute-apps=pid,used_memory --format=csv,noheader,nounits 2>/dev/null | awk -F', ' -v p="$kpid" '$1==p {print $2}')"
      [[ -n "$v" && "$v" -gt "$peak" ]] && peak=$v
    fi
    if (( SECONDS - start > TIMEOUT )); then
      note="timeout"
      if [[ -n "$kpid" ]]; then
        timeout 120 gdb -p "$kpid" -batch -ex "thread apply all bt 16" > "$RES/$(printf '%03d' "$i").hang-bt.txt" 2>&1
        kill -9 "$kpid" 2>/dev/null
      fi
      kill -9 "$launcher" 2>/dev/null
      break
    fi
    sleep 2
  done
  wait "$launcher" 2>/dev/null; rc=$?
  secs=$((SECONDS - start))
  sig=""
  if grep -qE "Segmentation fault|SIGSEGV|Aborted|core dumped|Signal [0-9]+ received" "$log" || (( rc > 128 && rc != 137 )); then
    sig="crash"
  fi
  if [[ -z "$sig" && -n "$kpid" ]]; then
    # A Kit crash handler can turn the signal into an ordinary exit code: ask systemd-coredump.
    coredumpctl list "$kpid" --no-legend >/dev/null 2>&1 && sig="crash"
  fi
  if [[ "$sig" == crash && -n "$kpid" ]]; then
    sleep 2
    coredumpctl info "$kpid" 2>/dev/null | awk '/Stack trace of thread/{n++} n==1' | head -20 > "$RES/$(printf '%03d' "$i").crash-stack.txt"
    note="${note:+$note;}$(grep -m1 '#0' "$RES/$(printf '%03d' "$i").crash-stack.txt" | awk '{print $4,$5,$6,$7}')"
  fi
  c() { grep -oP "STABILITY counters step=$1 .*" "$log" | head -1 | grep -oP "$2=\K[0-9]+"; }
  last="$(grep -oP 'STABILITY counters step=\K[a-z-]+' "$log" | tail -1)"
  pf="$(grep -c 'PROBE FAIL' "$log")"
  echo "$i,$variant,$rc,${sig:-},$secs,$peak,$(c start fds),$(c "${last:-start}" fds),$(c start rss_kb),$(c "${last:-start}" rss_kb),$(c start threads),$(c "${last:-start}" threads),$pf,${note}" >> "$RES/runs.csv"
  if [[ "$note" == timeout* ]]; then hung=$((hung + 1))
  elif [[ "$sig" == crash ]]; then crashed=$((crashed + 1))
  elif [[ $rc -ne 0 || $pf -ne 0 ]]; then failed=$((failed + 1))
  else ok=$((ok + 1)); fi
  printf 'run %3d variant %d rc %3d %s %4ds vram %5s MiB | ok %d crash %d hang %d fail %d\n' \
    "$i" "$variant" "$rc" "${sig:--}" "$secs" "$peak" "$ok" "$crashed" "$hung" "$failed"
done
echo "runs $RUNS: ok $ok, crashed $crashed, hung $hung, other failures $failed" | tee -a "$RES/summary.txt"
[[ $crashed -eq 0 && $hung -eq 0 && $failed -eq 0 ]]
