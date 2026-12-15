#!/usr/bin/env bash
# Pobiera oficjalne zrodla enkoderow blokowych bc7enc_rdo (MIT/public domain)
# uzywane przez natywny rtx_texconv oraz kodek BC6H z Microsoft DirectXTex
# (MIT; DirectXMath, DirectX-Headers: MIT; sal.h z dotnet/runtime, MIT) dla rtx_bc6h.
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"

DEST="$RTX_REMIX_DATA_DIR/native/textures/bc7enc_rdo"
REPO="https://github.com/richgel999/bc7enc_rdo.git"
COMMIT="b9438627eef73a1157e84201b6fa6eb2ffd6d9f0"

if [[ ! -d "$DEST/.git" ]]; then
  mkdir -p "$(dirname "$DEST")"
  git clone -q "$REPO" "$DEST"
fi
git -C "$DEST" checkout -q "$COMMIT"
echo "bc7enc_rdo: $DEST ($COMMIT, licencja: $DEST/LICENSE)"

# BC6H (skybox): DirectXTex + DirectXMath, przypiete tagi, oraz sal.h wymagany
# przez DirectXMath poza Windows (zgodnie z README DirectXMath).
fetch_tag() {  # repo tag dir sha
  local repo="$1" tag="$2" dir="$3" sha="$4"
  if [[ ! -d "$dir/.git" ]]; then
    git clone -q --depth 1 --branch "$tag" "https://github.com/$repo.git" "$dir"
  fi
  [[ "$(git -C "$dir" rev-parse HEAD)" == "$sha" ]] || { echo "BLAD: $repo != $sha" >&2; exit 1; }
}
SRC_DIR="$RTX_REMIX_DATA_DIR/src"
fetch_tag microsoft/DirectXTex may2026 "$SRC_DIR/DirectXTex" 4feb3e11a020f35b796fc769a74216a555d4f5ef
fetch_tag microsoft/DirectXMath may2026 "$SRC_DIR/DirectXMath" 5618277fa077ab65c60bb677c0275bbccd95914d
fetch_tag microsoft/DirectX-Headers v1.721.2 "$SRC_DIR/DirectX-Headers" 6064ae312901a77e8700e84a2341470d050fcbca
SAL="$SRC_DIR/sal/sal.h"
SAL_SHA=e26ee611231a859b5a800eb2e1606e7ca03b8e3981d7c98cf1ca20c89b658b68
if [[ ! -f "$SAL" ]]; then
  mkdir -p "$(dirname "$SAL")"
  curl -fsSL https://raw.githubusercontent.com/dotnet/runtime/v9.0.0/src/coreclr/pal/inc/rt/sal.h -o "$SAL"
fi
echo "$SAL_SHA  $SAL" | sha256sum --quiet -c -
echo "DirectXTex/DirectXMath/sal.h: $SRC_DIR"
