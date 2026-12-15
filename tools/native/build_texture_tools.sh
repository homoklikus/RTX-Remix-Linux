#!/usr/bin/env bash
# Buduje natywny rtx_texconv (BC4/BC5/BC7/RGBA8 -> mipmapowany DDS/KMG).
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"

BC7_DIR="$RTX_REMIX_DATA_DIR/native/textures/bc7enc_rdo"
STB_DIR="$RTX_REMIX_SOURCES_DIR/dxvk-remix/submodules/dlss/NVIDIAImageScaling/samples/third_party/stb"
OUT="$RTX_REMIX_DATA_DIR/native/textures/rtx_texconv"

if [[ ! -f "$BC7_DIR/bc7enc.cpp" ]]; then
  "$_ROOT/tools/native/fetch_texture_tools.sh"
fi
if [[ ! -f "$STB_DIR/stb_image.h" ]]; then
  echo "Brak stb_image.h w $STB_DIR" >&2
  exit 1
fi

mkdir -p "$(dirname "$OUT")"
echo "== Budowa rtx_texconv"
g++ -std=c++17 -O2 -g -DNDEBUG -w \
  -I"$BC7_DIR" -I"$STB_DIR" \
  "$_ROOT/tools/native/rtx_texconv.cpp" \
  "$BC7_DIR/bc7enc.cpp" \
  "$BC7_DIR/rgbcx.cpp" \
  "$BC7_DIR/bc7decomp.cpp" \
  -o "$OUT" -lm

(cd "$(dirname "$OUT")" && sha256sum rtx_texconv > rtx_texconv.sha256)
echo "Gotowe: $OUT"
