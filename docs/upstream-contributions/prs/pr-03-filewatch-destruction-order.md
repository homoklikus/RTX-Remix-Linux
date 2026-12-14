# PR draft: Fix FileWatch/AssetDataManager static destruction order

**Status:** draft, not published  
**Issue:** `issues/issue-04-filewatch-assetdatamanager-destruction-order.md`  
**Patch:** `0004`  
**Confidence:** high

## Summary

`AssetDataManager` is constructed before `FileWatch`, so at process exit
`FileWatch` is destroyed first. `AssetDataManager::~AssetDataManager()` calls
`FileWatch::get().removeAllWatchDirs()`, which dereferences the dangling
`Singleton` pointer and locks a destroyed mutex (UB/crash/hang).

## Change

Construct `FileWatch` in `AssetDataManager::AssetDataManager()` via
`(void) FileWatch::get();`. `FileWatch` is then destroyed after
`AssetDataManager` in all configurations.

## Testing / reproduction

`tests/test_singleton_destruction_order.cpp` aborts with
`USE-AFTER-DESTRUCTION` without `-DFIX_ORDER` (exit 134) and completes cleanly
with the ordering fix (exit 0). The native Linux port reproduced the failure
under gdb; the upstream fix is unconditional and does not need the local
`#ifndef _WIN32` workaround.

## Compatibility

Windows/MSVC and Linux/GCC/Clang. No API or layout change.
