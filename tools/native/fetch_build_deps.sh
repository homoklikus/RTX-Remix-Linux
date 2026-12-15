#!/usr/bin/env bash
# Pobiera zaleznosci czasu budowy natywnego runtime (audyt K5). Kazdy plik
# z sieci jest weryfikowany suma SHA-256; ponowne uruchomienie niczego nie
# pobiera, jesli pliki sa juz na miejscu.
#
#   OpenUSD v25.11 (naglowki zgodne z omni.usd.libs w Kit 110.1.1)
#   oneTBB v2021.13.0 (naglowki zgodne z libtbb.so.12.13 z Kita)
#   rtx-remix-slang (dokladny kompilator NVIDIA z packman-external.xml;
#     prywatny fork Slanga dostepny tylko jako win64 - uruchamiany przez Wine
#     wylacznie podczas budowy; runtime i Toolkit dzialaja bez Wine)
#   SPIRV-Tools (spirv-val do walidacji shaderow)
set -euo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"
SRC_DIR="$RTX_REMIX_DATA_DIR/src"
TOOLS_DIR="$RTX_REMIX_DATA_DIR/tools"
DXVK_SRC="$RTX_REMIX_SOURCES_DIR/dxvk-remix"
mkdir -p "$SRC_DIR" "$TOOLS_DIR"

fetch() { # url plik sha256
  local url="$1" out="$2" sha="$3"
  if [[ -f "$out" ]] && echo "$sha  $out" | sha256sum -c --status; then return 0; fi
  echo "GET $url"
  curl -fsSL --retry 3 -o "$out.part" "$url"
  echo "$sha  $out.part" | sha256sum -c --status || { echo "Bledna suma SHA-256: $url" >&2; rm -f "$out.part"; exit 1; }
  mv "$out.part" "$out"
}

fetch https://github.com/PixarAnimationStudios/OpenUSD/archive/refs/tags/v25.11.tar.gz \
  "$SRC_DIR/openusd-25.11.tar.gz" c37c633b5037a4552f61574670ecca8836229b78326bd62622f3422671188667
[[ -d "$SRC_DIR/OpenUSD-25.11/pxr" ]] || tar -xzf "$SRC_DIR/openusd-25.11.tar.gz" -C "$SRC_DIR"
fetch https://github.com/uxlfoundation/oneTBB/archive/refs/tags/v2021.13.0.tar.gz \
  "$SRC_DIR/onetbb.tar.gz" 3ad5dd08954b39d113dc5b3f8a8dc6dc1fd5250032b7c491eb07aed5c94133e1
[[ -d "$SRC_DIR/oneTBB-2021.13.0/include" ]] || tar -xzf "$SRC_DIR/onetbb.tar.gz" -C "$SRC_DIR"

# Kompilator Slang NVIDIA w wersji z packman-external.xml.
SLANG_VER="$(python3 - "$DXVK_SRC/packman-external.xml" <<'PY'
import sys, xml.etree.ElementTree as ET
for p in ET.parse(sys.argv[1]).iter("package"):
    if p.get("name") == "rtx-remix-slang": print(p.get("version")); break
PY
)"
if [[ ! -e "$TOOLS_DIR/slang-pkg/slangc.exe" ]]; then
  bash "$DXVK_SRC/scripts-common/packman/packman" install -l "$TOOLS_DIR/slang-pkg" rtx-remix-slang "$SLANG_VER"
fi
echo "Slang NVIDIA: $SLANG_VER"
command -v wine >/dev/null || { echo "Brak wine (wymagany tylko do kompilacji shaderow)" >&2; exit 1; }
command -v glslangValidator >/dev/null || { echo "Brak glslangValidator (pakiet glslang-tools)" >&2; exit 1; }

# spirv-val (SPIRV-Tools, wydanie Khronos) budowany lokalnie.
SPV_TAG="${SPIRV_TOOLS_TAG:-v2026.5}"
if [[ ! -x "$TOOLS_DIR/spirv-tools/bin/spirv-val" ]]; then
  rm -rf "$TOOLS_DIR/spirv-tools-src" "$TOOLS_DIR/spirv-tools-build"
  git clone -q --depth 1 -b "$SPV_TAG" https://github.com/KhronosGroup/SPIRV-Tools.git "$TOOLS_DIR/spirv-tools-src"
  hdr="$(grep -A1 spirv_headers_revision "$TOOLS_DIR/spirv-tools-src/DEPS" | grep -o '[0-9a-f]\{40\}' | head -1)"
  git clone -q https://github.com/KhronosGroup/SPIRV-Headers.git "$TOOLS_DIR/spirv-tools-src/external/spirv-headers"
  git -C "$TOOLS_DIR/spirv-tools-src/external/spirv-headers" checkout -q "$hdr"
  cmake -S "$TOOLS_DIR/spirv-tools-src" -B "$TOOLS_DIR/spirv-tools-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DSPIRV_SKIP_TESTS=ON -DSPIRV_WERROR=OFF >/dev/null
  ninja -C "$TOOLS_DIR/spirv-tools-build" spirv-val spirv-dis >/dev/null
  mkdir -p "$TOOLS_DIR/spirv-tools/bin"
  cp "$TOOLS_DIR/spirv-tools-build/tools/spirv-val" "$TOOLS_DIR/spirv-tools-build/tools/spirv-dis" "$TOOLS_DIR/spirv-tools/bin/"
  echo "$SPV_TAG" > "$TOOLS_DIR/spirv-tools/VERSION"
fi
echo "spirv-val: $("$TOOLS_DIR/spirv-tools/bin/spirv-val" --version | head -1)"
