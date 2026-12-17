// Minimal reproducer for the loader crash seen once in runtime_lifecycle_tests
// (16 Dec 2026, 22:46): at exit ld.so called libNRD.so's .fini_array entry
// unrelocated (rip = 0x3760, the file value of that entry).
//
// It repeats what the runtime does with NRD, without Vulkan or the runtime:
//   per "device": K handles of dlopen(libNRD.so) (one per NRDContext), each
//   CreateInstance + DestroyInstance, then K dlclose; optionally from several
//   threads at once and with a thread that is still alive in the library.
// Variants select the order of the operations; every variant ends with exit()
// so that ld.so runs the finalizers like at the end of the lifecycle test.
//
// Build: g++ -O1 -g -std=c++17 nrd_dlopen_cycles.cpp -I<nrd>/Include -ldl -lpthread
// Usage: nrd_dlopen_cycles <libNRD.so> <cycles> <handles> [--threads T] [--leak-last]
//                          [--dlclose-twice] [--exit-in-thread]
#include <dlfcn.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "NRD.h"

using PfnCreate = nrd::Result (*)(const nrd::InstanceCreationDesc&, nrd::Instance*&);
using PfnDestroy = void (*)(nrd::Instance&);

static int oneDevice(const char* path, int handles, bool leakLast, bool closeTwice) {
  std::vector<void*> libs;
  for (int h = 0; h < handles; ++h) {
    void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { std::fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
    libs.push_back(lib);
    auto create = reinterpret_cast<PfnCreate>(dlsym(lib, "CreateInstance"));
    auto destroy = reinterpret_cast<PfnDestroy>(dlsym(lib, "DestroyInstance"));
    if (!create || !destroy) { std::fprintf(stderr, "missing entry points\n"); return 1; }
    nrd::DenoiserDesc d = {};
    d.identifier = nrd::Identifier(h);
    d.denoiser = nrd::Denoiser::REBLUR_DIFFUSE_SPECULAR;
    nrd::InstanceCreationDesc desc = {};
    desc.denoisers = &d;
    desc.denoisersNum = 1;
    nrd::Instance* inst = nullptr;
    if (create(desc, inst) != nrd::Result::SUCCESS || !inst) { std::fprintf(stderr, "CreateInstance failed\n"); return 1; }
    destroy(*inst);
  }
  for (size_t i = 0; i < libs.size(); ++i) {
    if (leakLast && i + 1 == libs.size()) break;
    dlclose(libs[i]);
    if (closeTwice && i == 0) dlclose(libs[i]);   // deliberately unbalanced (diagnostic variant)
  }
  return 0;
}

int main(int argc, char** argv) {
  if (argc < 4) { std::fprintf(stderr, "usage: %s <libNRD.so> <cycles> <handles> [opts]\n", argv[0]); return 2; }
  const char* path = argv[1];
  const int cycles = std::atoi(argv[2]);
  const int handles = std::atoi(argv[3]);
  int threads = 1; bool leakLast = false, closeTwice = false, exitInThread = false;
  for (int i = 4; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--threads") && i + 1 < argc) threads = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--leak-last")) leakLast = true;
    else if (!std::strcmp(argv[i], "--dlclose-twice")) closeTwice = true;
    else if (!std::strcmp(argv[i], "--exit-in-thread")) exitInThread = true;
  }
  std::atomic<int> failures { 0 };
  for (int c = 0; c < cycles; ++c) {
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
      pool.emplace_back([&] { if (oneDevice(path, handles, leakLast, closeTwice)) ++failures; });
    for (auto& t : pool) t.join();
  }
  std::printf("cycles=%d handles=%d threads=%d failures=%d\n", cycles, handles, threads, failures.load());
  std::fflush(stdout);
  if (exitInThread) {
    std::thread([] { std::exit(0); }).join();
  }
  return failures.load() ? 1 : 0;
}
