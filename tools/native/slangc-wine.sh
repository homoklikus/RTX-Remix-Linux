#!/usr/bin/env bash
# Uruchamia oryginalny kompilator Slang z pakietu NVIDIA (win64) przez Wine.
# Uzywany wylacznie do kompilacji shaderow podczas budowy; prefiks Wine jest
# izolowany w katalogu projektu.
set -euo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
export WINEPREFIX="${WINEPREFIX:-$_ROOT/.data/wine-slang}"
export WINEDEBUG="${WINEDEBUG:--all}"
exec wine "$_ROOT/.data/tools/slang-pkg/slangc.exe" "$@"
