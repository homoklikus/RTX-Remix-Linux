#!/usr/bin/env bash
# Builds the object-count layer into .data/work/vk_object_count (layer json next to the library).
# Use: VK_ADD_LAYER_PATH=<that dir> VK_INSTANCE_LAYERS=VK_LAYER_RTXREMIX_object_count VK_COUNT_OUT=<file>
set -euo pipefail
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
OUT="$SRC/../../../.data/work/vk_object_count"
mkdir -p "$OUT"
gcc -O2 -Wall -shared -fPIC -fvisibility=hidden -o "$OUT/libVkLayer_rtxremix_object_count.so" "$SRC/vk_object_count_layer.c" -lpthread
cp "$SRC/VkLayer_rtxremix_object_count.json" "$OUT/"
echo "$OUT"
