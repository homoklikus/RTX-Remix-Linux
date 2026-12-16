#!/usr/bin/env bash
# DLSS Frame Generation / Multi Frame Generation on the native Linux runtime.
#
#   tools/native/run_dlfg_test.sh [frames-per-run]
#
# Runs tools/native/remix_windowed_render with --dlfg on Wayland and X11 for
# 1..N generated frames per rendered frame (N = the driver maximum, 5 on an RTX
# 5090) and with hardware present metering on and off. A run passes only when
# generated frames were actually presented (vkQueuePresentKHR succeeded for
# them), counted separately from rendered frames by DxvkDLFGPresenter; a
# capability report alone never passes. Needs a graphical session.
# Results: .data/tmp/dlfg-test/run-<time>/{summary.txt,*.log}
set -uo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"

FRAMES="${1:-600}"
BIN="$RTX_REMIX_DATA_DIR/native/dxvk-core/remix_windowed_render"
RES="${RTX_TEST_RUN_DIR:+$RTX_TEST_RUN_DIR/dlfg}"; RES="${RES:-$RTX_REMIX_DATA_DIR/tmp/dlfg-test/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$RES"

uid="$(id -u)"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
[[ -z "${WAYLAND_DISPLAY:-}" && -S "$XDG_RUNTIME_DIR/wayland-0" ]] && export WAYLAND_DISPLAY=wayland-0
if [[ -z "${DISPLAY:-}" ]]; then
  xw="$(pgrep -a Xwayland | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"
  [[ -n "$xw" ]] && export DISPLAY="$xw"
fi
[[ -z "${XAUTHORITY:-}" ]] && XAUTHORITY="$(ls "$XDG_RUNTIME_DIR"/xauth_* 2>/dev/null | head -1)" && export XAUTHORITY

printf 'rtx.dlfg.enablePresentMetering = False\n' > "$RES/cpu-pacing-rtx.conf"
MAXFG="${DLFG_MAX_FRAMES:-5}"

{
  echo "# DLFG/MFG test $(date -Iseconds), $FRAMES rendered frames per run"
  echo "# driver $(nvidia-smi --query-gpu=driver_version,name --format=csv,noheader 2>/dev/null)"
} > "$RES/summary.txt"

fail=0
run() { # name backend generated pacing
  local name="$1" backend="$2" n="$3" pacing="$4"
  local conf=()
  [[ "$pacing" == cpu ]] && conf=(DXVK_RTX_CONFIG_FILE="$RES/cpu-pacing-rtx.conf")
  ( cd "$(dirname "$BIN")" && env RTX_REFLEX_STATS=1 "${conf[@]}" timeout 300 "$BIN" 1280 720 "$FRAMES" \
      "--$backend" --dlfg --dlfg-frames "$n" ) > "$RES/$name.log" 2>&1
  local rc=$?
  local result
  result="$(grep -m1 '^DLFG RESULT' "$RES/$name.log" || echo "DLFG RESULT: none")"
  local reflex
  reflex="$(grep '^\[Reflex\] frames' "$RES/$name.log" | tail -1 | sed 's/^\[Reflex\] //')"
  # Pass: every rendered frame and (n x rendered) generated frames presented, 2 % slack
  # for the first frames before the requested count takes effect.
  local verdict=PASS
  if [[ $rc -ne 0 ]] || ! python3 - "$result" "$n" <<'PY'
import re, sys
r = dict(re.findall(r'(\w+)=([0-9.]+)', sys.argv[1]))
n = int(sys.argv[2])
try:
    rendered, pr, pg = int(r['rendered']), int(r['presented_rendered']), int(r['presented_generated'])
except KeyError:
    sys.exit(1)
ok = rendered > 0 and pr >= 0.98 * rendered and pg >= 0.98 * n * rendered and r.get('failed') == '0'
sys.exit(0 if ok else 1)
PY
  then verdict="FAIL (rc=$rc)"; fail=1; fi
  printf '%-28s %-10s %s | reflex: %s\n' "$name" "$verdict" "${result#DLFG RESULT: }" "${reflex:-n/a}" | tee -a "$RES/summary.txt"
}

for backend in wayland x11; do
  for ((n = 1; n <= MAXFG; n++)); do
    run "$backend-fg$n-metering" "$backend" "$n" metering
  done
  run "$backend-fg1-cpu-pacing" "$backend" 1 cpu
  run "$backend-fg3-cpu-pacing" "$backend" 3 cpu
done
echo "== Summary: $RES/summary.txt"
exit $fail
