# `SHA1Update` calls `memcpy` with null pointer for zero-length input (UBSan)

**Status:** draft, not published  
**Component:** `src/util/sha1/sha1.c:121-137` (caller `src/dxvk/dxvk_state_cache.cpp:28`)  
**Affected:** baseline `a64c875` and main `99ef323`  
**Confidence:** high (reproduced under UBSan nonnull check)

## Summary

`DxvkStateCache` initializes its static empty hash with:

```cpp
static const Sha1Hash g_nullHash = Sha1Hash::compute(nullptr, 0);
```

`Sha1Hash::compute` passes the null pointer and zero length to
`SHA1Update`, which unconditionally forms `&context->buffer[j]` and
`&data[i]` and calls `memcpy`. Passing a null pointer as a `memcpy` argument
is undefined behavior even when the size is zero and is rejected by GCC's
`-fsanitize=undefined` (null/nonnull attribute check):

```text
src/util/sha1/sha1.c:136:8: runtime error: null pointer passed as argument 2,
which is declared to never be null
#1 dxvk::Sha1Hash::compute(...) src/util/sha1/sha1_util.cpp:41
#3 __static_initialization_and_destruction_0 src/dxvk/dxvk_state_cache.cpp:28
```

The defect is in the common SHA1 helper (same pattern as upstream DXVK
copies); MSVC accepts the zero-size call in practice, hiding it on Windows.

## Reproduction

Build the runtime with `-fsanitize=address,undefined` (or
`-fsanitize=undefined` with `UBSAN_OPTIONS=halt_on_error=1`) and run any binary
linking `dxvk_state_cache.cpp` (e.g. `runtime_lifecycle_tests`). UBSan stops
during static initialization before `main`.

## Proposed fix

`patches/0013-util-sha1-skip-empty-update.patch` returns early from
`SHA1Update` when `len == 0`. The digest of empty input is unchanged
(`SHA1Init` state is kept; `count` is unchanged for zero bytes), and non-empty
inputs follow the existing path. Windows-compatible C11/C++17.

## Milestone-1 verification

Applied locally in `sources/dxvk-remix` commit `0ad8cdc`; sanitizer lifecycle
tests are re-run after rebuilding the affected object. Status: awaiting
independent review.
