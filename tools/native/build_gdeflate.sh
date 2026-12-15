#!/usr/bin/env bash
# Buduje natywna biblioteke GDeflate (CPU) zastepujaca kompresje/dekompresje
# z rtxio.dll (RTX IO, tylko Windows). RTX IO kompresuje bloby paczek .pkg
# metoda RTXIO_COMPRESSION_GDEFLATE_1_0; GDeflate jest otwartym kodekiem
# NVIDIA/Microsoft (Apache-2.0) z repozytorium microsoft/DirectStorage oraz
# forkiem NVIDIA/libdeflate. Interfejs GDeflate::Decompress ma ta sama
# sygnature co rtxioDecompress.
#
# Wynik: $RTX_REMIX_DATA_DIR/native/gdeflate/libgdeflate.a + naglowek GDeflate.h
set -euo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"

SRC="$RTX_REMIX_DATA_DIR/src/DirectStorage"
DS_COMMIT="${DIRECTSTORAGE_COMMIT:-1a68f63}"
LIBDEFLATE_COMMIT="8ba9502fb30d2bf728592d121f0d402e40c8cb05"
OUT="$RTX_REMIX_DATA_DIR/native/gdeflate"

if [[ ! -d "$SRC/.git" ]]; then
  git clone -q https://github.com/microsoft/DirectStorage.git "$SRC"
fi
git -C "$SRC" fetch -q --depth 50 origin main 2>/dev/null || true
git -C "$SRC" checkout -q "$DS_COMMIT"
git -C "$SRC" submodule update --init --depth 1 GDeflate/3rdparty/libdeflate
[[ "$(git -C "$SRC/GDeflate/3rdparty/libdeflate" rev-parse HEAD)" == "$LIBDEFLATE_COMMIT" ]] || {
  echo "BLAD: nieoczekiwany commit libdeflate" >&2; exit 1; }

G="$SRC/GDeflate"
L="$G/3rdparty/libdeflate"
OBJ="$OUT/obj"
mkdir -p "$OBJ"
CFLAGS=(-O2 -fPIC "${NATIVE_ARCH_FLAGS[@]}" -I"$L" -I"$L/common" -w)
for c in adler32 crc32 deflate_compress deflate_decompress gdeflate_compress gdeflate_decompress gzip_compress gzip_decompress utils zlib_compress zlib_decompress x86/cpu_features arm/cpu_features; do
  [[ -f "$L/lib/$c.c" ]] || continue
  gcc -std=c11 "${CFLAGS[@]}" -c "$L/lib/$c.c" -o "$OBJ/libdeflate_$(echo "$c" | tr '/' '_').o"
done
for cpp in GDeflateCompress GDeflateDecompress; do
  g++ -std=c++17 "${CFLAGS[@]}" -I"$G/GDeflate" -c "$G/GDeflate/$cpp.cpp" -o "$OBJ/$cpp.o"
done
rm -f "$OUT/libgdeflate.a"
ar rcs "$OUT/libgdeflate.a" "$OBJ"/*.o
cp "$G/GDeflate/GDeflate.h" "$G/GDeflate/config.h" "$OUT/"
cp "$G/GDeflate/LICENSE" "$OUT/LICENSE.GDeflate"
cp "$L/COPYING" "$OUT/COPYING.libdeflate"
echo "Gotowe: $OUT/libgdeflate.a ($(ar t "$OUT/libgdeflate.a" | wc -l) obiektow)"
