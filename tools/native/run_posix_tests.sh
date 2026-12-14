#!/usr/bin/env bash
# Buduje i uruchamia testy POSIX natywnego portu (mapowanie plikow, inotify).
#
# Testy nie wymagaja Vulkan ani RTX Runtime - linkuja tylko warstwe util.
# Uzycie: tools/native/run_posix_tests.sh
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
SRC="$_ROOT/sources/dxvk-remix"
OUT="$_ROOT/.data/native/tests"
BIN="$OUT/posix_tests"

mkdir -p "$OUT"

CXXFLAGS=(-std=c++17 -O2 -g -Wall -Wextra -Wno-unused-parameter
          -I"$SRC/src")

echo "== Budowa testow POSIX"
g++ "${CXXFLAGS[@]}" \
  "$_ROOT/tools/native/tests/posix_tests.cpp" \
  "$SRC/src/util/util_posix_file.cpp" \
  "$SRC/src/util/util_inotify_watcher.cpp" \
  -o "$BIN" -pthread

echo "== Uruchomienie testow POSIX"
"$BIN"
