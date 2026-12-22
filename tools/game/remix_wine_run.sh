#!/usr/bin/env bash
# Runs a Windows D3D9 game with the original (Windows) RTX Remix runtime under Wine or Proton on
# Linux, optionally triggers a scene capture, and prints what the Toolkit needs to make a project.
#
# The game folder must already contain the Remix runtime (d3d9.dll and .trex/), as on Windows:
# copy the runtime files there yourself or pass --install-runtime DIR. Nothing outside the game
# folder and the Wine prefix is changed.
#
# Usage:
#   tools/game/remix_wine_run.sh [options] <game.exe> [game arguments...]
# Options:
#   --wine BIN             Wine binary (default: /opt/wine-staging/bin/wine if present, else wine)
#   --proton DIR           use Proton from DIR (its "proton" script) instead of Wine; does not work yet (stage 9: no frame reaches the window, docs/etap-9.md)
#   --prefix DIR           Wine prefix / Proton compat data dir (default: <game dir>/.remix-wineprefix)
#   --capture-frame N      capture the scene once frame N is reached (DXVK_RTX_CAPTURE_ENABLE_ON_FRAME)
#   --no-replacements      start without mod replacements (needed for a capture)
#   --install-runtime DIR  copy d3d9.dll, .trex/ and the other runtime files from DIR into the game
#                          folder first (existing files are kept, use a clean game copy)
#   --timeout S            stop the game after S seconds (default: no limit)
#
# After the run the new captures in <game dir>/rtx-remix/captures are listed. In the Toolkit,
# create a project with the game folder's rtx-remix directory (a Linux path; Wine follows the
# symlinks the Toolkit creates in rtx-remix/mods).
set -uo pipefail

WINE_BIN=""; PROTON_DIR=""; PREFIX=""; CAPTURE_FRAME=""; NO_REPL=0; RUNTIME_DIR=""; TIMEOUT=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --wine) WINE_BIN="$2"; shift 2 ;;
    --proton) PROTON_DIR="$2"; shift 2 ;;
    --prefix) PREFIX="$2"; shift 2 ;;
    --capture-frame) CAPTURE_FRAME="$2"; shift 2 ;;
    --no-replacements) NO_REPL=1; shift ;;
    --install-runtime) RUNTIME_DIR="$2"; shift 2 ;;
    --timeout) TIMEOUT="$2"; shift 2 ;;
    -h|--help) sed -n '2,25p' "$0"; exit 0 ;;
    --) shift; break ;;
    -*) echo "unknown option $1" >&2; exit 2 ;;
    *) break ;;
  esac
done
[[ $# -ge 1 ]] || { sed -n '2,25p' "$0"; exit 2; }
EXE="$(realpath "$1")"; shift
GAME_DIR="$(dirname "$EXE")"
[[ -f "$EXE" ]] || { echo "no such file: $EXE" >&2; exit 2; }

if [[ -n "$RUNTIME_DIR" ]]; then
  # cp -n keeps files that already exist in the game folder
  cp -rn "$RUNTIME_DIR"/. "$GAME_DIR"/
fi
if [[ ! -f "$GAME_DIR/d3d9.dll" || ! -d "$GAME_DIR/.trex" ]]; then
  echo "warning: $GAME_DIR has no d3d9.dll or .trex/ (Remix runtime); the game runs without Remix" >&2
fi

PREFIX="${PREFIX:-$GAME_DIR/.remix-wineprefix}"
mkdir -p "$PREFIX" "$GAME_DIR/rtx-remix/captures"
if [[ $NO_REPL -eq 1 ]]; then
  grep -q '^rtx.enableReplacementAssets' "$GAME_DIR/rtx.conf" 2>/dev/null \
    || echo "rtx.enableReplacementAssets = False" >> "$GAME_DIR/rtx.conf"
fi

export WINEDLLOVERRIDES="d3d9=n,b${WINEDLLOVERRIDES:+;$WINEDLLOVERRIDES}"
[[ -n "$CAPTURE_FRAME" ]] && export DXVK_RTX_CAPTURE_ENABLE_ON_FRAME="$CAPTURE_FRAME"
before="$(mktemp)"; ls -1 "$GAME_DIR/rtx-remix/captures" > "$before" 2>/dev/null

cmd=()
# Started outside the graphical session (SSH, cron, scripts): use the session's display.
uid="$(id -u)"; export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
[[ -z "${DISPLAY:-}" ]] && export DISPLAY="$(pgrep -a Xwayland | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"
[[ -z "${XAUTHORITY:-}" ]] && export XAUTHORITY="$(ls "$XDG_RUNTIME_DIR"/xauth_* 2>/dev/null | head -1)"
[[ -z "${WAYLAND_DISPLAY:-}" ]] && export WAYLAND_DISPLAY="$(ls "$XDG_RUNTIME_DIR" 2>/dev/null | grep -m1 '^wayland-[0-9]*$')"
if [[ -n "$PROTON_DIR" ]]; then
  export STEAM_COMPAT_DATA_PATH="$PREFIX"
  export STEAM_COMPAT_CLIENT_INSTALL_PATH="${STEAM_COMPAT_CLIENT_INSTALL_PATH:-$HOME/.steam/steam}"
  cmd=("$PROTON_DIR/proton" run "$EXE" "$@")
else
  if [[ -z "$WINE_BIN" ]]; then
    if [[ -x /opt/wine-staging/bin/wine ]]; then WINE_BIN=/opt/wine-staging/bin/wine; else WINE_BIN=wine; fi
  fi
  export WINEPREFIX="$PREFIX"
  cmd=("$WINE_BIN" "$EXE" "$@")
fi
[[ -n "$TIMEOUT" ]] && cmd=(timeout "$TIMEOUT" "${cmd[@]}")

echo "game:    $EXE"
echo "runner:  ${cmd[*]}"
echo "prefix:  $PREFIX"
(cd "$GAME_DIR" && "${cmd[@]}")
rc=$?
echo "exit code: $rc"
# After the timeout, end what is left in the prefix: under Proton, timeout stops only the
# proton script and the game keeps running (stage 9: four RemixSample instances were left).
if [[ $rc -eq 124 ]]; then
  if [[ -n "$PROTON_DIR" ]]; then
    WINEPREFIX="$PREFIX/pfx" "$PROTON_DIR/files/bin/wineserver" -k 2>/dev/null
  else
    ws="$(dirname "$(command -v "$WINE_BIN")")/wineserver"
    [[ -x "$ws" ]] && WINEPREFIX="$PREFIX" "$ws" -k 2>/dev/null
  fi
  echo "prefix processes ended after the timeout"
fi

echo "new captures in $GAME_DIR/rtx-remix/captures:"
comm -13 <(sort "$before") <(ls -1 "$GAME_DIR/rtx-remix/captures" 2>/dev/null | sort) | sed 's/^/  /'
rm -f "$before"
echo "Toolkit: create a project with the rtx-remix directory $GAME_DIR/rtx-remix"
exit $rc
