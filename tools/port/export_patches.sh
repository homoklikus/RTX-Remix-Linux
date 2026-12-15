#!/usr/bin/env bash
# Eksportuje commity portu z sources/<repo> do patches/<repo>/*.patch w glownym
# repozytorium, zeby kod portu byl wersjonowany razem z narzedziami (audyt K1).
# Uzycie: tools/port/export_patches.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
while IFS='|' read -r name url base branch; do
  [[ -z "$name" || "$name" == \#* || -z "$branch" ]] && continue
  repo="$ROOT/sources/$name"
  out="$ROOT/patches/$name"
  if [[ -n "$(git -C "$repo" status --porcelain --untracked-files=no -- . ':!submodules')" ]]; then
    echo "BLAD: $name ma niezacommitowane zmiany - najpierw commit" >&2
    exit 1
  fi
  rm -rf "$out"
  mkdir -p "$out"
  git -C "$repo" format-patch -q --zero-commit --no-signature -o "$out" "$base..$branch"
  git -C "$repo" rev-parse "$branch" > "$out/HEAD"
  echo "$name: $(ls "$out"/*.patch | wc -l) patchy ($base..$branch)"
done < "$ROOT/tools/port/sources.conf"
