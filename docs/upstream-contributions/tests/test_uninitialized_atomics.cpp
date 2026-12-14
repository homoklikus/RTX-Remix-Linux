// Minimal reproduction for DxvkRaytracingPipeline::m_isCompiled and
// DxvkStateCache::m_workerCompilingRemixShaders (dxvk-remix, upstream a64c875 / main 99ef323).
//
// Both fields are std::atomic<...> members with no in-class initializer and no
// constructor initialization. With C++17 (meson.build: cpp_std=c++17) the default
// constructor of std::atomic leaves the object uninitialized.
//
// This test models the exact lifetime: placement-new into storage filled with 0xCD
// (the pattern MSVC debug heap uses) and reads the member before any store.
// Build: g++ -std=c++17 test_uninitialized_atomics.cpp -o /tmp/test && /tmp/test
//        clang++ -std=c++17 ...

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>

struct RaytracingPipelineModel {
  std::atomic_bool m_isCompiled; // dxvk_raytracing.h:187
  unsigned char *m_pipeline;      // default VK_NULL_HANDLE in DxvkRaytracingPipeline

  explicit RaytracingPipelineModel(unsigned char *pipeline) : m_pipeline(pipeline) {}

  unsigned char *getPipelineHandle() {
    if (m_isCompiled.load()) {
      return m_pipeline; // returns VK_NULL_HANDLE if the poisoned flag was non-zero
    }
    m_pipeline = reinterpret_cast<unsigned char *>(1); // simulate compilePipeline()
    return m_pipeline;
  }
};

struct StateCacheModel {
  std::atomic<uint32_t> m_workerCompilingRemixShaders; // dxvk_state_cache.h:188

  uint32_t remixShaderCompilationCount() const {
    return m_workerCompilingRemixShaders.load();
  }
};

int main() {
  alignas(16) unsigned char raytracingStorage[sizeof(RaytracingPipelineModel)];
  std::memset(raytracingStorage, 0xCD, sizeof(raytracingStorage));

  alignas(16) unsigned char cacheStorage[sizeof(StateCacheModel)];
  std::memset(cacheStorage, 0xCD, sizeof(cacheStorage));

  auto *pipeline = new (raytracingStorage) RaytracingPipelineModel(nullptr);
  auto *cache = new (cacheStorage) StateCacheModel;

  const int compiled = pipeline->m_isCompiled.load() ? 1 : 0;
  const uint32_t pending = cache->remixShaderCompilationCount();

  std::printf("C++%ld atomic_bool(0xCD storage)=%d, atomic<uint32_t>(0xCD storage)=%u\n",
              static_cast<long>(__cplusplus / 100), compiled, pending);
  std::printf("pipeline fast path returns null without compiling=%s\n",
              compiled && pipeline->getPipelineHandle() == nullptr ? "yes" : "no");
  return (compiled != 0 || pending != 0) ? 1 : 0;
}
