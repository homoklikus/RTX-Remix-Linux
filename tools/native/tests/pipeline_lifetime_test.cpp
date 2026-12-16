// Test of the deferred pipeline destruction queue (dxvk_pipeline_lifetime_linux.cpp).
//
// Real Vulkan device, real compute pipelines; vkDestroyPipeline goes through the
// dxvk loader exactly as in the runtime. Checked:
//   1. while any ray tracing creation is in flight, no pipeline is destroyed
//      (the queue only grows; stats().pending equals the number queued);
//   2. when the last creation ends, every queued pipeline is destroyed at once;
//   3. with more than 64 queued pipelines a new creation waits (gateWaits > 0)
//      and resumes after the drain, without deadlock (watchdog);
//   4. stress: 8 creator threads and 4 destroyer threads, 20000 operations,
//      finishes within the watchdog, queue empty at the end;
//   5. nothing leaks: every created pipeline is destroyed exactly once (counted
//      by a wrapper around the device's vkDestroyPipeline pointer); the
//      validation layer, if enabled, reports no leaked VkPipeline at
//      vkDestroyDevice.
#include "dxvk_pipeline_lifetime.h"

#include <atomic>
#include <functional>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>

using namespace dxvk;

namespace {
  std::atomic<uint64_t> g_destroyed{0};
  // Creations in flight as the test sees them: incremented after begin...() returns,
  // decremented before end...() is called, so it never exceeds the module's own
  // counter. A destruction while it is above zero is a real violation.
  std::atomic<uint32_t> g_inCreation{0};
  std::atomic<uint64_t> g_destroyedWhileCreating{0};
  PFN_vkDestroyPipeline g_realDestroy = nullptr;

  bool g_fake = false;   // PIPELINE_LIFETIME_FAKE_DEVICE=1: no driver (ThreadSanitizer runs)

  VKAPI_ATTR void VKAPI_CALL countingDestroy(VkDevice d, VkPipeline p, const VkAllocationCallbacks* a) {
    // (no stats() here: the module calls vkDestroyPipeline with its mutex held)
    if (g_inCreation.load() != 0)
      g_destroyedWhileCreating++;
    g_destroyed++;
    if (!g_fake)
      g_realDestroy(d, p, a);
  }

  // SPIR-V of: #version 450 / layout(local_size_x=1) in; void main() {}
  const uint32_t kShader[] = {
    0x07230203, 0x00010000, 0x0008000b, 0x00000006, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0005000f, 0x00000005, 0x00000004, 0x6e69616d, 0x00000000, 0x00060010, 0x00000004, 0x00000011,
    0x00000001, 0x00000001, 0x00000001, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002,
    0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x000100fd,
    0x00010038,
  };

  bool g_fail = false;
  void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    g_fail |= !ok;
  }
}

int main() {
  // Watchdog: a deadlock in the gate must fail the test, not hang it.
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(90));
    std::printf("FAIL watchdog: test did not finish in 90 s (deadlock?)\n");
    std::fflush(stdout);
    std::_Exit(2);
  }).detach();

  g_fake = std::getenv("PIPELINE_LIFETIME_FAKE_DEVICE") != nullptr;
  VkInstance instance = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkShaderModule sm = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  Rc<vk::DeviceFn> vkd;
  std::atomic<uint64_t> created{0};
  std::atomic<uint64_t> fakeHandle{0x1000};
  std::function<VkPipeline()> makePipeline;

  if (g_fake) {
    // The loader object only carries the function pointer used by the module;
    // pipelines are distinct fake handles that are never passed to a driver.
    std::printf("mode: fake device (no Vulkan driver; for ThreadSanitizer)\n");
    vkd = new vk::DeviceFn(false, VK_NULL_HANDLE, VK_NULL_HANDLE);
    vkd->vkDestroyPipeline = countingDestroy;
    makePipeline = [&]() { created++; return reinterpret_cast<VkPipeline>(fakeHandle.fetch_add(8)); };
  } else {
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ici.pApplicationInfo = &app;
    const char* layers[] = { "VK_LAYER_KHRONOS_validation" };
    if (std::getenv("PIPELINE_LIFETIME_VALIDATION")) { ici.enabledLayerCount = 1; ici.ppEnabledLayerNames = layers; }
    
    if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) { std::printf("FAIL vkCreateInstance\n"); return 1; }
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(instance, &n, nullptr);
    std::vector<VkPhysicalDevice> pds(n);
    vkEnumeratePhysicalDevices(instance, &n, pds.data());
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    for (auto p : pds) {
      VkPhysicalDeviceProperties props;
      vkGetPhysicalDeviceProperties(p, &props);
      if (props.vendorID == 0x10de) { pd = p; std::printf("GPU %s\n", props.deviceName); break; }
    }
    if (!pd) { std::printf("FAIL no NVIDIA GPU\n"); return 1; }
    float prio = 1.f;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    
    if (vkCreateDevice(pd, &dci, nullptr, &device) != VK_SUCCESS) { std::printf("FAIL vkCreateDevice\n"); return 1; }

    vkd = new vk::DeviceFn(false, instance, device);
    g_realDestroy = vkd->vkDestroyPipeline;
    vkd->vkDestroyPipeline = countingDestroy;

    VkShaderModuleCreateInfo smci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smci.codeSize = sizeof(kShader); smci.pCode = kShader;
    vkCreateShaderModule(device, &smci, nullptr, &sm);
    VkPipelineLayoutCreateInfo plci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    vkCreatePipelineLayout(device, &plci, nullptr, &layout);
      makePipeline = [&]() {
      VkComputePipelineCreateInfo cpci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
      cpci.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
      cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cpci.stage.module = sm; cpci.stage.pName = "main";
      cpci.layout = layout;
      VkPipeline p = VK_NULL_HANDLE;
      if (vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpci, nullptr, &p) == VK_SUCCESS) created++;
      return p;
    };

  }

  check(pipeline_lifetime::stats().enabled, "deferral enabled (RTX_DEFER_PIPELINE_DESTROY not 0)");

  // 1 + 2: queue while a creation is in flight, drain at its end.
  pipeline_lifetime::beginRaytracingPipelineCreation();
  g_inCreation++;
  for (int i = 0; i < 40; i++) pipeline_lifetime::destroyPipeline(vkd, makePipeline());
  check(g_destroyed == 0 && pipeline_lifetime::stats().pending == 40, "no destruction while a ray tracing creation is in flight (40 queued)");
  g_inCreation--;
  pipeline_lifetime::endRaytracingPipelineCreation();
  check(g_destroyed == 40 && pipeline_lifetime::stats().pending == 0, "all 40 destroyed when the creation ends");

  // 3: gate past 64 queued entries.
  const uint64_t waitsBefore = pipeline_lifetime::stats().gateWaits;
  pipeline_lifetime::beginRaytracingPipelineCreation();
  for (int i = 0; i < 100; i++) pipeline_lifetime::destroyPipeline(vkd, makePipeline());
  check(pipeline_lifetime::stats().pending == 100, "queue holds 100 entries while the creation runs (destruction itself never blocks)");
  std::atomic<bool> secondStarted{false};
  std::thread second([&] {
    pipeline_lifetime::beginRaytracingPipelineCreation();   // must wait: 100 >= 64
    secondStarted = true;
    pipeline_lifetime::endRaytracingPipelineCreation();
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  check(!secondStarted, "a new creation waits while 100 >= 64 entries are queued");
  pipeline_lifetime::endRaytracingPipelineCreation();     // drains, releases the waiter
  second.join();
  check(secondStarted && pipeline_lifetime::stats().gateWaits > waitsBefore, "the waiting creation resumes after the drain (gateWaits counted)");

  // 4: stress.
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> ops{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 8; t++) threads.emplace_back([&, t] {
    std::mt19937 rng(t);
    while (!stop) {
      pipeline_lifetime::beginRaytracingPipelineCreation();
      g_inCreation++;
      std::this_thread::sleep_for(std::chrono::microseconds(rng() % 300));
      g_inCreation--;
      pipeline_lifetime::endRaytracingPipelineCreation();
      ops++;
    }
  });
  for (int t = 0; t < 4; t++) threads.emplace_back([&, t] {
    std::mt19937 rng(100 + t);
    while (!stop) {
      pipeline_lifetime::destroyPipeline(vkd, makePipeline());
      if (rng() % 8 == 0) std::this_thread::sleep_for(std::chrono::microseconds(rng() % 200));
      ops++;
    }
  });
  while (ops < 20000) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  stop = true;
  for (auto& th : threads) th.join();
  auto s = pipeline_lifetime::stats();
  std::printf("stress: %llu operations, %llu pipelines created, deferred total %llu, gate waits %llu\n",
    (unsigned long long) ops.load(), (unsigned long long) created.load(),
    (unsigned long long) s.deferredTotal, (unsigned long long) s.gateWaits);
  check(s.creating == 0 && s.pending == 0, "stress: nothing in flight and queue empty at the end");
  check(g_destroyed == created, "every created pipeline destroyed exactly once (no leak, no double destroy)");
  check(g_destroyedWhileCreating == 0, "no pipeline destroyed while a creation was in flight");

  vkd = nullptr;
  if (!g_fake) {
    vkDestroyPipelineLayout(device, layout, nullptr);
    vkDestroyShaderModule(device, sm, nullptr);
    vkDestroyDevice(device, nullptr);
    vkDestroyInstance(instance, nullptr);
  }
  std::printf("%s\n", g_fail ? "RESULT FAIL" : "RESULT OK");
  return g_fail ? 1 : 0;
}
