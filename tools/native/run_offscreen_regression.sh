#!/usr/bin/env bash
# Regresja renderowania natywnego runtime: 3 obrazy referencyjne + 20
# niezaleznych przebiegow, porownanie z referencja stage III i walidacja Vulkan.
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
# shellcheck source=/dev/null
source "$_ROOT/tools/env.sh"

BIN="${OFFSCREEN_BIN:-$_ROOT/.data/native/dxvk-core/remix_offscreen_render}"
OUT="${OFFSCREEN_OUT:-${RTX_TEST_RUN_DIR:-$RTX_REMIX_DATA_DIR/tmp/test-runs/$(date +%Y%m%d-%H%M%S)}/offscreen}"
# Reference set: reference-stage5-nofma-v1 since 18 Dec 2026 (builds without FMA contraction;
# docs/referencje-offscreen-etap5.md). The stage III set stays unchanged and can be selected with
# OFFSCREEN_REF=.data/native/reference-stage3 (it matches only FMA-contracting AVX-512 builds).
REF="${OFFSCREEN_REF:-$_ROOT/.data/native/reference-stage5-nofma-v1}"
RUNS="${OFFSCREEN_RUNS:-20}"
VALIDATION="${VALIDATION:-1}"
WIDTH="${OFFSCREEN_WIDTH:-640}"
HEIGHT="${OFFSCREEN_HEIGHT:-360}"
FRAMES="${OFFSCREEN_FRAMES:-40}"
USDLIB="$_ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$_ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"

if [[ ! -x "$BIN" ]]; then
  echo "Brak renderera: $BIN" >&2
  exit 1
fi
for ref in offscreen-main.png offscreen-camera.png offscreen-lighting.png; do
  if [[ ! -f "$REF/$ref" ]]; then
    echo "Brak obrazu referencyjnego: $REF/$ref" >&2
    exit 1
  fi
done
mkdir -p "$OUT/logs" "$OUT/rtx-remix/logs"

export RTX_ENABLE_ASYNC_COMPILATION=0
export RTX_INTEGRATE_INDIRECT_MODE=1
export VK_ICD_FILENAMES="${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/nvidia_icd.json}"
export LD_LIBRARY_PATH="$PYPLUG:$USDLIB${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

# Czysty katalog roboczy dla kazdego procesu renderujacego (cache/logi lokalne).
run_render() {
  local name="$1" width="$2" height="$3" frames="$4" outpng="$5"
  local cam="$6" light="$7"
  local workdir="$OUT/work-$name"
  mkdir -p "$workdir/rtx-remix/logs" "$workdir/rtx-remix/captures"
  # Sciezka sky_gradient.dds w rendererze jest wzgledna: katalog roboczy musi
  # zawierac katalog rtx-remix/captures; skopiuj referencje nieba.
  if [[ -f "$_ROOT/rtx-remix/captures/sky_gradient.dds" ]]; then
    cp -p "$_ROOT/rtx-remix/captures/sky_gradient.dds" "$workdir/rtx-remix/captures/"
  fi
  local rc=0
  (cd "$workdir" && "$_ROOT/tools/native/run_with_backtrace.sh" 300 "$OUT/logs/$name" "$OUT/logs/$name.log" -- \
    "$BIN" "$width" "$height" "$frames" "$outpng" "$cam" "$light") || rc=$?
  local logfile="$workdir/rtx-remix/logs/remix-dxvk.log"
  if [[ -f "$logfile" ]]; then
    cp -p "$logfile" "$OUT/logs/$name.dxvk.log"
  fi
  if [[ "$rc" != "0" ]]; then
    echo "FAIL render $name rc=$rc" >&2
    tail -40 "$OUT/logs/$name.log" >&2 || true
    return 1
  fi
  if grep -q "common device objects were not disposed of" "$OUT/logs/$name.log" "$OUT/logs/$name.dxvk.log" 2>/dev/null; then
    echo "FAIL render $name: niezamkniete CommonDeviceObject" >&2
    return 1
  fi
  if [[ ! -s "$outpng" ]]; then
    echo "FAIL render $name: brak PNG $outpng" >&2
    return 1
  fi
  echo "RENDER_OK $name $outpng sha256=$(sha256sum "$outpng" | awk '{print $1}')"
}

echo "== Generowanie 3 obrazow referencyjnych ($WIDTH x $HEIGHT, $FRAMES klatek)"
run_render final-main "$WIDTH" "$HEIGHT" "$FRAMES" "$OUT/offscreen-main.png" "domyslna" "domyslne"
run_render final-camera "$WIDTH" "$HEIGHT" "$FRAMES" "$OUT/offscreen-camera.png" "alternatywna" "domyslne"
run_render final-lighting "$WIDTH" "$HEIGHT" "$FRAMES" "$OUT/offscreen-lighting.png" "domyslna" "alternatywne"

echo "== 20 niezaleznych przebiegow glownego renderu"
main_hashes="$OUT/main-hashes.txt"
: > "$main_hashes"
for i in $(seq 1 "$RUNS"); do
  png="$OUT/run-main-$i.png"
  run_render "run-main-$i" "$WIDTH" "$HEIGHT" "$FRAMES" "$png" "domyslna" "domyslne" \
    >> "$OUT/render-runs.log"
  sha256sum "$png" | awk '{print $1}' >> "$main_hashes"
  echo "RUN_OK $i/$RUNS"
done
unique_hashes="$(sort -u "$main_hashes" | wc -l | tr -d ' ')"
if [[ "$unique_hashes" != "1" ]]; then
  echo "FAIL: przebiegi main nie sa powtarzalne (unikalne hashe=$unique_hashes)" >&2
  sort "$main_hashes" | uniq -c >&2
  exit 1
fi
final_hash="$(head -1 "$main_hashes")"
if [[ "$(sha256sum "$OUT/offscreen-main.png" | awk '{print $1}')" != "$final_hash" ]]; then
  echo "FAIL: final-main rozni sie od 20 przebiegow" >&2
  exit 1
fi
echo "REPEATABILITY_OK runs=$RUNS sha256=$final_hash"

echo "== Porownanie z referencja: ${REF#"$_ROOT"/}"
for name in main camera lighting; do
  python3 "$_ROOT/tools/native/compare_render_images.py" \
    "$OUT/offscreen-$name.png" "$REF/offscreen-$name.png" --require-exact \
    | tee "$OUT/compare-$name.txt"
done

if [[ "$VALIDATION" == "1" ]]; then
  echo "== Walidacja Vulkan (render kontrolny)"
  export VK_LAYER_PATH="${VK_LAYER_PATH:-$_ROOT/.data/vulkan-validation}"
  export DXVK_ENABLE_VALIDATION_LAYERS=1
  export DXVK_ENABLE_VALIDATION_LAYER_EXTENDED_VALIDATION=0
  run_render validation 320 180 4 "$OUT/validation.png" "domyslna" "domyslne" \
    >> "$OUT/render-runs.log"
  if grep -qE "Validation Error|VUID-" "$OUT/logs/validation.log" "$OUT/logs/validation.dxvk.log" 2>/dev/null; then
    echo "FAIL: blad walidacji Vulkan" >&2
    grep -nE "Validation Error|VUID-" "$OUT/logs/validation.log" "$OUT/logs/validation.dxvk.log" | head -40 >&2 || true
    exit 1
  fi
  echo "VALIDATION_OK 0 errors"
fi

# Zachowaj nowe obrazy referencyjne w kanonicznej lokalizacji runtime.
cp -p "$OUT/offscreen-main.png" "$_ROOT/rtx-remix/captures/offscreen-main.png"
cp -p "$OUT/offscreen-camera.png" "$_ROOT/rtx-remix/captures/offscreen-camera.png"
cp -p "$OUT/offscreen-lighting.png" "$_ROOT/rtx-remix/captures/offscreen-lighting.png"
echo "WYNIK: OK"
