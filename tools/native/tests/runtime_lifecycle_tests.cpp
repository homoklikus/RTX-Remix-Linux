// Native RTX Remix Runtime lifecycle tests (Linux host, no D3D9).
//
// Uruchamiane przez tools/native/run_runtime_lifecycle_tests.sh w osobnych
// procesach dla kazdego scenariusza, z wlasnym katalogiem roboczym/logiem.
//
// Scenariusze:
//   cycles             - wielokrotne tworzenie/init/zamykanie/niszczenie
//                        (domyslnie 100 cykli + 1 warmup); sprawdza FD, RSS,
//                        wielokrotne wywolanie shutdown i ponowne uzycie adresu.
//   concurrent-shutdown - rownolegle wywolania shutdown na tym samym urzadzeniu,
//                        ponowne wywolanie po zakonczeniu watkow, kolejne
//                        urzadzenie po zniszczeniu poprzedniego.
//   active-workers     - zamykanie podczas aktywnych watkow prewarming/assetow
//                        oraz zaalokowanego RtxContext/zasobow GPU.
//
// Test nie wywoluje metod na zniszczonych obiektach: po shutdownNativeRuntime
// jedynie zwalnia Rc/uchwyty (destruktory), nigdy nie uzywa DxvkDevice.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cctype>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <dlfcn.h>
#include <malloc.h>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "dxvk_adapter.h"
#include "dxvk_device.h"
#include "dxvk_instance.h"
#include "dxvk_native_runtime.h"
#include "rtx_render/rtx_context.h"
#include "util/log/log.h"

namespace {

struct DeviceBundle {
  dxvk::Rc<dxvk::DxvkInstance> instance;
  dxvk::Rc<dxvk::DxvkAdapter> adapter;
  dxvk::Rc<dxvk::DxvkDevice> device;
  dxvk::Rc<dxvk::RtxContext> context;
};

int countOpenFds() {
  DIR* dir = opendir("/proc/self/fd");
  if (dir == nullptr) {
    return -1;
  }
  const int selfFd = dirfd(dir);
  int count = 0;
  while (dirent* entry = readdir(dir)) {
    if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0) {
      continue;
    }
    const int fd = std::atoi(entry->d_name);
    if (fd == selfFd) {
      continue;
    }
    ++count;
  }
  closedir(dir);
  return count;
}

long readVmRssKb() {
  std::ifstream status("/proc/self/status");
  std::string key;
  while (status >> key) {
    if (key == "VmRSS:") {
      long value = 0;
      status >> value;
      return value;
    }
  }
  return -1;
}

// LIFECYCLE_MEMORY_DETAIL=1: besides VmRSS, every sample prints where the resident memory is
// (/proc/self/smaps summed per mapping class), what glibc malloc holds (mallinfo2: in use, free
// inside the arenas, mmap-ed blocks) and the number of mappings. LIFECYCLE_MALLOC_TRIM=1 also calls
// malloc_trim(0) and prints VmRSS after it, which separates freed-but-retained heap
// (fragmentation, arena caching) from memory that is still allocated.
bool envFlag(const char* name) {
  const char* v = std::getenv(name);
  return v != nullptr && std::strcmp(v, "1") == 0;
}

std::string mappingClass(const std::string& path) {
  if (path.empty()) return "anon";
  if (path == "[heap]") return "heap";
  if (path.rfind("[stack", 0) == 0) return "stack";
  if (path.rfind("[", 0) == 0) return "special";
  if (path.rfind("/dev/nvidia", 0) == 0) return "dev_nvidia";
  if (path.rfind("/dev/dri", 0) == 0) return "dev_dri";
  if (path.rfind("/memfd:", 0) == 0) return "memfd";
  if (path.find("libnvidia") != std::string::npos || path.find("libcuda") != std::string::npos ||
      path.find("libnvoptix") != std::string::npos) return "lib_nvidia";
  if (path.find(".so") != std::string::npos) return "lib_other";
  if (path.find("(deleted)") != std::string::npos) return "deleted_file";
  return "file";
}

void logMemoryDetail(const char* tag, int cycle) {
  std::ifstream smaps("/proc/self/smaps");
  std::map<std::string, long> rssByClass, privDirtyByClass;
  std::string line, cls;
  long mappings = 0;
  while (std::getline(smaps, line)) {
    // A mapping header line starts with an address range "start-end perms ...".
    const size_t dash = line.find('-');
    if (dash != std::string::npos && dash > 0 && dash < 17 && std::isxdigit(static_cast<unsigned char>(line[0])) &&
        line.find(':') > dash + 1) {
      std::istringstream h(line);
      std::string range, perms, offset, dev, inode, path;
      h >> range >> perms >> offset >> dev >> inode;
      std::getline(h, path);
      const size_t first = path.find_first_not_of(' ');
      path = first == std::string::npos ? std::string() : path.substr(first);
      cls = mappingClass(path);
      ++mappings;
      continue;
    }
    long kb = 0;
    if (std::sscanf(line.c_str(), "Rss: %ld kB", &kb) == 1) rssByClass[cls] += kb;
    else if (std::sscanf(line.c_str(), "Private_Dirty: %ld kB", &kb) == 1) privDirtyByClass[cls] += kb;
  }
  const struct mallinfo2 mi = mallinfo2();
  std::printf("MEMORY %s cycle=%d mappings=%ld malloc_arena_kb=%zu malloc_inuse_kb=%zu malloc_free_kb=%zu malloc_mmap_kb=%zu",
              tag, cycle, mappings, mi.arena / 1024, mi.uordblks / 1024, mi.fordblks / 1024, mi.hblkhd / 1024);
  for (const auto& [k, v] : rssByClass) {
    std::printf(" rss_%s_kb=%ld privdirty_%s_kb=%ld", k.c_str(), v, k.c_str(), privDirtyByClass[k]);
  }
  std::printf("\n");
  // With the LD_PRELOAD allocation tracker (tools/diag/alloc_tracker.cpp) loaded, write its
  // live-allocation call stacks for this sample.
  using DumpFn = void (*)(const char*);
  if (auto dump = reinterpret_cast<DumpFn>(dlsym(RTLD_DEFAULT, "alloc_tracker_dump"))) {
    char name[64];
    std::snprintf(name, sizeof(name), "%s-%04d", tag, cycle + 1);
    dump(name);
  }
  if (envFlag("LIFECYCLE_MALLOC_TRIM")) {
    const long before = readVmRssKb();
    malloc_trim(0);
    std::printf("TRIM %s cycle=%d rss_before_kb=%ld rss_after_kb=%ld\n", tag, cycle, before, readVmRssKb());
  }
}

void logResourceSample(const char* tag, int cycle) {
  std::printf("RESOURCE %s cycle=%d rss_kb=%ld fds=%d\n",
              tag, cycle, readVmRssKb(), countOpenFds());
  if (envFlag("LIFECYCLE_MEMORY_DETAIL")) {
    logMemoryDetail(tag, cycle);
  }
  std::fflush(stdout);
}

DeviceBundle createBundle(bool withContext, uint32_t width = 64, uint32_t height = 64) {
  DeviceBundle bundle;
  bundle.instance = new dxvk::DxvkInstance();
  if (bundle.instance->adapterCount() == 0) {
    throw std::runtime_error("no Vulkan adapters");
  }
  bundle.adapter = bundle.instance->enumAdapters(0);
  if (bundle.adapter == nullptr) {
    throw std::runtime_error("enumAdapters(0) returned null");
  }
  const dxvk::DxvkDeviceFeatures features = dxvk::createNativeDeviceFeatures(*bundle.adapter);
  bundle.device = bundle.adapter->createDevice(bundle.instance, features);
  if (bundle.device == nullptr) {
    throw std::runtime_error("createDevice returned null");
  }
  if (withContext) {
    bundle.context = new dxvk::RtxContext(bundle.device);
    bundle.context->beginRecording(bundle.device->createCommandList());
    bundle.context->resetScreenResolution({width, height, 1});
  }
  return bundle;
}

// Releases only; after shutdown no DxvkDevice method is called.
void releaseBundle(DeviceBundle& bundle) {
  bundle.context = dxvk::Rc<dxvk::RtxContext>();
  bundle.device = dxvk::Rc<dxvk::DxvkDevice>();
  bundle.adapter = dxvk::Rc<dxvk::DxvkAdapter>();
  bundle.instance = dxvk::Rc<dxvk::DxvkInstance>();
}

int runCycles(int count, bool withContext, long rssLimitKb) {
  if (count < 1) {
    std::fprintf(stderr, "cycles count must be >= 1\n");
    return 2;
  }

  int failures = 0;

  auto oneCycle = [&](int index, bool warmup) -> std::uintptr_t {
    DeviceBundle bundle;
    try {
      bundle = createBundle(withContext);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "FAIL cycle %d (%s): %s\n", index, warmup ? "warmup" : "run", e.what());
      ++failures;
      return 0;
    }
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(bundle.device.ptr());

    // Powtorzone zamykanie na nadal istniejacym urzadzeniu: drugie wywolanie
    // musi byc bezpieczne i nie moze powtorzyc teardownu.
    dxvk::shutdownNativeRuntime(bundle.device);
    dxvk::shutdownNativeRuntime(bundle.device);

    releaseBundle(bundle);

    if (!warmup) {
      std::printf("CYCLE %d ok device_ptr=0x%lx\n", index, static_cast<unsigned long>(address));
      if (index % 10 == 9 || index + 1 == count) {
        logResourceSample("cycle", index);
      }
    }
    std::fflush(stdout);
    return address;
  };

  std::printf("SCENARIO cycles count=%d warmup=1 context=%d\n", count, withContext ? 1 : 0);
  std::fflush(stdout);

  const std::uintptr_t warmupAddress = oneCycle(-1, true);
  if (failures != 0) {
    return 1;
  }
  (void) warmupAddress;

  const int fdBaseline = countOpenFds();
  const long rssBaselineKb = readVmRssKb();
  logResourceSample("baseline", -1);

  std::unordered_set<std::uintptr_t> addresses;
  long rssPeakKb = rssBaselineKb;

  for (int i = 0; i < count; ++i) {
    const std::uintptr_t address = oneCycle(i, false);
    if (address != 0) {
      addresses.insert(address);
    }
    const long rss = readVmRssKb();
    if (rss > rssPeakKb) {
      rssPeakKb = rss;
    }
    if (failures > 0) {
      break;
    }
  }

  const int fdAfter = countOpenFds();
  const long rssAfterKb = readVmRssKb();
  logResourceSample("final", count - 1);

  const int fdDelta = fdAfter - fdBaseline;
  const long rssGrowthKb = rssAfterKb - rssBaselineKb;
  const int uniqueAddresses = static_cast<int>(addresses.size());
  const int reusedAddresses = count - uniqueAddresses;

  std::printf("SUMMARY cycles=%d rss_baseline_kb=%ld rss_peak_kb=%ld rss_final_kb=%ld rss_growth_kb=%ld fd_baseline=%d fd_final=%d fd_delta=%d unique_device_addresses=%d reused_addresses=%d\n",
              count, rssBaselineKb, rssPeakKb, rssAfterKb, rssGrowthKb,
              fdBaseline, fdAfter, fdDelta, uniqueAddresses, reusedAddresses);
  std::fflush(stdout);

  if (fdDelta != 0) {
    std::fprintf(stderr, "FAIL file descriptor leak: delta=%d\n", fdDelta);
    ++failures;
  }

  // 100 cykli nie powinno zwiekszac resident set trwale o wiecej niz 64 MiB
  // (allocator moze zachowac czesc aren; rzeczywisty wyciek urzadzenia/GPU
  // narastalby liniowo). W trybie sanitizerow RSS jest zdominowany przez
  // shadow memory/quarantine ASan, wiec limit jest jawnie wylaczany przez
  // --rss-limit-kb 0; wycieki pamieci sprawdza wtedy LSan.
  if (rssLimitKb > 0 && rssGrowthKb > rssLimitKb) {
    std::fprintf(stderr, "FAIL RSS growth too high: %ld KiB > %ld KiB\n",
                 rssGrowthKb, rssLimitKb);
    ++failures;
  } else if (rssLimitKb <= 0) {
    std::printf("RSS_LIMIT_DISABLED (sanitizer mode; leak checking by LSan)\n");
  }

  if (failures == 0) {
    std::printf("SCENARIO cycles RESULT OK\n");
    return 0;
  }
  std::printf("SCENARIO cycles RESULT FAIL failures=%d\n", failures);
  return 1;
}

int runConcurrentShutdown() {
  int failures = 0;

  std::printf("SCENARIO concurrent-shutdown\n");
  std::fflush(stdout);

  DeviceBundle first;
  try {
    first = createBundle(false);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL create first device: %s\n", e.what());
    return 1;
  }

  constexpr int kThreads = 8;
  std::atomic<int> ready{0};
  std::atomic<bool> go{false};
  std::vector<std::thread> threads;
  threads.reserve(kThreads);

  for (int i = 0; i < kThreads; ++i) {
    threads.emplace_back([&first, &ready, &go, &failures]() {
      // Rc copy keeps the device alive for the whole concurrent call.
      dxvk::Rc<dxvk::DxvkDevice> device = first.device;
      ready.fetch_add(1, std::memory_order_release);
      while (!go.load(std::memory_order_acquire)) {
        std::this_thread::yield();
      }
      dxvk::shutdownNativeRuntime(device);
    });
  }

  while (ready.load(std::memory_order_acquire) != kThreads) {
    std::this_thread::yield();
  }
  go.store(true, std::memory_order_release);
  for (auto& thread : threads) {
    thread.join();
  }

  // Still alive: call again from the main thread after concurrent callers.
  dxvk::shutdownNativeRuntime(first.device);
  dxvk::shutdownNativeRuntime(first.device);

  const std::uintptr_t firstAddress = reinterpret_cast<std::uintptr_t>(first.device.ptr());
  releaseBundle(first);
  std::printf("CONCURRENT first device shutdown and destroyed ptr=0x%lx\n", static_cast<unsigned long>(firstAddress));
  std::fflush(stdout);

  // Create the next device only after the previous one is destroyed.
  DeviceBundle second;
  try {
    second = createBundle(false);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL create second device: %s\n", e.what());
    return 1;
  }
  const std::uintptr_t secondAddress = reinterpret_cast<std::uintptr_t>(second.device.ptr());
  dxvk::shutdownNativeRuntime(second.device);
  dxvk::shutdownNativeRuntime(second.device);
  releaseBundle(second);
  std::printf("CONCURRENT second device shutdown and destroyed ptr=0x%lx\n", static_cast<unsigned long>(secondAddress));
  std::fflush(stdout);

  if (failures == 0) {
    std::printf("SCENARIO concurrent-shutdown RESULT OK\n");
    return 0;
  }
  std::printf("SCENARIO concurrent-shutdown RESULT FAIL failures=%d\n", failures);
  return 1;
}

int runActiveWorkers(int iterations) {
  if (iterations < 1) {
    std::fprintf(stderr, "iterations must be >= 1\n");
    return 2;
  }

  int failures = 0;
  std::printf("SCENARIO active-workers iterations=%d\n", iterations);
  std::fflush(stdout);

  for (int i = 0; i < iterations; ++i) {
    DeviceBundle bundle;
    try {
      bundle = createBundle(true, 64, 64);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "FAIL active-workers %d create: %s\n", i, e.what());
      ++failures;
      break;
    }

    // Device creation starts shader prewarming/asset loading threads and
    // texture async worker. Give them a short window to be active, then shut
    // down while they are running and while RtxContext/GPU resources exist.
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    dxvk::shutdownNativeRuntime(bundle.device);
    releaseBundle(bundle);

    std::printf("ACTIVE_WORKERS iteration=%d ok\n", i);
    std::fflush(stdout);
  }

  if (failures == 0) {
    std::printf("SCENARIO active-workers RESULT OK\n");
    return 0;
  }
  std::printf("SCENARIO active-workers RESULT FAIL failures=%d\n", failures);
  return 1;
}

} // namespace

int main(int argc, char** argv) {
  std::string scenario = "cycles";
  int count = -1;
  bool withContext = true;
  long rssLimitKb = 64 * 1024;

  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--scenario") == 0 && i + 1 < argc) {
      scenario = argv[++i];
    } else if (std::strcmp(argv[i], "--cycles") == 0 && i + 1 < argc) {
      count = std::atoi(argv[++i]);
    } else if (std::strcmp(argv[i], "--no-context") == 0) {
      withContext = false;
    } else if (std::strcmp(argv[i], "--with-context") == 0) {
      withContext = true;
    } else if (std::strcmp(argv[i], "--rss-limit-kb") == 0 && i + 1 < argc) {
      rssLimitKb = std::atol(argv[++i]);
    } else {
      std::fprintf(stderr, "Unknown argument: %s\n", argv[i]);
      return 2;
    }
  }

  dxvk::Logger::initRtxLog();

  try {
    if (scenario == "cycles") {
      if (count < 0) {
        count = 100;
      }
      return runCycles(count, withContext, rssLimitKb);
    }
    if (scenario == "concurrent-shutdown") {
      return runConcurrentShutdown();
    }
    if (scenario == "active-workers") {
      if (count < 0) {
        count = 5;
      }
      return runActiveWorkers(count);
    }
    std::fprintf(stderr, "Unknown scenario: %s\n", scenario.c_str());
    return 2;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "FATAL exception: %s\n", e.what());
    return 1;
  } catch (...) {
    std::fprintf(stderr, "FATAL unknown exception\n");
    return 1;
  }
}
