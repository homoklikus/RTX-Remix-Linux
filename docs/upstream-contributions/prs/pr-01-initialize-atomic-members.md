# PR draft: Initialize uninitialized atomic members

**Status:** draft, not published  
**Issues:** `issues/issue-01-uninitialized-raytracing-pipeline-flag.md`,
`issues/issue-02-uninitialized-state-cache-shader-counter.md`,
`issues/issue-09-uninitialized-threadpool-numtasks.md`  
**Patches:** `0001`, `0002`, `0009`  
**Confidence:** high

## Summary

Under the project's C++17 build, default construction of `std::atomic` does not
initialize the stored value. Three members are read before any store:

- `DxvkRaytracingPipeline::m_isCompiled` (`std::atomic_bool`) — a garbage true
  value makes `getPipelineHandle()` return a null pipeline without compiling;
- `DxvkStateCache::m_workerCompilingRemixShaders` (`std::atomic<uint32_t>`) —
  a garbage non-zero value makes `RtxContext::injectRTX` skip ray tracing;
- `WorkerThreadPool::m_numTasks` (`std::atomic_uint32_t`) — corrupts pending
  task accounting, waits and the destructor assertion.

All three are data-race-free once initialized and make behavior deterministic
on all compilers/allocators.

## Changes

- `src/dxvk/dxvk_raytracing.cpp`: add `: m_isCompiled(false)` to constructor.
- `src/dxvk/dxvk_state_cache.h`: `m_workerCompilingRemixShaders{0}`.
- `src/util/util_threadpool.h`: `m_numTasks{ 0 }`.

## Testing / reproduction

- `tests/test_uninitialized_atomics.cpp`: GCC 14.2 and Clang 19 with `-std=c++17`
  reproduce non-zero values from `0xCD`-poisoned storage; C++20 is a control.
- `tests/test_threadpool_num_tasks.cpp` (in-tree header): reports
  `numTasksApprox()=3452816845` before the fix.
- After patches, repeat with `EXPECT_FIXED=1 docs/upstream-contributions/tests/run_tests.sh`.

## Compatibility

C++17, MSVC/GCC/Clang safe. No ABI or API changes.
