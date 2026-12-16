// RTX IO (Linux): loading complete .pkg packages through the runtime.
//
// Loads every asset of a package into GPU resources twice:
//   1. through RtxIo (rtx_io_linux.cpp) exactly as the texture and geometry
//      loaders schedule it (per layer, loose mips one by one, packed mip tail
//      at once), with GPU or CPU decompression depending on the device and
//      DXVK_RTXIO_FORCE_CPU_DECODING;
//   2. through the classic loader path: AssetData::data() (CPU decoding with
//      checksum) + staging upload.
// Then it reads every GPU resource back and compares it byte for byte with the
// classic path and with the source files (DDS pixel data after the header,
// raw files as is). With a damaged package it checks that RTX IO rejects the
// damaged blobs (hasFailed) and the classic path throws.
//
// Usage: rtxio_load_benchmark <pkg_dir> <source_dir> [<damaged_pkg_dir>]
// Environment: DXVK_USE_RTXIO=1 (required), DXVK_RTXIO_FORCE_CPU_DECODING=1
// (optional), RTXIO_BENCH_REPEAT=N (default 3).
#include "dxvk_instance.h"
#include "dxvk_adapter.h"
#include "dxvk_device.h"
#include "dxvk_context.h"
#include "dxvk_format.h"
#include "dxvk_util.h"
#include "dxvk_native_runtime.h"
#include "rtx_render/rtx_io.h"
#include "rtx_render/rtx_asset_data_manager.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace dxvk;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

double ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

std::vector<uint8_t> readAll(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

size_t ddsHeaderSize(const std::vector<uint8_t>& b) {
  if (b.size() < 128 || std::memcmp(b.data(), "DDS ", 4) != 0) return 0;
  return 128 + (std::memcmp(b.data() + 84, "DX10", 4) == 0 ? 20 : 0);
}

size_t levelSize(const AssetInfo& info, uint32_t level) {
  const VkExtent3D ext = util::computeMipLevelExtent(info.extent, level);
  return util::computeImageDataSize(info.format, ext);
}

struct Asset {
  std::string name;
  Rc<AssetData> data;
  Rc<DxvkImage> image;
  Rc<DxvkBuffer> buffer;
  uint64_t syncpt = 0;
  bool enqueueFailed = false;
};

Rc<DxvkImage> createImage(DxvkDevice* device, const AssetInfo& info) {
  DxvkImageCreateInfo desc {};
  desc.type = VK_IMAGE_TYPE_2D;
  desc.format = info.format;
  desc.sampleCount = VK_SAMPLE_COUNT_1_BIT;
  desc.extent = info.extent;
  desc.numLayers = info.numLayers;
  desc.mipLevels = info.mipLevels;
  desc.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  desc.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  desc.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
  desc.tiling = VK_IMAGE_TILING_OPTIMAL;
  desc.layout = VK_IMAGE_LAYOUT_UNDEFINED;  // as the RTX IO texture loader allocates them
  return device->createImage(desc, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                             DxvkMemoryStats::Category::RTXMaterialTexture, "rtxio bench image");
}

Rc<DxvkBuffer> createBuffer(DxvkDevice* device, VkDeviceSize size, bool hostVisible) {
  DxvkBufferCreateInfo info {};
  info.size = std::max<VkDeviceSize>(size, 4);
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
  info.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_READ_BIT | VK_ACCESS_HOST_WRITE_BIT;
  return device->createBuffer(info,
    hostVisible ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
                : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
    DxvkMemoryStats::Category::RTXBuffer, "rtxio bench buffer");
}

// Same scheduling as scheduleImageLayerUpdateRtxIo() / RtxIoBufferDataUpdate().
bool enqueueAsset(DxvkDevice* device, Asset& a) {
  auto& rtxio = RtxIo::get();
  const AssetInfo& info = a.data->info();
  RtxIo::Handle file;
  if (!rtxio.openFile(info.filename, &file)) return false;

  if (info.type == AssetType::Buffer) {
    a.buffer = createBuffer(device, info.extent.width, false);
    RtxIo::FileSource src { file, 0, 0, info.compression != AssetCompression::None };
    a.data->placement(0, 0, 0, src.offset, src.size);
    src.hasCrc32 = a.data->checksum(0, 0, 0, src.crc32);
    a.syncpt = std::max(a.syncpt, rtxio.enqueueRead(RtxIo::BufferDest { a.buffer, 0, info.extent.width }, src));
    return rtxio.isSyncpointValid(a.syncpt);
  }

  a.image = createImage(device, info);
  const uint32_t tailMipLevels = info.mininumLevelsToUpload;
  for (uint32_t layer = 0; layer < info.numLayers; ++layer) {
    if (info.compression != AssetCompression::None) {
      RtxIo::FileSource src { file, 0, 0, true };
      RtxIo::ImageDest dst { a.image, uint16_t(layer), 0, 1 };
      for (uint32_t n = 0; n < info.mipLevels; ++n) {
        const bool isTail = info.mipLevels - n <= tailMipLevels;
        a.data->placement(layer, 0, n, src.offset, src.size);
        src.hasCrc32 = a.data->checksum(layer, 0, n, src.crc32);
        dst.startMip = uint16_t(n);
        dst.count = uint16_t(isTail ? tailMipLevels : 1);
        const uint64_t s = rtxio.enqueueRead(dst, src);
        if (!rtxio.isSyncpointValid(s)) return false;
        a.syncpt = std::max(a.syncpt, s);
        if (isTail) break;
      }
    } else {
      uint64_t offset; size_t size;
      a.data->placement(layer, 0, 0, offset, size);
      for (uint32_t n = 1; n < info.mipLevels; ++n) {
        uint64_t o; size_t s;
        a.data->placement(layer, 0, n, o, s);
        size += s;
      }
      RtxIo::FileSource src { file, offset, size, false };
      RtxIo::ImageDest dst { a.image, uint16_t(layer), 0, uint16_t(info.mipLevels) };
      const uint64_t s = rtxio.enqueueRead(dst, src);
      if (!rtxio.isSyncpointValid(s)) return false;
      a.syncpt = std::max(a.syncpt, s);
    }
  }
  return true;
}

// Classic path: CPU decode through AssetData::data(), then a staging upload.
size_t loadClassic(DxvkDevice* device, DxvkContext* ctx, Asset& a, std::vector<Rc<DxvkBuffer>>& keep) {
  const AssetInfo& info = a.data->info();
  size_t bytes = 0;
  if (info.type == AssetType::Buffer) {
    const auto* p = static_cast<const uint8_t*>(a.data->data(0, 0));
    auto staging = createBuffer(device, info.extent.width, true);
    std::memcpy(staging->mapPtr(0), p, info.extent.width);
    a.buffer = createBuffer(device, info.extent.width, false);
    ctx->copyBuffer(a.buffer, 0, staging, 0, info.extent.width);
    keep.push_back(staging);
    a.data->evictCache(0, 0);
    return info.extent.width;
  }
  a.image = createImage(device, info);
  for (uint32_t layer = 0; layer < info.numLayers; ++layer) {
    for (uint32_t level = 0; level < info.mipLevels; ++level) {
      const size_t n = levelSize(info, level);
      const auto* p = static_cast<const uint8_t*>(a.data->data(int(layer), int(level)));
      auto staging = createBuffer(device, n, true);
      std::memcpy(staging->mapPtr(0), p, n);
      ctx->copyBufferToImage(a.image, { VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1 }, { 0, 0, 0 },
                             util::computeMipLevelExtent(info.extent, level), staging, 0, 0, 0);
      keep.push_back(staging);
      bytes += n;
    }
    for (uint32_t level = 0; level < info.mipLevels; ++level) {
      a.data->evictCache(int(layer), int(level));
    }
  }
  return bytes;
}

std::vector<uint8_t> readBack(DxvkDevice* device, DxvkContext* ctx, const Asset& a) {
  const AssetInfo& info = a.data->info();
  size_t total = 0;
  if (a.buffer != nullptr && a.image == nullptr) total = info.extent.width;
  else for (uint32_t l = 0; l < info.mipLevels; ++l) total += levelSize(info, l) * info.numLayers;
  auto rb = createBuffer(device, total, true);
  if (a.image == nullptr) {
    ctx->copyBuffer(rb, 0, a.buffer, 0, total);
  } else {
    size_t offset = 0;
    for (uint32_t layer = 0; layer < info.numLayers; ++layer) {
      for (uint32_t level = 0; level < info.mipLevels; ++level) {
        ctx->copyImageToBuffer(rb, offset, 0, 0, a.image, { VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1 },
                               { 0, 0, 0 }, util::computeMipLevelExtent(info.extent, level));
        offset += levelSize(info, level);
      }
    }
  }
  ctx->flushCommandList();
  device->waitForIdle();
  const auto* p = static_cast<const uint8_t*>(rb->mapPtr(0));
  return std::vector<uint8_t>(p, p + total);
}

void printStatsDelta(const char* label, const RtxIo::Stats& a, const RtxIo::Stats& b) {
  auto ms = [](uint64_t ns) { return double(ns) / 1e6; };
  std::printf("%s: requests %llu (GPU %llu, CPU %llu, raw %llu, failed %llu), %llu GPU pages; "
              "read %.1f ms, parse+hash %.1f ms, CPU decode %.1f ms, staging %.1f ms, submit %.1f ms, "
              "submit-to-complete %.1f ms, verify %.1f ms (wall time per stage, summed over batches)\n",
              label,
              (unsigned long long) (b.requests - a.requests), (unsigned long long) (b.gpuDecodedRequests - a.gpuDecodedRequests),
              (unsigned long long) (b.cpuDecodedRequests - a.cpuDecodedRequests), (unsigned long long) (b.uncompressedRequests - a.uncompressedRequests),
              (unsigned long long) (b.failedRequests - a.failedRequests), (unsigned long long) (b.gpuPages - a.gpuPages),
              ms(b.readNs - a.readNs), ms(b.parseNs - a.parseNs), ms(b.cpuDecodeNs - a.cpuDecodeNs),
              ms(b.stagingNs - a.stagingNs), ms(b.submitNs - a.submitNs), ms(b.gpuWaitNs - a.gpuWaitNs),
              ms(b.verifyNs - a.verifyNs));
}

std::vector<Asset> findAssets(const fs::path& pkgDir, const fs::path& srcDir) {
  std::vector<Asset> assets;
  std::vector<fs::path> files;
  for (const auto& e : fs::recursive_directory_iterator(srcDir)) {
    if (e.is_regular_file()) files.push_back(e.path());
  }
  std::sort(files.begin(), files.end());
  for (const auto& f : files) {
    const auto rel = fs::relative(f, srcDir);
    Asset a;
    a.name = rel.string();
    try {
      a.data = AssetDataManager::get().findAsset((pkgDir / rel).string());
    } catch (const DxvkError& e) {
      std::printf("WARN %s: %s\n", a.name.c_str(), e.message().c_str());
    }
    if (a.data != nullptr) assets.push_back(std::move(a));
    else std::printf("WARN %s: not in the package\n", a.name.c_str());
  }
  return assets;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <pkg_dir> <source_dir> [<damaged_pkg_dir>]\n", argv[0]);
    return 2;
  }
  const fs::path pkgDir = argv[1], srcDir = argv[2];
  const int repeat = std::getenv("RTXIO_BENCH_REPEAT") ? std::max(1, std::atoi(std::getenv("RTXIO_BENCH_REPEAT"))) : 3;
  int failures = 0;
  std::setvbuf(stdout, nullptr, _IOLBF, 0);

  Rc<DxvkDevice> device;
  try {
    Rc<DxvkInstance> instance = new DxvkInstance();
    Rc<DxvkAdapter> adapter = instance->enumAdapters(0);
    DxvkDeviceFeatures features = createNativeDeviceFeatures(*adapter);
    device = adapter->createDevice(instance, features);
    if (!RtxIo::enabled() || !RtxIo::get().initialize(device.ptr())) {
      std::printf("FAIL RTX IO not enabled (set DXVK_USE_RTXIO=1)\n");
      return 2;
    }
    std::printf("RTX IO: %s decompression\n", RtxIo::get().gpuDecompressionActive() ? "GPU" : "CPU");

    AssetDataManager::get().setSearchPaths({ pkgDir });
    Rc<DxvkContext> ctx = device->createContext();
    ctx->beginRecording(device->createCommandList());

    double bestIo = 1e30, bestClassic = 1e30, firstIo = 0.0, bestWarmIo = 1e30;
    size_t assetBytes = 0, assetCount = 0;
    std::vector<Asset> ioAssets, classicAssets;
    for (int r = 0; r < repeat; ++r) {
      const RtxIo::Stats before = RtxIo::get().stats();
      // Timed from opening the package (dictionary) to data resident on the GPU.
      const auto t0 = Clock::now();
      ioAssets = findAssets(pkgDir, srcDir);
      uint64_t last = 0;
      for (Asset& a : ioAssets) {
        a.enqueueFailed = !enqueueAsset(device.ptr(), a);
        last = std::max(last, a.syncpt);
      }
      RtxIo::get().flush(false);
      const double t = ms(Clock::now() - t0);
      if (!RtxIo::get().isComplete(last)) {
        std::printf("FAIL RTX IO batch did not complete\n");
        ++failures;
      }
      bestIo = std::min(bestIo, t);
      if (r == 0) firstIo = t; else bestWarmIo = std::min(bestWarmIo, t);
      printStatsDelta(str::format("run ", r + 1, " RTX IO").c_str(), before, RtxIo::get().stats());

      std::vector<Rc<DxvkBuffer>> keep;
      const auto c0 = Clock::now();
      classicAssets = findAssets(pkgDir, srcDir);
      assetBytes = 0;
      for (Asset& a : classicAssets) assetBytes += loadClassic(device.ptr(), ctx.ptr(), a, keep);
      ctx->flushCommandList();
      device->waitForIdle();
      bestClassic = std::min(bestClassic, ms(Clock::now() - c0));
      assetCount = classicAssets.size();
      std::printf("run %d: RTX IO %.1f ms, classic %.1f ms\n", r + 1, t, ms(Clock::now() - c0));
    }

    // Byte-for-byte verification.
    size_t verified = 0;
    for (size_t i = 0; i < ioAssets.size(); ++i) {
      Asset& a = ioAssets[i];
      if (a.enqueueFailed || RtxIo::get().hasFailed(a.image != nullptr ? static_cast<DxvkResource*>(a.image.ptr())
                                                                       : static_cast<DxvkResource*>(a.buffer.ptr()))) {
        std::printf("FAIL %s: RTX IO rejected a valid asset\n", a.name.c_str());
        ++failures;
        continue;
      }
      const auto viaIo = readBack(device.ptr(), ctx.ptr(), a);
      const auto viaClassic = readBack(device.ptr(), ctx.ptr(), classicAssets[i]);
      const auto src = readAll(srcDir / a.name);
      const size_t hdr = ddsHeaderSize(src);
      const std::vector<uint8_t> expected(src.begin() + hdr, src.end());
      const bool ok = viaIo == viaClassic && viaIo == expected;
      std::printf("%s %s (%zu B)\n", ok ? "OK  " : "FAIL", a.name.c_str(), viaIo.size());
      if (!ok) ++failures; else ++verified;
    }
    const auto st = RtxIo::get().stats();
    std::printf("assets %zu, verified %zu, %.1f MB uncompressed; RTX IO %.1f ms (%.0f MB/s), classic %.1f ms (%.0f MB/s), speedup %.2fx\n",
                assetCount, verified, assetBytes / 1e6, bestIo, assetBytes / 1e3 / bestIo,
                bestClassic, assetBytes / 1e3 / bestClassic, bestClassic / bestIo);
    std::printf("RTX IO requests %llu (GPU %llu, CPU %llu, raw %llu, failed %llu), batches %llu, trusted blobs %llu\n",
                (unsigned long long) st.requests, (unsigned long long) st.gpuDecodedRequests,
                (unsigned long long) st.cpuDecodedRequests, (unsigned long long) st.uncompressedRequests,
                (unsigned long long) st.failedRequests, (unsigned long long) st.batches,
                (unsigned long long) st.trustedBlobs);
    if (repeat > 1) {
      std::printf("first load %.1f ms (%.0f MB/s), best later load %.1f ms (%.0f MB/s)\n",
                  firstIo, assetBytes / 1e3 / firstIo, bestWarmIo, assetBytes / 1e3 / bestWarmIo);
    }

    // Damaged package: RTX IO must reject the damaged blobs, nothing may crash.
    if (argc > 3) {
      const RtxIo::Stats before = RtxIo::get().stats();
      AssetDataManager::get().setSearchPaths({ fs::path(argv[3]) });
      auto bad = findAssets(argv[3], srcDir);
      uint64_t last = 0;
      for (Asset& a : bad) { a.enqueueFailed = !enqueueAsset(device.ptr(), a); last = std::max(last, a.syncpt); }
      RtxIo::get().flush(false);
      int rejected = 0, accepted = 0, silent = 0;
      for (Asset& a : bad) {
        const DxvkResource* res = a.image != nullptr ? static_cast<DxvkResource*>(a.image.ptr()) : static_cast<DxvkResource*>(a.buffer.ptr());
        if (a.enqueueFailed || RtxIo::get().hasFailed(res)) { ++rejected; continue; }
        // Accepted: must still be the right data (an undamaged blob).
        const auto viaIo = readBack(device.ptr(), ctx.ptr(), a);
        const auto src = readAll(srcDir / a.name);
        const std::vector<uint8_t> expected(src.begin() + ddsHeaderSize(src), src.end());
        if (viaIo == expected) ++accepted; else { ++silent; std::printf("FAIL %s: damaged data accepted\n", a.name.c_str()); }
      }
      printStatsDelta("damaged package RTX IO", before, RtxIo::get().stats());
      std::printf("damaged package: rejected %d, intact %d, silent errors %d\n", rejected, accepted, silent);
      if (silent != 0 || rejected == 0) ++failures;
    }

    ctx->flushCommandList();
    device->waitForIdle();
    RtxIo::get().release();
  } catch (const DxvkError& e) {
    std::printf("FAIL exception: %s\n", e.message().c_str());
    std::fflush(stdout);
    std::_Exit(1);
  }
  std::printf(failures == 0 ? "RESULT OK\n" : "RESULT FAIL\n");
  std::fflush(stdout);
  // The runtime's singletons keep the device alive, so its shader compiler
  // threads may still run at exit; the NVIDIA driver's exit handlers then tear
  // down code those threads execute (SIGSEGV in libnvidia-*, see the driver
  // crash report). Leave without exit handlers.
  std::_Exit(failures == 0 ? 0 : 1);
}
