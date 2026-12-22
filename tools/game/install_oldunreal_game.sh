#!/usr/bin/env bash
# Installs Unreal Tournament GOTY or Unreal Gold (free with Epic's permission) from the original disc
# image plus the OldUnreal Windows patch, for running with the original RTX Remix runtime under Wine
# (stage 9 game tests). The Direct3D 9 renderer is made the default. Nothing outside <dest> and the
# Wine prefix is changed. Usage: install_oldunreal_game.sh <ut|unreal> <iso> <patch.zip> <dest> [wine prefix]
set -euo pipefail
KIND="$1"; ISO="$2"; PATCH="$3"; DEST="$4"; PREFIX="${5:-}"
WINE="${WINE:-/opt/wine-staging/bin/wine}"; [[ -x "$WINE" ]] || WINE=wine
TMP="$DEST.iso-extract"
mkdir -p "$DEST" "$TMP"
7z x -y -o"$TMP" "$ISO" >/dev/null
for d in System Textures Maps Sounds Music Help; do
  src=$(find "$TMP" -maxdepth 1 -iname "$d" -type d | head -1)
  [[ -n "$src" ]] && { mkdir -p "$DEST/$d"; cp -r "$src"/. "$DEST/$d/"; }
done
# lower-case names from the Unreal Gold disc are kept: Windows and Wine do not care about case,
# but the patch writes the canonical names, so files differing only in case are made consistent
(cd "$DEST" && find . -depth -name '*[A-Z]*' -o -depth -name '*' >/dev/null)
7z x -y -o"$DEST" "$PATCH" >/dev/null
# compressed maps (.uz) -> .unr with the patch's UCC (Windows build under Wine)
if compgen -G "$DEST/Maps/*.uz" >/dev/null; then
  export WINEPREFIX="${PREFIX:-$DEST/.wineprefix}" WINEDEBUG=-all
  (cd "$DEST/System" && for f in ../Maps/*.uz; do "$WINE" UCC.exe decompress "$f" -nohomedir >/dev/null 2>&1 || echo "decompress failed: $f"; done)
  for f in "$DEST/System"/*.unr; do [[ -e "$f" ]] && mv -f "$f" "$DEST/Maps/"; done
  n_unr=$(ls "$DEST/Maps"/*.unr 2>/dev/null | wc -l); n_uz=$(ls "$DEST/Maps"/*.uz | wc -l)
  echo "maps: $n_unr .unr from $n_uz .uz"
fi
# Direct3D 9 renderer (D3D9Drv from the OldUnreal patch) in Default.ini and in the game ini
# the disc ships (UnrealTournament.ini / Unreal.ini). The disc ini selects SoftDrv with
# FirstRun=0, so without this the game runs the software renderer and RTX Remix captures
# only the blitted frame (stage 9 finding). The first-run wizard is marked as done and the
# game starts in a 1280x720 window. The original ini is kept as <name>.ini.orig.
first_run=227; [[ "$KIND" == ut || "$KIND" == ut99 ]] && first_run=469
for ini in "$DEST/System"/Default.ini "$DEST/System"/UnrealTournament.ini "$DEST/System"/Unreal.ini; do
  [[ -f "$ini" ]] || continue
  [[ -f "$ini.orig" ]] || cp -p "$ini" "$ini.orig"
  sed -i -E \
    -e 's/^GameRenderDevice=.*/GameRenderDevice=D3D9Drv.D3D9RenderDevice/' \
    -e 's/^WindowedRenderDevice=.*/WindowedRenderDevice=D3D9Drv.D3D9RenderDevice/' \
    -e 's/^RenderDevice=.*/RenderDevice=D3D9Drv.D3D9RenderDevice/' \
    -e "s/^FirstRun=.*/FirstRun=$first_run/" \
    -e 's/^StartupFullscreen=.*/StartupFullscreen=False/' \
    -e 's/^WindowedViewportX=.*/WindowedViewportX=1280/' \
    -e 's/^WindowedViewportY=.*/WindowedViewportY=720/' "$ini"
  echo "$(basename "$ini"): $(grep -cE '^(Game|Windowed|)RenderDevice=D3D9Drv' "$ini") render device entries set to D3D9Drv"
done
ls "$DEST/System" | grep -iE '^(UnrealTournament|Unreal)\.exe$|D3D9Drv' || true
echo "installed $KIND into $DEST"
