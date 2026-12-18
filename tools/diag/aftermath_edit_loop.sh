#!/usr/bin/env bash
# Stage 7, section 4: does a material or transform edit reach the HdRemix image, with and without
# Aftermath? Runs tools/tests/hdremix_integration_test.py in the Toolkit RUNS times per variant,
# interleaved, with HDREMIX_DEBUG_FRAMES=1 (one log line per rendered frame with the scene
# version), and records which edit checks failed.
#   aftermath   DXVK_ENABLE_AFTERMATH=1 (as tools/tests/run_aftermath_kit_check.sh)
#   plain       no Aftermath (as the integration test of the Toolkit regression)
# Suffixes (combinable, e.g. aftermath_cold_nowait):
#   _cold       empty driver shader cache and DXVK state cache for this run (per-process
#               __GL_SHADER_DISK_CACHE_PATH and DXVK_STATE_CACHE_PATH pointing into the run
#               directory; nothing global changes): every pipeline is compiled again, as after
#               a new build
#   _drvcold    empty driver shader cache only (__GL_SHADER_DISK_CACHE_PATH into the run directory),
#               the DXVK state cache is kept: the start-up prewarm compiles all its pipelines
#               for real, as on the first start after a new build
#   _nowait     HDREMIX_TEST_NO_SHADER_WAIT=1: captures without waiting for HdRemix shader
#               compilation (the behaviour of the test before stage 7)
# Usage: tools/diag/aftermath_edit_loop.sh <out dir> <runs> [variant...]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
rtx_import_session_env || echo "WARNING: no graphical session"
OUT="$1"; RUNS="$2"; shift 2
VARIANTS=("$@"); [[ ${#VARIANTS[@]} -eq 0 ]] && VARIANTS=(aftermath plain)
mkdir -p "$OUT"
[[ -f "$OUT/results.tsv" ]] || printf "variant\trun\trc\tseconds\tmaterial_edit\ttransform_edit\tall\n" > "$OUT/results.tsv"
for i in $(seq 1 "$RUNS"); do
  for v in "${VARIANTS[@]}"; do
    awk -F'\t' -v v="$v" -v r="$i" '$1==v && $2==r {f=1} END{exit !f}' "$OUT/results.tsv" && continue
    w="$OUT/$v/run$i"; mkdir -p "$w/dumps" "$w/vp"
    extra=(); [[ "$v" == aftermath* ]] && extra=(DXVK_ENABLE_AFTERMATH=1 DXVK_AFTERMATH_DUMP_PATH="$w/dumps")
    if [[ "$v" == *_cold* ]]; then
      mkdir -p "$w/glcache" "$w/statecache"
      extra+=(__GL_SHADER_DISK_CACHE_PATH="$w/glcache" DXVK_STATE_CACHE_PATH="$w/statecache")
    fi
    if [[ "$v" == *_drvcold* ]]; then
      mkdir -p "$w/glcache"
      extra+=(__GL_SHADER_DISK_CACHE_PATH="$w/glcache")
    fi
    [[ "$v" == *_nowait* ]] && extra+=(HDREMIX_TEST_NO_SHADER_WAIT=1)
    t0=$SECONDS
    env -u RTX_AFTERMATH_LIB "${extra[@]}" HDREMIX_DEBUG_FRAMES=1 RTX_VP_OUT="$w/vp" \
      timeout 900 "$ROOT/tools/run-toolkit.sh" --headless --/app/renderer/backend=remix --/crashreporter/enabled=false \
      --exec "\"$ROOT/tools/tests/hdremix_integration_test.py\"" > "$w/kit.log" 2>&1
    rc=$?
    m=PASS; grep -q 'PROBE FAIL: material edit updates' "$w/kit.log" && m=FAIL
    t=PASS; grep -q 'PROBE FAIL: transform edit updates' "$w/kit.log" && t=FAIL
    a=PASS; grep -qE 'PROBE FAIL|Traceback' "$w/kit.log" && a=FAIL
    grep -q 'PROBE PASS: material edit' "$w/kit.log" || [[ $m == FAIL ]] || m=NA
    printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\n" "$v" "$i" "$rc" "$((SECONDS - t0))" "$m" "$t" "$a" >> "$OUT/results.tsv"
    rm -rf "${w:?}/glcache" "${w:?}/statecache"
  done
done
awk -F'\t' 'NR>1 {n[$1]++; if ($3!=0) c[$1]++; if ($5=="FAIL") m[$1]++; if ($6=="FAIL") t[$1]++; if ($7=="FAIL") a[$1]++}
  END {printf "variant\truns\trc!=0\tmaterial_fail\ttransform_fail\tany_fail\n"; for (k in n) printf "%s\t%d\t%d\t%d\t%d\t%d\n", k, n[k], c[k]+0, m[k]+0, t[k]+0, a[k]+0}' \
  "$OUT/results.tsv" | tee "$OUT/summary.txt"
