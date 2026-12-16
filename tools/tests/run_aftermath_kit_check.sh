#!/usr/bin/env bash
# Aftermath inside the Toolkit (Omniverse Kit), where omni.gpu_foundation has
# already loaded libGFSDK_Aftermath_Lib.x64.so: the runtime must bind to that
# copy (no other copy is loaded or shipped), negotiate its API version, enable
# GPU crash dumps (or find them already enabled by Kit) and register shaders.
# No GPU fault is provoked; the check reads the runtime log.
#
#   tools/tests/run_aftermath_kit_check.sh
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
OUT="${RTX_TEST_RUN_DIR:-$RTX_REMIX_DATA_DIR/tmp/test-runs/$(date +%Y%m%d-%H%M%S)}/aftermath-kit"
mkdir -p "$OUT/dumps" "$OUT/vp"

uid="$(id -u)"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
[[ -z "${WAYLAND_DISPLAY:-}" && -S "$XDG_RUNTIME_DIR/wayland-0" ]] && export WAYLAND_DISPLAY=wayland-0
if [[ -z "${DISPLAY:-}" ]]; then
  xw="$(pgrep -a Xwayland | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"
  [[ -n "$xw" ]] && export DISPLAY="$xw"
fi
[[ -z "${XAUTHORITY:-}" ]] && XAUTHORITY="$(ls "$XDG_RUNTIME_DIR"/xauth_* 2>/dev/null | head -1)" && export XAUTHORITY

echo "== Kit with DXVK_ENABLE_AFTERMATH=1"
env -u RTX_AFTERMATH_LIB DXVK_ENABLE_AFTERMATH=1 DXVK_AFTERMATH_DUMP_PATH="$OUT/dumps" RTX_VP_OUT="$OUT/vp" \
  timeout 900 "$ROOT/tools/run-toolkit.sh" --headless --/app/renderer/backend=remix --/crashreporter/enabled=false \
  --exec "\"$ROOT/tools/tests/hdremix_integration_test.py\"" > "$OUT/kit.log" 2>&1
rc=$?
lib="$(grep -m1 'Aftermath library (process)' "$OUT/kit.log")"
state="$(grep -m1 -E 'Aftermath enabled|Aftermath already initialized|Aftermath requested, but unavailable|User requested Aftermath enablement, but it failed' "$OUT/kit.log")"
echo "kit rc=$rc"
echo "library: ${lib:-not reported}"
echo "state:   ${state:-not reported}"
ok=1
[[ $rc -eq 0 ]] || ok=0
grep -q "Aftermath library (process)" <<< "$lib" || ok=0
grep -qE "Aftermath enabled|Aftermath already initialized" <<< "$state" || ok=0
grep -qE "PROBE FAIL|Traceback" "$OUT/kit.log" && ok=0
[[ -n "$(ls -A "$OUT/dumps" 2>/dev/null)" ]] && echo "unexpected dump files in $OUT/dumps" && ok=0
if [[ $ok -eq 1 ]]; then echo "RESULT OK"; else echo "RESULT FAIL (log: $OUT/kit.log)"; fi
[[ $ok -eq 1 ]]
