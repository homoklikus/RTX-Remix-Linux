#!/usr/bin/env bash
# Independent NRC test (nrc_linux_test) built with AddressSanitizer +
# UndefinedBehaviorSanitizer (+ LeakSanitizer), in its own build directory.
# Leaks of system libraries and the NVIDIA driver are suppressed
# (tools/native/sanitizers/lsan-system.supp); project code never is. Leaks
# reported from "<unknown module>" come from libraries unloaded before exit
# (the Vulkan ICD) and are listed, not suppressed.
# Usage: tools/native/run_nrc_sanitizers.sh [out dir]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-$ROOT/.data/tmp/sanitizers/run-$(date +%Y%m%d-%H%M%S)}"
B="$ROOT/.data/native/dxvk-core-asan-nrc"
mkdir -p "$OUT" "$B"
NATIVE_BUILD_DIR="$B" NATIVE_SANITIZE_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined" \
  "$ROOT/tools/native/build_nrc_linux_test.sh" > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log"; exit 1; }
ASAN_OPTIONS="detect_leaks=1:halt_on_error=1:verify_asan_link_order=0" UBSAN_OPTIONS="print_stacktrace=1" \
LSAN_OPTIONS="suppressions=\"$ROOT/tools/native/sanitizers/lsan-system.supp\":print_suppressions=1" \
  timeout 300 stdbuf -oL "$B/nrc_linux_test" > "$OUT/nrc_asan.log" 2>&1   # line-buffered: LSan exits with _exit after its report
rc=$?
grep -E "^(PASS|FAIL)" "$OUT/nrc_asan.log"
asan=$(grep -c "ERROR: AddressSanitizer" "$OUT/nrc_asan.log")
ubsan=$(grep -c "runtime error:" "$OUT/nrc_asan.log")
own=$(grep -A12 -E "Direct leak|Indirect leak" "$OUT/nrc_asan.log" | grep -cE "rtx_nrc_linux|nrc_linux_test")
echo "AddressSanitizer errors: $asan, UBSan errors: $ubsan, leaks in project code: $own"
grep "^SUMMARY" "$OUT/nrc_asan.log"
tests_ok=$(grep -c "^PASS: 0 of" "$OUT/nrc_asan.log")
[[ $asan -eq 0 && $ubsan -eq 0 && $own -eq 0 && $tests_ok -eq 1 ]] && { echo "PASS ($OUT)"; exit 0; }
echo "FAIL ($OUT, exit $rc)"; exit 1
