#!/usr/bin/env bash
# Pobiera oficjalne zrodla enkoderow blokowych bc7enc_rdo (MIT/public domain)
# uzywane przez natywny rtx_texconv.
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
