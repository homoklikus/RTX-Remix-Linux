#!/usr/bin/env bash
# Buduje RTX Remix Toolkit po nałożeniu poprawek na pakiety Packman.
#
# Użycie:
#   tools/build.sh [argumenty repo.sh build]
#
# Poprawki (tools/patches/apply_packman_patches.py) są idempotentne, więc
# wielokrotne budowanie nie zmienia już zmienionych plików.

set -euo pipefail

_SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck source=/dev/null
source "$_SCRIPT_DIR/env.sh"

python3 "$RTX_REMIX_ROOT/tools/patches/apply_packman_patches.py" --quiet
python3 "$RTX_REMIX_ROOT/tools/l10n/patch_fonts.py" >/dev/null

cd "$RTX_REMIX_TOOLKIT_DIR"
exec ./repo.sh build "$@"
