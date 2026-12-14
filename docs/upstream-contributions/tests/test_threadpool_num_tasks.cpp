// Minimal reproduction for WorkerThreadPool::m_numTasks (src/util/util_threadpool.h:502).
// m_numTasks is a std::atomic_uint32_t with no initializer and the constructor does
// not store to it. Under C++17, placement-new into poisoned storage leaves a
// non-zero "pending task" count on a brand-new idle pool.
//
// Build (no NDEBUG): g++ -std=c++17 -I sources/dxvk-remix/src ... (see run_tests.sh)
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>
#include "util/util_string.h"
#include "util/util_threadpool.h"

// Tests only need the pool bookkeeping, not environment/logger initialization.
namespace dxvk::env { void setThreadName(const std::string&) {} }

int main() {
  using Pool = dxvk::WorkerThreadPool<8, false, false>;
  alignas(alignof(Pool)) unsigned char storage[sizeof(Pool)];
  std::memset(storage, 0xCD, sizeof(storage));
  Pool* pool = new (storage) Pool(1, "audit");
  const uint32_t tasks = pool->numTasksApprox();
  std::printf("fresh idle WorkerThreadPool<8,false,false>::numTasksApprox()=%u (expected 0)\n", tasks);
  // Destructor will also assert(m_numTasks == 0) in non-NDEBUG builds.
  pool->~Pool();
  return tasks == 0 ? 0 : 1;
}
