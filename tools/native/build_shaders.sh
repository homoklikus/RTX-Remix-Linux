#!/usr/bin/env bash
# Generuje naglowki shaderow RTX Remix natywnie na Linuksie.
#
# Uzywa oryginalnego kompilatora Slang z pakietu NVIDIA (win64) uruchamianego
# przez Wine w izolowanym prefiksie projektu oraz glslangValidator dla shaderow
# bazowych DXVK.
#
# Wymagania:
#   - pakiet rtx-remix-slang pobrany do .data/tools/slang-pkg
#     (packman install rtx-remix-slang slang-2025.10.4-39-g496fab196-win64-remix)
#   - glslangValidator w PATH
#   - sources/nrd (v4.14.0) i sources/nrd/Shaders/Include
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
SRC="$_ROOT/sources/dxvk-remix"
OUT="$_ROOT/.data/native/dxvk-shaders"

if [[ ! -x "$_ROOT/.data/tools/slang-pkg/slangc.exe" ]]; then
  echo "Brak kompilatora Slang: .data/tools/slang-pkg/slangc.exe" >&2
  echo "Pobierz: bash $SRC/scripts-common/packman/packman install -l ... rtx-remix-slang slang-2025.10.4-39-g496fab196-win64-remix" >&2
  exit 1
fi

mkdir -p "$OUT/rtx_shaders"

python3 "$SRC/scripts-common/compile_shaders.py" \
  -glslang "$(command -v glslangValidator)" \
  -slangc "$_ROOT/tools/native/slangc-wine.sh" \
  -spirvval /bin/true \
  -input "$SRC/src/dxvk/shaders/rtx" \
  -include "$SRC/src/dxvk/shaders" \
  -include "$SRC/submodules/rtxdi/rtxdi-sdk/include" \
  -include "$SRC/submodules/rtxcr/shaders/include" \
  -include "$SRC/submodules" \
  -include "$SRC/submodules/rtxdi/rtxdi-sdk/include/volumetrics" \
  -output "$OUT/rtx_shaders" \
  -parallel

# Shadery bazowe DXVK (glslang -> naglowki C).
for f in "$SRC"/src/dxvk/shaders/*.vert "$SRC"/src/dxvk/shaders/*.frag \
         "$SRC"/src/dxvk/shaders/*.comp "$SRC"/src/dxvk/shaders/*.geom \
         "$SRC"/src/dxvk/shaders/*.tesc "$SRC"/src/dxvk/shaders/*.tese; do
  [[ -e "$f" ]] || continue
  name="$(basename "${f%%.*}")"
  glslangValidator --quiet -V --target-env vulkan1.2 --vn "$name" -o "$OUT/$name.h" "$f"
done

echo "Naglowki RTX: $(find "$OUT/rtx_shaders" -name '*.h' | wc -l)"
echo "Naglowki bazowe: $(find "$OUT" -maxdepth 1 -name '*.h' | wc -l)"
