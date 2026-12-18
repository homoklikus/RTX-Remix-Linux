// Functional GPU test of the independent Linux NRC implementation
// (sources/dxvk-remix/src/dxvk/rtx_render/rtx_nrc_linux.cpp).
//
// Uses plain Vulkan (no DXVK) and only the public nrc::vulkan interface, the
// same way Remix drives it: caller-owned buffers, BeginFrame / QueryAndTrain /
// EndFrame recorded into the caller's command buffer.
//
// Each scenario writes synthetic training paths whose correct radiance is a
// known function of the surface position and material, trains for a number of
// frames and checks that the cache predicts that function at query points that
// were never trained on. A cache that only returns success (or zeros) fails.
//
// Scenarios: (1) cache with direct lighting, (2) indirect-only cache,
// (3) learnIrradiance (albedo demodulation), (4) self-training through the
// query of the last path vertex, (5) Resolve (AddQueryResultToOutput),
// (6) reset via ContextSettings::requestReset.
//
// Usage: nrc_linux_test [frames] [--json out.json]

#include <NrcVk.h>
#include "nrc_linux/nrc_linux_backend.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {

#define VK_CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { std::fprintf(stderr, "%s failed: %d (line %d)\n", #x, int(r_), __LINE__); std::exit(2); } } while (0)

struct Gpu {
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice phys = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  uint32_t family = 0;
  VkCommandPool pool = VK_NULL_HANDLE;
  VkPhysicalDeviceMemoryProperties mem {};
  VkQueryPool timestamps = VK_NULL_HANDLE;
  float timestampPeriod = 1.f;
  std::string name;
};

struct Buffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  void* mapped = nullptr;
};

bool tryFindMemory(const Gpu& g, uint32_t bits, VkMemoryPropertyFlags flags, uint32_t& out) {
  for (uint32_t i = 0; i < g.mem.memoryTypeCount; ++i)
    if ((bits & (1u << i)) && (g.mem.memoryTypes[i].propertyFlags & flags) == flags) {
      out = i;
      return true;
    }
  return false;
}

uint32_t findMemory(const Gpu& g, uint32_t bits, VkMemoryPropertyFlags flags) {
  uint32_t i;
  if (tryFindMemory(g, bits, flags, i))
    return i;
  std::fprintf(stderr, "no memory type\n");
  std::exit(2);
}

// Host-visible buffers keep the test simple: inputs are written and results
// read directly. The NRC network state itself lives in device-local memory.
Buffer createBuffer(const Gpu& g, VkDeviceSize size) {
  Buffer b;
  b.size = std::max<VkDeviceSize>(size, 16);
  VkBufferCreateInfo info { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
  info.size = b.size;
  info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  VK_CHECK(vkCreateBuffer(g.device, &info, nullptr, &b.buffer));
  VkMemoryRequirements req;
  vkGetBufferMemoryRequirements(g.device, b.buffer, &req);
  VkMemoryAllocateInfo alloc { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
  alloc.allocationSize = req.size;
  // Prefer device-local memory the CPU can map (resizable BAR): the GPU then
  // accesses the NRC buffers at VRAM speed as in Remix, where they are device local.
  if (!tryFindMemory(g, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                     VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, alloc.memoryTypeIndex))
    alloc.memoryTypeIndex = findMemory(g, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  VK_CHECK(vkAllocateMemory(g.device, &alloc, nullptr, &b.memory));
  VK_CHECK(vkBindBufferMemory(g.device, b.buffer, b.memory, 0));
  VK_CHECK(vkMapMemory(g.device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped));
  std::memset(b.mapped, 0, size_t(b.size));
  return b;
}

void destroyBuffer(const Gpu& g, Buffer& b) {
  if (!b.buffer) return;
  vkUnmapMemory(g.device, b.memory);
  vkDestroyBuffer(g.device, b.buffer, nullptr);
  vkFreeMemory(g.device, b.memory, nullptr);
  b = Buffer {};
}

Gpu createGpu() {
  Gpu g;
  VkApplicationInfo app { VK_STRUCTURE_TYPE_APPLICATION_INFO };
  app.apiVersion = VK_API_VERSION_1_3;
  app.pApplicationName = "nrc_linux_test";
  VkInstanceCreateInfo ici { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
  ici.pApplicationInfo = &app;
  std::vector<const char*> layers;
  if (const char* v = std::getenv("NRC_TEST_VALIDATION"); v && v[0] == '1')
    layers.push_back("VK_LAYER_KHRONOS_validation");
  ici.enabledLayerCount = uint32_t(layers.size());
  ici.ppEnabledLayerNames = layers.data();
  VK_CHECK(vkCreateInstance(&ici, nullptr, &g.instance));

  uint32_t count = 0;
  vkEnumeratePhysicalDevices(g.instance, &count, nullptr);
  std::vector<VkPhysicalDevice> devs(count);
  vkEnumeratePhysicalDevices(g.instance, &count, devs.data());
  for (VkPhysicalDevice d : devs) {
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(d, &p);
    if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU || !g.phys) {
      g.phys = d;
      g.name = p.deviceName;
      g.timestampPeriod = p.limits.timestampPeriod;
    }
  }
  if (!g.phys) { std::fprintf(stderr, "no Vulkan device\n"); std::exit(2); }
  vkGetPhysicalDeviceMemoryProperties(g.phys, &g.mem);

  uint32_t qcount = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &qcount, nullptr);
  std::vector<VkQueueFamilyProperties> qprops(qcount);
  vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &qcount, qprops.data());
  for (uint32_t i = 0; i < qcount; ++i)
    if (qprops[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { g.family = i; break; }

  VkPhysicalDeviceShaderAtomicFloatFeaturesEXT atomic { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT };
  atomic.shaderBufferFloat32AtomicAdd = VK_TRUE;
  // NRC_TEST_COOPMAT=1: device with VK_KHR_cooperative_matrix (Tensor Core backend of the
  // independent NRC); the library is told through SetLinuxDeviceCooperativeMatrixEnabled.
  const bool coopmat = std::getenv("NRC_TEST_COOPMAT") && std::getenv("NRC_TEST_COOPMAT")[0] == '1';
  VkPhysicalDeviceCooperativeMatrixFeaturesKHR cm {};
  cm.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR;
  cm.cooperativeMatrix = VK_TRUE;
  cm.pNext = &atomic;
  VkPhysicalDeviceVulkan11Features v11 {};
  v11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  v11.storageBuffer16BitAccess = coopmat ? VK_TRUE : VK_FALSE;
  v11.pNext = coopmat ? static_cast<void*>(&cm) : static_cast<void*>(&atomic);
  VkPhysicalDeviceVulkan12Features v12 { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
  v12.scalarBlockLayout = VK_TRUE;
  v12.shaderFloat16 = coopmat ? VK_TRUE : VK_FALSE;
  v12.vulkanMemoryModel = coopmat ? VK_TRUE : VK_FALSE;
  v12.vulkanMemoryModelDeviceScope = coopmat ? VK_TRUE : VK_FALSE;
  v12.pNext = &v11;
  VkPhysicalDeviceFeatures2 f2 { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
  f2.features.shaderStorageImageReadWithoutFormat = VK_TRUE;
  f2.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
  f2.pNext = &v12;

  const float prio = 1.f;
  VkDeviceQueueCreateInfo qci { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
  qci.queueFamilyIndex = g.family;
  qci.queueCount = 1;
  qci.pQueuePriorities = &prio;
  const char* exts[] = { VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME, VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME };
  VkDeviceCreateInfo dci { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
  dci.pNext = &f2;
  dci.queueCreateInfoCount = 1;
  dci.pQueueCreateInfos = &qci;
  dci.enabledExtensionCount = coopmat ? 2 : 1;
  dci.ppEnabledExtensionNames = exts;
  VK_CHECK(vkCreateDevice(g.phys, &dci, nullptr, &g.device));
  nrc::SetLinuxDeviceCooperativeMatrixEnabled(coopmat);
  vkGetDeviceQueue(g.device, g.family, 0, &g.queue);

  VkCommandPoolCreateInfo pci { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
  pci.queueFamilyIndex = g.family;
  pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  VK_CHECK(vkCreateCommandPool(g.device, &pci, nullptr, &g.pool));

  VkQueryPoolCreateInfo qp { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
  qp.queryType = VK_QUERY_TYPE_TIMESTAMP;
  qp.queryCount = 2;
  VK_CHECK(vkCreateQueryPool(g.device, &qp, nullptr, &g.timestamps));
  return g;
}

// --- encoders matching the formats the path tracer writes (NrcHelpers.hlsli) ---

uint16_t f32ToF16(float f) {
  uint32_t x;
  std::memcpy(&x, &f, 4);
  uint32_t sign = (x >> 16) & 0x8000u;
  int32_t exp = int32_t((x >> 23) & 0xff) - 127 + 15;
  uint32_t mant = x & 0x7fffffu;
  if (exp <= 0) return uint16_t(sign);
  if (exp >= 31) return uint16_t(sign | 0x7c00u);
  return uint16_t(sign | (uint32_t(exp) << 10) | ((mant + 0x1000u) >> 13));
}

uint32_t packR11G11B10(float r, float g, float b) {
  uint32_t ri = ((f32ToF16(r) + 8u) >> 4) & 0x000007ffu;
  uint32_t gi = ((f32ToF16(g) + 8u) << 7) & 0x003ff800u;
  uint32_t bi = ((uint32_t(f32ToF16(b)) + 16u) << 17) & 0xffc00000u;
  return ri | gi | bi;
}

uint32_t encodeLogLuv(float r, float g, float b) {
  const float X = 0.4123907992659595f * r + 0.3575843393838780f * g + 0.1804807884018343f * b;
  const float Y = 0.2126390058715104f * r + 0.7151686787677559f * g + 0.0721923153607337f * b;
  const float Z = 0.0193308187155918f * r + 0.1191947797946259f * g + 0.9505321522496608f * b;
  if (Y <= 0.f) return 0;
  const float logY = 409.6f * (std::log2(Y) + 20.f);
  const uint32_t le = uint32_t(std::clamp(logY, 0.f, 16383.f));
  if (le == 0) return 0;
  const float invDenom = 1.f / (-2.f * X + 12.f * Y + 3.f * (X + Y + Z));
  const uint32_t u = uint32_t(std::clamp(820.f * 4.f * X * invDenom, 0.f, 511.f));
  const uint32_t v = uint32_t(std::clamp(820.f * 9.f * Y * invDenom, 0.f, 511.f));
  return (le << 18) | (u << 9) | v;
}

int16_t snorm16(float v) {
  v = std::clamp(v, -1.f, 1.f);
  return int16_t(std::trunc(v * 32767.f + (v >= 0.f ? 0.5f : -0.5f)));
}

uint32_t encodeNormal(float x, float y, float z) {
  const float s = std::fabs(x) + std::fabs(y) + std::fabs(z);
  float px = x / s, py = y / s;
  if (z < 0.f) {
    const float wx = (1.f - std::fabs(py)) * (px >= 0.f ? 1.f : -1.f);
    const float wy = (1.f - std::fabs(px)) * (py >= 0.f ? 1.f : -1.f);
    px = wx; py = wy;
  }
  return (uint32_t(uint16_t(snorm16(px)))) | (uint32_t(uint16_t(snorm16(py))) << 16);
}

void sphericalUnorm(float x, float y, float z, float& theta, float& phi) {
  const float l = std::sqrt(x * x + y * y + z * z);
  x /= l; y /= l; z /= l;
  theta = std::acos(std::clamp(z, -1.f, 1.f)) / 3.14159265f;
  phi = std::atan2(-y, -x) / (2.f * 3.14159265f) + 0.5f;
}

// The radiance field the cache has to learn (outgoing radiance at a surface).
struct Sample {
  float pos[3];
  float normal[3];
  float albedo[3];
};

void field(const Sample& s, float out[3]) {
  const float* p = s.pos;
  const float shade = 0.6f + 0.4f * s.normal[2];
  out[0] = shade * (0.55f + 0.4f * std::sin(7.f * p[0] + 1.3f * p[2]));
  out[1] = shade * (0.50f + 0.4f * std::cos(5.f * p[1] - 2.f * p[0]));
  out[2] = shade * (0.45f + 0.35f * std::sin(6.f * p[2] + 4.f * p[1] * p[0]));
}

Sample randomSample(std::mt19937& rng) {
  std::uniform_real_distribution<float> u(0.f, 1.f);
  Sample s;
  for (float& c : s.pos) c = 0.05f + 0.9f * u(rng);
  float nx = u(rng) * 2.f - 1.f, ny = u(rng) * 2.f - 1.f, nz = u(rng);
  const float l = std::sqrt(nx * nx + ny * ny + nz * nz) + 1e-6f;
  s.normal[0] = nx / l; s.normal[1] = ny / l; s.normal[2] = nz / l;
  for (float& c : s.albedo) c = 0.3f + 0.6f * u(rng);
  return s;
}

NrcPackedPathVertex makeVertex(const Sample& s, const float radiance[3], const float throughput[3]) {
  NrcPackedPathVertex v {};
  v.data[0] = encodeLogLuv(radiance[0], radiance[1], radiance[2]);
  v.data[1] = encodeLogLuv(throughput[0], throughput[1], throughput[2]);
  const float rough = 0.5f;
  std::memcpy(&v.data[2], &rough, 4);
  v.data[3] = encodeNormal(s.normal[0], s.normal[1], s.normal[2]);
  v.data[4] = encodeNormal(0.f, 0.f, 1.f);
  v.data[5] = packR11G11B10(s.albedo[0], s.albedo[1], s.albedo[2]);
  v.data[6] = packR11G11B10(0.04f, 0.04f, 0.04f);
  v.encodedPosition = { s.pos[0], s.pos[1], s.pos[2] };
  return v;
}

NrcRadianceParams makeParams(const Sample& s) {
  NrcRadianceParams p {};
  p.encodedPosition = { s.pos[0], s.pos[1], s.pos[2] };
  p.roughness = 0.5f;
  sphericalUnorm(s.normal[0], s.normal[1], s.normal[2], p.normal.x, p.normal.y);
  sphericalUnorm(0.f, 0.f, 1.f, p.viewDirection.x, p.viewDirection.y);
  p.albedo = { s.albedo[0], s.albedo[1], s.albedo[2] };
  p.specular = { 0.04f, 0.04f, 0.04f };
  return p;
}

enum class Scenario { Direct, Indirect, LearnIrradiance, SelfTraining, Reset };

struct Result {
  std::string name;
  float errorBefore = 0.f;
  float errorAfter = 0.f;
  float loss = 0.f;
  double msPerFrame = 0.0;
  double gpuMsPerFrame = 0.0;
  bool pass = false;
  std::string note;
};

void check(nrc::Status s, const char* what) {
  if (s != nrc::Status::OK) {
    std::fprintf(stderr, "%s returned status %d\n", what, int(s));
    std::exit(3);
  }
}

struct Harness {
  Gpu& g;
  nrc::vulkan::Context* ctx = nullptr;
  nrc::ContextSettings cs {};
  nrc::vulkan::Buffers views {};
  Buffer buffers[int(nrc::BufferIdx::Count)];
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  uint32_t numQueries = 0;
  uint32_t numTrainingPaths = 0;

  explicit Harness(Gpu& gpu) : g(gpu) {
    VkCommandBufferAllocateInfo a { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    a.commandPool = g.pool;
    a.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    a.commandBufferCount = 1;
    VK_CHECK(vkAllocateCommandBuffers(g.device, &a, &cmd));
    VkFenceCreateInfo f { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VK_CHECK(vkCreateFence(g.device, &f, nullptr, &fence));
  }

  nrc_uint2 frameDims { 256, 128 };
  nrc_uint2 trainDims { 128, 128 };

  void configure(bool includeDirect, bool learnIrradiance, bool reset) {
    cs.learnIrradiance = learnIrradiance;
    cs.includeDirectLighting = includeDirect;
    cs.requestReset = reset;
    cs.sceneBoundsMin = { 0.f, 0.f, 0.f };
    cs.sceneBoundsMax = { 1.f, 1.f, 1.f };
    cs.smallestResolvableFeatureSize = 0.005f;
    cs.frameDimensions = frameDims;
    cs.trainingDimensions = trainDims;
    cs.samplesPerPixel = 1;
    cs.maxPathVertices = 4;
    nrc::BuffersAllocationInfo info;
    check(nrc::vulkan::Context::GetBuffersAllocationInfo(cs, info), "GetBuffersAllocationInfo");
    for (int i = 0; i < int(nrc::BufferIdx::Count); ++i) {
      const size_t bytes = info.allocationInfo[i].elementCount * info.allocationInfo[i].elementSize;
      if (bytes == 0) continue;
      if (!buffers[i].buffer || buffers[i].size < bytes) {
        destroyBuffer(g, buffers[i]);
        buffers[i] = createBuffer(g, bytes);
      }
      views.buffers[i].resource = buffers[i].buffer;
      views.buffers[i].allocatedSize = buffers[i].size;
      views.buffers[i].allocatedOffset = 0;
      views.buffers[i].memory = buffers[i].memory;
    }
    check(ctx->Configure(cs, &views), "Configure");
  }

  template <typename T> T* data(nrc::BufferIdx idx) {
    return static_cast<T*>(buffers[int(idx)].mapped);
  }

  // One frame: BeginFrame, path tracer output (counters), QueryAndTrain, EndFrame.
  double frame(const nrc::FrameSettings& fs, float* loss, double* gpuMs) {
    VK_CHECK(vkResetCommandBuffer(cmd, 0));
    VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));
    check(ctx->BeginFrame(cmd, fs), "BeginFrame");
    // The path tracer would now write queries and training paths; this test
    // pre-fills them in host memory and only sets the query counter.
    const uint32_t counters[2] = { numQueries, 0 };
    vkCmdUpdateBuffer(cmd, buffers[int(nrc::BufferIdx::Counter)].buffer, 0, sizeof(counters), counters);
    VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    vkCmdResetQueryPool(cmd, g.timestamps, 0, 2);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g.timestamps, 0);
    check(ctx->QueryAndTrain(cmd, loss), "QueryAndTrain");
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g.timestamps, 1);
    VK_CHECK(vkEndCommandBuffer(cmd));
    const auto t0 = std::chrono::steady_clock::now();
    VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    VK_CHECK(vkQueueSubmit(g.queue, 1, &si, fence));
    check(ctx->EndFrame(g.queue), "EndFrame");
    VK_CHECK(vkWaitForFences(g.device, 1, &fence, VK_TRUE, UINT64_MAX));
    VK_CHECK(vkResetFences(g.device, 1, &fence));
    const auto t1 = std::chrono::steady_clock::now();
    uint64_t ts[2] = {};
    if (vkGetQueryPoolResults(g.device, g.timestamps, 0, 2, sizeof(ts), ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && gpuMs)
      *gpuMs = double(ts[1] - ts[0]) * g.timestampPeriod * 1e-6;
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
  }

  void destroy() {
    for (Buffer& b : buffers) destroyBuffer(g, b);
    vkDestroyFence(g.device, fence, nullptr);
  }
};

// Fills training paths and queries for a scenario. Returns the expected query
// values (what the cache should predict, in application units).
std::vector<float> fillScenario(Harness& h, Scenario sc, std::mt19937& rng, std::vector<Sample>& querySamples) {
  const uint32_t trainPaths = h.cs.trainingDimensions.x * h.cs.trainingDimensions.y;
  const uint32_t queryPaths = h.cs.frameDimensions.x * h.cs.frameDimensions.y;
  auto* info = h.data<NrcPackedTrainingPathInfo>(nrc::BufferIdx::TrainingPathInfo);
  auto* verts = h.data<NrcPackedPathVertex>(nrc::BufferIdx::TrainingPathVertices);
  auto* qparams = h.data<NrcRadianceParams>(nrc::BufferIdx::QueryRadianceParams);
  const uint32_t flagExited = 1u << 12;

  // Queries 0..Q-1: evaluation points (never trained). For self-training the
  // tail queries of the training paths follow.
  const uint32_t evalQueries = 8192;
  std::mt19937 evalRng(99); // evaluation points are the same every frame
  querySamples.clear();
  std::vector<float> expected;
  for (uint32_t q = 0; q < evalQueries; ++q) {
    Sample s = randomSample(evalRng);
    querySamples.push_back(s);
    qparams[q] = makeParams(s);
    float f[3];
    field(s, f);
    if (sc == Scenario::LearnIrradiance)
      for (int c = 0; c < 3; ++c) f[c] /= (s.albedo[c] + 0.04f); // the cache stores demodulated radiance
    expected.insert(expected.end(), f, f + 3);
  }
  uint32_t nextQuery = evalQueries;

  for (uint32_t p = 0; p < trainPaths; ++p) {
    Sample s0 = randomSample(rng);
    float f[3];
    field(s0, f);
    const float zero[3] = { 0.f, 0.f, 0.f };
    const float one[3] = { 1.f, 1.f, 1.f };
    NrcPackedTrainingPathInfo pi {};
    pi.queryBufferIndex = 0xFFFFFFFFu;
    const uint32_t base = p * h.cs.maxPathVertices;
    switch (sc) {
    case Scenario::Direct:
    case Scenario::Reset:
    case Scenario::LearnIrradiance:
      // Two vertices: radiance gathered at vertex 0 is f, the path then leaves
      // the scene after vertex 1. As the path tracer writes it, the radiance of
      // the last vertex of an exited path includes what its escaping ray
      // brought back, i.e. it is that vertex's reflected radiance estimate, and
      // the cache trains on it when direct lighting is included: vertex 1
      // therefore carries the field's own value at its position (a zero there
      // would contradict the field).
      {
        Sample s1 = randomSample(rng);
        float f1[3];
        field(s1, f1);
        verts[base + 0] = makeVertex(s0, f, zero);
        verts[base + 1] = makeVertex(s1, f1, zero);
      }
      pi.packedData = 2 | flagExited;
      break;
    case Scenario::Indirect: {
      // Indirect-only cache: target at vertex 0 is throughput_0 * R(1) = f.
      Sample s1 = randomSample(rng);
      verts[base + 0] = makeVertex(s0, zero, one);
      verts[base + 1] = makeVertex(s1, f, zero);
      pi.packedData = 2 | flagExited;
      break;
    }
    case Scenario::SelfTraining: {
      // Three vertices, vertex 2 is closed by the cache's prediction at its own
      // query. Vertex 1 gathers 0.5 * f(s1) and passes 0.5 * cache(s2) when the
      // field at s2 equals f(s1): we place s2 = s1 so the fixed point is f(s1).
      Sample s1 = randomSample(rng);
      float f1[3];
      field(s1, f1);
      float half[3] = { 0.5f * f1[0], 0.5f * f1[1], 0.5f * f1[2] };
      float halfThr[3] = { 0.5f, 0.5f, 0.5f };
      verts[base + 0] = makeVertex(s0, f, zero);
      verts[base + 1] = makeVertex(s1, half, halfThr);
      verts[base + 2] = makeVertex(s1, zero, zero);
      pi.packedData = 3; // not exited -> self-training query at vertex 2
      pi.queryBufferIndex = nextQuery;
      qparams[nextQuery++] = makeParams(s1);
      break;
    }
    }
    info[p] = pi;
  }
  (void)queryPaths;
  h.numQueries = nextQuery;
  h.numTrainingPaths = trainPaths;
  return expected;
}

float evalError(Harness& h, const std::vector<float>& expected, float unpack) {
  const auto* qr = h.data<nrc_float3>(nrc::BufferIdx::QueryRadiance);
  double sumAbs = 0.0, sumRef = 0.0;
  const size_t n = expected.size() / 3;
  for (size_t i = 0; i < n; ++i) {
    const float pred[3] = { qr[i].x * unpack, qr[i].y * unpack, qr[i].z * unpack };
    for (int c = 0; c < 3; ++c) {
      sumAbs += std::fabs(pred[c] - expected[3 * i + c]);
      sumRef += std::fabs(expected[3 * i + c]);
    }
  }
  return float(sumAbs / std::max(sumRef, 1e-9)); // relative mean absolute error
}

Result runScenario(Gpu& g, Scenario sc, uint32_t frames) {
  Result r;
  const char* names[] = { "direct", "indirect", "learn_irradiance", "self_training", "reset" };
  r.name = names[int(sc)];
  Harness h(g);
  check(nrc::vulkan::Context::Create(g.device, g.phys, g.instance, h.ctx), "Create");
  h.configure(sc != Scenario::Indirect, sc == Scenario::LearnIrradiance, false);

  std::mt19937 rng(1234 + int(sc));
  std::vector<Sample> qs;
  const std::vector<float> expected = fillScenario(h, sc, rng, qs);

  nrc::FrameSettings fs;
  fs.maxExpectedAverageRadianceValue = 1.f;
  fs.proportionPrimarySegmentsToTrainOn = 1.f;   // vertex 0 carries the signal
  fs.numTrainingIterations = 4;
  fs.usedTrainingDimensions = h.cs.trainingDimensions;

  NrcConstants constants;
  check(h.ctx->PopulateShaderConstants(constants), "PopulateShaderConstants");
  const float unpack = constants.radianceUnpackMultiplier;

  // Frame 0 without training: prediction of the untrained network.
  nrc::FrameSettings noTrain = fs;
  noTrain.trainTheCache = false;
  h.frame(noTrain, nullptr, nullptr);
  r.errorBefore = evalError(h, expected, unpack);

  double ms = 0.0, gpuMs = 0.0;
  float loss = 0.f;
  for (uint32_t f = 0; f < frames; ++f) {
    // New training paths every frame, as the path tracer produces them.
    fillScenario(h, sc, rng, qs);
    double gms = 0.0;
    ms += h.frame(fs, &loss, &gms);
    gpuMs += gms;
    if (sc == Scenario::Reset && f == frames / 2) {
      const float mid = evalError(h, expected, unpack);
      h.configure(true, false, true); // requestReset
      h.frame(noTrain, nullptr, nullptr);
      const float afterReset = evalError(h, expected, unpack);
      r.note = "error before reset " + std::to_string(mid) + ", right after reset " + std::to_string(afterReset);
      if (!(afterReset > 4.f * mid && afterReset > 0.3f)) {
        r.note += " (reset did not reinitialise the network)";
        r.pass = false;
        r.errorAfter = afterReset;
        h.destroy();
        nrc::vulkan::Context::Destroy(*h.ctx);
        return r;
      }
    }
  }
  // Read the last prediction made with the final weights.
  h.frame(noTrain, nullptr, nullptr);
  r.errorAfter = evalError(h, expected, unpack);
  r.loss = loss;
  r.msPerFrame = ms / frames;
  r.gpuMsPerFrame = gpuMs / frames;
  // Thresholds: the untrained network is far off (>60 %); after training the
  // relative error on unseen points must be small. These are properties of the
  // learned function, not of the API calls.
  const float limit = sc == Scenario::SelfTraining ? 0.12f : 0.08f;
  r.pass = r.errorBefore > 0.6f && r.errorAfter < limit;
  h.destroy();
  check(nrc::vulkan::Context::Destroy(*h.ctx), "Destroy");
  return r;
}

bool runResolve(Gpu& g, std::string& note) {
  // Resolve(AddQueryResultToOutput): output += prefixThroughput * query radiance.
  Harness h(g);
  check(nrc::vulkan::Context::Create(g.device, g.phys, g.instance, h.ctx), "Create");
  h.configure(true, false, false);
  const uint32_t w = h.cs.frameDimensions.x, hgt = h.cs.frameDimensions.y;

  VkImageCreateInfo ii { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
  ii.imageType = VK_IMAGE_TYPE_2D;
  ii.format = VK_FORMAT_R32G32B32A32_SFLOAT;
  ii.extent = { w, hgt, 1 };
  ii.mipLevels = 1;
  ii.arrayLayers = 1;
  ii.samples = VK_SAMPLE_COUNT_1_BIT;
  ii.tiling = VK_IMAGE_TILING_OPTIMAL;
  ii.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  VkImage image;
  VK_CHECK(vkCreateImage(g.device, &ii, nullptr, &image));
  VkMemoryRequirements req;
  vkGetImageMemoryRequirements(g.device, image, &req);
  VkMemoryAllocateInfo alloc { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = findMemory(g, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  VkDeviceMemory mem;
  VK_CHECK(vkAllocateMemory(g.device, &alloc, nullptr, &mem));
  VK_CHECK(vkBindImageMemory(g.device, image, mem, 0));
  VkImageViewCreateInfo vi { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
  vi.image = image;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = ii.format;
  vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
  VkImageView view;
  VK_CHECK(vkCreateImageView(g.device, &vi, nullptr, &view));
  Buffer readback = createBuffer(g, VkDeviceSize(w) * hgt * 16);

  // Query path info: every pixel points at query index = pixel, prefix throughput 0.5.
  auto* qpi = h.data<NrcPackedQueryPathInfo>(nrc::BufferIdx::QueryPathInfo);
  auto* qr = h.data<nrc_float3>(nrc::BufferIdx::QueryRadiance);
  auto* qparams = h.data<NrcRadianceParams>(nrc::BufferIdx::QueryRadianceParams);
  std::mt19937 rng(7);
  for (uint32_t i = 0; i < w * hgt; ++i) {
    qpi[i].prefixThroughput = encodeLogLuv(0.5f, 0.5f, 0.5f);
    qpi[i].queryBufferIndex = (i % 7 == 0) ? 0xFFFFFFFFu : i; // some pixels without a query
    qparams[i] = makeParams(randomSample(rng));
  }
  h.numQueries = w * hgt;

  nrc::FrameSettings fs;
  fs.trainTheCache = false;
  fs.maxExpectedAverageRadianceValue = 2.f;
  h.frame(fs, nullptr, nullptr); // runs inference -> QueryRadiance
  // Overwrite the inferred values with known ones before the resolve.
  for (uint32_t i = 0; i < w * hgt; ++i)
    qr[i] = { 0.25f, 0.5f, float(i % 5) * 0.1f };

  VK_CHECK(vkResetCommandBuffer(h.cmd, 0));
  VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
  VK_CHECK(vkBeginCommandBuffer(h.cmd, &bi));
  check(h.ctx->BeginFrame(h.cmd, fs), "BeginFrame");
  const uint32_t counters[2] = { h.numQueries, 0 };
  vkCmdUpdateBuffer(h.cmd, h.buffers[0].buffer, 0, sizeof(counters), counters);
  VkImageMemoryBarrier ib { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
  ib.srcAccessMask = 0;
  ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  ib.image = image;
  ib.subresourceRange = vi.subresourceRange;
  vkCmdPipelineBarrier(h.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib);
  VkClearColorValue clear {};
  clear.float32[0] = 1.f; clear.float32[1] = 1.f; clear.float32[2] = 1.f; clear.float32[3] = 0.75f;
  vkCmdClearColorImage(h.cmd, image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &vi.subresourceRange);
  VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
  mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  vkCmdPipelineBarrier(h.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
  check(h.ctx->Resolve(h.cmd, view), "Resolve");
  mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  vkCmdPipelineBarrier(h.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
  VkBufferImageCopy copy {};
  copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
  copy.imageExtent = { w, hgt, 1 };
  vkCmdCopyImageToBuffer(h.cmd, image, VK_IMAGE_LAYOUT_GENERAL, readback.buffer, 1, &copy);
  VK_CHECK(vkEndCommandBuffer(h.cmd));
  VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
  si.commandBufferCount = 1;
  si.pCommandBuffers = &h.cmd;
  VK_CHECK(vkQueueSubmit(g.queue, 1, &si, h.fence));
  h.ctx->EndFrame(g.queue);
  VK_CHECK(vkWaitForFences(g.device, 1, &h.fence, VK_TRUE, UINT64_MAX));

  // Expected: 1 + decode(0.5) * q * 2 (radianceUnpackMultiplier); LogLuv is lossy (~0.2 %).
  const float* px = static_cast<const float*>(readback.mapped);
  double maxErr = 0.0;
  for (uint32_t i = 0; i < w * hgt; ++i) {
    const bool has = (i % 7) != 0;
    const float exp[3] = {
      1.f + (has ? 0.5f * 0.25f * 2.f : 0.f),
      1.f + (has ? 0.5f * 0.5f * 2.f : 0.f),
      1.f + (has ? 0.5f * float(i % 5) * 0.1f * 2.f : 0.f) };
    for (int c = 0; c < 3; ++c)
      maxErr = std::max(maxErr, double(std::fabs(px[4 * i + c] - exp[c])));
    maxErr = std::max(maxErr, double(std::fabs(px[4 * i + 3] - 0.75f))); // alpha preserved
  }
  note = "max abs error " + std::to_string(maxErr);

  destroyBuffer(g, readback);
  vkDestroyImageView(g.device, view, nullptr);
  vkDestroyImage(g.device, image, nullptr);
  vkFreeMemory(g.device, mem, nullptr);
  h.destroy();
  nrc::vulkan::Context::Destroy(*h.ctx);
  return maxErr < 0.01;
}

// Cost at a real resolution: one query per pixel at 1920x1080 plus the default
// training load (training dimensions from ComputeIdealTrainingDimensions).
Result runPerf(Gpu& g, uint32_t width, uint32_t height) {
  Result r;
  r.name = "perf_" + std::to_string(width) + "x" + std::to_string(height);
  Harness h(g);
  check(nrc::vulkan::Context::Create(g.device, g.phys, g.instance, h.ctx), "Create");
  h.frameDims = { width, height };
  h.trainDims = nrc::ComputeIdealTrainingDimensions(h.frameDims, 4, 2.15f);
  h.configure(false, true, false);
  std::mt19937 rng(5);
  auto* qparams = h.data<NrcRadianceParams>(nrc::BufferIdx::QueryRadianceParams);
  const uint32_t queries = width * height;
  std::vector<NrcRadianceParams> tmp(queries);
  for (uint32_t q = 0; q < queries; ++q)
    tmp[q] = makeParams(randomSample(rng));
  std::memcpy(qparams, tmp.data(), tmp.size() * sizeof(NrcRadianceParams));
  // Training paths: 3 vertices each, not exited, self-training query after the frame queries.
  auto* info = h.data<NrcPackedTrainingPathInfo>(nrc::BufferIdx::TrainingPathInfo);
  auto* verts = h.data<NrcPackedPathVertex>(nrc::BufferIdx::TrainingPathVertices);
  const uint32_t paths = h.trainDims.x * h.trainDims.y;
  std::vector<NrcPackedPathVertex> vtmp(size_t(paths) * h.cs.maxPathVertices);
  std::vector<NrcPackedTrainingPathInfo> itmp(paths);
  std::vector<NrcRadianceParams> qtmp(paths);
  for (uint32_t p = 0; p < paths; ++p) {
    const float rad[3] = { 0.3f, 0.2f, 0.1f }, thr[3] = { 0.5f, 0.5f, 0.5f };
    for (uint32_t v = 0; v < 3; ++v)
      vtmp[size_t(p) * h.cs.maxPathVertices + v] = makeVertex(randomSample(rng), rad, thr);
    itmp[p].packedData = 3;
    itmp[p].queryBufferIndex = queries + p;
    qtmp[p] = makeParams(randomSample(rng));
  }
  std::memcpy(verts, vtmp.data(), vtmp.size() * sizeof(NrcPackedPathVertex));
  std::memcpy(info, itmp.data(), itmp.size() * sizeof(NrcPackedTrainingPathInfo));
  std::memcpy(qparams + queries, qtmp.data(), qtmp.size() * sizeof(NrcRadianceParams));
  h.numQueries = queries + paths;

  nrc::FrameSettings fs;
  fs.maxExpectedAverageRadianceValue = 2.5f;
  fs.numTrainingIterations = 4;
  double gpu = 0.0, wall = 0.0;
  const uint32_t frames = 60;
  for (uint32_t f = 0; f < frames; ++f) {
    double gms = 0.0;
    wall += h.frame(fs, nullptr, &gms);
    if (f >= 10) gpu += gms; // skip warm-up
  }
  r.gpuMsPerFrame = gpu / (frames - 10);
  r.msPerFrame = wall / frames;
  r.note = std::to_string(queries + paths) + " queries, training " + std::to_string(h.trainDims.x) + "x" +
           std::to_string(h.trainDims.y) + " paths";
  r.pass = r.gpuMsPerFrame > 0.0;
  h.destroy();
  check(nrc::vulkan::Context::Destroy(*h.ctx), "Destroy");
  return r;
}

void logger(const char* msg, nrc::LogLevel level) {
  if (level >= nrc::LogLevel::Info)
    std::printf("  log: %s\n", msg);
}

} // namespace

int main(int argc, char** argv) {
  uint32_t frames = 300;
  const char* jsonPath = nullptr;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--json") == 0 && i + 1 < argc) jsonPath = argv[++i];
    else frames = uint32_t(std::max(1, std::atoi(argv[i])));
  }
  Gpu g = createGpu();
  std::printf("GPU: %s, frames per scenario: %u\n", g.name.c_str(), frames);

  nrc::GlobalSettings gs;
  gs.enableGPUMemoryAllocation = false;
  gs.loggerFn = &logger;
  check(nrc::vulkan::Initialize(gs), "Initialize");
  if (nrc::vulkan::Initialize(gs) != nrc::Status::AlreadyInitialized) {
    std::printf("FAIL second Initialize did not report AlreadyInitialized\n");
    return 1;
  }

  std::vector<Result> results;
  for (Scenario sc : { Scenario::Direct, Scenario::Indirect, Scenario::LearnIrradiance, Scenario::SelfTraining, Scenario::Reset })
    results.push_back(runScenario(g, sc, frames));
  std::string resolveNote;
  Result rr;
  rr.name = "resolve";
  rr.pass = runResolve(g, resolveNote);
  rr.note = resolveNote;
  results.push_back(rr);
  results.push_back(runPerf(g, 1280, 720));
  results.push_back(runPerf(g, 1920, 1080));
  results.push_back(runPerf(g, 3840, 2160));
  nrc::vulkan::Shutdown();

  int failures = 0;
  for (const Result& r : results) {
    std::printf("%s %-16s error untrained %.3f -> trained %.4f, loss %.4f, %.2f ms/frame wall, %.2f ms/frame GPU %s\n",
      r.pass ? "PASS" : "FAIL", r.name.c_str(), r.errorBefore, r.errorAfter, r.loss, r.msPerFrame, r.gpuMsPerFrame, r.note.c_str());
    failures += r.pass ? 0 : 1;
  }
  if (jsonPath) {
    if (FILE* f = std::fopen(jsonPath, "w")) {
      std::fprintf(f, "{\n  \"gpu\": \"%s\",\n  \"frames\": %u,\n  \"results\": [\n", g.name.c_str(), frames);
      for (size_t i = 0; i < results.size(); ++i) {
        const Result& r = results[i];
        std::fprintf(f, "    {\"name\": \"%s\", \"pass\": %s, \"error_untrained\": %.5f, \"error_trained\": %.5f, \"loss\": %.5f, \"ms_wall\": %.3f, \"ms_gpu\": %.3f, \"note\": \"%s\"}%s\n",
          r.name.c_str(), r.pass ? "true" : "false", r.errorBefore, r.errorAfter, r.loss, r.msPerFrame, r.gpuMsPerFrame, r.note.c_str(), i + 1 < results.size() ? "," : "");
      }
      std::fprintf(f, "  ]\n}\n");
      std::fclose(f);
    }
  }
  vkDestroyQueryPool(g.device, g.timestamps, nullptr);
  vkDestroyCommandPool(g.device, g.pool, nullptr);
  vkDestroyDevice(g.device, nullptr);
  vkDestroyInstance(g.instance, nullptr);
  std::printf("%s: %d of %zu scenarios failed\n", failures ? "FAIL" : "PASS", failures, results.size());
  return failures ? 1 : 0;
}
