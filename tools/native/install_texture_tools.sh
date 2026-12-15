#!/usr/bin/env bash
# Instaluje natywny rtx_texconv w katalogach uzywanych przez runtime i Toolkit.
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"

SRC="$RTX_REMIX_DATA_DIR/native/textures/rtx_texconv"
if [[ ! -x "$SRC" ]]; then
  echo "Brak $SRC (uruchom tools/native/build_texture_tools.sh)" >&2
  exit 1
fi

# Nie instalujemy w katalogu paczki Windows NVTT (deps/tools/nvtt -> packman
# nvtt-exporter-standalone-windows); natywny runtime/Toolkit szuka narzedzia
# w .data/native lub przez RTX_TEXCONV/PATH.
DEFAULT_DESTS=("$RTX_REMIX_DATA_DIR/native/dxvk-core" "$RTX_REMIX_DATA_DIR/native/hdremix")

if (( $# > 0 )); then
  DESTS=("$@")
else
  DESTS=("${DEFAULT_DESTS[@]}")
fi

for dest in "${DESTS[@]}"; do
  mkdir -p "$dest"
  cp -p "$SRC" "$dest/rtx_texconv"
  cp -p "$RTX_REMIX_DATA_DIR/native/textures/bc7enc_rdo/LICENSE" "$dest/rtx_texconv-LICENSE.txt"
  if [[ -x "$(dirname "$SRC")/rtx_bc6h" ]]; then
    cp -p "$(dirname "$SRC")/rtx_bc6h" "$dest/rtx_bc6h"
    cp -p "$RTX_REMIX_DATA_DIR/src/DirectXTex/LICENSE" "$dest/rtx_bc6h-DirectXTex-LICENSE.txt"
  fi
  echo "Zainstalowano rtx_texconv w $dest"
done
