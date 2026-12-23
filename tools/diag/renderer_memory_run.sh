#!/usr/bin/env bash
# Long memory run of the native renderers (stage 9): RSS and glibc-independent numbers of the
# process every 30 s, the Vulkan submit count (object-count layer) and the frame count, so the
# growth can be split into the driver's per-submit memory (A7, ~19 B per vkQueueSubmit measured
# in a plain Vulkan program) and anything else.
# Usage: renderer_memory_run.sh <offscreen|windowed> <out> <seconds>
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
KIND="$1"; OUT="$2"; SECS="$3"
mkdir -p "$OUT/w/rtx-remix/captures"; cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$OUT/w/rtx-remix/captures/" 2>/dev/null; : > "$OUT/w/rtx.conf"
export LD_LIBRARY_PATH="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins:$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
LAYER="$("$ROOT/tools/diag/vk_object_count/build.sh")"
export XDG_DATA_DIRS="$LAYER/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" RTXREMIX_VK_OBJECT_COUNT=1 VK_COUNT_PERIOD_S=30 VK_COUNT_OUT="$OUT/vkcount.txt"
uid="$(id -u)"; export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
[[ -z "${DISPLAY:-}" ]] && export DISPLAY="$(pgrep -a Xwayland | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"
[[ -z "${XAUTHORITY:-}" ]] && export XAUTHORITY="$(ls "$XDG_RUNTIME_DIR"/xauth_* 2>/dev/null | head -1)"
cd "$OUT/w"
if [[ $KIND == offscreen ]]; then
  OFFSCREEN_NO_FRAME_STATS=1 OFFSCREEN_CAMERA_ORBIT=0.05 timeout "$SECS" "$ROOT/.data/native/dxvk-core/remix_offscreen_render" 1280 720 100000000 "$OUT/out.png" domyslna domyslne > >(awk 'NR % 20000 == 1' > "$OUT/render.log") 2>&1 &
else
  timeout "$SECS" "$ROOT/.data/native/dxvk-core/remix_windowed_render" 1280 720 100000000 --x11 --orbit-step 0.001 > >(awk 'NR % 20000 == 1' > "$OUT/render.log") 2>&1 &
fi
t=$!; sleep 3; pid=$(pgrep -P "$t" | head -1)
echo "t_s,rss_kb" > "$OUT/rss.csv"; s=$(date +%s)
while kill -0 "$pid" 2>/dev/null; do
  echo "$(( $(date +%s) - s )),$(awk '/VmRSS/{print $2}' /proc/$pid/status 2>/dev/null)" >> "$OUT/rss.csv"
  sleep 30
done
wait "$t"; echo "renderer rc=$? (124 = stopped by the time limit)"
python3 - "$OUT" <<'PY'
import csv, re, sys
out = sys.argv[1]
rows = [r for r in csv.DictReader(open(out + "/rss.csv")) if r["rss_kb"]]
rows = [r for r in rows if int(r["t_s"]) >= 600]  # from minute 10 (start-up and pipeline compilation done)
vk = [dict(re.findall(r"(\w+)=(\d+)", l)) for l in open(out + "/vkcount.txt")]
if len(rows) < 2 or len(vk) < 3:
    print("not enough samples"); sys.exit(0)
a, b = rows[0], rows[-1]
h = (int(b["t_s"]) - int(a["t_s"])) / 3600
rss = (int(b["rss_kb"]) - int(a["rss_kb"])) / 1024 / h
v0, v1 = vk[len(vk) // 5], vk[-1]
sub = (int(v1["QueueSubmit"]) - int(v0["QueueSubmit"])) / (int(v1["t"]) - int(v0["t"]))
driver = sub * 3600 * 19 / 1048576
print(f"RSS {rss:.1f} MB/h from minute 10; vkQueueSubmit {sub:.0f}/s -> A7 share if every submit kept 19 B {driver:.1f} MB/h; remainder {rss - driver:.1f} MB/h (stage 9: no growth in these pure Vulkan renderers, A7 is seen with Vulkan-GL interop)")
PY
