#!/usr/bin/env bash
# Builds tools/native/tests/remixapi_startup_test (stage 9) with the same flags and libraries
# as the windowed renderer. Output: <dxvk-core>/remixapi_startup_test.
set -euo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
BUILD="$_ROOT/tools/native/build_windowed_render.sh"
# Reuse the windowed renderer build line, with the test source and output name.
script="$(sed \
  -e 's#"$_ROOT/tools/native/remix_windowed_render.cpp"#"$_ROOT/tools/native/tests/remixapi_startup_test.cpp"#' \
  -e 's#-o "$OUT/remix_windowed_render"#-o "$OUT/remixapi_startup_test"#' \
  -e 's#Budowa demo WSI (Wayland/X11): $OUT/remix_windowed_render#Build: $OUT/remixapi_startup_test#' \
  -e 's#Gotowe: $OUT/remix_windowed_render#Done: $OUT/remixapi_startup_test#' \
  -e 's#_ROOT="$(cd "$(dirname "${BASH_SOURCE\[0\]}")/../.." \&\& pwd -P)"#_ROOT="'"$_ROOT"'"#' \
  -e 's#source "$(cd "$(dirname "${BASH_SOURCE\[0\]}")" \&\& pwd -P)/native_flags.sh"#source "'"$_ROOT"'/tools/native/native_flags.sh"#' \
  "$BUILD")"
grep -q 'remixapi_startup_test.cpp' <<<"$script" || { echo "build line not found in $BUILD" >&2; exit 1; }
bash -c "$script"
