#!/usr/bin/env bash
# Pobiera oficjalne biblioteki feature NGX (DLSS Super Resolution, Ray
# Reconstruction, Frame Generation) dla Linuksa x86_64 z repozytorium
# NVIDIA/DLSS w wersji v310.9.16 oraz plik licencji.
#
# Pliki sa zapisywane w $RTX_REMIX_DATA_DIR/native/ngx (poza repozytorium,
# poniewaz sa to duze binaria objete licencja NVIDIA RTX SDKs License).
# Kazda pobrana biblioteka jest weryfikowana suma SHA-256.
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"

DEST="${NGX_LIBS_DIR:-$RTX_REMIX_DATA_DIR/native/ngx}"
TAG="${NGX_SDK_TAG:-v310.9.16}"
BASE="https://raw.githubusercontent.com/NVIDIA/DLSS/$TAG"

declare -A FILES=(
  ["libnvidia-ngx-dlss.so.310.9.16"]="30982c937afed85c96b8d313323de9a650a2eec6de1bb0f714b21750f4ce98f6"
  ["libnvidia-ngx-dlssd.so.310.9.16"]="a5d59de18841f15779039dda567a15dd723ba737915f489271fdb5f109fbfb96"
  ["libnvidia-ngx-dlssg.so.310.9.16"]="574839cae01c835de4d5845c36ca9cf75361f8160bd52397142c36a24e29e6f7"
  ["LICENSE.txt"]="d4216e39ebef5f9b50a6712ebb37beeb5379862a67733a9999c651f21592aaf0"
)

mkdir -p "$DEST"

fetch_one() {
  local name="$1" expected="$2"
  local url="$BASE/lib/Linux_x86_64/rel/$name"
  if [[ "$name" == "LICENSE.txt" ]]; then
    url="$BASE/LICENSE.txt"
  fi
  local target="$DEST/$name"
  if [[ -f "$target" ]]; then
    local actual
    actual="$(sha256sum "$target" | awk '{print $1}')"
    if [[ "$actual" == "$expected" ]]; then
      echo "OK (cache) $name"
      return 0
    fi
    echo "Nieprawidlowa suma SHA-256 dla $target, pobieram ponownie" >&2
    rm -f "$target"
  fi
  echo "GET $url"
  local tmp="$target.part"
  curl -fsSL --retry 3 --connect-timeout 20 -o "$tmp" "$url"
  local actual
  actual="$(sha256sum "$tmp" | awk '{print $1}')"
  if [[ "$actual" != "$expected" ]]; then
    echo "Blad SHA-256 dla $name: oczekiwano $expected, otrzymano $actual" >&2
    rm -f "$tmp"
    return 1
  fi
  mv "$tmp" "$target"
  if [[ "$name" == libnvidia-ngx-*.so.* ]]; then
    chmod +x "$target"
  fi
  echo "OK $name ($actual)"
}

for name in "${!FILES[@]}"; do
  fetch_one "$name" "${FILES[$name]}"
done

echo "Biblioteki NGX: $DEST (NVIDIA DLSS $TAG, licencja: $DEST/LICENSE.txt)"
