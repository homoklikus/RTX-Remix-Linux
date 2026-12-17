#!/usr/bin/env bash
# Generuje naglowki shaderow RTX Remix natywnie na Linuksie.
#
# Uzywa oryginalnego kompilatora Slang z pakietu NVIDIA (win64) uruchamianego
# przez Wine w izolowanym prefiksie projektu oraz glslangValidator dla shaderow
# bazowych DXVK. Wine jest potrzebne WYLACZNIE tutaj, podczas budowy: wersja
# rtx-remix-slang (2025.10.4-39-g496fab196) to prywatny fork NVIDIA bez wydania
# na Linuksa, a publiczny Slang (sprawdzone 2026.5 i 2026.24) konczy sie
# SIGSEGV w SemanticsDeclBasesVisitor::visitStructDecl na shaderach wolumetrii
# i czasteczek (z -zero-initialize) albo bledem E56003 (bez niej). Ten sam
# kompilator co na Windows daje identyczny SPIR-V. Inny kompilator: SLANGC=...
#
# Etap 5: natywny kompilator - publiczny Slang 2026.24.1 z poprawka bledu
# (tools/native/patches/slang-2026.24.1-struct-bases-snapshot.patch, przyczyna
# SIGSEGV powyzej) budowany przez tools/native/build_slang_native.sh:
#   SLANGC="$(tools/native/build_slang_native.sh --print-path)" \
#   NATIVE_SHADERS_DIR=.data/native/dxvk-shaders-slang-native tools/native/build_shaders.sh
# Wine pozostaje domyslne do czasu pelnej weryfikacji natywnego SPIR-V.
#
# Wymagania:
#   - pakiet rtx-remix-slang pobrany do .data/tools/slang-pkg
#     (packman install rtx-remix-slang slang-2025.10.4-39-g496fab196-win64-remix)
#   - glslangValidator w PATH
#   - sources/nrd (v4.14.0) i sources/nrd/Shaders/Include
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
SRC="$_ROOT/sources/dxvk-remix"
OUT="${NATIVE_SHADERS_DIR:-$_ROOT/.data/native/dxvk-shaders}"

# SLANGC=<native slangc> (np. z tools/native/build_slang_native.sh) pomija Wine.
# Wine runs the .exe without the executable bit (packman extracts it as 0664), so only
# its presence is checked.
if [[ -z "${SLANGC:-}" && ! -f "$_ROOT/.data/tools/slang-pkg/slangc.exe" ]]; then
  echo "Brak kompilatora Slang: .data/tools/slang-pkg/slangc.exe" >&2
  echo "Pobierz: bash $SRC/scripts-common/packman/packman install -l ... rtx-remix-slang slang-2025.10.4-39-g496fab196-win64-remix" >&2
  exit 1
fi

mkdir -p "$OUT/rtx_shaders"

python3 "$SRC/scripts-common/compile_shaders.py" \
  -glslang "$(command -v glslangValidator)" \
  -slangc "${SLANGC:-$_ROOT/tools/native/slangc-wine.sh}" \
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

# Walidacja SPIR-V (compile_shaders.py przyjmuje -spirvval, ale go nie uzywa).
SPIRV_VAL="${SPIRV_VAL:-$_ROOT/.data/tools/spirv-tools/bin/spirv-val}"
if [[ -x "$SPIRV_VAL" ]]; then
  python3 "$_ROOT/tools/native/validate_shaders.py" "$SPIRV_VAL" "$OUT"
else
  echo "UWAGA: brak spirv-val ($SPIRV_VAL) - uruchom tools/native/fetch_build_deps.sh" >&2
  exit 1
fi
echo "Naglowki bazowe: $(find "$OUT" -maxdepth 1 -name '*.h' | wc -l)"
