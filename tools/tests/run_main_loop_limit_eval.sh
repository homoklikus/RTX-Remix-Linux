#!/usr/bin/env bash
# Stage 9: effect of the Linux main-loop frame-rate limit (30 / 60 / 120 Hz / unlimited).
# For each limit one Toolkit session with a real captured project in an HdRemix viewport:
#  - inside Kit (tools/tests/main_loop_limit_probe.py): update rate and frame intervals, UI click
#    latency, edit latency, transform drag rate, viewport frame rate;
#  - from outside during the steady phase: REST /status and MCP tools/list latency, CPU time of the
#    Kit process, GPU board power (nvidia-smi, whole GPU), RSS, vkQueueSubmit rate (object-count layer).
# The user's preference is restored by the probe. Usage: run_main_loop_limit_eval.sh <out> [project.usda] [seconds]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; PROJECT="${2:-}"; SECS="${3:-120}"
mkdir -p "$OUT"
source "$ROOT/tools/env.sh" >/dev/null 2>&1
uid="$(id -u)"; export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
[[ -z "${DISPLAY:-}" ]] && export DISPLAY="$(pgrep -a Xwayland | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"
[[ -z "${XAUTHORITY:-}" ]] && export XAUTHORITY="$(ls "$XDG_RUNTIME_DIR"/xauth_* 2>/dev/null | head -1)"
LAYER="$("$ROOT/tools/diag/vk_object_count/build.sh")"
for L in ${MLL_LIMITS:-60 30 120 0}; do
  D="$OUT/limit-$L"; mkdir -p "$D"
  echo "== limit $L"
  MLL_LIMIT=$L MLL_PROJECT="$PROJECT" MLL_SECONDS="$SECS" \
    XDG_DATA_DIRS="$LAYER/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" RTXREMIX_VK_OBJECT_COUNT=1 \
    VK_COUNT_PERIOD_S=5 VK_COUNT_OUT="$D/vkcount.txt" \
    timeout 1200 "$ROOT/tools/run-toolkit.sh" ${MLL_KIT_MODE:---no-window} --/app/renderer/backend=remix --/crashreporter/enabled=false \
    --exec "\"$ROOT/tools/tests/main_loop_limit_probe.py\"" > "$D/kit.log" 2>&1 &
  wrapper=$!
  python3 "$ROOT/tools/tests/main_loop_limit_sampler.py" "$D" > "$D/sampler.log" 2>&1
  wait $wrapper; echo "rc=$?" > "$D/rc"
  grep -h '^MLL' "$D/kit.log"; grep -h '^SAMPLE' "$D/sampler.log"
done
