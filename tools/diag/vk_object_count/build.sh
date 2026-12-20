#!/usr/bin/env bash
# Builds the object-count layer into .data/work/vk_object_count and writes two manifests:
#  - explicit: <out>/VkLayer_rtxremix_object_count.json
#      VK_ADD_LAYER_PATH=<out> VK_LOADER_LAYERS_ENABLE=*rtxremix_object_count   (plain Vulkan apps)
#  - implicit: <out>/share/vulkan/implicit_layer.d/ (enabled only with RTXREMIX_VK_OBJECT_COUNT=1)
#      XDG_DATA_DIRS=<out>/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share} RTXREMIX_VK_OBJECT_COUNT=1
#    Kit needs the implicit one: carb.graphics-vulkan clears the layer variables before vkCreateInstance.
# Prints <out>. Nothing outside the project is changed.
set -euo pipefail
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
OUT="$(cd "$SRC/../../.." && pwd -P)/.data/work/vk_object_count"
mkdir -p "$OUT/share/vulkan/implicit_layer.d"
gcc -O2 -Wall -shared -fPIC -fvisibility=hidden -o "$OUT/libVkLayer_rtxremix_object_count.so" "$SRC/vk_object_count_layer.c" -lpthread
cp "$SRC/VkLayer_rtxremix_object_count.json" "$OUT/"
python3 - "$SRC/VkLayer_rtxremix_object_count.json" "$OUT" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
m["layer"]["library_path"] = sys.argv[2] + "/libVkLayer_rtxremix_object_count.so"
m["layer"]["enable_environment"] = {"RTXREMIX_VK_OBJECT_COUNT": "1"}
m["layer"]["disable_environment"] = {"RTXREMIX_VK_OBJECT_COUNT_DISABLE": "1"}
json.dump(m, open(sys.argv[2] + "/share/vulkan/implicit_layer.d/VkLayer_rtxremix_object_count.json", "w"), indent=2)
PY
echo "$OUT"
