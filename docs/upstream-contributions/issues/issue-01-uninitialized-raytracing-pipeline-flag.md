# Uninitialized `DxvkRaytracingPipeline::m_isCompiled` can skip pipeline creation

**Status:** draft, not published  
**Component:** `src/dxvk/dxvk_raytracing.{h,cpp}`  
**Affected:** baseline `a64c875` and main `99ef323`; release tags `remix-1.0.0` through `remix-1.6.1`  
**Introduced:** `98314db1` (2023-04-05, "RTX Remix!")  
**Confidence:** high

## Summary

`DxvkRaytracingPipeline::m_isCompiled` is a `std::atomic_bool` with no
in-class initializer, and the constructor (`dxvk_raytracing.cpp:154-161`) does
not initialize it. The project requests C++17 (`meson.build:27`); before C++20
the default constructor of `std::atomic` does not initialize the contained
value. A fresh pipeline object can therefore appear already compiled.

`getPipelineHandle()` takes a fast path when `m_isCompiled` reads true:

```cpp
VkPipeline DxvkRaytracingPipeline::getPipelineHandle() {
  if (m_isCompiled) {
    return m_pipeline; // still VK_NULL_HANDLE
  }
  compilePipeline();
  return m_pipeline;
}
```

`compilePipeline()` also skips `createPipeline()` because its guard is
`if (!m_isCompiled)`.

## Impact

Depending on heap contents, a new ray-tracing pipeline may return
`VK_NULL_HANDLE` without ever being compiled. This produced nondeterministic
rendering failures (missing/zero direct lighting, inconsistent output between
runs). With zero-filled allocator memory the bug is latent.

## Reproduction

`tests/test_uninitialized_atomics.cpp` placement-news a model of the class into
`0xCD`-poisoned storage, matching MSVC debug heap patterns:

```bash
g++ -std=c++17 tests/test_uninitialized_atomics.cpp -o /tmp/repro && /tmp/repro
# C++2017 atomic_bool(0xCD storage)=1, ...
# pipeline fast path returns null without compiling=yes (exit 1)

g++ -std=c++20 tests/test_uninitialized_atomics.cpp -o /tmp/control && /tmp/control
# C++2020 atomic_bool(0xCD storage)=0 (exit 0)
```

GCC 14.2 and Clang 19 reproduce the C++17 failure; C++20 is the control.
MSVC was not available in the audit environment, but the project uses C++17
(`vc++17`/`c++17`, `meson.build:150-164`) where the same uninitialized-atomic
rule applies.

## Proposed fix

`patches/0001-dxvk-raytracing-initialize-m_isCompiled.patch` adds
`: m_isCompiled(false)` to the constructor initializer list. Windows/MSVC safe,
no behavior change beyond deterministic initialization.

## Milestone-1 verification (2026-12-14)

Milestone-1 Linux runtime: 100 lifecycle cycles with `RtxContext` + 20 independent offscreen renders were stable; C++17/20 model tests pass as expected. MSVC/Windows execution not available. Status: awaiting independent review.
