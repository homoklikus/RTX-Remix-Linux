// Microbenchmark for the NRC optimisation study (stage 5, section 7): GPU time and accuracy of
// the NRC network evaluation (64 inputs, 3 x 64 hidden ReLU, 3 outputs) with
//   fp32  - the shared-memory fp32 layer scheme used by rtx_render/nrc_linux (baseline),
//   coop  - VK_KHR_cooperative_matrix (Tensor Cores), fp16 operands, fp32 accumulation.
// Plain Vulkan, independent of Remix. Inputs are random features in [0,1) (the hash-grid
// encoding is not part of this benchmark), weights He-initialised random values.
// Prints median GPU ms per evaluation of N samples and the output difference coop vs fp32.
// Usage: nrc_mlp_bench [N ...]   (default: 921600 3686400)
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "nrc_mlp_bench_fp32.h"
#include "nrc_mlp_bench_coopmat.h"

#define VK_CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { std::fprintf(stderr, "%s failed: %d (line %d)\n", #x, int(r_), __LINE__); std::exit(2); } } while (0)

namespace {
VkPhysicalDevice phys; VkDevice dev; VkQueue queue; uint32_t family = 0; VkPhysicalDeviceMemoryProperties memProps; float tsPeriod = 1.f;

struct Buf { VkBuffer b = VK_NULL_HANDLE; VkDeviceMemory m = VK_NULL_HANDLE; void* p = nullptr; VkDeviceSize size = 0; };

Buf makeBuf(VkDeviceSize size) {
  Buf r; r.size = std::max<VkDeviceSize>(size, 16);
  VkBufferCreateInfo bi {}; bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; bi.size = r.size; bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  VK_CHECK(vkCreateBuffer(dev, &bi, nullptr, &r.b));
  VkMemoryRequirements req; vkGetBufferMemoryRequirements(dev, r.b, &req);
  VkMemoryAllocateInfo ai {}; ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO; ai.allocationSize = req.size; ai.memoryTypeIndex = UINT32_MAX;
  const VkMemoryPropertyFlags want[2] = { VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT };
  for (VkMemoryPropertyFlags f : want) {
    for (uint32_t i = 0; i < memProps.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; ++i)
      if ((req.memoryTypeBits & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & f) == f) ai.memoryTypeIndex = i;
    if (ai.memoryTypeIndex != UINT32_MAX) break;
  }
  VK_CHECK(vkAllocateMemory(dev, &ai, nullptr, &r.m));
  VK_CHECK(vkBindBufferMemory(dev, r.b, r.m, 0));
  VK_CHECK(vkMapMemory(dev, r.m, 0, VK_WHOLE_SIZE, 0, &r.p));
  return r;
}

uint16_t toHalf(float f) {
  uint32_t x; std::memcpy(&x, &f, 4);
  uint32_t sign = (x >> 16) & 0x8000u; int32_t e = int32_t((x >> 23) & 0xff) - 127 + 15; uint32_t m = x & 0x7fffffu;
  if (e <= 0) return uint16_t(sign);
  if (e >= 31) return uint16_t(sign | 0x7c00u);
  uint32_t h = sign | (uint32_t(e) << 10) | (m >> 13);
  uint32_t rem = m & 0x1fffu;
  if (rem > 0x1000u || (rem == 0x1000u && (h & 1u))) ++h;   // round to nearest even
  return uint16_t(h);
}
}  // namespace

int main(int argc, char** argv) {
  std::vector<uint32_t> sizes;
  for (int i = 1; i < argc; ++i) sizes.push_back(uint32_t(std::atoi(argv[i])));
  if (sizes.empty()) sizes = { 921600u, 3686400u };

  VkApplicationInfo app {}; app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO; app.apiVersion = VK_API_VERSION_1_3; app.pApplicationName = "nrc_mlp_bench";
  VkInstanceCreateInfo ici {}; ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO; ici.pApplicationInfo = &app;
  VkInstance inst; VK_CHECK(vkCreateInstance(&ici, nullptr, &inst));
  uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, nullptr); std::vector<VkPhysicalDevice> ds(n); vkEnumeratePhysicalDevices(inst, &n, ds.data());
  VkPhysicalDeviceProperties props {};
  for (auto d : ds) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(d, &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) { phys = d; props = p; } }
  if (!phys) { std::fprintf(stderr, "no discrete GPU\n"); return 2; }
  tsPeriod = props.limits.timestampPeriod;
  vkGetPhysicalDeviceMemoryProperties(phys, &memProps);
  std::printf("GPU %s, driver %u.%u\n", props.deviceName, props.driverVersion >> 22, (props.driverVersion >> 14) & 0xff);

  auto getProps = reinterpret_cast<PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR>(
    vkGetInstanceProcAddr(inst, "vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR"));
  bool has16 = false;
  if (getProps) {
    uint32_t c = 0; getProps(phys, &c, nullptr);
    std::vector<VkCooperativeMatrixPropertiesKHR> cp(c);
    for (auto& e : cp) { e = {}; e.sType = VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_PROPERTIES_KHR; }
    getProps(phys, &c, cp.data());
    for (auto& p : cp)
      if (p.MSize == 16 && p.NSize == 16 && p.KSize == 16 && p.AType == VK_COMPONENT_TYPE_FLOAT16_KHR && p.BType == VK_COMPONENT_TYPE_FLOAT16_KHR &&
          p.CType == VK_COMPONENT_TYPE_FLOAT32_KHR && p.ResultType == VK_COMPONENT_TYPE_FLOAT32_KHR && p.scope == VK_SCOPE_SUBGROUP_KHR) has16 = true;
  }
  std::printf("cooperative matrix 16x16x16 fp16*fp16+fp32 (subgroup): %s\n", has16 ? "yes" : "no");
  if (!has16) return 3;

  uint32_t qc = 0; vkGetPhysicalDeviceQueueFamilyProperties(phys, &qc, nullptr); std::vector<VkQueueFamilyProperties> qp(qc); vkGetPhysicalDeviceQueueFamilyProperties(phys, &qc, qp.data());
  for (uint32_t i = 0; i < qc; ++i) if (qp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { family = i; break; }

  VkPhysicalDeviceCooperativeMatrixFeaturesKHR cm {}; cm.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR; cm.cooperativeMatrix = VK_TRUE;
  VkPhysicalDeviceVulkan11Features v11 {}; v11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES; v11.storageBuffer16BitAccess = VK_TRUE; v11.pNext = &cm;
  VkPhysicalDeviceVulkan12Features v12 {}; v12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES; v12.shaderFloat16 = VK_TRUE; v12.vulkanMemoryModel = VK_TRUE; v12.pNext = &v11;
  VkPhysicalDeviceFeatures2 f2 {}; f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2; f2.pNext = &v12;
  const float prio = 1.f;
  VkDeviceQueueCreateInfo dq {}; dq.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO; dq.queueFamilyIndex = family; dq.queueCount = 1; dq.pQueuePriorities = &prio;
  const char* exts[] = { VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME };
  VkDeviceCreateInfo dci {}; dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO; dci.pNext = &f2; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &dq; dci.enabledExtensionCount = 1; dci.ppEnabledExtensionNames = exts;
  VK_CHECK(vkCreateDevice(phys, &dci, nullptr, &dev));
  vkGetDeviceQueue(dev, family, 0, &queue);

  // network
  std::mt19937 rng(12345);
  std::normal_distribution<float> nd(0.f, 1.f);
  std::vector<float> w32(13520, 0.f);
  std::vector<uint16_t> w16(13312, 0);
  std::vector<float> bias(4 * 16 * 64, 0.f);
  const uint32_t off32[4] = { 0, 4160, 8320, 12480 }, offB32[4] = { 4096, 8256, 12416, 13504 }, off16[4] = { 0, 4096, 8192, 12288 };
  for (int l = 0; l < 4; ++l) {
    const uint32_t outs = l < 3 ? 64 : 16, used = l < 3 ? 64 : 3;
    const float s = std::sqrt(2.f / 64.f);
    for (uint32_t i = 0; i < 64; ++i)
      for (uint32_t o = 0; o < outs; ++o) {
        const float v = o < used ? s * nd(rng) : 0.f;
        w32[off32[l] + i * outs + o] = v;
        w16[off16[l] + i * outs + o] = toHalf(v);
      }
    for (uint32_t o = 0; o < used; ++o) {
      const float b = 0.05f * nd(rng);
      w32[offB32[l] + o] = b;
      for (int r = 0; r < 16; ++r) bias[l * 1024 + r * 64 + o] = b;
    }
  }
  const uint32_t maxN = *std::max_element(sizes.begin(), sizes.end());
  Buf in = makeBuf(VkDeviceSize(maxN) * 64 * 4), bw32 = makeBuf(w32.size() * 4), bw16 = makeBuf(w16.size() * 2), bb = makeBuf(bias.size() * 4);
  Buf out32 = makeBuf(VkDeviceSize(maxN) * 12), out16 = makeBuf(VkDeviceSize(maxN) * 12);
  {
    std::uniform_real_distribution<float> ud(0.f, 1.f);
    float* p = static_cast<float*>(in.p);
    for (size_t i = 0; i < size_t(maxN) * 64; ++i) p[i] = ud(rng);
  }
  std::memcpy(bw32.p, w32.data(), w32.size() * 4); std::memcpy(bw16.p, w16.data(), w16.size() * 2); std::memcpy(bb.p, bias.data(), bias.size() * 4);

  VkDescriptorSetLayoutBinding binds[5];
  for (uint32_t i = 0; i < 5; ++i) binds[i] = { i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
  VkDescriptorSetLayoutCreateInfo dl {}; dl.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO; dl.bindingCount = 5; dl.pBindings = binds;
  VkDescriptorSetLayout dsl; VK_CHECK(vkCreateDescriptorSetLayout(dev, &dl, nullptr, &dsl));
  VkPushConstantRange pcr { VK_SHADER_STAGE_COMPUTE_BIT, 0, 4 };
  VkPipelineLayoutCreateInfo pl {}; pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO; pl.setLayoutCount = 1; pl.pSetLayouts = &dsl; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pcr;
  VkPipelineLayout layout; VK_CHECK(vkCreatePipelineLayout(dev, &pl, nullptr, &layout));
  auto makePipe = [&](const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo sm {}; sm.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO; sm.codeSize = size; sm.pCode = code;
    VkShaderModule mod; VK_CHECK(vkCreateShaderModule(dev, &sm, nullptr, &mod));
    VkComputePipelineCreateInfo cp {}; cp.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cp.stage.module = mod; cp.stage.pName = "main";
    cp.layout = layout;
    VkPipeline p; VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cp, nullptr, &p));
    vkDestroyShaderModule(dev, mod, nullptr);
    return p;
  };
  VkPipeline pFp32 = makePipe(nrc_mlp_bench_fp32, sizeof(nrc_mlp_bench_fp32));
  VkPipeline pCoop = makePipe(nrc_mlp_bench_coopmat, sizeof(nrc_mlp_bench_coopmat));

  VkDescriptorPoolSize ps { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 10 };
  VkDescriptorPoolCreateInfo dpi {}; dpi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO; dpi.maxSets = 2; dpi.poolSizeCount = 1; dpi.pPoolSizes = &ps;
  VkDescriptorPool dp; VK_CHECK(vkCreateDescriptorPool(dev, &dpi, nullptr, &dp));
  VkDescriptorSet sets[2]; VkDescriptorSetLayout dsls[2] = { dsl, dsl };
  VkDescriptorSetAllocateInfo dai {}; dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO; dai.descriptorPool = dp; dai.descriptorSetCount = 2; dai.pSetLayouts = dsls;
  VK_CHECK(vkAllocateDescriptorSets(dev, &dai, sets));
  for (int s = 0; s < 2; ++s) {
    VkDescriptorBufferInfo bi[5] = { { in.b, 0, VK_WHOLE_SIZE }, { bw32.b, 0, VK_WHOLE_SIZE }, { s ? out16.b : out32.b, 0, VK_WHOLE_SIZE },
                                     { bw16.b, 0, VK_WHOLE_SIZE }, { bb.b, 0, VK_WHOLE_SIZE } };
    VkWriteDescriptorSet wr[5];
    for (uint32_t i = 0; i < 5; ++i) { wr[i] = {}; wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wr[i].dstSet = sets[s]; wr[i].dstBinding = i; wr[i].descriptorCount = 1; wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wr[i].pBufferInfo = &bi[i]; }
    vkUpdateDescriptorSets(dev, 5, wr, 0, nullptr);
  }

  VkCommandPoolCreateInfo cpi {}; cpi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO; cpi.queueFamilyIndex = family; cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  VkCommandPool pool; VK_CHECK(vkCreateCommandPool(dev, &cpi, nullptr, &pool));
  VkCommandBufferAllocateInfo cai {}; cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO; cai.commandPool = pool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
  VkCommandBuffer cmd; VK_CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
  const uint32_t reps = 30;
  VkQueryPoolCreateInfo qpi {}; qpi.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO; qpi.queryType = VK_QUERY_TYPE_TIMESTAMP; qpi.queryCount = 2 * reps;
  VkQueryPool qpool; VK_CHECK(vkCreateQueryPool(dev, &qpi, nullptr, &qpool));

  auto run = [&](VkPipeline p, VkDescriptorSet set, uint32_t count, uint32_t samplesPerGroup) {
    VkCommandBufferBeginInfo bi {}; bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));
    vkCmdResetQueryPool(cmd, qpool, 0, 2 * reps);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &count);
    VkMemoryBarrier mb {}; mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER; mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    for (uint32_t r = 0; r < reps; ++r) {
      vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qpool, 2 * r);
      vkCmdDispatch(cmd, (count + samplesPerGroup - 1) / samplesPerGroup, 1, 1);
      vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 2 * r + 1);
      vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    }
    VK_CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo si {}; si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO; si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
    VK_CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE)); VK_CHECK(vkQueueWaitIdle(queue));
    std::vector<uint64_t> ts(2 * reps);
    VK_CHECK(vkGetQueryPoolResults(dev, qpool, 0, 2 * reps, ts.size() * 8, ts.data(), 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    std::vector<double> ms;
    for (uint32_t r = 2; r < reps; ++r) ms.push_back(double(ts[2 * r + 1] - ts[2 * r]) * tsPeriod * 1e-6);  // first two: warm-up
    std::sort(ms.begin(), ms.end());
    return ms[ms.size() / 2];
  };

  for (uint32_t count : sizes) {
    const double t32 = run(pFp32, sets[0], count, 64);
    const double t16 = run(pCoop, sets[1], count, 64);
    const float* a = static_cast<const float*>(out32.p); const float* b = static_cast<const float*>(out16.p);
    double maxAbs = 0, sumAbs = 0, sumRef = 0, maxRel = 0;
    for (size_t i = 0; i < size_t(count) * 3; ++i) {
      const double d = std::fabs(double(a[i]) - double(b[i]));
      maxAbs = std::max(maxAbs, d); sumAbs += d; sumRef += std::fabs(a[i]);
      maxRel = std::max(maxRel, d / std::max(1e-3, std::fabs(double(a[i]))));
    }
    std::printf("N=%u  fp32 %.4f ms  coopmat %.4f ms  speed-up %.2fx  |coop-fp32| mean %.3e (relative to mean |out| %.3e), max %.3e, max rel %.3e\n",
                count, t32, t16, t32 / t16, sumAbs / (double(count) * 3), sumAbs / std::max(1e-12, sumRef), maxAbs, maxRel);
  }
  vkDeviceWaitIdle(dev);
  return 0;
}
