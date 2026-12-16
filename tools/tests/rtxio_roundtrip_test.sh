#!/usr/bin/env bash
# Test zgodnosci natywnych narzedzi RTX IO (Linux) z oryginalnymi
# RtxIoResourcePackager.exe/RtxIoResourceExtractor.exe uruchamianymi przez
# Wine WYLACZNIE jako generator i weryfikator danych testowych.
#
# Wzorzec: paczka Windows rozpakowana ekstraktorem Windows (out-win-win).
#  - paczka Linux vs paczka Windows (te same opcje co Toolkit: -c 12 -v -m 8)
#  - linux-extract(paczka Windows), windows-extract(paczka Linux),
#    linux-extract(paczka Linux): wszystkie musza byc identyczne ze wzorcem
#    i bez bledow CRC32.
#  - pliki surowe musza byc identyczne z wejsciem, a dane pikseli DDS
#    (za naglowkiem) identyczne z wejsciem.
# Bez Wine wykonywana jest tylko petla natywna i porownanie z wejsciem.
# RTXIO_TEST_BIG=1 dodaje bloby wielokawalkowe (~90 MB).
# Ekstraktor Windows dziala z -t 1: wielowatkowo ma wyscig przy tworzeniu
# katalogow (plik bywa pomijany z "Unable to open"); wersja Linux go naprawia
# (tools/rtxio/patches/0002).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
BIN="$RTX_REMIX_DATA_DIR/native/rtxio-tools/bin"
WINBIN="${RTXIO_WIN_BIN:-$RTX_REMIX_DATA_DIR/win-install/exts/lightspeed.trex.rtxio.core/deps/rtxio/bin}"
WORK="${RTXIO_ROUNDTRIP_DIR:-${RTX_TEST_RUN_DIR:-$RTX_REMIX_DATA_DIR/tmp/test-runs/$(date +%Y%m%d-%H%M%S)}/rtxio-roundtrip}"
[[ -e "$WORK/lin/mod.pkg" ]] && { echo "$WORK already holds results" >&2; exit 1; }
mkdir -p "$WORK/lin" "$WORK/win"
big=(); [[ "${RTXIO_TEST_BIG:-0}" == "1" ]] && big=(--big)
python3 "$ROOT/tools/tests/make_dds_fixtures.py" "$WORK/in" "${big[@]}" > "$WORK/fixtures.txt"
find "$WORK/in" -type f | sort > "$WORK/list.txt"
OPTS=(-c 12 -v -m 8)
fail=0

tree_eq() {  # <wzorzec> <wynik> <etykieta>
  local n=0 bad=0 f rel
  while read -r f; do
    rel="${f#"$1"/}"; n=$((n+1))
    cmp -s "$f" "$2/$rel" || { echo "  ROZNICA: $rel"; bad=$((bad+1)); }
  done < <(find "$1" -type f | sort)
  local extra; extra=$(( $(find "$2" -type f | wc -l) - n ))
  if (( bad == 0 && extra == 0 )); then echo "PASS $3 ($n plikow)"; else echo "FAIL $3 (roznice: $bad, nadmiarowe: $extra)"; fail=1; fi
}
no_crc_errors() {  # <log> <etykieta>
  if grep -qiE "CRC32 failed|Decompression failed|Unable to" "$1"; then echo "FAIL $2: bledy w logu $1"; fail=1; else echo "PASS $2: brak bledow CRC/dekompresji"; fi
}
payload_eq_input() {  # <wynik> <etykieta>
  python3 - "$WORK/in" "$1" "$2" <<'PY' || fail=1
import sys, pathlib
src, out, label = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]), sys.argv[3]
def body(b):
    if b[:4] != b"DDS ":
        return b
    off = 128 + (20 if b[84:88] == b"DX10" else 0)
    return b[off:]
bad = [str(p.relative_to(src)) for p in sorted(src.rglob("*")) if p.is_file()
       and body(p.read_bytes()) != body((out / p.relative_to(src)).read_bytes())]
print(("FAIL " if bad else "PASS ") + label + (": " + ", ".join(bad) if bad else ""))
sys.exit(1 if bad else 0)
PY
}

"$BIN/RtxIoResourcePackager" -l "$WORK/list.txt" -o "$WORK/lin/mod.pkg" -b "$WORK/in" "${OPTS[@]}" > "$WORK/linpack.log"
"$BIN/RtxIoResourceExtractor" --crc32 --force -o "$WORK/out-lin-lin" "$WORK/lin/mod.pkg" > "$WORK/x-lin-lin.log"
no_crc_errors "$WORK/x-lin-lin.log" "linux-pack -> linux-extract"
payload_eq_input "$WORK/out-lin-lin" "linux-pack -> linux-extract: dane == wejscie"

if command -v wine >/dev/null && [[ -f "$WINBIN/RtxIoResourcePackager.exe" ]]; then
  export WINEDEBUG=-all WINEPREFIX="${WINEPREFIX:-$RTX_REMIX_DATA_DIR/wine-tools}"
  export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
  w() { winepath -w "$1"; }
  sed 's|^|Z:|; s|/|\\|g' "$WORK/list.txt" > "$WORK/list-win.txt"
  ( cd "$WINBIN" && wine RtxIoResourcePackager.exe -l "$(w "$WORK/list-win.txt")" -o "$(w "$WORK/win/mod.pkg")" \
      -b "$(w "$WORK/in")" "${OPTS[@]}" ) > "$WORK/winpack.log" 2>&1
  ( cd "$WINBIN" && wine RtxIoResourceExtractor.exe -t 1 --crc32 --force -o "$(w "$WORK/out-win-win")" "$(w "$WORK/win/mod.pkg")" ) > "$WORK/x-win-win.log" 2>&1
  no_crc_errors "$WORK/x-win-win.log" "wzorzec windows-pack -> windows-extract"
  if cmp -s "$WORK/win/mod.pkg" "$WORK/lin/mod.pkg"; then
    echo "PASS paczka Linux identyczna bajt w bajt z paczka Windows ($(stat -c %s "$WORK/lin/mod.pkg") B)"
  else
    echo "FAIL paczka Linux rozni sie od paczki Windows ($(cmp -l "$WORK/win/mod.pkg" "$WORK/lin/mod.pkg" 2>/dev/null | wc -l) bajtow)"; fail=1
  fi
  "$BIN/RtxIoResourceExtractor" --crc32 --force -o "$WORK/out-win-lin" "$WORK/win/mod.pkg" > "$WORK/x-win-lin.log"
  no_crc_errors "$WORK/x-win-lin.log" "windows-pack -> linux-extract"
  ( cd "$WINBIN" && wine RtxIoResourceExtractor.exe -t 1 --crc32 --force -o "$(w "$WORK/out-lin-win")" "$(w "$WORK/lin/mod.pkg")" ) > "$WORK/x-lin-win.log" 2>&1
  no_crc_errors "$WORK/x-lin-win.log" "linux-pack -> windows-extract"
  tree_eq "$WORK/out-win-win" "$WORK/out-lin-lin" "linux-pack -> linux-extract == wzorzec"
  tree_eq "$WORK/out-win-win" "$WORK/out-win-lin" "windows-pack -> linux-extract == wzorzec"
  tree_eq "$WORK/out-win-win" "$WORK/out-lin-win" "linux-pack -> windows-extract == wzorzec"
else
  echo "SKIP krokow Windows (brak wine lub RtxIoResourcePackager.exe)"
fi
(( fail == 0 )) && echo "WYNIK OK" || { echo "WYNIK FAIL"; exit 1; }
