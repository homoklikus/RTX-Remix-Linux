#!/usr/bin/env bash
# Builds a native Linux Slang compiler for the RTX Remix shaders.
#
# Source: public Slang v2026.24.1 (https://github.com/shader-slang/slang,
# Apache-2.0 WITH LLVM-exception) plus one fix from this project:
#   tools/native/patches/slang-2026.24.1-struct-bases-snapshot.patch
# SemanticsDeclBasesVisitor::visitStructDecl iterated over the struct's member
# list while checking a base, which can add members to the same struct; the list
# reallocated and the iterator read freed memory (SIGSEGV in
# adjustFilterCursorImpl on the volumetric, particle and NEE-cache shaders).
# The fix iterates over a snapshot of the inheritance clauses.
#
# Output: .data/tools/slang-src-2026.24.1/build-relwithdeb/RelWithDebInfo/bin/slangc
# (with libslang-compiler and libslang-glslang next to it).
#
# Usage: tools/native/build_slang_native.sh [--print-path]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
VER=2026.24.1
SRC="$ROOT/.data/tools/slang-src-$VER"
BUILD="$SRC/build-relwithdeb"
BIN="$BUILD/RelWithDebInfo/bin/slangc"
PATCH="$ROOT/tools/native/patches/slang-$VER-struct-bases-snapshot.patch"

if [[ "${1:-}" == "--print-path" ]]; then
  echo "$BIN"
  exit 0
fi

if [[ ! -d "$SRC/.git" ]]; then
  git clone -q --depth 1 --branch "v$VER" --recurse-submodules --shallow-submodules \
    https://github.com/shader-slang/slang.git "$SRC"
fi
# Apply the fix once (git apply --check fails when it is already applied).
if (cd "$SRC" && git apply --check "$PATCH" 2>/dev/null); then
  (cd "$SRC" && git apply "$PATCH")
  echo "Applied $(basename "$PATCH")"
elif (cd "$SRC" && git apply --reverse --check "$PATCH" 2>/dev/null); then
  echo "Patch already applied"
else
  echo "Patch $(basename "$PATCH") does not apply to $SRC" >&2
  exit 1
fi

cmake -S "$SRC" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DSLANG_ENABLE_TESTS=OFF -DSLANG_ENABLE_EXAMPLES=OFF -DSLANG_ENABLE_GFX=OFF \
  -DSLANG_ENABLE_SLANGD=OFF -DSLANG_ENABLE_SLANGRT=ON -DSLANG_SLANG_LLVM_FLAVOR=DISABLE \
  -DSLANG_ENABLE_REPLAYER=OFF > "$BUILD.cmake.log" 2>&1
cmake --build "$BUILD" --target slangc slang-glslang -j "${NATIVE_BUILD_JOBS:-$(nproc)}"
"$BIN" -version
echo "Gotowe: $BIN"
