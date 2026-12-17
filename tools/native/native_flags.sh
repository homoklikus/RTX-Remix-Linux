#!/usr/bin/env bash
# Wspolne flagi kompilacji natywnego runtime RTX Remix (dolaczane przez `source`).
#
# NATIVE_ARCH_FLAGS - bazowy poziom ISA. Domyslnie x86-64-v2 (SSE4.2/POPCNT,
#   kazdy procesor x86-64 od ok. 2009 r.). Szersze sciezki SIMD (AVX2/AVX-512)
#   sa wybierane w czasie dzialania przez fast::g_simdSupportLevel i funkcje
#   z atrybutem target, wiec binaria nie wymagaja AVX-512 (audyt K3).
#   Nadpisanie: NATIVE_ARCH="x86-64-v3" (lub "native" do lokalnych pomiarow).
# USD_CONFIG_INC - wygenerowany pxr/pxr.h zgodny z OpenUSD w Kit 110.1.1
#   (przestrzen nazw pxrInternal_v0_25_11__pxrReserved__), trzymany w repo
#   zamiast w /tmp/usdinc (audyt K2).
# NATIVE_PORT_WARN_FLAGS - ostrzezenia dla kodu portu (audyt W6); kod
#   upstream nadal jest kompilowany z -w, zeby nie zalewac logu tysiacami
#   ostrzezen GCC dla kodu pisanego pod MSVC.

_NATIVE_FLAGS_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
USD_CONFIG_INC="$_NATIVE_FLAGS_DIR/usd-config"
NATIVE_ARCH="${NATIVE_ARCH:-x86-64-v2}"
# -ffp-contract=off: no fused multiply-add contraction of separate * and +. With FMA
# (x86-64-v3, native, AVX-512) GCC contracts by default and the CPU-side math
# (matrices, transforms, light data) rounds differently, which changed the offscreen
# render by up to 7/255 against the stage-3 references (built with -mavx512f). Without
# contraction the result no longer depends on NATIVE_ARCH (verified bit-identical for
# AVX-512 and x86-64-v2 builds) and matches the MSVC default (/fp:precise, no contraction).
NATIVE_ARCH_FLAGS=(-march="$NATIVE_ARCH" -mtune=generic -ffp-contract=off)
NATIVE_PORT_WARN_FLAGS=(-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare)
# Informacja debugowa jest wydzielana do pliku .debug (objcopy) po linkowaniu.
NATIVE_SPLIT_DEBUG="${NATIVE_SPLIT_DEBUG:-1}"

# native_split_debug <plik> - przenosi DWARF do <plik>.debug i dodaje debuglink.
native_split_debug() {
  local bin="$1"
  [[ "$NATIVE_SPLIT_DEBUG" == "1" ]] || return 0
  [[ -f "$bin" ]] || return 0
  objcopy --only-keep-debug "$bin" "$bin.debug"
  objcopy --strip-debug --add-gnu-debuglink="$bin.debug" "$bin"
}

# native_rel_rpath <katalog_binarki> <katalog_bibliotek> - wypisuje wpis RUNPATH
# wzgledny wobec $ORIGIN (audyt K4: brak bezwzglednych sciezek w binariach).
native_rel_rpath() {
  python3 -c 'import os,sys; print("$ORIGIN/" + os.path.relpath(sys.argv[2], sys.argv[1]))' "$1" "$2"
}
