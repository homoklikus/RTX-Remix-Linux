#!/usr/bin/env bash
# Full regression of the Linux port (native runtime, RTX IO, HdRemix, Toolkit, unit tests).
# Usage: tools/tests/run_full_regression.sh [output-dir]
# Default output: .data/tmp/full-regression-<date>; earlier result directories are kept.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
rtx_import_session_env || echo "WARNING: no graphical session; GUI steps will fail with FAIL ENV"
OUT="${1:-$RTX_REMIX_DATA_DIR/tmp/full-regression-$(date +%Y%m%d-%H%M)}"
mkdir -p "$OUT/unit-tests"
# Every test writes below this directory; nothing earlier is deleted.
export RTX_TEST_RUN_DIR="$OUT/work"
mkdir -p "$RTX_TEST_RUN_DIR"
declare -A R
step() { # name command...
  local name="$1"; shift
  local s=$SECONDS
  "$@" > "$OUT/$name.log" 2>&1
  local rc=$?
  R[$name]="rc=$rc ($((SECONDS - s)) s)"
  echo "$name: ${R[$name]}"
}
N="$ROOT/tools/native"
step posix              "$N/run_posix_tests.sh"
step lifecycle          "$N/run_runtime_lifecycle_tests.sh"
step offscreen          "$N/run_offscreen_regression.sh"
step hdremix_plugin     "$N/run_hdremix_plugin_tests.sh"
step asset_packages     "$N/run_asset_package_tests.sh"
step rtxio_roundtrip    env RTXIO_ROUNDTRIP_DIR="$RTX_TEST_RUN_DIR/rtxio-roundtrip-standalone" "$ROOT/tools/tests/rtxio_roundtrip_test.sh"
step rtxio_gpu_probe    "$RTX_REMIX_DATA_DIR/native/rtxio-tools/bin/rtxio_gpu_decompress_probe"
step rtxio_load        "$N/run_rtxio_load_benchmark.sh"
step aftermath_linux   "$N/run_aftermath_linux_test.sh"
step dlfg              "$N/run_dlfg_test.sh" 600
step toolkit            "$ROOT/tools/tests/run_toolkit_regression.sh"
step aftermath_kit     "$ROOT/tools/tests/run_aftermath_kit_check.sh"
# Stage 5: independent NRC, temporal upscaler, offline crash reports, HdRemix hot reload.
step nrc_linux         bash -c '"$0/tools/native/build_nrc_linux_test.sh" && "$0/.data/native/dxvk-core/nrc_linux_test"' "$ROOT"
step nrc_eval          "$ROOT/tools/tests/run_nrc_evaluation.sh" "$RTX_TEST_RUN_DIR/nrc-eval"
step upscaler_eval     "$ROOT/tools/tests/run_upscaler_evaluation.sh" "$RTX_TEST_RUN_DIR/upscaler-eval"
step privacy           "$ROOT/tools/tests/run_privacy_check.sh"
step hdremix_hotreload "$ROOT/tools/tests/run_hdremix_hotreload_test.sh"
step fg_quality        "$ROOT/tools/tests/run_fg_quality_eval.sh"
step openxr_sim        "$ROOT/tools/tests/run_openxr_test.sh"
step stage5_validation "$ROOT/tools/tests/run_stage5_validation.sh"
step pipeline_lifetime "$ROOT/tools/native/run_pipeline_lifetime_test.sh"
step rtxio_project     "$ROOT/tools/tests/run_rtxio_project_test.sh"
step toolkit_nrc       "$ROOT/tools/tests/run_toolkit_nrc_test.sh"
step runtime_features  "$ROOT/tools/tests/run_runtime_features_check.sh" "$RTX_TEST_RUN_DIR/runtime-features"
step remaster_cycle    "$ROOT/tools/tests/run_remaster_cycle.sh" "$RTX_TEST_RUN_DIR/remaster-cycle"
step nrc_sanitizers    "$ROOT/tools/native/run_nrc_sanitizers.sh" "$RTX_TEST_RUN_DIR/nrc-sanitizers"

# Kit unit tests of every extension touched by the port.
EXTS=(lightspeed.aftermath.preload lightspeed.hdremix.renderer_settings lightspeed.hydra.remix.core
      lightspeed.l10n lightspeed.trex.app.style lightspeed.trex.packaging.core lightspeed.trex.project_wizard.core
      lightspeed.trex.rtxio.core lightspeed.trex.schemas lightspeed.trex.viewports.shared.widget
      omni.flux.asset_importer.core omni.flux.nvtt.core omni.flux.service.documentation
      omni.flux.utils.common omni.flux.validator.manager.core omni.flux.validator.manager.window
      omni.flux.validator.mass.core omni.flux.validator.mass.window)
BUILD="$RTX_REMIX_BUILD_DIR/linux-x86_64/release"
unit_ok=0; unit_fail=()
for e in "${EXTS[@]}"; do
  ( cd "$BUILD" && timeout 1500 "./tests-$e.sh" ) > "$OUT/unit-tests/$e.log" 2>&1
  rc=$?
  ran=$(grep -aoE 'Ran [0-9]+ tests' "$OUT/unit-tests/$e.log" | tail -1)
  echo "unit $e: rc=$rc $ran"
  if [[ $rc -eq 0 ]]; then unit_ok=$((unit_ok + 1)); else unit_fail+=("$e"); fi
done
echo
echo "== Summary ($OUT)"
for k in posix lifecycle offscreen hdremix_plugin asset_packages rtxio_roundtrip rtxio_gpu_probe rtxio_load aftermath_linux dlfg toolkit aftermath_kit nrc_linux nrc_eval upscaler_eval privacy hdremix_hotreload fg_quality openxr_sim stage5_validation pipeline_lifetime rtxio_project toolkit_nrc runtime_features remaster_cycle nrc_sanitizers; do
  echo "$k: ${R[$k]}"
done
grep -E "^(remix_features|scene_features|depth|integration|rtx_|ai_settings|l10n|texture_tools|rtxio|usdg|services|comfyui) " "$OUT/toolkit.log" | sed 's/^/  /'
echo "unit tests: $unit_ok/${#EXTS[@]} extensions passed ${unit_fail[*]:+(failed: ${unit_fail[*]})}"
# Non-zero exit when any step or unit-test extension failed (the summary above lists which).
failed_steps=()
for k in "${!R[@]}"; do [[ "${R[$k]}" == rc=0* ]] || failed_steps+=("$k"); done
if (( ${#failed_steps[@]} || ${#unit_fail[@]} )); then
  echo "FAILED: ${failed_steps[*]} ${unit_fail[*]}"
  exit 1
fi
echo "ALL PASSED"
