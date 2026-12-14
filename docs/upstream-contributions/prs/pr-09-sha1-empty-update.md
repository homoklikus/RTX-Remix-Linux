# PR draft: Skip disabled SHA1Update call for zero-length input

**Status:** draft, not published  
**Issue:** `issues/issue-13-sha1-update-null-empty-input.md`  
**Patch:** `0013`  
**Confidence:** high

## Summary

`Sha1Hash::compute(nullptr, 0)` (used to initialize `g_nullHash` in
`DxvkStateCache`) reaches `SHA1Update` and calls `memcpy` with a null source
pointer and zero length, which is UB and aborts under UBSan's nonnull check.

## Change

- `src/util/sha1/sha1.c`: return early from `SHA1Update` when `len == 0`.

## Testing

Build with `-fsanitize=address,undefined -fno-sanitize-recover=all` and run
`native` lifecycle tests; static initialization no longer triggers UBSan.
SHA1 behavior for non-empty data is unchanged. Windows/MSVC not executed in
this environment; C11/C++17 compatible.
