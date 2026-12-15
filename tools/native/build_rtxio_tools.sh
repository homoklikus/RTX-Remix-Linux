#!/usr/bin/env bash
# Buduje natywne (Linux) narzedzia RTX IO: RtxIoResourcePackager oraz
# RtxIoResourceExtractor, z przykladowych zrodel RTX IO SDK (licencja MIT,
# tools/rtxio/upstream-samples) i niezaleznej implementacji strumienia RTX IO
# GDeflate 1.0 (sources/dxvk-remix/src/dxvk/rtx_render/rtx_io_gdeflate_linux.cpp,
# wspolnej z runtime) opartej na libdeflate/GDEFLATE. Zastepuje pliki .exe uruchamiane przez
# Toolkit (lightspeed.trex.rtxio.core) na Windows.
#
# Wynik: $RTX_REMIX_DATA_DIR/native/rtxio-tools/bin/{RtxIoResourcePackager,RtxIoResourceExtractor}
set -euo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"

GD="$RTX_REMIX_DATA_DIR/native/gdeflate"
if [[ ! -f "$GD/libgdeflate.a" ]]; then
  "$_ROOT/tools/native/build_gdeflate.sh"
fi
LIBDEFLATE_INC="$RTX_REMIX_DATA_DIR/src/DirectStorage/GDeflate/3rdparty/libdeflate"
R="$_ROOT/tools/rtxio"
OUT="$RTX_REMIX_DATA_DIR/native/rtxio-tools"
mkdir -p "$OUT/bin" "$OUT/obj"

( cd "$R/upstream-samples" && sha256sum --quiet -c SHA256SUMS ) || {
  echo "BLAD: zrodla przykladow RTX IO roznia sie od skopiowanych" >&2; exit 1; }

# Kopia robocza przykladow z poprawkami POSIX (tools/rtxio/patches).
SRCW="$OUT/src"
rm -rf "$SRCW"; cp -r "$R/upstream-samples" "$SRCW"
for p in "$R"/patches/*.patch; do
  [[ -f "$p" ]] || continue
  patch -s --binary -d "$SRCW" -p1 < "$p"
done

CXX_FLAGS=(-std=c++17 -O2 "${NATIVE_ARCH_FLAGS[@]}" -Wall -Wno-unused-variable -Wno-unused-function
  -Wno-sign-compare -Wno-switch -Wno-unused-but-set-variable -Wno-parentheses -Wno-format
  -D_FILE_OFFSET_BITS=64 -D_LARGEFILE64_SOURCE
  # Naglowki dolaczane przechodnio przez MSVC, a jawnie potrzebne w GCC.
  -include list -include cstring -include algorithm
  -I"$R/compat" -I"$SRCW" -I"$GD" -I"$LIBDEFLATE_INC")

CODEC_DIR="$_ROOT/sources/dxvk-remix/src/dxvk/rtx_render"
g++ "${CXX_FLAGS[@]}" -c "$CODEC_DIR/rtx_io_gdeflate_linux.cpp" -o "$OUT/obj/rtx_io_gdeflate_linux.o"
g++ "${CXX_FLAGS[@]}" -I"$CODEC_DIR" -c "$R/rtxio_gdeflate.cpp" -o "$OUT/obj/rtxio_gdeflate.o"
for tool in RtxIoResourcePackager RtxIoResourceExtractor; do
  g++ "${CXX_FLAGS[@]}" "$SRCW/$tool.cpp" "$OUT/obj/rtxio_gdeflate.o" "$OUT/obj/rtx_io_gdeflate_linux.o" \
    "$GD/libgdeflate.a" -pthread -o "$OUT/bin/$tool"
done
cp "$R/NOTICE" "$OUT/NOTICE"
echo "Gotowe: $OUT/bin (RtxIoResourcePackager, RtxIoResourceExtractor)"
