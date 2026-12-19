#!/usr/bin/env bash
# Independent NRC in the Toolkit viewport (stage 7, section 5): Tensor Core backend activation,
# viewport resolution changes, integrator switches and project reopen
# (tools/tests/nrc_viewport_cycle.py), once with the default backend selection (auto = Tensor
# Cores when available) and once with RTX_NRC_LINUX_BACKEND=fp32 (reference and fallback).
# The user's Toolkit settings file is backed up and restored as in run_toolkit_nrc_test.sh.
# Usage: tools/tests/run_nrc_viewport_check.sh [out dir]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
rtx_import_session_env || { echo "FAIL ENV: no graphical session" >&2; exit 3; }
OUT="${1:-$RTX_REMIX_DATA_DIR/tmp/nrc-viewport/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$OUT"
PROJECT="${RTX_PROJECT_PATH:-$RTX_REMIX_DATA_DIR/tmp/remaster/game/rtx-remix/mods/MyRemaster/MyRemaster.usda}"
BUILD="$RTX_REMIX_DATA_DIR/work/toolkit-build/linux-x86_64/release"
LOG="$BUILD/rtx-remix/logs/remix-dxvk.log"
CFG="$BUILD/data/Kit/RTX Remix/1.7/user.config.json"
[[ -f "$CFG" ]] && cp -p "$CFG" "$OUT/user.config.json.before"
cfg_hash() { [[ -f "$CFG" ]] && sha256sum "$CFG" | cut -d' ' -f1; }
H0="$(cfg_hash)"
restore_cfg() { [[ -n "$H0" && "$(cfg_hash)" != "$H0" ]] && cp -p "$OUT/user.config.json.before" "$CFG" && echo "NOTE: Toolkit settings file restored"; }
trap restore_cfg EXIT
fail=0
for backend in auto fp32; do
  d="$OUT/$backend"; mkdir -p "$d"
  env RTX_NRC_LINUX_BACKEND="$backend" RTX_PROJECT_PATH="$PROJECT" RTX_VP_OUT="$d" timeout -k 10 900 "$ROOT/tools/run-toolkit.sh" \
    --/app/renderer/backend=remix --/crashreporter/enabled=false --/log/outputStreamLevel=Info \
    --exec "\"$ROOT/tools/tests/nrc_viewport_cycle.py\"" > "$d/toolkit.log" 2>&1
  rc=$?
  cp -p "$LOG" "$d/remix-dxvk.log" 2>/dev/null || true
  if [[ -f "$d/remix-dxvk.log" ]]; then errs=$(grep -c " err: " "$d/remix-dxvk.log"); else errs=-1; fi
  backends=$(grep -a "backend: " "$d/remix-dxvk.log" "$d/toolkit.log" 2>/dev/null | grep -ao 'backend: [^(]*' | sort | uniq -c | tr '\n' ';')
  created=$(grep -ac "\[independent NRC\] created" "$d/remix-dxvk.log" "$d/toolkit.log" 2>/dev/null | awk -F: '{s+=$NF} END{print s+0}')
  caps=$(grep -a "PROBE captured" "$d/toolkit.log" | awk '$4>0' | wc -l)
  echo "backend=$backend rc=$rc runtime errors=$errs NRC contexts created=$created captures=$caps/6 selected: $backends"
  grep -a "PROBE captured" "$d/toolkit.log" | sed 's/^/   /'
  want="Tensor Cores"; [[ $backend == fp32 ]] && want="fp32"
  grep -aq "backend: $want" "$d/remix-dxvk.log" "$d/toolkit.log" 2>/dev/null || { echo "   FAIL: backend '$want' not reported"; fail=1; }
  [[ $rc -eq 0 && $caps -eq 6 ]] || { echo "   FAIL backend=$backend"; fail=1; }
  [[ "$errs" == 0 ]] || echo "   NOTE: $errs runtime error lines (see remix-dxvk.log)"
  H="$(cfg_hash)"; [[ -n "$H0" && "$H" != "$H0" ]] && cp -p "$OUT/user.config.json.before" "$CFG" && echo "   NOTE: settings file restored"
done
python3 - "$OUT" <<'PY'
import os, sys
import numpy as np
from PIL import Image
out = sys.argv[1]
def load(b, n):
    p = os.path.join(out, b, n)
    return np.asarray(Image.open(p).convert("RGB"), dtype=np.float64) if os.path.exists(p) else None
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)
def bright_psnr(a, b):
    # Dark and mid-tone areas carry a per-frame dither pattern (values 0-60 changing every
    # frame; stage 7 run 1 gave 23 dB raw for two otherwise matching images), so the backends
    # are compared on pixels that are bright (>= 100 in every channel) in both images.
    m = (a.min(axis=2) >= 100) & (b.min(axis=2) >= 100)
    e = float(((a - b)[m] ** 2).mean()) if m.any() else 0.0
    return (99.0 if e == 0 else 10 * np.log10(255 ** 2 / e)), 100.0 * m.mean()
for n in ("step1_nrc_960x540.png", "step2_nrc_1920x1080.png", "step2_nrc_1280x720.png", "step3_restir.png", "step3_nrc_again.png", "step4_nrc_reopened.png"):
    a, b = load("auto", n), load("fp32", n)
    if a is not None and b is not None and a.shape == b.shape:
        bp, frac = bright_psnr(a, b)
        print(f"{n:28s} Tensor Cores vs FP32: PSNR {psnr(a, b):.2f} dB raw, {bp:.2f} dB on bright pixels ({frac:.0f} %), mean {a.mean():.1f} / {b.mean():.1f}")
PY
echo "RESULT $([[ $fail -eq 0 ]] && echo PASS || echo FAIL)"
exit $fail
