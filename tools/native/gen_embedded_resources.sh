#!/usr/bin/env bash
# Generuje naglowki zasobow osadzanych w runtime (odpowiednik generatora
# `embedding_compiler`/nv_xxd z meson.build dxvk-remix) z tych samych,
# przypietych pakietow co oficjalny build (packman-external.xml):
#   rtx-remix-omni_core_materials@16 -> .data/native/dxvk-mdl/*.mdl.h
#   rtx-remix-fonts@2                -> .data/native/dxvk-fonts/*.ttf.h
# Wczesniej MDL pochodzily z instalacji Toolkit 1.6.1 (inna wersja plikow),
# a krok nie byl zapisany w zadnym skrypcie (audyt K5).
set -euo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"
SRC="$RTX_REMIX_SOURCES_DIR/dxvk-remix"
EXT="$RTX_REMIX_DATA_DIR/native/external"
PACKMAN="$SRC/scripts-common/packman/packman"
mkdir -p "$EXT"

# Wersje czytane z packman-external.xml, zeby nie rozjechaly sie z upstreamem.
pkg_version() {
  python3 - "$SRC/packman-external.xml" "$1" <<'PY'
import sys, xml.etree.ElementTree as ET
for pkg in ET.parse(sys.argv[1]).iter("package"):
    if pkg.get("name") == sys.argv[2]:
        print(pkg.get("version")); break
PY
}
for spec in "rtx-remix-omni_core_materials omni_core_materials" "rtx-remix-fonts fonts"; do
  set -- $spec
  ver="$(pkg_version "$1")"
  [[ -n "$ver" ]] || { echo "Brak wersji $1 w packman-external.xml" >&2; exit 1; }
  bash "$PACKMAN" install -l "$EXT/$2" "$1" "$ver" >/dev/null
  echo "$1@$ver -> $EXT/$2"
done

embed() { python3 "$_ROOT/tools/native/embed_font.py" "$1" "$2" >/dev/null; }
MDL_OUT="$RTX_REMIX_DATA_DIR/native/dxvk-mdl"
FONT_OUT="$RTX_REMIX_DATA_DIR/native/dxvk-fonts"
mkdir -p "$MDL_OUT" "$FONT_OUT"
# Lista zgodna z src/lssusd/meson.build.
for m in AperturePBR_Opacity AperturePBR_Translucent AperturePBR_Model AperturePBR_Normal AperturePBR_SpriteSheet; do
  embed "$EXT/omni_core_materials/Base/$m.mdl" "$MDL_OUT/$m.mdl.h"
done
# Lista zgodna z src/dxvk/meson.build (dxvk_embedded_data_files).
embed "$EXT/fonts/NVIDIASans/NVIDIASansMd.ttf" "$FONT_OUT/NVIDIASansMd.ttf.h"
embed "$EXT/fonts/NVIDIASans/NVIDIASansBd.ttf" "$FONT_OUT/NVIDIASansBd.ttf.h"
embed "$EXT/fonts/RobotoMono/RobotoMonoRg.ttf" "$FONT_OUT/RobotoMonoRg.ttf.h"
echo "Naglowki: $MDL_OUT, $FONT_OUT"
