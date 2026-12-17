#!/usr/bin/env bash
# Independent NRC inside the RTX Remix Toolkit with a real project (needs a
# graphics session). The Toolkit selects the indirect integrator through
# lightspeed.hdremix.renderer_settings (default 2 = RTX Neural Radiance Cache,
# pushed to HdRemix as rtx.integrateIndirectMode). For modes 2 (NRC), 1
# (ReSTIR GI) and 0 (importance sampling) the Toolkit opens the remaster project
# in StageCraft, the integrator is selected during the session as a user does in
# the preferences, and the HdRemix viewport is captured
# (tools/tests/toolkit_integrator_capture.py; see there why not at start-up).
# Checks: the runtime log of mode 2 shows the independent NRC initialised and
# activated, no errors in any mode, non-empty captures; PSNR of NRC and ReSTIR
# GI against importance sampling is reported.
# The user's Toolkit settings file is backed up first and compared after every
# run; if Kit changed it, the backup is put back and the run is reported.
#
# Usage: tools/tests/run_toolkit_nrc_test.sh [out dir]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
if ! rtx_import_session_env; then
  echo "FAIL ENV: no graphical session (DISPLAY/WAYLAND_DISPLAY) - the GUI test cannot run" >&2
  exit 3
fi
echo "session: DISPLAY=${DISPLAY:-} WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-} XAUTHORITY=${XAUTHORITY:+set}"
OUT="${1:-${RTX_TEST_RUN_DIR:+$RTX_TEST_RUN_DIR/toolkit-nrc}}"
OUT="${OUT:-$RTX_REMIX_DATA_DIR/tmp/toolkit-nrc/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$OUT"
PROJECT="${RTX_PROJECT_PATH:-$RTX_REMIX_DATA_DIR/tmp/remaster/game/rtx-remix/mods/MyRemaster/MyRemaster.usda}"
BUILD="$RTX_REMIX_DATA_DIR/work/toolkit-build/linux-x86_64/release"
LOG="$BUILD/rtx-remix/logs/remix-dxvk.log"
CFG="$BUILD/data/Kit/RTX Remix/1.7/user.config.json"
KEY=/persistent/exts/lightspeed.hdremix.renderer_settings/integrateIndirectMode
# Without the override the Toolkit keeps the capture's integrator at start-up
# (settings_bridge.py, same as on Windows), so the selected mode would not apply.
OVERRIDE=/persistent/exts/lightspeed.hdremix.renderer_settings/overrideCaptureIntegrator
[[ -f "$PROJECT" ]] || { echo "FAIL: project missing: $PROJECT"; exit 1; }
[[ -f "$CFG" ]] && cp -p "$CFG" "$OUT/user.config.json.before"
cfg_hash() { [[ -f "$CFG" ]] && sha256sum "$CFG" | cut -d' ' -f1; }
H0="$(cfg_hash)"
# Put the user's settings back also when the test is interrupted.
restore_cfg() { [[ -n "$H0" && "$(cfg_hash)" != "$H0" ]] && cp -p "$OUT/user.config.json.before" "$CFG" && echo "NOTE: Toolkit settings file restored"; }
trap restore_cfg EXIT
fail=0

for mode in 2 1 0; do
  d="$OUT/mode$mode"
  mkdir -p "$d"
  RTX_PROJECT_PATH="$PROJECT" RTX_VP_OUT="$d" RTX_INTEGRATOR_MODE="$mode" timeout -k 10 400 "$ROOT/tools/run-toolkit.sh" \
    --/app/renderer/backend=remix --/crashreporter/enabled=false --/log/outputStreamLevel=Info \
    --exec "\"$ROOT/tools/tests/toolkit_integrator_capture.py\"" > "$d/toolkit.log" 2>&1
  rc=$?
  cp -p "$LOG" "$d/remix-dxvk.log" 2>/dev/null || true
  if [[ -f "$d/remix-dxvk.log" ]]; then errs=$(grep -c " err: " "$d/remix-dxvk.log"); else errs=-1; fi
  cap=$(grep -a "PROBE captured" "$d/toolkit.log" | tail -1)
  active=$(grep -a "Integrate Indirect Mode: .* - activated" "$d/remix-dxvk.log" | tail -1 | sed 's/.*Integrate Indirect Mode: //')
  want=("Importance Sampled" "ReSTIR GI" "Neural Radiance Cache"); want="${want[$mode]}"
  [[ "$active" == "$want"* ]] || { echo "   FAIL mode $mode: runtime active integrator is [$active], expected [$want]"; fail=1; }
  pushed=$(grep -a "integrateIndirectMode set to" "$d/toolkit.log" | tail -1 | sed 's/.*integrateIndirectMode set to //')
  printf 'mode %s: rc=%s errors=%s toolkit pushed=[%s] runtime active=[%s]\n' "$mode" "$rc" "$errs" "$pushed" "$active"
  grep -aq "PROBE viewport engine: .*HdRemix" "$d/toolkit.log" || { echo "   FAIL mode $mode: the viewport did not render with HdRemix"; fail=1; }
  [[ $rc -eq 0 && "$errs" == 0 && -s "$d/viewport_project.png" ]] || { echo "   FAIL mode $mode"; fail=1; }
  if [[ $mode == 2 ]]; then
    if grep -q "\[independent NRC\] initialised" "$d/remix-dxvk.log" && grep -q "Neural Radiance Cache - activated" "$d/remix-dxvk.log"; then
      echo "   PASS independent NRC initialised and activated in the Toolkit"
      grep -m1 "\[independent NRC\] created" "$d/remix-dxvk.log" | sed 's/^\[[^]]*\] info: */   /'
    else
      echo "   FAIL independent NRC not active in the Toolkit"; fail=1
    fi
  fi
  H="$(cfg_hash)"
  if [[ -n "$H0" && "$H" != "$H0" ]]; then
    cp -p "$OUT/user.config.json.before" "$CFG"
    echo "   NOTE: Kit changed the Toolkit settings file in mode $mode; the backup was restored"
  fi
done

python3 - "$OUT" <<'PY'
import sys, os
import numpy as np
from PIL import Image
out = sys.argv[1]
def load(m):
    p = os.path.join(out, f"mode{m}", "viewport_project.png")
    return np.asarray(Image.open(p).convert("RGB"), dtype=np.float32) if os.path.exists(p) else None
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)
i, r, n = load(0), load(1), load(2)
for name, img in (("importance", i), ("restir_gi", r), ("nrc", n)):
    if img is not None:
        print(f"{name:11s} mean {img.mean():6.1f}  non-black {100 * (img.max(axis=2) > 8).mean():5.1f}%")
if i is not None and r is not None and n is not None and i.shape == r.shape == n.shape:
    print(f"PSNR vs importance sampling: ReSTIR GI {psnr(r, i):.2f} dB, NRC {psnr(n, i):.2f} dB; NRC vs ReSTIR GI {psnr(n, r):.2f} dB")
PY
echo "== $([[ $fail -eq 0 ]] && echo PASS || echo FAIL) ($OUT)"
exit $fail
