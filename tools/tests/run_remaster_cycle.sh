#!/usr/bin/env bash
# Stage 8 full remaster cycle on Linux:
#   1. capture   Windows test game (RemixSample.exe, original runtime) under Wine, capture on frame 300
#   2. pbr       ComfyUI PBRify on a CC0 texture (ambientCG Bricks075A, already in ComfyUI's input)
#   3. toolkit   project, HdRemix render, DDS ingest, edits, save/reopen, render, mod + RTX IO package
#                (tools/tests/remaster_cycle_toolkit.py)
#   4. playback  the packaged mod in the original runtime under Wine; screenshot with and without
#                the mod (DXVK_DUMP_SCREENSHOT_FRAME), the two must differ
# Works on a copy of the stage V test game in the output directory; nothing else is changed.
# Usage: tools/tests/run_remaster_cycle.sh [out dir]
#   CYCLE_ONLY_PLAYBACK=1  only step 4, on the game copy and package of an earlier run in [out dir]
#   CYCLE_SCREENSHOT_FRAME runtime frame of the playback screenshots (default 600)
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-$ROOT/.data/tmp/remaster-cycle-$(date +%Y%m%d-%H%M%S)}"
# Game (stage 9: any D3D9 game folder; default the RemixSample test game of stage V):
#   CYCLE_GAME_SRC     folder copied into <out>/game (the original is not changed)
#   CYCLE_GAME_EXE     executable relative to that folder;   CYCLE_GAME_ARGS  its arguments
#   CYCLE_RUNTIME_SRC  folder with the Remix runtime (d3d9.dll, .trex/) to install next to the exe
#   CYCLE_CAPTURE_FRAME / CYCLE_SCREENSHOT_FRAME / CYCLE_RUN_TIMEOUT
SRC_GAME="${CYCLE_GAME_SRC:-$ROOT/.data/tmp/remaster/game}"
EXE="${CYCLE_GAME_EXE:-RemixSample.exe}"
read -r -a GAME_ARGS <<< "${CYCLE_GAME_ARGS:-}"
RUNTIME_OPT=(); [[ -n "${CYCLE_RUNTIME_SRC:-}" ]] && RUNTIME_OPT=(--install-runtime "$CYCLE_RUNTIME_SRC")
RUN_TIMEOUT="${CYCLE_RUN_TIMEOUT:-300}"
PREFIX="$ROOT/.data/tmp/remaster/wineprefix-staging"
G="$OUT/game"
GD="$(dirname "$G/$EXE")"   # folder of the executable: rtx.conf, rtx-remix/, Screenshots/
mkdir -p "$OUT"
source "$ROOT/tools/env.sh" >/dev/null 2>&1
uid="$(id -u)"; export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
if [[ -z "${DISPLAY:-}" ]]; then xw="$(pgrep -a Xwayland | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"; [[ -n "$xw" ]] && export DISPLAY="$xw"; fi
[[ -z "${XAUTHORITY:-}" ]] && XAUTHORITY="$(ls "$XDG_RUNTIME_DIR"/xauth_* 2>/dev/null | head -1)" && export XAUTHORITY
fail=0
step() { echo "CYCLE $1 $2 ${3:-}"; [[ "$2" == PASS ]] || fail=1; }
# Unreal Engine 1 games leave System/Running.ini when they are ended by the timeout, and on the
# next start ask whether to start in safe mode (a dialog that blocks the run). The marker of
# the previous (test) run is moved into the output folder before each start.
clear_run_marker() {
  [[ -f "$GD/Running.ini" ]] && mv "$GD/Running.ini" "$OUT/Running.ini.before-$1"
  return 0
}

if [[ -z "${CYCLE_ONLY_PLAYBACK:-}" ]]; then
echo "== 1. capture (Wine)"
rsync -a --exclude 'playback_*' --exclude 'rtx-remix/captures/*' --exclude 'rtx-remix/logs/*' \
  --exclude 'rtx-remix/mods/*' "$SRC_GAME/" "$G/"
clear_run_marker capture
"$ROOT/tools/game/remix_wine_run.sh" --prefix "$PREFIX" "${RUNTIME_OPT[@]}" --capture-frame "${CYCLE_CAPTURE_FRAME:-300}" \
  --no-replacements --timeout "$RUN_TIMEOUT" "$G/$EXE" "${GAME_ARGS[@]}" > "$OUT/capture.log" 2>&1
CAPTURE="$(find "$GD/rtx-remix/captures" -maxdepth 1 -name 'capture_*.usd' | sort | tail -1)"
# A capture counts only if it holds the scene: CYCLE_MIN_MESHES / CYCLE_MIN_TEXTURES (stage 9:
# a game that fell back to its software renderer produced a capture of 2 meshes and 1 texture).
if [[ -n "$CAPTURE" ]]; then
  n_mesh=$(find "$GD/rtx-remix/captures/meshes" -name '*.usd*' 2>/dev/null | wc -l)
  n_tex=$(find "$GD/rtx-remix/captures/textures" -name '*.dds' 2>/dev/null | wc -l)
  if (( n_mesh >= ${CYCLE_MIN_MESHES:-1} && n_tex >= ${CYCLE_MIN_TEXTURES:-1} )); then
    step capture PASS "$CAPTURE ($n_mesh meshes, $n_tex textures)"
  else
    step capture FAIL "$CAPTURE has $n_mesh meshes and $n_tex textures (minimum ${CYCLE_MIN_MESHES:-1}/${CYCLE_MIN_TEXTURES:-1})"
  fi
else
  step capture FAIL "no capture USD"
fi
# Capture mode only for the capture run: remove the line remix_wine_run.sh added to the copy.
sed -i '/^rtx.enableReplacementAssets = False$/d' "$GD/rtx.conf"

echo "== 2. pbr (ComfyUI)"
PY="$RTX_REMIX_DATA_DIR/comfyui/venv/bin/python"; MAIN="$RTX_REMIX_DATA_DIR/comfyui/ComfyUI/main.py"
PBR="$OUT/pbr"; mkdir -p "$PBR"
if [[ -x "$PY" && -f "$MAIN" ]]; then
  "$PY" "$MAIN" --port 8190 > "$OUT/comfyui_server.log" 2>&1 & cpid=$!
  for _ in $(seq 1 180); do curl -fs http://127.0.0.1:8190/ >/dev/null 2>&1 && break; sleep 1; done
  python3 - "$ROOT" "$PBR" > "$OUT/pbr.log" 2>&1 <<'PY'
import json, pathlib, shutil, sys, time, urllib.request, urllib.error
root, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
base = "http://127.0.0.1:8190"
wf = json.loads((root / "sources/ComfyUI-RTX-Remix/api_workflows/integration_pbrify.json").read_text())
wf["177"]["inputs"]["image"] = "bricks075a_color.png"
for node in wf.values():
    if node.get("class_type") == "RTXRemixDownloadModel":
        node["inputs"]["force_download"] = False
req = urllib.request.Request(base + "/prompt", data=json.dumps({"prompt": wf, "client_id": "stage8-cycle"}).encode(),
                             headers={"Content-Type": "application/json"})
pid = json.loads(urllib.request.urlopen(req, timeout=30).read())["prompt_id"]
print("prompt", pid, flush=True)
deadline = time.time() + 900
while time.time() < deadline:
    time.sleep(2)
    try:
        hist = json.loads(urllib.request.urlopen(f"{base}/history/{pid}", timeout=10).read())
    except urllib.error.HTTPError:
        continue
    if pid in hist:
        break
else:
    print("timeout"); sys.exit(1)
comfy_out = root / ".data/comfyui/ComfyUI/output"
n = 0
for node in hist[pid].get("outputs", {}).values():
    for img in node.get("images", []):
        src = comfy_out / img.get("subfolder", "") / img["filename"]
        if src.exists():
            shutil.copy2(src, out / src.name); n += 1
print("copied", n, sorted(p.name for p in out.iterdir()))
sys.exit(0 if n else 1)
PY
  rc=$?
  kill "$cpid" 2>/dev/null; wait "$cpid" 2>/dev/null
  [[ $rc -eq 0 && -n "$(ls "$PBR"/albedo* 2>/dev/null)" ]] && step pbr PASS "$(ls "$PBR" | tr '\n' ' ')" || step pbr FAIL "see pbr.log"
else
  step pbr FAIL "ComfyUI not installed in .data/comfyui"
fi

echo "== 3. toolkit"
CYCLE_OUT="$OUT/toolkit" CYCLE_REMIX_DIR="$GD/rtx-remix" CYCLE_CAPTURE="$CAPTURE" CYCLE_PBR_DIR="$PBR" \
  timeout 1800 "$ROOT/tools/run-toolkit.sh" --headless --/app/renderer/backend=remix --/crashreporter/enabled=false \
  --exec "\"$ROOT/tools/tests/remaster_cycle_toolkit.py\"" > "$OUT/toolkit.log" 2>&1
grep -h '^CYCLE ' "$OUT/toolkit.log" | sed 's/^CYCLE /CYCLE toolkit:/'
grep -q '^CYCLE RESULT PASS' "$OUT/toolkit.log" || fail=1
fi

echo "== 4. playback (Wine, original runtime)"
PKG="$OUT/toolkit/package"
if [[ -n "$(find "$PKG" -name 'mod.usd*' 2>/dev/null)" ]]; then
  MODS="$GD/rtx-remix/mods"; mkdir -p "$MODS"
  # The project wizard linked the project into mods/; the packaged mod replaces that link in the copy.
  [[ -L "$MODS/Stage8Remaster" ]] && mv "$MODS/Stage8Remaster" "$OUT/mods-link-Stage8Remaster"
  [[ -d "$MODS/Stage8Remaster" ]] || cp -r "$PKG" "$MODS/Stage8Remaster"
  # base2 repeats the run without the mod: the control for differences that come from timing
  # (flybys, animations), not from the mod (stage 9: a grey UT frame passed the old 0.1 % test).
  for v in mod base base2; do
    conf_backup="$OUT/rtx.conf.before-$v"; cp -p "$GD/rtx.conf" "$conf_backup"
    [[ $v == base* ]] && echo "rtx.enableReplacementAssets = False" >> "$GD/rtx.conf"
    # The runtime writes Screenshots/ next to the game; one attempt more if no screenshot appeared.
    for attempt in 1 2; do
      mkdir -p "$GD/Screenshots"; find "$GD/Screenshots" -maxdepth 1 -name 'rtxImagePostTonemapping*.dds' -exec mv -t "$OUT" {} + 2>/dev/null
      clear_run_marker "playback-$v-$attempt"
      DXVK_DUMP_SCREENSHOT_FRAME="${CYCLE_SCREENSHOT_FRAME:-600}" "$ROOT/tools/game/remix_wine_run.sh" --prefix "$PREFIX" \
        --timeout "$RUN_TIMEOUT" "$G/$EXE" "${GAME_ARGS[@]}" > "$OUT/playback-$v-$attempt.log" 2>&1
      cp -p "$GD/rtx-remix/logs/remix-dxvk.log" "$OUT/playback-$v-$attempt.remix-dxvk.log" 2>/dev/null
      shot="$(find "$GD/Screenshots" -maxdepth 1 -name 'rtxImagePostTonemapping*.dds' | sort | tail -1)"
      [[ -n "$shot" ]] && { mv "$shot" "$OUT/playback-$v.dds"; break; }
      echo "playback $v attempt $attempt: no screenshot"
    done
    cp -p "$conf_backup" "$GD/rtx.conf"
  done
  python3 - "$OUT" "$ROOT/tools/diag" > "$OUT/playback-compare.txt" 2>&1 <<'PY'
import sys
sys.path.insert(0, sys.argv[2])
import numpy as np
from PIL import Image
from dds_to_png import read
out = sys.argv[1]
img = {v: read(f"{out}/playback-{v}.dds") for v in ("mod", "base", "base2")}
for v, a in img.items():
    Image.fromarray(a).save(f"{out}/playback-{v}.png")
def diff(x, y):
    d = np.abs(img[x].astype(np.float64) - img[y].astype(np.float64)).mean(axis=2)
    return d.mean(), (d > 10).mean() * 100
m_mean, m_px = diff("mod", "base")
c_mean, c_px = diff("base2", "base")
detail = float(np.std(img["base"].astype(np.float64).mean(axis=2)))
print(f"mod vs base: mean abs difference {m_mean:.3f}, pixels differing > 10: {m_px:.2f} %")
print(f"control base2 vs base: mean abs difference {c_mean:.3f}, pixels differing > 10: {c_px:.2f} %")
print(f"frame detail (std of luminance): {detail:.1f}")
# The mod must change clearly more than a repeated run without it, in a frame that shows a scene.
ok = detail > 8 and m_px > 1.0 and m_px > 3 * c_px
sys.exit(0 if ok else 1)
PY
  [[ $? -eq 0 ]] && step playback PASS "$(tr '\n' ';' < "$OUT/playback-compare.txt")" || step playback FAIL "$(tr '\n' ';' < "$OUT/playback-compare.txt" 2>/dev/null)"
else
  step playback FAIL "no packaged mod"
fi

echo "RESULT $([[ $fail -eq 0 ]] && echo PASS || echo FAIL)"
exit $fail
