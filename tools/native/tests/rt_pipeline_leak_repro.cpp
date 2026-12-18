/*
* rt_pipeline_leak_repro: renderer-independent reproducer for the host memory retained per device
* lifecycle (RTX Remix Linux port, stage 6). Plain Vulkan, no DXVK, no Remix code.
*
* It recreates exactly the ray tracing pipelines recorded from the RTX Remix runtime (recipe made by
* tools/diag/gfxr_rt_recipe.py from a GFXReconstruct capture: descriptor set layouts, pipeline
* layouts, SPIR-V modules, stages and groups) and, per cycle,
*   creates a VkDevice (unless --keep-device), the layouts and modules, compiles every recorded ray
*   tracing pipeline (--repeat times, on --threads threads, optionally through one shared
*   VkPipelineCache or deferred host operations), destroys everything and the device,
* and prints the process's heap in use (mallinfo2: uordblks + hblkhd) and resident memory.
* Nothing is rendered; no invalid usage is intended (run with VK_LAYER_KHRONOS_validation).
* Usage: rt_pipeline_leak_repro --recipe <dir> [--cycles N] [--threads T] [--repeat R]
*                                [--keep-device] [--cache] [--deferred]
* With tools/diag/alloc_tracker.so preloaded, REPRO_DUMP_CYCLES=20,60 writes the tracker's live
* allocation stacks after those cycles (tags cycle-20, cycle-60).
*/
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <malloc.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

template <class T> T vks(VkStructureType type) {
  T t {};
  t.sType = type;
  return t;
}

[[noreturn]] void die(const char* what, VkResult r) {
  std::fprintf(stderr, "FAIL %s: VkResult %d\n", what, int(r));
  std::exit(2);
}
#define VK_CHECK(expr) do { VkResult r__ = (expr); if (r__ != VK_SUCCESS && r__ != VK_OPERATION_NOT_DEFERRED_KHR) die(#expr, r__); } while (0)

struct Binding { uint32_t binding, type, count, stages, flags, immutable; };
struct Dsl { uint32_t flags; std::vector<Binding> bindings; };
struct Pl { std::vector<uint64_t> sets; std::vector<VkPushConstantRange> ranges; };
struct Stage { uint32_t stage; uint64_t module; std::string name; };
struct Group { uint32_t type, general, chit, ahit, isect; };
struct Pipe { uint32_t flags; uint64_t layout; uint32_t recursion; std::vector<Stage> stages; std::vector<Group> groups; };
struct Recipe {
  std::map<uint64_t, Dsl> dsl;
  std::map<uint64_t, Pl> pl;
  std::map<uint64_t, std::vector<uint32_t>> mods;
  std::vector<Pipe> pipes;
};

Recipe loadRecipe(const std::string& dir) {
  Recipe r;
  std::ifstream in(dir + "/recipe.txt");
  if (!in) { std::fprintf(stderr, "no recipe in %s\n", dir.c_str()); std::exit(2); }
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream s(line);
    std::string kind; s >> kind;
    if (kind == "DSL") {
      uint64_t id; Dsl d; uint32_t n; s >> id >> d.flags >> n;
      for (uint32_t i = 0; i < n; ++i) { Binding b; s >> b.binding >> b.type >> b.count >> b.stages >> b.flags >> b.immutable; d.bindings.push_back(b); }
      r.dsl[id] = d;
    } else if (kind == "PL") {
      uint64_t id; Pl p; uint32_t n; s >> id >> n;
      for (uint32_t i = 0; i < n; ++i) { uint64_t x; s >> x; p.sets.push_back(x); }
      s >> n;
      for (uint32_t i = 0; i < n; ++i) { VkPushConstantRange rg; s >> rg.stageFlags >> rg.offset >> rg.size; p.ranges.push_back(rg); }
      r.pl[id] = p;
    } else if (kind == "MOD") {
      uint64_t id; std::string file; s >> id >> file;
      std::ifstream f(dir + "/" + file, std::ios::binary);
      std::vector<char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      std::vector<uint32_t> code(bytes.size() / 4);
      std::memcpy(code.data(), bytes.data(), code.size() * 4);
      r.mods[id] = std::move(code);
    } else if (kind == "PIPE") {
      Pipe p; uint32_t n; s >> p.flags >> p.layout >> p.recursion >> n;
      for (uint32_t i = 0; i < n; ++i) { Stage st; s >> st.stage >> st.module >> st.name; p.stages.push_back(st); }
      s >> n;
      for (uint32_t i = 0; i < n; ++i) { Group g; s >> g.type >> g.general >> g.chit >> g.ahit >> g.isect; p.groups.push_back(g); }
      r.pipes.push_back(p);
    }
  }
  return r;
}

long rssKb() {
  std::ifstream f("/proc/self/status");
  std::string k; long v = 0;
  while (f >> k) { if (k == "VmRSS:") { f >> v; break; } }
  return v;
}
long inUseKb() {
  struct mallinfo2 m = mallinfo2();
  return long((m.uordblks + m.hblkhd) / 1024);
}

struct Options { std::string recipe; int cycles = 50; int threads = 4; int repeat = 1; bool keepDevice = false; bool cache = false; bool deferred = false; };

struct Gpu {
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice phys = VK_NULL_HANDLE;
  uint32_t family = 0;
  std::vector<const char*> exts;
  PFN_vkCreateRayTracingPipelinesKHR createRt = nullptr;
  PFN_vkCreateDeferredOperationKHR createDeferred = nullptr;
  PFN_vkDeferredOperationJoinKHR joinDeferred = nullptr;
  PFN_vkGetDeferredOperationResultKHR resultDeferred = nullptr;
  PFN_vkDestroyDeferredOperationKHR destroyDeferred = nullptr;
};

// Feature structures: everything the device supports is enabled (the Remix device enables these
// groups too); queried and passed unchanged to vkCreateDevice.
struct Features {
  VkPhysicalDeviceFeatures2 core = vks<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
  VkPhysicalDeviceVulkan11Features v11 = vks<VkPhysicalDeviceVulkan11Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
  VkPhysicalDeviceVulkan12Features v12 = vks<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
  VkPhysicalDeviceVulkan13Features v13 = vks<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
  VkPhysicalDeviceAccelerationStructureFeaturesKHR as = vks<VkPhysicalDeviceAccelerationStructureFeaturesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR);
  VkPhysicalDeviceRayTracingPipelineFeaturesKHR rt = vks<VkPhysicalDeviceRayTracingPipelineFeaturesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR);
  VkPhysicalDeviceRayQueryFeaturesKHR rq = vks<VkPhysicalDeviceRayQueryFeaturesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR);
  VkPhysicalDeviceOpacityMicromapFeaturesEXT omm = vks<VkPhysicalDeviceOpacityMicromapFeaturesEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT);
  VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV ser = vks<VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_NV);
  VkPhysicalDeviceShaderAtomicFloatFeaturesEXT af = vks<VkPhysicalDeviceShaderAtomicFloatFeaturesEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT);
  // Only structures of enabled extensions are chained (VkDeviceCreateInfo valid usage); the
  // extensions the recorded pipelines need are checked in createInstance().
  void chain(const std::vector<const char*>& exts) {
    auto has = [&](const char* n) { for (auto e : exts) if (!std::strcmp(e, n)) return true; return false; };
    void** tail = &core.pNext;
    auto link = [&](auto& st) { *tail = &st; tail = &st.pNext; };
    link(v11); link(v12); link(v13); link(as); link(rt); link(rq);
    if (has(VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME)) link(omm);
    if (has(VK_NV_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME)) link(ser);
    if (has(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME)) link(af);
    *tail = nullptr;
  }
};

Gpu createInstance() {
  Gpu g;
  VkApplicationInfo app = vks<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO); app.apiVersion = VK_API_VERSION_1_3; app.pApplicationName = "rt_pipeline_leak_repro";
  VkInstanceCreateInfo ici = vks<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO); ici.pApplicationInfo = &app;
  VK_CHECK(vkCreateInstance(&ici, nullptr, &g.instance));
  uint32_t n = 0; vkEnumeratePhysicalDevices(g.instance, &n, nullptr);
  std::vector<VkPhysicalDevice> ds(n); vkEnumeratePhysicalDevices(g.instance, &n, ds.data());
  for (auto d : ds) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(d, &p); if (p.vendorID == 0x10de) { g.phys = d; std::printf("GPU %s\n", p.deviceName); break; } }
  if (!g.phys) { std::fprintf(stderr, "no NVIDIA GPU\n"); std::exit(2); }
  uint32_t qc = 0; vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &qc, nullptr);
  std::vector<VkQueueFamilyProperties> qp(qc); vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &qc, qp.data());
  for (uint32_t i = 0; i < qc; ++i) if (qp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { g.family = i; break; }
  uint32_t ec = 0; vkEnumerateDeviceExtensionProperties(g.phys, nullptr, &ec, nullptr);
  std::vector<VkExtensionProperties> ep(ec); vkEnumerateDeviceExtensionProperties(g.phys, nullptr, &ec, ep.data());
  static const char* want[] = { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
    VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME,
    VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME, VK_NV_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME,
    VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME };
  for (const char* w : want)
    for (auto& e : ep) if (!std::strcmp(e.extensionName, w)) { g.exts.push_back(w); break; }
  for (const char* need : { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
                            VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME }) {
    bool found = false;
    for (auto e : g.exts) found |= !std::strcmp(e, need);
    if (!found) { std::fprintf(stderr, "device lacks %s\n", need); std::exit(2); }
  }
  return g;
}

void loadDeviceFns(Gpu& g, VkDevice dev) {
  g.createRt = reinterpret_cast<PFN_vkCreateRayTracingPipelinesKHR>(vkGetDeviceProcAddr(dev, "vkCreateRayTracingPipelinesKHR"));
  g.createDeferred = reinterpret_cast<PFN_vkCreateDeferredOperationKHR>(vkGetDeviceProcAddr(dev, "vkCreateDeferredOperationKHR"));
  g.joinDeferred = reinterpret_cast<PFN_vkDeferredOperationJoinKHR>(vkGetDeviceProcAddr(dev, "vkDeferredOperationJoinKHR"));
  g.resultDeferred = reinterpret_cast<PFN_vkGetDeferredOperationResultKHR>(vkGetDeviceProcAddr(dev, "vkGetDeferredOperationResultKHR"));
  g.destroyDeferred = reinterpret_cast<PFN_vkDestroyDeferredOperationKHR>(vkGetDeviceProcAddr(dev, "vkDestroyDeferredOperationKHR"));
}

VkDevice createDevice(Gpu& g) {
  Features f; f.chain(g.exts);
  vkGetPhysicalDeviceFeatures2(g.phys, &f.core);
  f.chain(g.exts);
  const float prio = 1.f;
  VkDeviceQueueCreateInfo q = vks<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO); q.queueFamilyIndex = g.family; q.queueCount = 1; q.pQueuePriorities = &prio;
  VkDeviceCreateInfo dci = vks<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO); dci.pNext = &f.core; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &q;
  dci.enabledExtensionCount = uint32_t(g.exts.size()); dci.ppEnabledExtensionNames = g.exts.data();
  VkDevice dev; VK_CHECK(vkCreateDevice(g.phys, &dci, nullptr, &dev));
  loadDeviceFns(g, dev);
  return dev;
}

void compileAll(Gpu& g, VkDevice dev, const Recipe& r, const Options& o) {
  VkSampler sampler; VkSamplerCreateInfo sci = vks<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
  VK_CHECK(vkCreateSampler(dev, &sci, nullptr, &sampler));
  std::map<uint64_t, VkDescriptorSetLayout> dsl;
  for (auto& [id, d] : r.dsl) {
    std::vector<VkDescriptorSetLayoutBinding> b; std::vector<VkDescriptorBindingFlags> fl; std::vector<std::vector<VkSampler>> imm;
    for (auto& x : d.bindings) {
      imm.emplace_back(x.immutable ? x.count : 0, sampler);
      b.push_back({ x.binding, VkDescriptorType(x.type), x.count, x.stages, x.immutable ? imm.back().data() : nullptr });
      fl.push_back(x.flags);
    }
    VkDescriptorSetLayoutBindingFlagsCreateInfo bf = vks<VkDescriptorSetLayoutBindingFlagsCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO);
    bf.bindingCount = uint32_t(fl.size()); bf.pBindingFlags = fl.data();
    VkDescriptorSetLayoutCreateInfo ci = vks<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO); ci.pNext = &bf;
    ci.flags = d.flags; ci.bindingCount = uint32_t(b.size()); ci.pBindings = b.data();
    VK_CHECK(vkCreateDescriptorSetLayout(dev, &ci, nullptr, &dsl[id]));
  }
  std::map<uint64_t, VkPipelineLayout> pl;
  for (auto& [id, p] : r.pl) {
    std::vector<VkDescriptorSetLayout> sets; for (auto s : p.sets) sets.push_back(dsl.at(s));
    VkPipelineLayoutCreateInfo ci = vks<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    ci.setLayoutCount = uint32_t(sets.size()); ci.pSetLayouts = sets.data();
    ci.pushConstantRangeCount = uint32_t(p.ranges.size()); ci.pPushConstantRanges = p.ranges.data();
    VK_CHECK(vkCreatePipelineLayout(dev, &ci, nullptr, &pl[id]));
  }
  std::map<uint64_t, VkShaderModule> mods;
  for (auto& [id, code] : r.mods) {
    VkShaderModuleCreateInfo ci = vks<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO); ci.codeSize = code.size() * 4; ci.pCode = code.data();
    VK_CHECK(vkCreateShaderModule(dev, &ci, nullptr, &mods[id]));
  }
  VkPipelineCache cache = VK_NULL_HANDLE;
  if (o.cache) { VkPipelineCacheCreateInfo ci = vks<VkPipelineCacheCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO); VK_CHECK(vkCreatePipelineCache(dev, &ci, nullptr, &cache)); }

  const size_t total = r.pipes.size() * size_t(o.repeat);
  std::vector<VkPipeline> out(total, VK_NULL_HANDLE);
  std::atomic<size_t> next { 0 };
  auto worker = [&]() {
    for (size_t i; (i = next++) < total;) {
      const Pipe& p = r.pipes[i % r.pipes.size()];
      std::vector<VkPipelineShaderStageCreateInfo> st;
      for (auto& s : p.stages) {
        VkPipelineShaderStageCreateInfo si = vks<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
        si.stage = VkShaderStageFlagBits(s.stage); si.module = mods.at(s.module); si.pName = s.name.c_str();
        st.push_back(si);
      }
      std::vector<VkRayTracingShaderGroupCreateInfoKHR> gr;
      for (auto& x : p.groups) {
        VkRayTracingShaderGroupCreateInfoKHR gi = vks<VkRayTracingShaderGroupCreateInfoKHR>(VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR);
        gi.type = VkRayTracingShaderGroupTypeKHR(x.type); gi.generalShader = x.general; gi.closestHitShader = x.chit;
        gi.anyHitShader = x.ahit; gi.intersectionShader = x.isect; gr.push_back(gi);
      }
      VkRayTracingPipelineCreateInfoKHR ci = vks<VkRayTracingPipelineCreateInfoKHR>(VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR);
      ci.flags = p.flags; ci.stageCount = uint32_t(st.size()); ci.pStages = st.data();
      ci.groupCount = uint32_t(gr.size()); ci.pGroups = gr.data(); ci.maxPipelineRayRecursionDepth = p.recursion;
      ci.layout = pl.at(p.layout); ci.basePipelineIndex = -1;
      VkDeferredOperationKHR op = VK_NULL_HANDLE;
      if (o.deferred) VK_CHECK(g.createDeferred(dev, nullptr, &op));
      VkResult res = g.createRt(dev, op, cache, 1, &ci, nullptr, &out[i]);
      if (op) {
        if (res == VK_OPERATION_DEFERRED_KHR) {
          VkResult j;
          while ((j = g.resultDeferred(dev, op)) == VK_NOT_READY) g.joinDeferred(dev, op);
          res = j;
        }
        g.destroyDeferred(dev, op, nullptr);
      }
      if (res != VK_SUCCESS && res != VK_OPERATION_NOT_DEFERRED_KHR) die("vkCreateRayTracingPipelinesKHR", res);
    }
  };
  std::vector<std::thread> th;
  for (int t = 0; t < o.threads; ++t) th.emplace_back(worker);
  for (auto& t : th) t.join();
  for (auto p : out) vkDestroyPipeline(dev, p, nullptr);
  if (cache) vkDestroyPipelineCache(dev, cache, nullptr);
  for (auto& [id, m] : mods) vkDestroyShaderModule(dev, m, nullptr);
  for (auto& [id, l] : pl) vkDestroyPipelineLayout(dev, l, nullptr);
  for (auto& [id, l] : dsl) vkDestroyDescriptorSetLayout(dev, l, nullptr);
  vkDestroySampler(dev, sampler, nullptr);
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&]() { return i + 1 < argc ? argv[++i] : (char*)""; };
    if (a == "--recipe") o.recipe = next();
    else if (a == "--cycles") o.cycles = std::atoi(next());
    else if (a == "--threads") o.threads = std::max(1, std::atoi(next()));
    else if (a == "--repeat") o.repeat = std::max(1, std::atoi(next()));
    else if (a == "--keep-device") o.keepDevice = true;
    else if (a == "--cache") o.cache = true;
    else if (a == "--deferred") o.deferred = true;
    else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
  }
  Recipe r = loadRecipe(o.recipe);
  std::printf("recipe: %zu ray tracing pipelines, %zu modules, %zu layouts; cycles %d, threads %d, repeat %d, keep-device %d, cache %d, deferred %d\n",
              r.pipes.size(), r.mods.size(), r.pl.size(), o.cycles, o.threads, o.repeat, int(o.keepDevice), int(o.cache), int(o.deferred));
  Gpu g = createInstance();
  VkDevice kept = o.keepDevice ? createDevice(g) : VK_NULL_HANDLE;
  std::vector<int> dumpAt;
  if (const char* e = std::getenv("REPRO_DUMP_CYCLES")) {
    std::stringstream ss(e);
    for (std::string t; std::getline(ss, t, ',');) dumpAt.push_back(std::atoi(t.c_str()));
  }
  using DumpFn = void (*)(const char*);
  auto dumpFn = reinterpret_cast<DumpFn>(dlsym(RTLD_DEFAULT, "alloc_tracker_dump"));
  std::printf("cycle\theap_in_use_kb\trss_kb\n");
  for (int c = 0; c <= o.cycles; ++c) {
    VkDevice dev = o.keepDevice ? kept : createDevice(g);
    compileAll(g, dev, r, o);
    if (!o.keepDevice) vkDestroyDevice(dev, nullptr);
    std::printf("%d\t%ld\t%ld\n", c, inUseKb(), rssKb());
    if (dumpFn && std::find(dumpAt.begin(), dumpAt.end(), c) != dumpAt.end())
      dumpFn(("cycle-" + std::to_string(c)).c_str());
    std::fflush(stdout);
  }
  if (kept) vkDestroyDevice(kept, nullptr);
  vkDestroyInstance(g.instance, nullptr);
  return 0;
}
