/*
* driver_init_stress: minimal stand-alone reproducer for the sporadic NVIDIA
* driver SIGSEGV seen while the RTX Remix runtime starts inside Omniverse Kit
* on Linux (libnvidia-glcore.so.620.70.10 + 0xe7234b, NULL read at +0x2a8 of
* an object, in a driver worker thread created by vkCreateDevice).
*
* It uses only Vulkan (plus optional EGL/OpenGL and NGX) and mimics what the
* runtime does at startup, with every ingredient switchable:
*   - one or more VkDevices in one process (Kit's own renderer + Remix);
*   - many compute and ray tracing pipelines compiled in parallel right after
*     device creation, as DXVK's state cache workers do, optionally through
*     one shared VkPipelineCache and with deferred host operations;
*   - an OpenGL (EGL) context created, used and destroyed meanwhile;
*   - NGX initialised before or after the compilation starts;
*   - teardown while compilation still runs (pipelines/device destroyed after
*     joining, or the process exiting while compiler threads run).
* Nothing here touches the GPU beyond pipeline compilation and small GL
* clears; no invalid usage is intended (run with VK_LAYER_KHRONOS_validation
* to confirm). Exit code 0 on success; a driver fault ends the process with
* SIGSEGV, which the driver script counts.
*/
#include <vulkan/vulkan.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <malloc.h>
#include <fstream>
#include <vector>

#ifdef WITH_NGX
#include <nvsdk_ngx_vk.h>
#endif

#include "driver_init_stress_spirv.h"  // generated: comp_spv, rgen_spv, rmiss_spv, rchit_spv

namespace {

  struct Options {
    int devices = 1;
    int threads = 8;
    int pipelines = 64;           // per device
    bool rt = true;
    bool compute = true;
    bool cache = true;            // one VkPipelineCache per device shared by all threads
    bool deferred = false;        // VK_KHR_deferred_host_operations for RT pipelines
    bool parallelDevices = false; // create devices concurrently
    bool gl = false;
    int glIterations = 20;
    bool ngx = false;
    bool ngxFirst = false;        // NGX before compilation starts (else concurrently)
    std::string ngxPath = ".";
    bool exitDuringCompile = false;
    bool destroyEarly = false;    // destroy pipelines as soon as each is created
    bool serializeDestroy = false; // workaround test: vkDestroyPipeline excludes pipeline creation
    int loops = 1;
    unsigned seed = 0;
  };

  [[noreturn]] void die(const char* what, VkResult r) {
    std::fprintf(stderr, "FAIL %s: VkResult %d\n", what, int(r));
    std::fflush(stderr);
    std::_Exit(2);
  }

#define VK_CHECK(expr) do { VkResult r__ = (expr); if (r__ != VK_SUCCESS) die(#expr, r__); } while (0)

  bool parseArgs(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
      std::string a = argv[i];
      auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
      if (a == "--devices") o.devices = std::max(1, std::atoi(next()));
      else if (a == "--threads") o.threads = std::max(1, std::atoi(next()));
      else if (a == "--pipelines") o.pipelines = std::max(1, std::atoi(next()));
      else if (a == "--no-rt") o.rt = false;
      else if (a == "--no-compute") o.compute = false;
      else if (a == "--no-cache") o.cache = false;
      else if (a == "--deferred") o.deferred = true;
      else if (a == "--parallel-devices") o.parallelDevices = true;
      else if (a == "--gl") o.gl = true;
      else if (a == "--gl-iterations") o.glIterations = std::max(1, std::atoi(next()));
      else if (a == "--ngx") o.ngx = true;
      else if (a == "--ngx-first") { o.ngx = true; o.ngxFirst = true; }
      else if (a == "--ngx-path") o.ngxPath = next();
      else if (a == "--exit-during-compile") o.exitDuringCompile = true;
      else if (a == "--destroy-early") o.destroyEarly = true;
      else if (a == "--serialize-destroy") o.serializeDestroy = true;
      else if (a == "--loops") o.loops = std::max(1, std::atoi(next()));
      else if (a == "--seed") o.seed = unsigned(std::strtoul(next(), nullptr, 10));
      else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return false; }
    }
    return true;
  }

  struct Device {
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkPipelineCache cache = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderModule comp = VK_NULL_HANDLE, rgen = VK_NULL_HANDLE, rmiss = VK_NULL_HANDLE, rchit = VK_NULL_HANDLE;
    PFN_vkCreateRayTracingPipelinesKHR createRt = nullptr;
    PFN_vkCreateDeferredOperationKHR createDeferred = nullptr;
    PFN_vkDeferredOperationJoinKHR joinDeferred = nullptr;
    PFN_vkGetDeferredOperationResultKHR deferredResult = nullptr;
    PFN_vkDestroyDeferredOperationKHR destroyDeferred = nullptr;
    std::mutex mutex;
    std::shared_mutex createDestroy;  // used with --serialize-destroy
    std::vector<VkPipeline> pipelines;
    bool rt = false;
  };

  VkShaderModule makeModule(VkDevice dev, const unsigned char* code, size_t size) {
    VkShaderModuleCreateInfo info = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    info.codeSize = size;
    info.pCode = reinterpret_cast<const uint32_t*>(code);
    VkShaderModule m;
    VK_CHECK(vkCreateShaderModule(dev, &info, nullptr, &m));
    return m;
  }

  bool hasExtension(VkPhysicalDevice phys, const char* name) {
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(phys, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> exts(n);
    vkEnumerateDeviceExtensionProperties(phys, nullptr, &n, exts.data());
    for (auto& e : exts) if (std::strcmp(e.extensionName, name) == 0) return true;
    return false;
  }

  void createDevice(VkInstance instance, VkPhysicalDevice phys, const Options& o, Device& d,
                    const std::vector<const char*>& extraExts) {
    d.phys = phys;
    d.rt = o.rt && hasExtension(phys, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
    std::vector<const char*> exts = extraExts;
    VkPhysicalDeviceBufferDeviceAddressFeatures bda = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR };
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES };
    VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    features.pNext = &timeline;
    timeline.pNext = &bda;
    bda.bufferDeviceAddress = VK_TRUE;
    timeline.timelineSemaphore = VK_TRUE;
    if (d.rt) {
      for (const char* e : { VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                             VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME }) {
        exts.push_back(e);
      }
      bda.pNext = &as;
      as.pNext = &rtp;
      as.accelerationStructure = VK_TRUE;
      rtp.rayTracingPipeline = VK_TRUE;
    }

    uint32_t qfCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &qfCount, nullptr);
    std::vector<VkQueueFamilyProperties> qfs(qfCount);
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &qfCount, qfs.data());
    uint32_t family = 0;
    for (uint32_t i = 0; i < qfCount; ++i) if (qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { family = i; break; }
    const float prio = 1.0f;
    VkDeviceQueueCreateInfo q = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    q.queueFamilyIndex = family;
    q.queueCount = 1;
    q.pQueuePriorities = &prio;
    VkDeviceCreateInfo info = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    info.pNext = &features;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &q;
    info.enabledExtensionCount = uint32_t(exts.size());
    info.ppEnabledExtensionNames = exts.data();
    VK_CHECK(vkCreateDevice(phys, &info, nullptr, &d.device));

    if (o.cache) {
      VkPipelineCacheCreateInfo ci = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
      VK_CHECK(vkCreatePipelineCache(d.device, &ci, nullptr, &d.cache));
    }
    VkDescriptorSetLayoutBinding bindings[2] = {};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_ALL;
    bindings[1].binding = 1;
    bindings[1].descriptorType = d.rt ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_ALL;
    VkDescriptorSetLayoutCreateInfo sl = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    sl.bindingCount = 2;
    sl.pBindings = bindings;
    VK_CHECK(vkCreateDescriptorSetLayout(d.device, &sl, nullptr, &d.setLayout));
    VkPushConstantRange pc = { VK_SHADER_STAGE_ALL, 0, 16 };
    VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &d.setLayout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pc;
    VK_CHECK(vkCreatePipelineLayout(d.device, &pl, nullptr, &d.layout));

    d.comp = makeModule(d.device, comp_spv, comp_spv_len);
    if (d.rt) {
      d.rgen = makeModule(d.device, rgen_spv, rgen_spv_len);
      d.rmiss = makeModule(d.device, rmiss_spv, rmiss_spv_len);
      d.rchit = makeModule(d.device, rchit_spv, rchit_spv_len);
      d.createRt = reinterpret_cast<PFN_vkCreateRayTracingPipelinesKHR>(vkGetDeviceProcAddr(d.device, "vkCreateRayTracingPipelinesKHR"));
      d.createDeferred = reinterpret_cast<PFN_vkCreateDeferredOperationKHR>(vkGetDeviceProcAddr(d.device, "vkCreateDeferredOperationKHR"));
      d.joinDeferred = reinterpret_cast<PFN_vkDeferredOperationJoinKHR>(vkGetDeviceProcAddr(d.device, "vkDeferredOperationJoinKHR"));
      d.deferredResult = reinterpret_cast<PFN_vkGetDeferredOperationResultKHR>(vkGetDeviceProcAddr(d.device, "vkGetDeferredOperationResultKHR"));
      d.destroyDeferred = reinterpret_cast<PFN_vkDestroyDeferredOperationKHR>(vkGetDeviceProcAddr(d.device, "vkDestroyDeferredOperationKHR"));
    }
    (void) instance;
  }

  // Specialization constant 0 makes every pipeline a distinct compile.
  VkPipeline compilePipeline(Device& d, const Options& o, uint32_t index) {
    const uint32_t specValue = index * 2654435761u + o.seed;
    VkSpecializationMapEntry entry = { 0, 0, sizeof(uint32_t) };
    VkSpecializationInfo spec = { 1, &entry, sizeof(uint32_t), &specValue };
    VkPipeline pipeline = VK_NULL_HANDLE;
    const bool rt = d.rt && (!o.compute || (index & 1));
    if (!rt) {
      VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
      ci.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
      ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
      ci.stage.module = d.comp;
      ci.stage.pName = "main";
      ci.stage.pSpecializationInfo = &spec;
      ci.layout = d.layout;
      VK_CHECK(vkCreateComputePipelines(d.device, d.cache, 1, &ci, nullptr, &pipeline));
      return pipeline;
    }
    VkPipelineShaderStageCreateInfo stages[3] = {};
    const VkShaderStageFlagBits kinds[3] = { VK_SHADER_STAGE_RAYGEN_BIT_KHR, VK_SHADER_STAGE_MISS_BIT_KHR, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR };
    const VkShaderModule modules[3] = { d.rgen, d.rmiss, d.rchit };
    for (int s = 0; s < 3; ++s) {
      stages[s] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
      stages[s].stage = kinds[s];
      stages[s].module = modules[s];
      stages[s].pName = "main";
      stages[s].pSpecializationInfo = &spec;
    }
    VkRayTracingShaderGroupCreateInfoKHR groups[3] = {};
    for (int g = 0; g < 3; ++g) {
      groups[g] = { VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR };
      groups[g].generalShader = VK_SHADER_UNUSED_KHR;
      groups[g].closestHitShader = VK_SHADER_UNUSED_KHR;
      groups[g].anyHitShader = VK_SHADER_UNUSED_KHR;
      groups[g].intersectionShader = VK_SHADER_UNUSED_KHR;
    }
    groups[0].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR; groups[0].generalShader = 0;
    groups[1].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR; groups[1].generalShader = 1;
    groups[2].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR; groups[2].closestHitShader = 2;
    VkRayTracingPipelineCreateInfoKHR ci = { VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR };
    ci.stageCount = 3;
    ci.pStages = stages;
    ci.groupCount = 3;
    ci.pGroups = groups;
    ci.maxPipelineRayRecursionDepth = 1;
    ci.layout = d.layout;
    VkDeferredOperationKHR op = VK_NULL_HANDLE;
    if (o.deferred && d.createDeferred) {
      VK_CHECK(d.createDeferred(d.device, nullptr, &op));
    }
    VkResult r = d.createRt(d.device, op, d.cache, 1, &ci, nullptr, &pipeline);
    if (op != VK_NULL_HANDLE) {
      if (r == VK_OPERATION_DEFERRED_KHR) {
        // Join from this thread until done, as DXVK's deferred path does.
        VkResult j;
        do { j = d.joinDeferred(d.device, op); } while (j == VK_THREAD_IDLE_KHR);
        r = d.deferredResult(d.device, op);
      } else if (r == VK_OPERATION_NOT_DEFERRED_KHR) {
        r = VK_SUCCESS;
      }
      d.destroyDeferred(d.device, op, nullptr);
    }
    if (r != VK_SUCCESS) die("vkCreateRayTracingPipelinesKHR", r);
    return pipeline;
  }

  void compileAll(Device& d, const Options& o, std::atomic<bool>& started) {
    std::atomic<int> next { 0 };
    std::vector<std::thread> workers;
    for (int t = 0; t < o.threads; ++t) {
      workers.emplace_back([&] {
        for (int i = next++; i < o.pipelines; i = next++) {
          started = true;
          VkPipeline p;
          if (o.serializeDestroy) {
            std::shared_lock<std::shared_mutex> lock(d.createDestroy);
            p = compilePipeline(d, o, uint32_t(i));
          } else {
            p = compilePipeline(d, o, uint32_t(i));
          }
          if (o.destroyEarly) {
            if (o.serializeDestroy) {
              std::unique_lock<std::shared_mutex> lock(d.createDestroy);
              vkDestroyPipeline(d.device, p, nullptr);
            } else {
              vkDestroyPipeline(d.device, p, nullptr);
            }
          } else {
            std::lock_guard<std::mutex> lock(d.mutex);
            d.pipelines.push_back(p);
          }
        }
      });
    }
    for (auto& w : workers) w.join();
  }

  void destroyDevice(Device& d) {
    for (VkPipeline p : d.pipelines) vkDestroyPipeline(d.device, p, nullptr);
    d.pipelines.clear();
    for (VkShaderModule m : { d.comp, d.rgen, d.rmiss, d.rchit }) if (m) vkDestroyShaderModule(d.device, m, nullptr);
    vkDestroyPipelineLayout(d.device, d.layout, nullptr);
    vkDestroyDescriptorSetLayout(d.device, d.setLayout, nullptr);
    if (d.cache) vkDestroyPipelineCache(d.device, d.cache, nullptr);
    vkDestroyDevice(d.device, nullptr);
  }

  // EGL (surfaceless) OpenGL context: created, used and destroyed.
  void exerciseGl(int iterations) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major, minor;
    if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &major, &minor)) {
      std::fprintf(stderr, "WARN EGL unavailable\n");
      return;
    }
    eglBindAPI(EGL_OPENGL_API);
    const EGLint cfgAttr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE };
    EGLConfig cfg;
    EGLint n = 0;
    eglChooseConfig(dpy, cfgAttr, &cfg, 1, &n);
    for (int i = 0; i < iterations && n > 0; ++i) {
      EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, nullptr);
      const EGLint pbAttr[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
      EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pbAttr);
      if (ctx != EGL_NO_CONTEXT && eglMakeCurrent(dpy, surf, surf, ctx)) {
        glClearColor(float(i & 1), 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        glFinish();
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      }
      if (surf != EGL_NO_SURFACE) eglDestroySurface(dpy, surf);
      if (ctx != EGL_NO_CONTEXT) eglDestroyContext(dpy, ctx);
    }
    eglTerminate(dpy);
  }

#ifdef WITH_NGX
  void initNgx(VkInstance instance, Device& d, const std::string& path) {
    const std::wstring wpath(path.begin(), path.end());
    const wchar_t* paths[] = { wpath.c_str() };
    NVSDK_NGX_FeatureCommonInfo common = {};
    common.PathListInfo.Path = paths;
    common.PathListInfo.Length = 1;
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init(0x2E3C3F1Bull, wpath.c_str(), instance, d.phys, d.device,
                                               vkGetInstanceProcAddr, vkGetDeviceProcAddr, &common);
    if (NVSDK_NGX_FAILED(r)) {
      std::fprintf(stderr, "WARN NGX init failed: 0x%x\n", unsigned(r));
      return;
    }
    NVSDK_NGX_Parameter* params = nullptr;
    NVSDK_NGX_VULKAN_GetCapabilityParameters(&params);
    if (params) NVSDK_NGX_VULKAN_DestroyParameters(params);
  }
  void shutdownNgx(Device& d) { NVSDK_NGX_VULKAN_Shutdown1(d.device); }
#else
  void initNgx(VkInstance, Device&, const std::string&) { std::fprintf(stderr, "WARN built without NGX\n"); }
  void shutdownNgx(Device&) {}
#endif

}  // namespace

int main(int argc, char** argv) {
  Options o;
  if (!parseArgs(argc, argv, o)) return 2;
  std::setvbuf(stdout, nullptr, _IOLBF, 0);

  std::vector<const char*> instExts;
  std::vector<const char*> devExts;
#ifdef WITH_NGX
  if (o.ngx) {
    unsigned ni = 0, nd = 0;
    const char** ie = nullptr;
    const char** de = nullptr;
    if (NVSDK_NGX_SUCCEED(NVSDK_NGX_VULKAN_RequiredExtensions(&ni, &ie, &nd, &de))) {
      instExts.assign(ie, ie + ni);
      devExts.assign(de, de + nd);
    }
  }
#endif

  VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
  app.pApplicationName = "driver_init_stress";
  app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
  ici.pApplicationInfo = &app;
  ici.enabledExtensionCount = uint32_t(instExts.size());
  ici.ppEnabledExtensionNames = instExts.data();
  VkInstance instance;
  VK_CHECK(vkCreateInstance(&ici, nullptr, &instance));
  uint32_t physCount = 0;
  vkEnumeratePhysicalDevices(instance, &physCount, nullptr);
  std::vector<VkPhysicalDevice> phys(physCount);
  vkEnumeratePhysicalDevices(instance, &physCount, phys.data());
  VkPhysicalDevice gpu = VK_NULL_HANDLE;
  for (auto p : phys) {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(p, &props);
    if (props.vendorID == 0x10DE) { gpu = p; break; }
  }
  if (gpu == VK_NULL_HANDLE) { std::fprintf(stderr, "FAIL no NVIDIA GPU\n"); return 2; }

  const auto t0 = std::chrono::steady_clock::now();
  size_t compiled = 0;
  for (int loop = 0; loop < o.loops; ++loop) {
    std::vector<Device> devices(o.devices);
    if (o.parallelDevices) {
      std::vector<std::thread> creators;
      for (auto& d : devices) creators.emplace_back([&, ptr = &d] { createDevice(instance, gpu, o, *ptr, devExts); });
      for (auto& c : creators) c.join();
    } else {
      for (auto& d : devices) createDevice(instance, gpu, o, d, devExts);
    }

    if (o.ngx && o.ngxFirst) initNgx(instance, devices.back(), o.ngxPath);

    std::atomic<bool> started { false };
    std::vector<std::thread> compilers;
    for (auto& d : devices) compilers.emplace_back([&, ptr = &d] { compileAll(*ptr, o, started); });

    std::thread side;
    if (o.gl || (o.ngx && !o.ngxFirst)) {
      side = std::thread([&] {
        while (!started) std::this_thread::yield();
        if (o.ngx && !o.ngxFirst) initNgx(instance, devices.back(), o.ngxPath);
        if (o.gl) exerciseGl(o.glIterations);
      });
    }

    if (o.exitDuringCompile) {
      while (!started) std::this_thread::yield();
      std::this_thread::sleep_for(std::chrono::milliseconds(50 + (o.seed % 50)));
      std::printf("exit while compiling\n");
      std::exit(0);  // runs the driver's exit handlers with compiler threads active
    }

    for (auto& c : compilers) c.join();
    if (side.joinable()) side.join();
    for (auto& d : devices) compiled += o.destroyEarly ? size_t(o.pipelines) : d.pipelines.size();
    if (o.ngx) shutdownNgx(devices.back());
    for (auto& d : devices) destroyDevice(d);
    // STRESS_MEMORY=1: process memory after every loop (all pipelines and devices destroyed).
    // Malloc memory still in use after vkDestroyDevice grows only if something keeps it.
    if (const char* m = std::getenv("STRESS_MEMORY"); m && m[0] == '1') {
      long rss = -1;
      std::ifstream status("/proc/self/status");
      for (std::string key; status >> key;) { if (key == "VmRSS:") { status >> rss; break; } }
      const struct mallinfo2 mi = mallinfo2();
      std::printf("LOOP %d rss_kb=%ld malloc_inuse_kb=%zu malloc_mmap_kb=%zu malloc_free_kb=%zu\n", loop, rss,
                  mi.uordblks / 1024, mi.hblkhd / 1024, mi.fordblks / 1024);
      std::fflush(stdout);
    }
  }
  vkDestroyInstance(instance, nullptr);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::printf("OK %zu pipelines in %.0f ms\n", compiled, ms);
  return 0;
}
