/*
* RTX IO on Linux: GPU decompression probe (VK_NV_memory_decompression).
*
* Checks whether the NVIDIA Linux driver can decompress RTX Remix .pkg asset
* blobs (RTX IO "GDeflate 1.0", see rtx_io_gdeflate_linux.h) on the GPU, the
* way rtxio.dll does on Windows, and compares the result and the speed with the
* CPU decoder used by the Linux runtime.
*
*   1. Builds test data (a file given on the command line, or synthetic
*      texture-like data), compresses it with the same encoder the Linux
*      packager uses (rtxio_gdeflate::compress).
*   2. Uploads the blob, records one VkDecompressMemoryRegionNV per 64 KiB tile
*      and runs vkCmdDecompressMemoryNV. The extension decodes raw GDeflate 1.0
*      pages (compressed and decompressed size at most 64 KiB each); the chunk
*      header and tile table of the RTX IO stream are parsed on the CPU, which
*      is also what rtxio.dll has to do.
*   3. Reads the result back, compares it byte for byte with the input and
*      with rtxio_gdeflate::decompress (CPU), and prints throughput.
*
* Usage: rtxio_gpu_decompress_probe [input-file] [--repeat N]
* Exit code 0 = GPU output identical to the input and to the CPU decoder.
*/
#include <vulkan/vulkan.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "rtx_render/rtx_io_gdeflate_linux.h"

namespace {

#define VK_CHECK(expr)                                                        \
  do {                                                                        \
    VkResult _r = (expr);                                                     \
    if (_r != VK_SUCCESS) {                                                   \
      std::fprintf(stderr, "FAIL %s -> %d (line %d)\n", #expr, _r, __LINE__); \
      std::exit(2);                                                           \
    }                                                                         \
  } while (0)

struct Buffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceAddress address = 0;
  void* mapped = nullptr;
};

uint32_t findMemoryType(VkPhysicalDevice gpu, uint32_t bits, VkMemoryPropertyFlags flags) {
  VkPhysicalDeviceMemoryProperties props;
  vkGetPhysicalDeviceMemoryProperties(gpu, &props);
  for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
    if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags)
      return i;
  }
  std::fprintf(stderr, "FAIL no memory type for flags 0x%x\n", flags);
  std::exit(2);
}

Buffer createBuffer(VkDevice device, VkPhysicalDevice gpu, VkDeviceSize size,
                    VkBufferUsageFlags usage, VkMemoryPropertyFlags flags) {
  Buffer b;
  VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = size;
  info.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  VK_CHECK(vkCreateBuffer(device, &info, nullptr, &b.buffer));
  VkMemoryRequirements req;
  vkGetBufferMemoryRequirements(device, b.buffer, &req);
  VkMemoryAllocateFlagsInfo flagsInfo = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
  flagsInfo.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
  VkMemoryAllocateInfo alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.pNext = &flagsInfo;
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = findMemoryType(gpu, req.memoryTypeBits, flags);
  VK_CHECK(vkAllocateMemory(device, &alloc, nullptr, &b.memory));
  VK_CHECK(vkBindBufferMemory(device, b.buffer, b.memory, 0));
  VkBufferDeviceAddressInfo addr = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
  addr.buffer = b.buffer;
  b.address = vkGetBufferDeviceAddress(device, &addr);
  if (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
    VK_CHECK(vkMapMemory(device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped));
  return b;
}

void destroyBuffer(VkDevice device, Buffer& b) {
  if (b.mapped) vkUnmapMemory(device, b.memory);
  vkDestroyBuffer(device, b.buffer, nullptr);
  vkFreeMemory(device, b.memory, nullptr);
  b = {};
}

std::vector<uint8_t> makeSyntheticData(size_t size) {
  // Texture-like content: smooth gradients with noise and repeated blocks,
  // compressing roughly like real BCn/RGBA mod textures (ratio ~1.5-3).
  std::vector<uint8_t> data(size);
  uint32_t state = 0x12345678u;
  for (size_t i = 0; i < size; ++i) {
    state = state * 1664525u + 1013904223u;
    const uint8_t noise = static_cast<uint8_t>((state >> 24) & 0x1f);
    const uint8_t base = static_cast<uint8_t>((i / 4096) * 7 + (i % 256));
    data[i] = (i % 3 == 0) ? base : static_cast<uint8_t>(base ^ noise);
  }
  return data;
}

struct ChunkRegion {
  size_t offset;            // of the compressed tile in the blob
  size_t compressedSize;
  size_t decompressedSize;  // 64 KiB, the blob's last tile may be shorter
  size_t dstOffset;
};

// Splits a blob into its tiles (layout in rtx_io_gdeflate_linux.h).
bool parseChunks(const std::vector<uint8_t>& blob, size_t uncompressedSize,
                 std::vector<ChunkRegion>& out) {
  using namespace dxvk::rtxio_gdeflate;
  size_t offset = 0;
  while (offset < blob.size()) {
    if (offset + 8 > blob.size()) return false;
    const uint8_t* p = blob.data() + offset;
    if (p[0] != 4 || p[1] != (4 ^ 0xff)) return false;
    uint16_t firstTile;
    uint32_t bits;
    std::memcpy(&firstTile, p + 2, 2);
    std::memcpy(&bits, p + 4, 4);
    const uint32_t numTiles = (bits >> 4) & 0x3ff;
    const uint32_t lastTileSize = bits >> 14;
    if ((bits & 0xf) != 6 || numTiles == 0 || numTiles > kMaxTilesPerChunk) return false;
    (void) lastTileSize;
    const uint32_t* table = reinterpret_cast<const uint32_t*>(p + 8);
    const size_t dataStart = offset + 8 + size_t(numTiles) * 4;
    for (uint32_t t = 0; t < numTiles; ++t) {
      const size_t begin = t == 0 ? 0 : table[t];
      const size_t end = t + 1 < numTiles ? table[t + 1] : (numTiles > 1 ? table[numTiles - 1] : 0) + table[0];
      const size_t dstOffset = (size_t(firstTile) + t) * kTileSize;
      if (dstOffset >= uncompressedSize || end < begin || end - begin > kTileSize) return false;
      const size_t decompressed = std::min(kTileSize, uncompressedSize - dstOffset);
      out.push_back({dataStart + begin, end - begin, decompressed, dstOffset});
    }
    offset += kChunkStride;
  }
  return true;
}

double ms(std::chrono::steady_clock::duration d) {
  return std::chrono::duration<double, std::milli>(d).count();
}

}  // namespace

int main(int argc, char** argv) {
  std::string inputPath;
  int repeat = 5;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--repeat") && i + 1 < argc) repeat = std::max(1, std::atoi(argv[++i]));
    else inputPath = argv[i];
  }

  std::vector<uint8_t> input;
  if (!inputPath.empty()) {
    std::ifstream f(inputPath, std::ios::binary);
    input.assign(std::istreambuf_iterator<char>(f), {});
  } else {
    input = makeSyntheticData(64 * 1024 * 1024 + 12345);  // non-tile-aligned tail on purpose
  }
  if (input.empty()) {
    std::fprintf(stderr, "FAIL empty input\n");
    return 2;
  }

  const unsigned workers = std::max(1u, std::thread::hardware_concurrency());
  std::vector<uint8_t> blob;
  if (!dxvk::rtxio_gdeflate::compress(input.data(), input.size(), 9, workers, blob)) {
    std::fprintf(stderr, "FAIL CPU compression\n");
    return 2;
  }
  std::vector<ChunkRegion> chunks;
  if (!parseChunks(blob, input.size(), chunks)) {
    std::fprintf(stderr, "FAIL chunk parse\n");
    return 2;
  }
  std::printf("input %zu bytes, blob %zu bytes, %zu tiles\n", input.size(), blob.size(), chunks.size());

  // CPU reference (the runtime's current backend).
  std::vector<uint8_t> cpuOut(input.size());
  auto t0 = std::chrono::steady_clock::now();
  bool cpuOk = true;
  for (int r = 0; r < repeat; ++r)
    cpuOk &= dxvk::rtxio_gdeflate::decompress(blob.data(), blob.size(), cpuOut.data(), cpuOut.size(), workers);
  const double cpuMs = ms(std::chrono::steady_clock::now() - t0) / repeat;
  cpuOk &= cpuOut == input;

  // ------------------------------------------------------------- Vulkan
  VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "rtxio_gpu_decompress_probe";
  app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ici.pApplicationInfo = &app;
  VkInstance instance;
  VK_CHECK(vkCreateInstance(&ici, nullptr, &instance));

  uint32_t gpuCount = 0;
  vkEnumeratePhysicalDevices(instance, &gpuCount, nullptr);
  std::vector<VkPhysicalDevice> gpus(gpuCount);
  vkEnumeratePhysicalDevices(instance, &gpuCount, gpus.data());
  VkPhysicalDevice gpu = VK_NULL_HANDLE;
  for (VkPhysicalDevice candidate : gpus) {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(candidate, &props);
    if (props.vendorID == 0x10de) { gpu = candidate; std::printf("GPU %s\n", props.deviceName); break; }
  }
  if (gpu == VK_NULL_HANDLE) { std::fprintf(stderr, "FAIL no NVIDIA GPU\n"); return 2; }

  VkPhysicalDeviceMemoryDecompressionFeaturesNV decompFeatures = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_DECOMPRESSION_FEATURES_NV};
  VkPhysicalDeviceVulkan12Features v12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  v12.pNext = &decompFeatures;
  VkPhysicalDeviceFeatures2 features2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  features2.pNext = &v12;
  vkGetPhysicalDeviceFeatures2(gpu, &features2);
  VkPhysicalDeviceMemoryDecompressionPropertiesNV decompProps = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_DECOMPRESSION_PROPERTIES_NV};
  VkPhysicalDeviceProperties2 props2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
  props2.pNext = &decompProps;
  vkGetPhysicalDeviceProperties2(gpu, &props2);
  std::printf("memoryDecompression=%u methods=0x%llx maxIndirectCount=%llu bufferDeviceAddress=%u\n",
              decompFeatures.memoryDecompression,
              (unsigned long long) decompProps.decompressionMethods,
              (unsigned long long) decompProps.maxDecompressionIndirectCount,
              v12.bufferDeviceAddress);
  if (!decompFeatures.memoryDecompression ||
      !(decompProps.decompressionMethods & VK_MEMORY_DECOMPRESSION_METHOD_GDEFLATE_1_0_BIT_NV)) {
    std::fprintf(stderr, "FAIL GDeflate 1.0 GPU decompression not supported\n");
    return 3;
  }

  uint32_t qfCount = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qfCount, nullptr);
  std::vector<VkQueueFamilyProperties> qfs(qfCount);
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qfCount, qfs.data());
  uint32_t family = UINT32_MAX;
  for (uint32_t i = 0; i < qfCount; ++i)
    if (qfs[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { family = i; break; }
  const float priority = 1.0f;
  VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  qci.queueFamilyIndex = family;
  qci.queueCount = 1;
  qci.pQueuePriorities = &priority;

  VkPhysicalDeviceMemoryDecompressionFeaturesNV enableDecomp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_DECOMPRESSION_FEATURES_NV};
  enableDecomp.memoryDecompression = VK_TRUE;
  VkPhysicalDeviceVulkan12Features enable12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  enable12.bufferDeviceAddress = VK_TRUE;
  enable12.pNext = &enableDecomp;
  const char* extensions[] = {VK_NV_MEMORY_DECOMPRESSION_EXTENSION_NAME};
  VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  dci.pNext = &enable12;
  dci.queueCreateInfoCount = 1;
  dci.pQueueCreateInfos = &qci;
  dci.enabledExtensionCount = 1;
  dci.ppEnabledExtensionNames = extensions;
  VkDevice device;
  VK_CHECK(vkCreateDevice(gpu, &dci, nullptr, &device));
  VkQueue queue;
  vkGetDeviceQueue(device, family, 0, &queue);
  auto pfnDecompress = reinterpret_cast<PFN_vkCmdDecompressMemoryNV>(
      vkGetDeviceProcAddr(device, "vkCmdDecompressMemoryNV"));
  if (!pfnDecompress) { std::fprintf(stderr, "FAIL vkCmdDecompressMemoryNV missing\n"); return 3; }

  // Tile data in the stream has no alignment guarantee, while region source
  // addresses must be aligned: lay the tiles out at 16-byte boundaries.
  std::vector<uint8_t> packed;
  for (ChunkRegion& c : chunks) {
    const size_t at = (packed.size() + 15) & ~size_t(15);
    packed.resize(at + c.compressedSize);
    std::memcpy(packed.data() + at, blob.data() + c.offset, c.compressedSize);
    c.offset = at;
  }
  Buffer src = createBuffer(device, gpu, packed.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  std::memcpy(src.mapped, packed.data(), packed.size());
  Buffer dst = createBuffer(device, gpu, input.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  Buffer readback = createBuffer(device, gpu, input.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                 VK_MEMORY_PROPERTY_HOST_CACHED_BIT);

  std::vector<VkDecompressMemoryRegionNV> regions;
  for (const ChunkRegion& c : chunks) {
    VkDecompressMemoryRegionNV r = {};
    r.srcAddress = src.address + c.offset;
    r.dstAddress = dst.address + c.dstOffset;
    r.compressedSize = c.compressedSize;
    r.decompressedSize = c.decompressedSize;
    r.decompressionMethod = VK_MEMORY_DECOMPRESSION_METHOD_GDEFLATE_1_0_BIT_NV;
    regions.push_back(r);
  }

  VkQueryPoolCreateInfo qpci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
  qpci.queryCount = 2;
  VkQueryPool queries;
  VK_CHECK(vkCreateQueryPool(device, &qpci, nullptr, &queries));

  VkCommandPoolCreateInfo cpci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  cpci.queueFamilyIndex = family;
  cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  VkCommandPool pool;
  VK_CHECK(vkCreateCommandPool(device, &cpci, nullptr, &pool));
  VkCommandBufferAllocateInfo cbai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  cbai.commandPool = pool;
  cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cbai.commandBufferCount = 1;
  VkCommandBuffer cmd;
  VK_CHECK(vkAllocateCommandBuffers(device, &cbai, &cmd));
  VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkFence fence;
  VK_CHECK(vkCreateFence(device, &fci, nullptr, &fence));

  double gpuMs = 0.0, wallMs = 0.0;
  for (int r = 0; r < repeat; ++r) {
    VK_CHECK(vkResetCommandBuffer(cmd, 0));
    VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &begin));
    vkCmdResetQueryPool(cmd, queries, 0, 2);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queries, 0);
    pfnDecompress(cmd, static_cast<uint32_t>(regions.size()), regions.data());
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 1);
    VkMemoryBarrier barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 1, &barrier, 0, nullptr, 0, nullptr);
    if (r == repeat - 1) {
      VkBufferCopy copy = {0, 0, input.size()};
      vkCmdCopyBuffer(cmd, dst.buffer, readback.buffer, 1, &copy);
    }
    VK_CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    auto w0 = std::chrono::steady_clock::now();
    VK_CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    VK_CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
    wallMs += ms(std::chrono::steady_clock::now() - w0);
    VK_CHECK(vkResetFences(device, 1, &fence));
    uint64_t stamps[2] = {};
    VK_CHECK(vkGetQueryPoolResults(device, queries, 0, 2, sizeof(stamps), stamps, sizeof(uint64_t),
                                   VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    gpuMs += double(stamps[1] - stamps[0]) * props2.properties.limits.timestampPeriod / 1.0e6;
  }
  gpuMs /= repeat;
  wallMs /= repeat;

  const uint8_t* gpuOut = static_cast<const uint8_t*>(readback.mapped);
  size_t firstDiff = input.size();
  for (size_t i = 0; i < input.size(); ++i)
    if (gpuOut[i] != input[i]) { firstDiff = i; break; }
  const bool gpuOk = firstDiff == input.size();

  const double mib = double(input.size()) / (1024.0 * 1024.0);
  std::printf("CPU decode (%u threads): %.2f ms, %.0f MiB/s, match=%d\n", workers, cpuMs, mib / (cpuMs / 1000.0), cpuOk ? 1 : 0);
  std::printf("GPU decode (VK_NV_memory_decompression): %.3f ms GPU, %.2f ms submit+wait, %.0f MiB/s, match=%d",
              gpuMs, wallMs, mib / (gpuMs / 1000.0), gpuOk ? 1 : 0);
  if (!gpuOk) std::printf(" first difference at byte %zu", firstDiff);
  std::printf("\n");

  vkDestroyFence(device, fence, nullptr);
  vkDestroyCommandPool(device, pool, nullptr);
  vkDestroyQueryPool(device, queries, nullptr);
  destroyBuffer(device, readback);
  destroyBuffer(device, dst);
  destroyBuffer(device, src);
  vkDestroyDevice(device, nullptr);
  vkDestroyInstance(instance, nullptr);

  std::printf(gpuOk && cpuOk ? "PROBE PASS\n" : "PROBE FAIL\n");
  return gpuOk && cpuOk ? 0 : 1;
}
