#!/usr/bin/env bash
# HdRemix texture hot reload (inotify) without reopening the stage: modify in
# place, atomic replace, rename away, create, delete, create again, on a
# texture whose path has spaces and Polish characters. Checks the colour of
# the textured cube after every step. Also renders the per-vertex/per-face
# displayColor scene.
#
# Usage: tools/tests/run_hdremix_hotreload_test.sh [out dir]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
OUT="${1:-${RTX_TEST_RUN_DIR:-$ROOT/.data/tmp/test-runs/$(date +%Y%m%d-%H%M%S)}/hdremix_hotreload}"
PLUGIN_DIR="${HDREMIX_PLUGIN_OUT:-$RTX_REMIX_DATA_DIR/native/hdremix}"
BIN="$ROOT/.data/native/tests/hdremix/hdremix_plugin_test"
[[ -x "$BIN" ]] || { echo "Brak $BIN (tools/native/run_hdremix_plugin_tests.sh buduje test)" >&2; exit 1; }
D="$OUT/Zażółć gęślą jaźń"
mkdir -p "$D/źródła"
python3 - "$D" "$OUT" "$ROOT/tools/native/tests/hdremix_displaycolor_scene.usda" <<'EOF'
import shutil, sys
from PIL import Image
d, out, base = sys.argv[1:4]
cols = {"czerwona": (230, 20, 20), "zielona": (20, 200, 20), "niebieska": (20, 40, 230), "żółta": (230, 220, 20)}
for n, c in cols.items():
    Image.new("RGB", (64, 64), c).save(f"{d}/źródła/{n}.png")
tex = f"{d}/tekstura główna.png"
shutil.copy(f"{d}/źródła/czerwona.png", tex)
s = open(base).read()
s = s.replace('''        color3f[] primvars:displayColor = [(1, 0, 0), (0, 1, 0), (0, 0, 1), (1, 1, 0), (0, 1, 1), (1, 0, 1)] (
            interpolation = "uniform"
        )''', '        rel material:binding = </World/Looks/HotReload>', 1)
mat = f'''        def Material "HotReload"
        {{
            token outputs:surface.connect = </World/Looks/HotReload/PreviewSurface.outputs:surface>
            def Shader "PreviewSurface"
            {{
                uniform token info:id = "UsdPreviewSurface"
                color3f inputs:diffuseColor.connect = </World/Looks/HotReload/Tex.outputs:rgb>
                float inputs:roughness = 0.6
                token outputs:surface
            }}
            def Shader "Tex"
            {{
                uniform token info:id = "UsdUVTexture"
                asset inputs:file = @{tex}@
                float3 outputs:rgb
            }}
        }}

'''
s = s.replace('    def "Looks"\n    {\n', '    def "Looks"\n    {\n' + mat, 1)
open(f"{out}/hotreload_scene.usda", "w").write(s)
S = f"{d}/źródła"
ops = [("modify", tex, f"{S}/zielona.png"), ("atomic", tex, f"{S}/niebieska.png"),
       ("rename", tex, f"{d}/odłożona.png"), ("create", tex, f"{S}/żółta.png"),
       ("delete", tex), ("create", tex, f"{S}/czerwona.png")]
open(f"{out}/ops.txt", "w").write("\n".join("\t".join(o) for o in ops) + "\n")
EOF
USDLIB="$(ls -d "$RTX_REMIX_BUILD_DIR"/linux-x86_64/release/extscache/omni.usd.libs-*/bin | head -1)"
PYPLUG="$(ls -d "$RTX_REMIX_DATA_DIR"/packman/chk/kit-kernel/*/kernel/plugins | head -1)"
export LD_LIBRARY_PATH="$USDLIB:$PYPLUG" PXR_PLUGINPATH_NAME="$RTX_REMIX_DATA_DIR/native/usd-plugins/usdg"
"$BIN" "$PLUGIN_DIR" "$ROOT/tools/native/tests/hdremix_displaycolor_scene.usda" "$OUT/displaycolor.png" 90 960 540 1 0 > "$OUT/displaycolor.log" 2>&1
HDREMIX_TEST_TEXTURE_OPS="$OUT/ops.txt" "$BIN" "$PLUGIN_DIR" "$OUT/hotreload_scene.usda" "$OUT/hr.png" 30 640 360 1 0 > "$OUT/hotreload.log" 2>&1
python3 - "$OUT" <<'EOF'
import sys
import numpy as np
from PIL import Image
out = sys.argv[1]
def region(path, box):
    a = np.asarray(Image.open(path).convert("RGB")).astype(float)
    h, w, _ = a.shape
    y0, y1, x0, x1 = box
    return a[int(h*y0):int(h*y1), int(w*x0):int(w*x1)].reshape(-1, 3).mean(0)
cube = (0.48, 0.66, 0.31, 0.46)
# expected dominant channel per step: red, green, blue, fallback(grey), yellow, fallback, red
expect = ["r", "g", "b", "grey", "y", "grey", "r"]
fails = 0
for i, e in enumerate(expect):
    r, g, b = region(f"{out}/hr.png.step{i}.png", cube)
    ok = {"r": r > 1.6*g and r > 1.6*b, "g": g > 1.6*r and g > 1.6*b, "b": b > 1.6*r and b > 1.6*g,
          "y": r > 1.6*b and g > 1.6*b, "grey": max(r, g, b) - min(r, g, b) < 25}[e]
    fails += 0 if ok else 1
    print(f"{'PASS' if ok else 'FAIL'} step {i} expected {e}: mean {r:.0f} {g:.0f} {b:.0f}")
# displayColor: quad corners (vertex interpolation) and cube faces (uniform)
q = {"red corner": (0.75, 0.80, 0.56, 0.60), "green corner": (0.75, 0.80, 0.82, 0.86)}
r, g, b = region(f"{out}/displaycolor.png", q["red corner"]); okr = r > 1.4*g and r > 1.4*b
r2, g2, b2 = region(f"{out}/displaycolor.png", q["green corner"]); okg = g2 > 1.2*r2 and g2 > 1.2*b2
print(f"{'PASS' if okr else 'FAIL'} displayColor vertex: red corner {r:.0f} {g:.0f} {b:.0f}")
print(f"{'PASS' if okg else 'FAIL'} displayColor vertex: green corner {r2:.0f} {g2:.0f} {b2:.0f}")
fails += (not okr) + (not okg)
sys.exit(1 if fails else 0)
EOF
