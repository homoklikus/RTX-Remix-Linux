#!/usr/bin/env bash
# Stage 8 runtime feature checks with the native offscreen renderer:
#   cache    DXVK state cache lifecycle: a cache without runtime id is moved to .prev and a .meta is
#            written; the next start keeps the cache; the variant limit trims a runaway cache
#            (old 35k-entry Toolkit cache, if its copy exists); DXVK_STATE_CACHE_RESET=1 resets it
#   capture  native scene capture (DXVK_RTX_CAPTURE_ENABLE_ON_FRAME) writes a capture USD
#   visible  visible-set export over @RemixVisibleSetDump answers two requests
#   message  MessageChannel notification UWM_REMIX_UIACTIVE_MSG reaches @RemixMessageChannelClient
#   remixapi remixapi_native_CopyRenderingOutput copies the final output into a host image (same as the render)
# Every check uses its own work directory; the cache check uses its own DXVK_STATE_CACHE_PATH.
# Usage: tools/tests/run_runtime_features_check.sh [out dir] [offscreen binary]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-$ROOT/.data/tmp/runtime-features-$(date +%Y%m%d-%H%M%S)}"
BIN="${2:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
NAME="$(basename "$BIN")"
OLD_CACHE="$ROOT/.data/diag/dxvk-cache-before-reset-20261220/kit.dxvk-cache"
export LD_LIBRARY_PATH="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins:$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
mkdir -p "$OUT"
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
prep() { mkdir -p "$1/rtx-remix/captures"; cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$1/rtx-remix/captures/" 2>/dev/null; printf '%s\n' "${@:2}" > "$1/rtx.conf"; }
run() { # dir frames [env...]
  local w="$1" frames="$2"; shift 2
  (cd "$w" && env "$@" timeout 300 "$BIN" 640 360 "$frames" "$w/out.png" domyslna domyslne > "$w/stdout.log" 2>&1)
  local rc=$?; echo "$rc" > "$w/rc"
  # A crash at start-up (driver issue A1, libnvidia-eglcore) is reported, not hidden.
  [[ $rc -eq 0 ]] || { echo "FAIL renderer exit $(basename "$w") rc=$rc"; fail=1; }
}

echo "== cache"
C="$OUT/cache"; mkdir -p "$C"
printf 'DXVK\x0c\x00\x00\x00\x00\x00\x00\x00' > "$C/$NAME.dxvk-cache"   # valid empty v12 cache without .meta
w="$OUT/cache1"; prep "$w"; run "$w" 30 DXVK_STATE_CACHE_PATH="$C"
check "cache without runtime id moved to .prev" '[[ -f "$C/$NAME.dxvk-cache.prev" ]] && grep -q "has no runtime id" "$w/stdout.log"'
check "meta written" 'grep -q "^runtime " "$C/$NAME.dxvk-cache.meta"'
w="$OUT/cache2"; prep "$w"; run "$w" 30 DXVK_STATE_CACHE_PATH="$C"
check "second start keeps the cache" '! grep -q "previous file kept" "$w/stdout.log"'
if [[ -f "$OLD_CACHE" ]]; then
  cp -p "$OLD_CACHE" "$C/$NAME.dxvk-cache"
  w="$OUT/cache3"; prep "$w"; run "$w" 30 DXVK_STATE_CACHE_PATH="$C"
  check "variant limit trims a runaway cache" 'grep -q "Dropped [0-9]* state cache entries beyond 1024" "$w/stdout.log"'
fi
w="$OUT/cache4"; prep "$w"; run "$w" 30 DXVK_STATE_CACHE_PATH="$C" DXVK_STATE_CACHE_RESET=1
check "reset on request" 'grep -q "reset on request" "$w/stdout.log"'

echo "== capture"
w="$OUT/capture"; prep "$w" "rtx.enableReplacementAssets = False"; run "$w" 120 DXVK_RTX_CAPTURE_ENABLE_ON_FRAME=20
check "native capture writes a USD" '[[ -n "$(find "$w/rtx-remix/captures" -name "capture_*.usd" -size +1k)" ]]'

echo "== visible"
w="$OUT/visible"; prep "$w"
(cd "$w" && RTX_VISIBLE_SET_DUMP_ENABLE=1 timeout 120 "$BIN" 640 360 40000 "$w/out.png" domyslna domyslne > "$w/stdout.log" 2>&1) & pid=$!
for _ in $(seq 120); do grep -q 'listening for requests' "$w/stdout.log" 2>/dev/null && break; sleep 0.5; done
sleep 2
python3 "$ROOT/tools/diag/remix_visible_set_request.py" --id 4242 --in-view --image --log "$w/stdout.log" --timeout 30 > "$w/answer1.txt" 2>&1
python3 "$ROOT/tools/diag/remix_visible_set_request.py" --id 4243 --detail 1 --log "$w/stdout.log" --timeout 30 > "$w/answer2.txt" 2>&1
kill "$pid" 2>/dev/null; wait "$pid" 2>/dev/null
check "visible set answers request 4242" 'grep -q "\"file\"" "$w/answer1.txt"'
check "visible set answers request 4243" 'grep -q "\"file\"" "$w/answer2.txt" && grep -q "\"requestId\": *4243" "$w/rtx-remix/logs/remix-visible-set.json"'

echo "== message"
python3 "$ROOT/tools/diag/remix_message_channel_listen.py" --count 1 --timeout 90 > "$OUT/messages.txt" 2>&1 & lp=$!
sleep 1
w="$OUT/message"; prep "$w" "rtx.showUI = 1"; run "$w" 60
wait "$lp"
check "MessageChannel notification received" 'grep -q "^UWM_REMIX_UIACTIVE_MSG 1 0" "$OUT/messages.txt"'

echo "== remixapi"
w="$OUT/remixapi"; prep "$w"; run "$w" 60 OFFSCREEN_REMIXAPI_COPY_TEST="$w/copy.png"
check "remixapi_native_CopyRenderingOutput (FINAL_COLOR) equals the render" 'grep -q "REMIXAPI_COPY_TEST rc=0 saved=1" "$w/stdout.log" && python3 -c "
import sys, numpy as np
from PIL import Image
a = np.asarray(Image.open(sys.argv[1]).convert(\"RGB\"), dtype=float); b = np.asarray(Image.open(sys.argv[2]).convert(\"RGB\"), dtype=float)
sys.exit(0 if a.shape == b.shape and np.abs(a - b).max() <= 1 else 1)" "$w/out.png" "$w/copy.png"'

echo "RESULT $([[ $fail -eq 0 ]] && echo PASS || echo FAIL)"
exit $fail
