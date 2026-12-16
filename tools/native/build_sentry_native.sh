#!/usr/bin/env bash
# Builds sentry-native 0.15.3 (MIT, the version the Windows Remix build uses)
# for the Linux runtime: static library, breakpad backend (in-process
# minidumps, no handler executable) and NO network transport
# (SENTRY_TRANSPORT=none), so crash reports can only be written locally.
#
# Source: https://github.com/getsentry/sentry-native (tag 0.15.3), cloned into
# .data/src/sentry-native-0.15.3. Output: .data/native/sentry-native/{include,lib}.
#
# Symbols are built hidden so the runtime .so files do not export sentry,
# breakpad or libunwind symbols (they must not interpose Kit's copies).
#
# Usage: tools/native/build_sentry_native.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
SRC="$ROOT/.data/src/sentry-native-0.15.3"
BUILD="$ROOT/.data/native/sentry-native-build"
OUT="$ROOT/.data/native/sentry-native"

if [[ ! -f "$SRC/CMakeLists.txt" ]]; then
  git clone --depth 1 --branch 0.15.3 --recurse-submodules --shallow-submodules \
    https://github.com/getsentry/sentry-native.git "$SRC"
fi
cmake -S "$SRC" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DCMAKE_C_VISIBILITY_PRESET=hidden -DCMAKE_CXX_VISIBILITY_PRESET=hidden -DCMAKE_VISIBILITY_INLINES_HIDDEN=ON \
  "-DCMAKE_C_FLAGS=-DSENTRY_API=" "-DCMAKE_CXX_FLAGS=-DSENTRY_API=" \
  -DSENTRY_BUILD_SHARED_LIBS=OFF \
  -DSENTRY_BACKEND=breakpad \
  -DSENTRY_TRANSPORT=none \
  -DSENTRY_BUILD_TESTS=OFF \
  -DSENTRY_BUILD_EXAMPLES=OFF \
  -DCMAKE_INSTALL_PREFIX="$OUT" >/dev/null
cmake --build "$BUILD" --parallel "${NATIVE_BUILD_JOBS:-8}"
cmake --install "$BUILD" >/dev/null
echo "Gotowe: $OUT (backend breakpad, transport none)"
ls "$OUT/lib"
