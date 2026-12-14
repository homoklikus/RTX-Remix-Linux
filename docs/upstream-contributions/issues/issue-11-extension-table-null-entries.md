# Fixed-size extension table leaves null pointers when `_WIN64` is undefined

**Status:** draft, not published  
**Component:** `src/dxvk/dxvk_adapter.cpp:354-400`, `src/dxvk/dxvk_extensions.cpp:38-42`  
**Affected:** baseline `a64c875` and main `99ef323`; release tags `remix-1.0.0` through `remix-1.6.1` on non-Win64 builds  
**Confidence:** high (portability/dormant on official Windows x64 builds)

## Summary

`DxvkAdapter::createDevice()` builds a fixed-size array:

```cpp
std::array<DxvkExt*, 43> devExtensionList = {{
  ... 27 entries ...
#ifdef _WIN64
  &devExtensions.khrDeferredHostOperations,
  &devExtensions.khrAccelerationStructure,
  &devExtensions.khrRayQueries,
#endif
  ... remaining entries ...
}};
```

Without `_WIN64` (e.g. a non-Windows toolchain or a non-64-bit build) the array
has 43 slots but only 40 initializers, so the three conditional slots are null.
`DxvkNameSet::enableExtensions()` iterates all 43 entries and dereferences
`ext->mode()`/`ext->name()` unconditionally, causing a null-pointer dereference
during device creation. The same `_WIN64` guard also hides the corresponding
acceleration-structure/ray-query feature pNext setup
(`dxvk_adapter.cpp:553-563`).

Official Windows 64-bit builds define `_WIN64`, so this is mainly a portability
and build-configuration bug; it blocked the Linux port until `7377f2c`.

## Reproduction

`tests/test_extension_array_null.cpp` models the 43-slot array:

```bash
g++ -std=c++17 tests/test_extension_array_null.cpp -o /tmp/ext && /tmp/ext
# entries=43 null_entries=3 (exit 1)
g++ -std=c++17 -DWIN64 tests/test_extension_array_null.cpp -o /tmp/ext && /tmp/ext
# entries=43 null_entries=0 (exit 0)
```

## Proposed fix

`patches/0011-dxvk-adapter-use-vector-for-extension-list.patch` replaces the
fixed `std::array<DxvkExt*, 43>` with `std::vector<DxvkExt*>`. No null entries
can appear; Windows behavior is unchanged. A full Linux port still needs its
own toolchain/extension policy (the local port combines this with an x86_64
guard in `7377f2c`), which is outside this minimal upstream patch.

## Milestone-1 verification (2026-12-14)

Milestone-1 Linux runtime: local `7377f2c` (vector + x86_64 guard) allowed 100 device creation cycles; model test reports 3 null entries without `WIN64` and 0 with. Windows x64 behavior unchanged by inspection; no Windows execution. Status: awaiting independent review.
