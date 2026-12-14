# `AssetDataManager` destructor uses `FileWatch` after it has been destroyed

**Status:** draft, not published  
**Component:** `src/dxvk/rtx_render/rtx_asset_data_manager.cpp`, `rtx_file_watch.{h,cpp}`  
**Affected:** baseline `a64c875` and main `99ef323`; release tags `remix-1.4.2` through `remix-1.6.1` (verified by source inspection; release tags are on separate release branches)  
**Introduced:** `3aed5482` (2026-01-09, file-watch hot reload)  
**Confidence:** high

## Summary

Both classes use `Singleton<T>`, which stores an object-local static and a
static raw pointer (`util_singleton.h:29-46`). Destruction order is the reverse
of construction order.

During device startup `AssetDataManager` is constructed first
(`DxvkObjects -> SceneManager -> AssetReplacer -> ModManager ->
AssetDataManager`). `FileWatch` is constructed later by `setSearchPaths()` /
`RtxTextureManager` (`FileWatch::get().setTextureManager(this)`). At process
exit `FileWatch` is therefore destroyed before `AssetDataManager`. However:

```cpp
AssetDataManager::~AssetDataManager() {
  FileWatch::get().removeAllWatchDirs(); // locks destroyed FileWatch::m_mutex
}
```

`FileWatch::~FileWatch()` locks the same mutex and ends its thread
(`rtx_file_watch.cpp:567-570`, `630-636`). `Singleton::get()` still returns the
dangling `g_ptr` after destruction, so the destructor locks a destroyed
`std::mutex` (undefined behavior: hang/crash). GDB confirmed the construction
order in the native runtime.

## Reproduction

`tests/test_singleton_destruction_order.cpp` models the two `Singleton`
objects and destruction order:

```bash
g++ -std=c++17 tests/test_singleton_destruction_order.cpp -pthread -o /tmp/repro
/tmp/repro
# USE-AFTER-DESTRUCTION: FileWatch::removeAllWatchDirs on destroyed FileWatch
# abort (exit 134)

g++ -std=c++17 -DFIX_ORDER tests/test_singleton_destruction_order.cpp -pthread -o /tmp/fixed
/tmp/fixed  # exit 0
```

## Port status

Adopted unconditionally in the Linux port commit `8d46214` (the earlier
`#ifndef _WIN32` workaround from `568bbd1` was removed).

## Proposed fix

`patches/0004-rtx-asset-data-manager-filewatch-destruction-order.patch` calls
`(void) FileWatch::get();` in `AssetDataManager::AssetDataManager()`. This
constructs `FileWatch` first on every platform, so its static is destroyed after
`AssetDataManager` regardless of other call sites. Windows-safe; no local
`#ifndef _WIN32` workaround needed.

## Milestone-1 verification (2026-12-14)

Milestone-1 Linux runtime: adopted unconditionally in local commit `8d46214`; 100 lifecycle cycles exited cleanly with no hang/UAF. Windows FileWatch implementation was not executed. Status: awaiting independent review.
