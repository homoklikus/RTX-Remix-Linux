# PR draft: Use vector for device extension list to avoid null entries

**Status:** draft, not published  
**Issue:** `issues/issue-11-extension-table-null-entries.md`  
**Patch:** `0011`  
**Confidence:** high

## Summary

`DxvkAdapter::createDevice()` uses `std::array<DxvkExt*, 43>` with three
entries conditionally compiled under `#ifdef _WIN64`. When `_WIN64` is not
defined, the last three slots remain null and `DxvkNameSet::enableExtensions()`
dereferences them unconditionally, crashing during device creation.

## Change

Replace the fixed array with `std::vector<DxvkExt*>` and adjust initialization
braces. The vector always contains exactly the entries compiled in.

## Testing / reproduction

`tests/test_extension_array_null.cpp` reports `null_entries=3` without `WIN64`
and `null_entries=0` with `-DWIN64`. Apply the patch and re-check that the
conditional list has no null entries; Windows x64 behavior is identical.

## Compatibility

MSVC/GCC/Clang, no API change. Note: enabling ray tracing on non-Windows
toolchains still requires a separate extension-policy decision (the Linux port
uses an x86_64 guard in commit `7377f2c`); this patch only removes the latent
null dereference from the current guard.
