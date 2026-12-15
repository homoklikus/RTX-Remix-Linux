#!/usr/bin/env bash
# Kopiuje natywne biblioteki AI (NRD + oficjalne feature NGX) do katalogow
# docelowych, z ktorych korzysta natywny runtime i HdRemix.
#
# Uzycie: tools/native/install_ai_runtime_libs.sh [katalog ...]
# Domyslnie: .data/native/dxvk-core i .data/native/hdremix
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"

NRD_LIB="$RTX_REMIX_DATA_DIR/native/nrd/libNRD.so"
NGX_DIR="${NGX_LIBS_DIR:-$RTX_REMIX_DATA_DIR/native/ngx}"

if [[ ! -f "$NRD_LIB" ]]; then
  echo "Brak $NRD_LIB (uruchom tools/native/build_nrd.sh)" >&2
  exit 1
fi
if ! ls "$NGX_DIR"/libnvidia-ngx-dlss.so.* >/dev/null 2>&1; then
  echo "Brak bibliotek NGX w $NGX_DIR (uruchom tools/native/fetch_ngx_libs.sh)" >&2
  exit 1
fi

if (( $# == 0 )); then
  set -- "$RTX_REMIX_DATA_DIR/native/dxvk-core" "$RTX_REMIX_DATA_DIR/native/hdremix"
fi

for dest in "$@"; do
  mkdir -p "$dest"
  cp -p "$NRD_LIB" "$dest/libNRD.so"
  cp -p "$NGX_DIR"/libnvidia-ngx-dlss.so.* "$dest/"
  cp -p "$NGX_DIR"/libnvidia-ngx-dlssd.so.* "$dest/"
  cp -p "$NGX_DIR"/libnvidia-ngx-dlssg.so.* "$dest/"
  cp -p "$NGX_DIR/LICENSE.txt" "$dest/NVIDIA-NGX-LICENSE.txt"
  echo "Zainstalowano NRD + NGX w $dest"
done
