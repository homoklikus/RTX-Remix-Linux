# Uninitialized `WorkerThreadPool::m_numTasks` corrupts task accounting and assertions

**Status:** draft, not published  
**Component:** `src/util/util_threadpool.h:502`  
**Affected:** baseline `a64c875` and main `99ef323`; release tags `remix-1.0.0` through `remix-1.6.1`  
**Confidence:** high

## Summary

`WorkerThreadPool` stores its pending-task count in:

```cpp
alignas(CACHE_LINE_SIZE) std::atomic_uint32_t m_numTasks;
```

The constructor (`util_threadpool.h:296-317`) never initializes it and the
member has no in-class initializer. Under C++17 its initial value is
indeterminate. `numTasksApprox()`, `isFullApprox()`, the worker low-latency wait
predicate (`m_numTasks > 0`), `--m_numTasks` and the destructor assertion
`assert(m_numTasks == 0)` all consume the garbage value.

Consequences include workers spinning/blocking on a count that never matches
queued tasks, underflow when decrementing from garbage, and assertion failures
in debug builds. This is the same pattern as findings A and B in the audit
report.

## Reproduction

`tests/test_threadpool_num_tasks.cpp` placement-news
`WorkerThreadPool<8,false,false>` in `0xCD`-poisoned storage using the in-tree
header (built with `-DNDEBUG` to focus on the observed count):

```bash
docs/upstream-contributions/tests/run_tests.sh
# fresh idle WorkerThreadPool<8,false,false>::numTasksApprox()=3452816845 (expected 0)
# test exits 1 on unpatched upstream header
```

## Port status

Applied in the Linux port commit `30c646d`; `EXPECT_FIXED=1
docs/upstream-contributions/tests/run_tests.sh` now passes the in-tree
`WorkerThreadPool::m_numTasks` test (rc=0).

## Proposed fix

`patches/0009-util-threadpool-initialize-m_numTasks.patch` initializes the
member as `std::atomic_uint32_t m_numTasks{ 0 };`. Windows-safe C++17.

## Milestone-1 verification (2026-12-14)

Milestone-1: applied locally in `30c646d`; in-tree test passes with `EXPECT_FIXED=1` (`numTasksApprox()=0`) and lifecycle tests pass. MSVC/Windows not executed. Status: awaiting independent review.
