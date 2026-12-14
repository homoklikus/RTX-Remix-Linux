// Minimal reproduction for AssetDataManager/FileWatch static destruction order.
// Models upstream:
//   - AssetDataManager is first constructed from SceneManager/AssetReplacer/ModManager.
//   - FileWatch is constructed afterwards (setSearchPaths or RtxTextureManager ctor).
//   - At process exit, file-scope/function-local statics are destroyed in reverse
//     order: FileWatch first, AssetDataManager second.
//   - AssetDataManager::~AssetDataManager calls FileWatch::get().removeAllWatchDirs(),
//     which locks the destroyed FileWatch mutex.
//
// Compile without FIX_ORDER to reproduce the failure, and with -DFIX_ORDER for the fix:
//   g++ -std=c++17 test_singleton_destruction_order.cpp -pthread -o /tmp/repro && timeout 3 /tmp/repro
//   g++ -std=c++17 -DFIX_ORDER test_singleton_destruction_order.cpp -pthread -o /tmp/fixed && /tmp/fixed

#include <cstdio>
#include <cstdlib>
#include <mutex>

template<typename T>
class Singleton {
public:
  static T& get() {
    static T* g_ptr;
    if (g_ptr != nullptr) {
      return *g_ptr;
    }
    static T g_instance;
    g_ptr = &g_instance;
    return *g_ptr;
  }
};

class FileWatch : public Singleton<FileWatch> {
public:
  FileWatch() { std::printf("FileWatch constructed\n"); }
  ~FileWatch() {
    std::printf("FileWatch destructed\n");
    m_alive = false;
    std::lock_guard<std::mutex> lock(m_mutex);
  }
  void removeAllWatchDirs() {
    std::printf("FileWatch::removeAllWatchDirs alive=%d\n", int(m_alive));
    if (!m_alive) {
      std::fprintf(stderr, "USE-AFTER-DESTRUCTION: FileWatch::removeAllWatchDirs on destroyed FileWatch\n");
      std::abort(); // upstream bug: locks destroyed std::mutex -> UB/hang
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    std::printf("FileWatch::removeAllWatchDirs done\n");
  }
  void installDir(const char*) {}
private:
  bool m_alive = true;
  std::mutex m_mutex;
};

class AssetDataManager : public Singleton<AssetDataManager> {
public:
  AssetDataManager() {
#ifdef FIX_ORDER
    // Upstream fix: construct FileWatch before AssetDataManager so FileWatch is
    // destroyed after it, regardless of static destruction order.
    (void) FileWatch::get();
#endif
    std::printf("AssetDataManager constructed\n");
  }
  ~AssetDataManager() {
    std::printf("AssetDataManager destructor -> FileWatch::get()\n");
    FileWatch::get().removeAllWatchDirs();
    std::printf("AssetDataManager destructor done\n");
  }
  void setSearchPaths() {
    // First FileWatch use after AssetDataManager construction (when FIX_ORDER is off).
    FileWatch::get().installDir("mods");
  }
};

int main() {
  AssetDataManager::get().setSearchPaths();
  std::printf("main returning (statics now destroyed in reverse order)\n");
  return 0;
}
