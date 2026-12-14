# Uninitialized `DxvkStateCache::m_workerCompilingRemixShaders` disables ray tracing

**Status:** draft, not published  
**Component:** `src/dxvk/dxvk_state_cache.h`  
**Affected:** baseline `a64c875` and main `99ef323`; release tags `remix-1.0.0` through `remix-1.6.1`  
**Introduced:** `e1b727c9` (2025-03-05, "Remix update 03/2025")  
**Confidence:** high

## Summary

`m_workerCompilingRemixShaders` is declared as:

```cpp
std::atomic<uint32_t> m_workerCompilingRemixShaders;
```

It has no in-class initializer and is not initialized in
`DxvkStateCache::DxvkStateCache` (`dxvk_state_cache.cpp:173-179`). Under the
project's C++17 build it can start with arbitrary bits. `remixShaderCompilationCount()`
returns this value, and `RtxContext::injectRTX` computes:

```cpp
const auto asyncShaderCompilationActive =
  RtxOptions::Shader::enableAsyncCompilation() &&
  common->pipelineManager().remixShaderCompilationCount() > 0;
...
if (isRaytracingEnabled && isCameraValid && !asyncShaderCompilationActive) {
  // ray tracing path
}
```

A garbage non-zero counter makes Remix believe async shader compilation is
always active, so it skips the entire ray-traced path, keeps the present
throttle at 33 ms and leaves HUD/test-trace state inconsistent.

## Reproduction

`tests/test_uninitialized_atomics.cpp` models the atomic in `0xCD`-poisoned
storage:

```bash
g++ -std=c++17 tests/test_uninitialized_atomics.cpp -o /tmp/repro && /tmp/repro
# atomic<uint32_t>(0xCD storage)=3452816845 (exit 1)
```

The in-tree test build in the port consistently reproduced a non-zero initial
value before the local fix.

## Proposed fix

`patches/0002-dxvk-state-cache-initialize-remix-shader-counter.patch` changes
the declaration to `m_workerCompilingRemixShaders{0}`. MSVC and GCC/Clang
compatible; C++17 atomic brace initialization is well-defined.

## Milestone-1 verification (2026-12-14)

Milestone-1 Linux runtime: 100 lifecycle cycles + 20 independent offscreen renders completed with ray tracing active; C++17/20 model tests confirm the semantics. MSVC/Windows execution not available. Status: awaiting independent review.
