#!/usr/bin/env bash
# Downloads the two legally free test games of stage 9 (Epic allowed their free distribution via
# the Internet Archive / OldUnreal in 2024): Unreal Tournament GOTY (CD1) and Unreal Gold, plus the
# OldUnreal Windows patches (469f / 227k; Direct3D 9 renderer). Checks the SHA-256 sums published by
# OldUnreal's FullGameInstallers. Usage: fetch_unreal_games.sh <out dir>
set -euo pipefail
OUT="$1"; mkdir -p "$OUT"; cd "$OUT"
get() { # name url size sha256
  if [[ -f "$1" ]] && echo "$4  $1" | sha256sum -c --quiet 2>/dev/null; then echo "ok $1"; return; fi
  curl -fL --retry 3 -o "$1" "$2"
  [[ -z "$4" ]] || echo "$4  $1" | sha256sum -c
}
get UT_GOTY_CD1.iso https://files.oldunreal.net/UT_GOTY_CD1.ISO 649633792 e184984ca88f001c5ddd52035d76cd64e266e26c74975161b5ed72366c74704f
get UNREAL_GOLD.iso https://files.oldunreal.net/UNREAL_GOLD.ISO 676734976 7e360d0cc9e5533f38859819fd3cbfea7c475ecd428f9f433b5f8e1d5742cbca
api() { curl -fsSL "https://api.github.com/repos/OldUnreal/$1/releases/latest"; }
for spec in "UnrealTournamentPatches:Windows-x86.zip" "Unreal-testing:Windows.zip"; do
  repo=${spec%%:*}; suffix=${spec#*:}
  url=$(api "$repo" | python3 -c "import json,sys; print([a['browser_download_url'] for a in json.load(sys.stdin)['assets'] if a['name'].endswith('$suffix') and 'SDK' not in a['name']][0])")
  name=$(basename "$url"); [[ -f "$name" ]] || curl -fL --retry 3 -o "$name" "$url"
  echo "patch $name $(sha256sum "$name" | cut -c1-16)"
done
sha256sum *.iso *.zip > SHA256SUMS
echo DONE
