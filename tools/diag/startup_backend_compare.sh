#!/usr/bin/env bash
# Stage 6, section 6: interleaved start-up comparison of the paths that create the RTX Remix
# runtime, to see where the driver crash at HdRemix start-up (glcore +0xe7234b) occurs.
#   kit_remix     Toolkit (Kit) headless, HdRemix delegate, rtx_scene_test.py
#   kit_features  Toolkit (Kit) headless, HdRemix delegate, remix_features + scene_features tests
#                 (the tests in which the 3 crashes of 2026-12-18 happened)
#   kit_features_1thr     as kit_features, DXVK with one pipeline compiler thread
#   kit_features_nocache  as kit_features, DXVK state cache off (no pipeline prewarm at start-up)
#   kit_safety_<mode>     as kit_features with RTX_HDREMIX_COMPILE_SAFETY=<mode> (always, startup, off;
#                 stage 7) and HDREMIX_DEBUG_FRAMES=1 (per-frame render times for stutter analysis)
#                 (both through DXVK_CONFIG_FILE, which the Toolkit keeps when it is set; the
#                 Toolkit's own dxvk.conf only sets dxvk.enableAftermath = True, kept here)
#   kit_rtx       Toolkit (Kit) headless, Omniverse RTX renderer, same test (no Remix runtime)
#   kit_storm     Toolkit (Kit) headless, Storm (OpenGL), same test (no Remix runtime)
#   plugin        HdRemix plugin tests without Kit (tools/native/run_hdremix_plugin_tests.sh)
#   offscreen     offscreen renderer start-up without Kit (offscreen_startup_crash_loop.sh default)
# Run i of every variant before run i+1. Per run: exit code, duration, signal, and the faulting
# module of a new systemd-coredump entry of a process under the project directory (if any). Resumable (runs in results.tsv are skipped).
# Usage: tools/diag/startup_backend_compare.sh <out> <runs> [variants...]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; RUNS="$2"; shift 2
VARIANTS=("$@"); [[ ${#VARIANTS[@]} -eq 0 ]] && VARIANTS=(kit_remix kit_rtx kit_storm plugin offscreen)
mkdir -p "$OUT"
[[ -f "$OUT/results.tsv" ]] || printf "variant\trun\trc\tseconds\tcore\n" > "$OUT/results.tsv"
nvidia-smi --query-gpu=driver_version,name --format=csv,noheader > "$OUT/driver.txt"

last_core() { coredumpctl list --no-pager --no-legend 2>/dev/null | tail -1 | awk '{print $5}'; }

for i in $(seq 1 "$RUNS"); do
  for v in "${VARIANTS[@]}"; do
    awk -F'\t' -v v="$v" -v r="$i" '$1==v && $2==r {f=1} END{exit !f}' "$OUT/results.tsv" && continue
    w="$OUT/$v/run$i"; mkdir -p "$w"
    before="$(last_core)"; t0=$(date +%s)
    case "$v" in
      kit_remix) TOOLKIT_REGRESSION_OUT="$w" TEST_TIMEOUT=600 "$ROOT/tools/tests/run_toolkit_regression.sh" rtx_remix > "$w/driver.log" 2>&1 ;;
      kit_features) TOOLKIT_REGRESSION_OUT="$w" TEST_TIMEOUT=600 "$ROOT/tools/tests/run_toolkit_regression.sh" remix_features scene_features > "$w/driver.log" 2>&1 ;;
      kit_features_1thr|kit_features_nocache)
        conf="$w/dxvk.conf"; echo "dxvk.enableAftermath = True" > "$conf"
        if [[ "$v" == kit_features_1thr ]]; then echo "dxvk.numCompilerThreads = 1" >> "$conf"; else echo "dxvk.enableStateCache = False" >> "$conf"; fi
        DXVK_CONFIG_FILE="$conf" TOOLKIT_REGRESSION_OUT="$w" TEST_TIMEOUT=600 "$ROOT/tools/tests/run_toolkit_regression.sh" remix_features scene_features > "$w/driver.log" 2>&1 ;;
      kit_safety_always|kit_safety_startup|kit_safety_off)
        RTX_HDREMIX_COMPILE_SAFETY="${v#kit_safety_}" HDREMIX_DEBUG_FRAMES=1 TOOLKIT_REGRESSION_OUT="$w" TEST_TIMEOUT=600 \
          "$ROOT/tools/tests/run_toolkit_regression.sh" remix_features scene_features > "$w/driver.log" 2>&1 ;;
      kit_rtx)   TOOLKIT_REGRESSION_OUT="$w" TEST_TIMEOUT=600 "$ROOT/tools/tests/run_toolkit_regression.sh" rtx_rtx > "$w/driver.log" 2>&1 ;;
      kit_storm) TOOLKIT_REGRESSION_OUT="$w" TEST_TIMEOUT=600 "$ROOT/tools/tests/run_toolkit_regression.sh" rtx_storm > "$w/driver.log" 2>&1 ;;
      plugin)    RTX_TEST_RUN_DIR="$w" timeout 900 "$ROOT/tools/native/run_hdremix_plugin_tests.sh" > "$w/driver.log" 2>&1 ;;
      offscreen) "$ROOT/tools/diag/offscreen_startup_crash_loop.sh" "$w" 1 default > "$w/driver.log" 2>&1 ;;
      *) echo "unknown variant $v" >&2; continue ;;
    esac
    rc=$?; t1=$(date +%s)
    # The wrappers return 0 even when a child crashed; take the child's status from the logs.
    if [[ "$v" == kit_* ]] && grep -q "FAIL (rc=" "$w/driver.log"; then
      rc="$(grep -o 'FAIL (rc=[0-9]*' "$w/driver.log" | head -1 | tr -dc 0-9)"
    elif [[ "$v" == offscreen ]] && [[ -f "$w/results.tsv" ]]; then
      rc="$(awk -F'\t' 'NR==2{print $3}' "$w/results.tsv")"
    fi
    after="$(last_core)"; core="-"
    if [[ -n "$after" && "$after" != "$before" ]] && coredumpctl info --no-pager "$after" 2>/dev/null | grep -q "Executable: $ROOT/"; then
      core="$(coredumpctl info --no-pager "$after" 2>/dev/null | awk '/Command Line|Signal:/{print}' | tr '\n' ' ' | cut -c1-200)"
      coredumpctl info --no-pager "$after" > "$w/coredump-info.txt" 2>&1
    fi
    printf "%s\t%s\t%s\t%s\t%s\n" "$v" "$i" "$rc" "$((t1 - t0))" "$core" >> "$OUT/results.tsv"
  done
  echo "$(date +%T) run $i done"
done
awk -F'\t' 'NR>1 {n[$1]++; if ($3!=0) f[$1]++; if ($5!="-") c[$1]++}
  END {printf "variant\truns\tnonzero\tcores\n"; for (k in n) printf "%s\t%d\t%d\t%d\n", k, n[k], f[k]+0, c[k]+0}' \
  "$OUT/results.tsv" | tee "$OUT/summary.txt"
