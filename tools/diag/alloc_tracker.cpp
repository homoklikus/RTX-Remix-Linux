// Minimal live-allocation tracker (LD_PRELOAD) for the lifecycle memory investigation (stage 5).
// heaptrack and Valgrind are not installed on the test machine and the system is not changed.
//
// Interposes malloc/calloc/realloc/free/memalign/posix_memalign/aligned_alloc. Every allocation
// whose size passes the sampling rule is recorded with an 12-frame call stack (libgcc unwinder);
// free/realloc remove it. On SIGUSR2, or when the program calls alloc_tracker_dump(tag) (found with
// dlsym), it writes the call stacks with the most live bytes to $ALLOC_TRACKER_DIR/<tag>.txt.
//   ALLOC_TRACKER_DIR       output directory (required to enable the tracker)
//   ALLOC_TRACKER_SAMPLE    record 1 of N allocations smaller than 64 KiB (default 1 = all);
//                           larger allocations are always recorded. Live bytes are scaled back.
// Build: g++ -O2 -g -fPIC -shared -o alloc_tracker.so alloc_tracker.cpp -ldl -lpthread
#include <dlfcn.h>
#include <execinfo.h>
#include <pthread.h>
#include <signal.h>
#include <unwind.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>
#include <algorithm>
#include <cerrno>

extern "C" {
void* __libc_malloc(size_t);
void* __libc_calloc(size_t, size_t);
void* __libc_realloc(void*, size_t);
void __libc_free(void*);
void* __libc_memalign(size_t, size_t);
}

#ifndef ALLOC_TRACKER_FRAMES
#define ALLOC_TRACKER_FRAMES 12
#endif

namespace {

constexpr int kFrames = ALLOC_TRACKER_FRAMES;  // build with -DALLOC_TRACKER_FRAMES=N (default 12)
constexpr size_t kTable = 1u << 22;          // open-addressing table of live sampled blocks
constexpr size_t kStacks = 1u << 16;         // distinct call stacks

struct Block { uintptr_t ptr; uint32_t size; uint32_t stack; };
struct Stack { uint64_t hash; void* frames[kFrames]; std::atomic<int64_t> liveBytes; std::atomic<int64_t> liveCount; std::atomic<int64_t> totalAllocs; };

Block* g_blocks = nullptr;
Stack* g_stacks = nullptr;
std::atomic<bool> g_enabled{false};
pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
thread_local int t_inside = 0;
uint32_t g_sample = 1;
std::atomic<uint64_t> g_counter{0};
char g_dir[1024] = {0};

struct UnwindState { void** frames; int count; int skip; };

_Unwind_Reason_Code unwindCb(struct _Unwind_Context* ctx, void* arg) {
  auto* st = static_cast<UnwindState*>(arg);
  if (st->skip > 0) { --st->skip; return _URC_NO_REASON; }
  if (st->count >= kFrames) return _URC_END_OF_STACK;
  st->frames[st->count++] = reinterpret_cast<void*>(_Unwind_GetIP(ctx));
  return _URC_NO_REASON;
}

uint32_t internStack() {
  void* frames[kFrames] = {};
  UnwindState st{frames, 0, 3};
  _Unwind_Backtrace(unwindCb, &st);
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < kFrames; ++i) { h ^= reinterpret_cast<uintptr_t>(frames[i]); h *= 1099511628211ull; }
  size_t idx = h & (kStacks - 1);
  for (size_t n = 0; n < kStacks; ++n, idx = (idx + 1) & (kStacks - 1)) {
    if (g_stacks[idx].hash == h) return static_cast<uint32_t>(idx);
    if (g_stacks[idx].hash == 0) {
      g_stacks[idx].hash = h;
      std::memcpy(g_stacks[idx].frames, frames, sizeof(frames));
      return static_cast<uint32_t>(idx);
    }
  }
  return 0;
}

bool sampled(size_t size) {
  if (g_sample <= 1 || size >= 65536) return true;
  return (g_counter.fetch_add(1, std::memory_order_relaxed) % g_sample) == 0;
}

void recordAlloc(void* p, size_t size) {
  if (!p || !g_enabled.load(std::memory_order_relaxed) || t_inside || !sampled(size)) return;
  ++t_inside;
  pthread_mutex_lock(&g_lock);
  const uint32_t s = internStack();
  const int64_t weight = (g_sample > 1 && size < 65536) ? static_cast<int64_t>(size) * g_sample : static_cast<int64_t>(size);
  size_t idx = (reinterpret_cast<uintptr_t>(p) >> 4) & (kTable - 1);
  for (size_t n = 0; n < kTable; ++n, idx = (idx + 1) & (kTable - 1)) {
    if (g_blocks[idx].ptr == 0 || g_blocks[idx].ptr == 1) {
      g_blocks[idx] = Block{reinterpret_cast<uintptr_t>(p), static_cast<uint32_t>(std::min<int64_t>(weight, UINT32_MAX)), s};
      g_stacks[s].liveBytes += weight;
      g_stacks[s].liveCount += 1;
      g_stacks[s].totalAllocs += 1;
      break;
    }
  }
  pthread_mutex_unlock(&g_lock);
  --t_inside;
}

void recordFree(void* p) {
  if (!p || !g_enabled.load(std::memory_order_relaxed) || t_inside) return;
  ++t_inside;
  pthread_mutex_lock(&g_lock);
  size_t idx = (reinterpret_cast<uintptr_t>(p) >> 4) & (kTable - 1);
  for (size_t n = 0; n < kTable; ++n, idx = (idx + 1) & (kTable - 1)) {
    if (g_blocks[idx].ptr == 0) break;
    if (g_blocks[idx].ptr == reinterpret_cast<uintptr_t>(p)) {
      g_stacks[g_blocks[idx].stack].liveBytes -= g_blocks[idx].size;
      g_stacks[g_blocks[idx].stack].liveCount -= 1;
      g_blocks[idx].ptr = 1;  // tombstone
      break;
    }
  }
  pthread_mutex_unlock(&g_lock);
  --t_inside;
}

void dumpTo(const char* tag) {
  if (!g_enabled.load()) return;
  ++t_inside;
  char path[1200];
  std::snprintf(path, sizeof(path), "%s/%s.txt", g_dir, tag);
  FILE* f = std::fopen(path, "w");
  if (!f) { --t_inside; return; }
  pthread_mutex_lock(&g_lock);
  // top 60 stacks by live bytes
  static uint32_t order[kStacks];
  size_t n = 0;
  for (size_t i = 0; i < kStacks; ++i) if (g_stacks[i].hash && g_stacks[i].liveBytes.load() > 0) order[n++] = static_cast<uint32_t>(i);
  std::sort(order, order + n, [](uint32_t a, uint32_t b) { return g_stacks[a].liveBytes.load() > g_stacks[b].liveBytes.load(); });
  int64_t total = 0;
  for (size_t i = 0; i < n; ++i) total += g_stacks[order[i]].liveBytes.load();
  std::fprintf(f, "TOTAL_LIVE_BYTES %lld STACKS %zu SAMPLE %u\n", static_cast<long long>(total), n, g_sample);
  // ALLOC_TRACKER_MAX_STACKS: how many stacks to write (default 60, largest live bytes first)
  const char* maxEnv = std::getenv("ALLOC_TRACKER_MAX_STACKS");
  const size_t maxStacks = maxEnv ? size_t(std::strtoul(maxEnv, nullptr, 10)) : 60;
  for (size_t i = 0; i < n && i < maxStacks; ++i) {
    Stack& s = g_stacks[order[i]];
    std::fprintf(f, "STACK id=%u live_bytes=%lld live_count=%lld total_allocs=%lld\n", order[i],
                 static_cast<long long>(s.liveBytes.load()), static_cast<long long>(s.liveCount.load()),
                 static_cast<long long>(s.totalAllocs.load()));
    for (int k = 0; k < kFrames && s.frames[k]; ++k) {
      Dl_info info{};
      if (dladdr(s.frames[k], &info) && info.dli_fname) {
        std::fprintf(f, "  %s+0x%lx %s\n", info.dli_fname,
                     static_cast<unsigned long>(reinterpret_cast<uintptr_t>(s.frames[k]) - reinterpret_cast<uintptr_t>(info.dli_fbase)),
                     info.dli_sname ? info.dli_sname : "?");
      } else {
        std::fprintf(f, "  %p\n", s.frames[k]);
      }
    }
  }
  pthread_mutex_unlock(&g_lock);
  std::fclose(f);
  --t_inside;
}

void onSignal(int) {
  static int n = 0;
  char tag[32];
  std::snprintf(tag, sizeof(tag), "signal-%d", n++);
  dumpTo(tag);
}

__attribute__((constructor)) void init() {
  const char* dir = std::getenv("ALLOC_TRACKER_DIR");
  if (!dir || !*dir) return;
  std::snprintf(g_dir, sizeof(g_dir), "%s", dir);
  if (const char* s = std::getenv("ALLOC_TRACKER_SAMPLE")) g_sample = static_cast<uint32_t>(std::max(1, std::atoi(s)));
  ++t_inside;
  g_blocks = static_cast<Block*>(__libc_calloc(kTable, sizeof(Block)));
  g_stacks = static_cast<Stack*>(__libc_calloc(kStacks, sizeof(Stack)));
  void* warm[4]; backtrace(warm, 4);  // loads libgcc_s before the first tracked allocation
  signal(SIGUSR2, onSignal);
  --t_inside;
  g_enabled = (g_blocks && g_stacks);
}

}  // namespace

extern "C" {
void alloc_tracker_dump(const char* tag) { dumpTo(tag); }

void* malloc(size_t n) { void* p = __libc_malloc(n); recordAlloc(p, n); return p; }
void* calloc(size_t a, size_t b) { void* p = __libc_calloc(a, b); recordAlloc(p, a * b); return p; }
void* realloc(void* old, size_t n) {
  recordFree(old);
  void* p = __libc_realloc(old, n);
  if (p) recordAlloc(p, n); else if (n && old) recordAlloc(old, n);
  return p;
}
void free(void* p) { recordFree(p); __libc_free(p); }
void* memalign(size_t a, size_t n) { void* p = __libc_memalign(a, n); recordAlloc(p, n); return p; }
void* aligned_alloc(size_t a, size_t n) { void* p = __libc_memalign(a, n); recordAlloc(p, n); return p; }
int posix_memalign(void** out, size_t a, size_t n) {
  void* p = __libc_memalign(a, n);
  if (!p) return ENOMEM;
  recordAlloc(p, n); *out = p; return 0;
}
}
