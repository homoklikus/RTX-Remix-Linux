#!/usr/bin/env bash
# Reproductions and regression checks for the upstream RTX Remix audit findings.
#
# Usage:
#   docs/upstream-contributions/tests/run_tests.sh
#   EXPECT_FIXED=1 docs/upstream-contributions/tests/run_tests.sh
#
# EXPECT_FIXED=0 (default) expects the unpatched upstream bug reproductions to
# fail as documented in docs/audyt-bledow-upstream.md.
# EXPECT_FIXED=1 expects the in-tree header test (WorkerThreadPool::m_numTasks)
# to pass after applying patch 0009 to sources/dxvk-remix. The standalone model
# tests (atomics, extension table, singleton) model upstream code directly and
# always reproduce the bug/control as documented.

set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
T="$ROOT/docs/upstream-contributions/tests"
OUT="${AUDIT_TEST_BUILD:-/tmp/audit-tests}"
SRC="$ROOT/sources/dxvk-remix"
SHADERS="${AUDIT_SHADER_DIR:-$ROOT/.data/native/dxvk-shaders}"
EXPECT_FIXED="${EXPECT_FIXED:-0}"

mkdir -p "$OUT"
ulimit -c 0 2>/dev/null || true

fails=0
passes=0

check_rc() {
  local name="$1" expected="$2" actual="$3"
  if [ "$actual" = "$expected" ]; then
    echo "PASS $name (rc=$actual, expected=$expected)"
    passes=$((passes + 1))
  else
    echo "FAIL $name (rc=$actual, expected=$expected)"
    fails=$((fails + 1))
  fi
}

# 1. Uninitialized std::atomic members: C++17 leaves garbage, C++20 zero-inits.
# These are standalone semantic models of upstream classes, not in-tree builds.
exp17=1
for cc in g++ clang++; do
  command -v "$cc" >/dev/null 2>&1 || continue
  for std in c++17 c++20; do
    "$cc" -std="$std" "$T/test_uninitialized_atomics.cpp" -o "$OUT/atomic-$cc-$std" || exit 1
    "$OUT/atomic-$cc-$std"
    rc=$?
    if [ "$std" = "c++17" ]; then
      check_rc "uninitialized atomics $cc $std" "$exp17" "$rc"
    else
      check_rc "uninitialized atomics $cc $std (control)" 0 "$rc"
    fi
  done
done

# 2. Conditional extension table (dxvk_adapter.cpp) model.
exp_ext=1
g++ -std=c++17 "$T/test_extension_array_null.cpp" -o "$OUT/ext-no-win64" || exit 1
"$OUT/ext-no-win64"
check_rc "extension list without _WIN64" "$exp_ext" "$?"
g++ -std=c++17 -DWIN64 "$T/test_extension_array_null.cpp" -o "$OUT/ext-win64" || exit 1
"$OUT/ext-win64"
check_rc "extension list with _WIN64 (control)" 0 "$?"

# 3. Singleton destruction order: AssetDataManager destructor uses FileWatch.
g++ -std=c++17 "$T/test_singleton_destruction_order.cpp" -pthread -o "$OUT/singleton-bug" || exit 1
timeout 5 "$OUT/singleton-bug"
check_rc "FileWatch destruction order (bug model aborts)" 134 "$?"
g++ -std=c++17 -DFIX_ORDER "$T/test_singleton_destruction_order.cpp" -pthread -o "$OUT/singleton-fixed" || exit 1
timeout 5 "$OUT/singleton-fixed"
check_rc "FileWatch destruction order (fixed model)" 0 "$?"

# 4. Compiled Remix shaders require SPIR-V DrawParameters (Capability 4427).
if [ -d "$SHADERS" ]; then
  python3 "$T/scan_shader_capability.py" "$SHADERS"
  check_rc "SPIR-V DrawParameters scan" 0 "$?"
else
  echo "SKIP SPIR-V scan: $SHADERS not found"
fi

# 5. WorkerThreadPool::m_numTasks against the in-tree header.
if [ "$EXPECT_FIXED" = "1" ]; then
  exp_pool=0
else
  exp_pool=1
fi
INC=(-I"$SRC/src" -I"$SRC/src/util" -I"$SRC/include" -I"$SRC/include/platform"
     -I"$SRC/src/util/platform")
if ! g++ -std=c++17 -DNDEBUG -mavx2 -mavx512f -mavx512bw -mavx512vl \
  -msse3 -mssse3 -msse4.1 -mbmi -mbmi2 -mlzcnt -mpopcnt \
  "${INC[@]}" -include "$SRC/src/util/platform/win32_compat.h" \
  "$T/test_threadpool_num_tasks.cpp" \
  "$SRC/src/util/util_string.cpp" "$SRC/src/util/thread.cpp" \
  "$SRC/src/util/util_fastops.cpp" -pthread -o "$OUT/threadpool" \
  2>"$OUT/threadpool-build.log"; then
  cat "$OUT/threadpool-build.log"
  exit 1
fi
timeout 5 "$OUT/threadpool"
check_rc "WorkerThreadPool::m_numTasks (in-tree header)" "$exp_pool" "$?"

echo "Summary: $passes passed, $fails failed"
exit "$([ "$fails" -eq 0 ] && echo 0 || echo 1)"
