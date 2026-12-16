#!/usr/bin/env bash
# Deferred pipeline destruction queue (src/dxvk/dxvk_pipeline_lifetime_linux.cpp):
# functional test on a real Vulkan device, then the same test with
# ThreadSanitizer instrumenting the module and the test (the rest of the
# runtime comes uninstrumented from libdxvk_native.a; the Vulkan loader is
# replaced by a stub and the pipelines are fake handles, because the NVIDIA
# driver does not run under ThreadSanitizer), then with the Khronos
# validation layer (leaked VkPipeline at vkDestroyDevice).
#
# Usage: tools/native/run_pipeline_lifetime_test.sh [out dir]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/native/native_flags.sh"
SRC="$ROOT/sources/dxvk-remix"
OUT_BUILD="${NATIVE_BUILD_DIR:-$ROOT/.data/native/dxvk-core}"
OUT="${1:-${RTX_TEST_RUN_DIR:+$RTX_TEST_RUN_DIR/pipeline-lifetime}}"
OUT="${OUT:-$ROOT/.data/tmp/pipeline-lifetime/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$OUT"
INC=(-I"$SRC/src" -I"$SRC/src/dxvk" -I"$SRC/src/util" -I"$SRC/include" -I"$SRC/include/vulkan/include")
FLAGS=(-std=c++17 -g -O1 -D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR -DNOMINMAX
       -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}")
T="$ROOT/tools/native/tests/pipeline_lifetime_test.cpp"
M="$SRC/src/dxvk/dxvk_pipeline_lifetime_linux.cpp"
LIBS=("$OUT_BUILD/libdxvk_native.a" -lvulkan -lpthread -ldl)
rc=0

echo "== build"
g++ "${FLAGS[@]}" "$T" "$M" "${LIBS[@]}" -o "$OUT/pipeline_lifetime_test" > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log"; exit 1; }
# ThreadSanitizer cannot run the NVIDIA driver (SEGV in a driver thread during
# instance/device creation): this variant replaces dxvk's Vulkan loader with a
# stub (libvulkan is linked but no instance is created, so no driver loads)
# and runs the test with fake pipeline handles (PIPELINE_LIFETIME_FAKE_DEVICE).
g++ "${FLAGS[@]}" -fsanitize=thread "$T" "$M" "$ROOT/tools/native/tests/pipeline_lifetime_loader_stub.cpp" \
  "$OUT_BUILD/libdxvk_native.a" -lvulkan -lpthread -ldl -o "$OUT/pipeline_lifetime_test_tsan" > "$OUT/build-tsan.log" 2>&1 || { tail -20 "$OUT/build-tsan.log"; exit 1; }

echo "== functional"
timeout -k 5 120 "$OUT/pipeline_lifetime_test" | tee "$OUT/functional.log"
[[ ${PIPESTATUS[0]} -eq 0 ]] || rc=1

echo "== ThreadSanitizer"
PIPELINE_LIFETIME_FAKE_DEVICE=1 TSAN_OPTIONS="halt_on_error=0 second_deadlock_stack=1 report_signal_unsafe=0" timeout -k 5 120 "$OUT/pipeline_lifetime_test_tsan" > "$OUT/tsan.log" 2>&1
r=$?
grep -E "^(PASS|FAIL|RESULT|stress)" "$OUT/tsan.log"
n=$(grep -c "WARNING: ThreadSanitizer" "$OUT/tsan.log")
# Only reports that involve the module or the test count; races inside the
# uninstrumented driver/loader are not attributable here.
own=$(grep -A30 "WARNING: ThreadSanitizer" "$OUT/tsan.log" | grep -cE "dxvk_pipeline_lifetime_linux|pipeline_lifetime_test")
echo "ThreadSanitizer reports: $n (involving the module or the test: $own)"
[[ $r -eq 0 && $own -eq 0 ]] || rc=1

echo "== validation layer"
if [[ -f "$ROOT/.data/vulkan-validation/libVkLayer_khronos_validation.so" ]]; then
  VK_LAYER_PATH="$ROOT/.data/vulkan-validation" PIPELINE_LIFETIME_VALIDATION=1 "$OUT/pipeline_lifetime_test" > "$OUT/validation.log" 2>&1
  r=$?
  v=$(grep -cE "VUID-|Validation Error|has not been destroyed" "$OUT/validation.log")
  grep -E "^RESULT" "$OUT/validation.log"
  echo "validation messages: $v"
  [[ $r -eq 0 && $v -eq 0 ]] || rc=1
fi
echo "== $([[ $rc -eq 0 ]] && echo PASS || echo FAIL) ($OUT)"
exit $rc
