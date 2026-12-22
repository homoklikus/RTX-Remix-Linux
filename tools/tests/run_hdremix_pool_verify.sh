#!/usr/bin/env bash
# Stage 9: HdRemix device pool verification. The same Toolkit sequence (hdremix_pool_verify.py) runs
# with the pool off and on; captures of the two runs are compared, device creation is counted with
# the object-count layer, and the logs are checked for pool reuse and clean shutdown.
# Usage: run_hdremix_pool_verify.sh <out> [project A] [project B] [reopens]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; A="${2:-}"; B="${3:-}"; N="${4:-100}"
mkdir -p "$OUT"
source "$ROOT/tools/env.sh" >/dev/null 2>&1
uid="$(id -u)"; export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
[[ -z "${DISPLAY:-}" ]] && export DISPLAY="$(pgrep -a Xwayland | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"
[[ -z "${XAUTHORITY:-}" ]] && export XAUTHORITY="$(ls "$XDG_RUNTIME_DIR"/xauth_* 2>/dev/null | head -1)"
LAYER="$("$ROOT/tools/diag/vk_object_count/build.sh")"
fail=0
for pool in ${POOLV_MODES:-0 1}; do  # 0: off, 1: on (default since stage 9)
  D="$OUT/pool$pool"; mkdir -p "$D"
  s=$(date +%s)
  RTX_HDREMIX_DEVICE_POOL=$pool POOLV_OUT="$D/captures" POOLV_PROJECT_A="$A" POOLV_PROJECT_B="$B" POOLV_REOPENS="$N" \
    XDG_DATA_DIRS="$LAYER/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" RTXREMIX_VK_OBJECT_COUNT=1 \
    VK_COUNT_PERIOD_S=10 VK_COUNT_OUT="$D/vkcount.txt" \
    timeout 7200 "$ROOT/tools/run-toolkit.sh" --headless --/app/renderer/backend=remix --/crashreporter/enabled=false \
    --exec "\"$ROOT/tools/tests/hdremix_pool_verify.py\"" > "$D/kit.log" 2>&1
  rc=$?
  echo "pool=$pool rc=$rc $(( $(date +%s) - s )) s; $(grep -c '^PROBE PASS' "$D/kit.log") PASS, $(grep -c '^PROBE FAIL' "$D/kit.log") FAIL"
  grep -E '^PROBE (FAIL|ids|features|reopen)' "$D/kit.log"
  echo "   devices created $(grep -c 'pipeline compile safety' "$D/kit.log"), pooled reuse $(grep -c 'device pool: reusing' "$D/kit.log"), kept $(grep -c 'device pool: Vulkan device kept' "$D/kit.log")"
  echo "   vulkan: $(tail -1 "$D/vkcount.txt" 2>/dev/null | grep -oE '(Device|DestroyDevice|Instance|DestroyInstance)=[0-9]+' | tr '\n' ' ')"
  grep -q 'POOLV RESULT PASS' "$D/kit.log" && [[ $rc -eq 0 ]] || fail=1
  # shutdown: Kit ends the process without destroying the last render delegate (in both modes no
  # runtime shutdown is logged after the quit request), so the device in use at that moment is left
  # to the driver's process-exit cleanup. The check: no more devices left than that one (plus one
  # created by the process outside HdRemix), i.e. no device piling up across scene switches.
  last="$(tail -1 "$D/vkcount.txt" 2>/dev/null)"
  dc=$(grep -oE ' Device=[0-9]+' <<<"$last" | cut -d= -f2); dd=$(grep -oE 'DestroyDevice=[0-9]+' <<<"$last" | cut -d= -f2)
  left=$(( ${dc:-0} - ${dd:-0} ))
  echo "   shutdown: devices created ${dc:-?}, destroyed ${dd:-0}, left to process exit $left; idle-device exit message $(grep -c 'idle Vulkan device shut down at exit' "$D/kit.log")"
  [[ -n "$dc" && $left -le 2 ]] || { echo "   FAIL more than two Vulkan devices alive at the end"; fail=1; }
done
if [[ -d "$OUT/pool0/captures" && -d "$OUT/pool1/captures" ]]; then
  python3 - "$OUT/pool0/captures" "$OUT/pool1/captures" <<'PY'
import math, os, sys
import numpy as np
from PIL import Image
a, b = sys.argv[1], sys.argv[2]
worst = 99.0
for name in sorted(os.listdir(a)):
    if not name.endswith(".png") or not os.path.exists(os.path.join(b, name)):
        continue
    x = np.asarray(Image.open(os.path.join(a, name)).convert("RGB"), dtype=np.float64)
    y = np.asarray(Image.open(os.path.join(b, name)).convert("RGB"), dtype=np.float64)
    if x.shape != y.shape:
        print(f"COMPARE {name}: size differs"); worst = 0; continue
    mse = ((x - y) ** 2).mean()
    psnr = 99.0 if mse == 0 else 10 * math.log10(255 ** 2 / mse)
    worst = min(worst, psnr)
    print(f"COMPARE {name}: pool off vs on PSNR {psnr:.1f} dB, mean abs {np.abs(x - y).mean():.2f}")
print(f"COMPARE worst PSNR {worst:.1f} dB")
PY
fi
echo "RESULT $([[ $fail -eq 0 ]] && echo PASS || echo FAIL)"
exit $fail
