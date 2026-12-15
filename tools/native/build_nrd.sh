#!/usr/bin/env bash
# Buduje natywna biblioteke NRD (libNRD.so) dla Linuksa z oficjalnych zrodel
# NVIDIA-RTX/NRD v4.14.0 (sources/nrd) z osadzonymi shaderami SPIR-V.
#
# Zaleznosci pobierane sa z oficjalnych repozytoriow NVIDIA/Microsoft do
# $RTX_REMIX_DATA_DIR/tools:
#   - DXC (Microsoft DirectXShaderCompiler, linux_dxc_2026_11_25)
#   - ShaderMake (commit 674e713 - zgodny z opcja --useAPI uzywana przez NRD)
#   - MathLib (tag v11 + patch kompatybilnosci NRD 4.14.0)
#
# Wynik: $RTX_REMIX_DATA_DIR/native/nrd/libNRD.so
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"

NRD_SRC="${NRD_SRC_DIR:-$RTX_REMIX_SOURCES_DIR/nrd}"
BUILD_DIR="${NRD_BUILD_DIR:-$RTX_REMIX_DATA_DIR/native/nrd-build}"
OUT_DIR="${NRD_OUT_DIR:-$RTX_REMIX_DATA_DIR/native/nrd}"
TOOLS_DIR="$RTX_REMIX_DATA_DIR/tools"
DXC_DIR="$TOOLS_DIR/dxc"
SHADERMAKE_DIR="$TOOLS_DIR/shadermake-compat"
MATHLIB_DIR="$TOOLS_DIR/mathlib-compat"
PATCH_FILE="$_ROOT/tools/patches/nrd-4.14.0-mathlib-compat.patch"

DXC_URL="https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.10.2611/linux_dxc_2026_11_25.x86_x64.tar.gz"
SHADERMAKE_URL="https://github.com/NVIDIA-RTX/ShaderMake.git"
SHADERMAKE_COMMIT="674e713091cf76b4b9c9c67eb094ba3fd440f306"
MATHLIB_URL="https://github.com/NVIDIA-RTX/MathLib.git"
MATHLIB_TAG="v11"

mkdir -p "$TOOLS_DIR" "$OUT_DIR" "$BUILD_DIR"

if [[ ! -d "$NRD_SRC" || ! -f "$NRD_SRC/Include/NRD.h" ]]; then
  echo "Brak zrodel NRD w $NRD_SRC (sklonuj https://github.com/NVIDIA-RTX/NRD v4.14.0)" >&2
  exit 1
fi

# Kompatybilnosc NRD 4.14.0 z MathLib v1.3+ (col2/GetRow0 -> [2]/Row(...)).
if [[ -f "$PATCH_FILE" ]]; then
  if git -C "$NRD_SRC" apply --check "$PATCH_FILE" >/dev/null 2>&1; then
    git -C "$NRD_SRC" apply "$PATCH_FILE"
    echo "Zastosowano patch MathLib: $PATCH_FILE"
  elif git -C "$NRD_SRC" apply --reverse --check "$PATCH_FILE" >/dev/null 2>&1; then
    echo "Patch MathLib juz zastosowany"
  else
    # Zrodla moga nie byc repozytorium git; sprawdz recznie.
    if ! grep -q "m_WorldToView.Row(0)" "$NRD_SRC/Source/Relax.cpp" 2>/dev/null; then
      echo "Nie mozna zastosowac patchego MathLib do $NRD_SRC" >&2
      exit 1
    fi
  fi
fi

if [[ ! -x "$DXC_DIR/bin/dxc" ]]; then
  echo "== Pobieranie DXC (DirectXShaderCompiler)"
  rm -rf "$DXC_DIR"
  mkdir -p "$DXC_DIR"
  curl -fsSL --retry 3 --connect-timeout 20 "$DXC_URL" -o "$DXC_DIR/dxc.tar.gz"
  tar -xzf "$DXC_DIR/dxc.tar.gz" -C "$DXC_DIR"
  rm -f "$DXC_DIR/dxc.tar.gz"
fi
echo "DXC: $("$DXC_DIR/bin/dxc" --version 2>&1 | head -1)"

if [[ ! -d "$SHADERMAKE_DIR/.git" ]]; then
  git clone -q "$SHADERMAKE_URL" "$SHADERMAKE_DIR"
fi
git -C "$SHADERMAKE_DIR" checkout -q "$SHADERMAKE_COMMIT"

if [[ ! -d "$MATHLIB_DIR/.git" ]]; then
  git clone -q "$MATHLIB_URL" "$MATHLIB_DIR"
fi
git -C "$MATHLIB_DIR" checkout -q "$MATHLIB_TAG"

# ShaderMake jest uruchamiany z katalogu sources/nrd i wywoluje kompilator
# przez powloke; sciezka wzgledna bez spacji omija problem z miejscem w
# katalogu projektu ("RTX Remix linux").
DXC_RELATIVE="../../.data/tools/dxc/bin/dxc"
if [[ "$TOOLS_DIR" != "$_ROOT/.data/tools" ]]; then
  # Poza domyslnym układem katalogow uzyj sciezki absolutnej.
  DXC_RELATIVE="$DXC_DIR/bin/dxc"
fi

echo "== Konfiguracja NRD (CMake/Ninja)"
cmake -S "$NRD_SRC" -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DNRD_EMBEDS_SPIRV_SHADERS=ON \
  -DNRD_EMBEDS_DXIL_SHADERS=OFF \
  -DNRD_EMBEDS_DXBC_SHADERS=OFF \
  -DNRD_SHADERS_PATH="$BUILD_DIR/shaders" \
  -DFETCHCONTENT_SOURCE_DIR_SHADERMAKE="$SHADERMAKE_DIR" \
  -DFETCHCONTENT_SOURCE_DIR_MATHLIB="$MATHLIB_DIR" \
  -DDXC_PATH="$DXC_RELATIVE" \
  -DDXC_SPIRV_PATH="$DXC_RELATIVE"

echo "== Budowa NRD"
cmake --build "$BUILD_DIR" -j "${NATIVE_BUILD_JOBS:-16}"

NRD_LIB=""
for candidate in \
  "$NRD_SRC/_Bin/Release/libNRD.so" \
  "$NRD_SRC/_Bin/libNRD.so" \
  "$BUILD_DIR/libNRD.so" \
  "$BUILD_DIR/Release/libNRD.so"; do
  if [[ -f "$candidate" ]]; then
    NRD_LIB="$candidate"
    break
  fi
done
if [[ -z "$NRD_LIB" ]]; then
  echo "Nie znaleziono zbudowanego libNRD.so" >&2
  exit 1
fi

cp -p "$NRD_LIB" "$OUT_DIR/libNRD.so"
(cd "$OUT_DIR" && sha256sum libNRD.so > libNRD.so.sha256)
echo "Gotowe: $OUT_DIR/libNRD.so"
