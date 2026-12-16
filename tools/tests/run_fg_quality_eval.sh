#!/usr/bin/env bash
# Image quality of DLSS Frame Generation / Multi Frame Generation on the native
# Linux runtime (tools/native/remix_windowed_render, RTX 5090).
#
# For every multiplier (n generated frames per rendered frame) and window system
# (Wayland, X11) two runs are made with the camera orbiting the scene:
#   - FG run: --dlfg-frames n, orbit step S per rendered frame; the presenter
#     saves each generated frame (RTX_DLFG_CAPTURE_DIR), the demo saves the
#     rendered frames;
#   - reference run: no frame generation, step S/(n+1), so a rendered frame
#     exists at the time of every generated frame.
# tools/tests/fg_quality_metrics.py then compares each generated frame with
# the reference frame at the same time, against two baselines computed from the
# same rendered frames (repeat the previous frame / blend the two neighbours)
# and against the noise floor (FG-run rendered frame vs reference frame at the
# same time). Presented rendered and generated frame counts and rates are
# reported separately.
#
# Usage: tools/tests/run_fg_quality_eval.sh [out dir]
#   FGQ_MAX_FRAMES (default 5), FGQ_STEP (default 0.02 rad), FGQ_BACKENDS ("wayland x11")
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
OUT="${1:-${RTX_TEST_RUN_DIR:+$RTX_TEST_RUN_DIR/fg-quality}}"
OUT="${OUT:-$RTX_REMIX_DATA_DIR/tmp/fg-quality/run-$(date +%Y%m%d-%H%M%S)}"
BIN="$RTX_REMIX_DATA_DIR/native/dxvk-core/remix_windowed_render"
MAXFG="${FGQ_MAX_FRAMES:-5}"
STEP="${FGQ_STEP:-0.02}"
BACKENDS="${FGQ_BACKENDS:-wayland x11}"
FROM=30      # first rendered frame whose generated frames are captured
COUNT=6      # rendered frames (batches) captured
mkdir -p "$OUT"

uid="$(id -u)"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
[[ -z "${WAYLAND_DISPLAY:-}" && -S "$XDG_RUNTIME_DIR/wayland-0" ]] && export WAYLAND_DISPLAY=wayland-0
if [[ -z "${DISPLAY:-}" ]]; then
  xw="$(pgrep -a Xwayland | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"
  [[ -n "$xw" ]] && export DISPLAY="$xw"
fi
[[ -z "${XAUTHORITY:-}" ]] && XAUTHORITY="$(ls "$XDG_RUNTIME_DIR"/xauth_* 2>/dev/null | head -1)" && export XAUTHORITY

echo "# FG image quality $(date -Iseconds), step $STEP rad/rendered frame, driver $(nvidia-smi --query-gpu=driver_version --format=csv,noheader 2>/dev/null)" > "$OUT/summary.txt"
fail=0
for backend in $BACKENDS; do
  for ((n = 1; n <= MAXFG; n++)); do
    d="$OUT/$backend-fg$n"
    mkdir -p "$d/fg" "$d/ref"
    # FG run: generated frames of rendered frames FROM..FROM+COUNT-1, rendered frames around them.
    ( cd "$(dirname "$BIN")" && env RTX_DLFG_CAPTURE_DIR="$d/fg" RTX_DLFG_CAPTURE_FROM="$FROM" RTX_DLFG_CAPTURE_COUNT="$COUNT" \
        timeout 300 "$BIN" 1280 720 $((FROM + COUNT + 10)) "--$backend" --dlfg-frames "$n" --orbit-step "$STEP" \
        --capture-dir "$d/fg" --capture-from $((FROM - 1)) --capture-count $((COUNT + 2)) ) > "$d/fg.log" 2>&1
    rc1=$?
    # Reference run: same camera path, (n+1) x finer, no frame generation.
    refstep="$(python3 -c "print($STEP / ($n + 1))")"
    reffrom=$(( (FROM - 2) * (n + 1) + 1 ))
    refcount=$(( (COUNT + 2) * (n + 1) + 1 ))
    ( cd "$(dirname "$BIN")" && timeout 300 "$BIN" 1280 720 $((reffrom + refcount + 2)) "--$backend" --orbit-step "$refstep" \
        --capture-dir "$d/ref" --capture-from "$reffrom" --capture-count "$refcount" ) > "$d/ref.log" 2>&1
    rc2=$?
    if [[ $rc1 -ne 0 || $rc2 -ne 0 ]]; then
      echo "$backend fg$n: FAIL (runs rc=$rc1/$rc2)" | tee -a "$OUT/summary.txt"; fail=1; continue
    fi
    python3 "$ROOT/tools/tests/fg_quality_metrics.py" "$d" "$n" "$FROM" "$COUNT" "$backend" | tee -a "$OUT/summary.txt"
    [[ ${PIPESTATUS[0]} -eq 0 ]] || fail=1
  done
done
echo "== $OUT/summary.txt"
exit $fail
