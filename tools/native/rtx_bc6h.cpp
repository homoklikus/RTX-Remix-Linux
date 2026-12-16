// rtx_bc6h - native Linux BC6H_UF16 encoder for RTX Remix Toolkit.
//
// NVTT (nvtt30205.dll) is Windows-only, and the Toolkit encodes skybox
// textures as BC6H_UF16. This tool takes linear float RGBA pixels written by
// omni.flux.nvtt.core (raw file: "RGBAF32\0", uint32 width, uint32 height,
// float32 RGBA, top row first), builds the mip chain in linear space and
// writes a DX10 DDS (DXGI_FORMAT_BC6H_UF16). Blocks are encoded with the BC6H
// codec of Microsoft DirectXTex (MIT).
// Standard headers first: sal.h (needed by DirectXMath off Windows) defines
// annotation macros such as __valid that clash with libstdc++ internals.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include <BC.h>

namespace {

constexpr char kMagic[8] = {'R', 'G', 'B', 'A', 'F', '3', '2', '\0'};
constexpr uint32_t kDxgiBc6hUf16 = 95;
constexpr float kHalfMax = 65504.0f;

enum class Filter { Box, Min, Max };

struct Level {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<float> rgba;
};

void writeU32(std::vector<uint8_t>& out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i)));
}

bool readInput(const std::string& path, Level& level, std::string& error) {
  std::ifstream f(path, std::ios::binary);
  if (!f) { error = "cannot open " + path; return false; }
  char magic[8];
  uint32_t wh[2];
  f.read(magic, 8);
  f.read(reinterpret_cast<char*>(wh), 8);
  if (!f || std::memcmp(magic, kMagic, 8) != 0 || wh[0] == 0 || wh[1] == 0 ||
      wh[0] > 32768 || wh[1] > 32768) {
    error = "not an RGBAF32 file: " + path;
    return false;
  }
  level.width = wh[0];
  level.height = wh[1];
  level.rgba.resize(size_t(wh[0]) * wh[1] * 4);
  f.read(reinterpret_cast<char*>(level.rgba.data()), std::streamsize(level.rgba.size() * sizeof(float)));
  if (!f) { error = "truncated pixel data in " + path; return false; }
  for (float& v : level.rgba) {
    // BC6H_UF16 stores non-negative half floats; NaN and negatives become 0.
    v = std::isfinite(v) ? std::clamp(v, 0.0f, kHalfMax) : (v > 0.0f ? kHalfMax : 0.0f);
  }
  return true;
}

Level downsample(const Level& src, Filter filter) {
  Level dst;
  dst.width = std::max(1u, src.width / 2);
  dst.height = std::max(1u, src.height / 2);
  dst.rgba.resize(size_t(dst.width) * dst.height * 4);
  for (uint32_t y = 0; y < dst.height; ++y) {
    for (uint32_t x = 0; x < dst.width; ++x) {
      const uint32_t x0 = std::min(x * 2, src.width - 1), x1 = std::min(x * 2 + 1, src.width - 1);
      const uint32_t y0 = std::min(y * 2, src.height - 1), y1 = std::min(y * 2 + 1, src.height - 1);
      const float* p[4] = {
        &src.rgba[(size_t(y0) * src.width + x0) * 4], &src.rgba[(size_t(y0) * src.width + x1) * 4],
        &src.rgba[(size_t(y1) * src.width + x0) * 4], &src.rgba[(size_t(y1) * src.width + x1) * 4]};
      float* out = &dst.rgba[(size_t(y) * dst.width + x) * 4];
      for (int c = 0; c < 4; ++c) {
        if (filter == Filter::Min) out[c] = std::min({p[0][c], p[1][c], p[2][c], p[3][c]});
        else if (filter == Filter::Max) out[c] = std::max({p[0][c], p[1][c], p[2][c], p[3][c]});
        else out[c] = 0.25f * (p[0][c] + p[1][c] + p[2][c] + p[3][c]);
      }
    }
  }
  return dst;
}

std::vector<uint8_t> encodeLevel(const Level& level) {
  const uint32_t bw = (level.width + 3) / 4, bh = (level.height + 3) / 4;
  std::vector<uint8_t> out(size_t(bw) * bh * 16);
  std::atomic<uint32_t> nextRow{0};
  auto worker = [&]() {
    for (uint32_t by; (by = nextRow.fetch_add(1)) < bh;) {
      for (uint32_t bx = 0; bx < bw; ++bx) {
        DirectX::XMVECTOR block[NUM_PIXELS_PER_BLOCK];
        for (uint32_t i = 0; i < 16; ++i) {
          // Edge blocks repeat the last row/column, like NVTT and DirectXTex.
          const uint32_t x = std::min(bx * 4 + (i % 4), level.width - 1);
          const uint32_t y = std::min(by * 4 + (i / 4), level.height - 1);
          const float* p = &level.rgba[(size_t(y) * level.width + x) * 4];
          block[i] = DirectX::XMVectorSet(p[0], p[1], p[2], p[3]);
        }
        DirectX::D3DXEncodeBC6HU(&out[(size_t(by) * bw + bx) * 16], block, DirectX::BC_FLAGS_NONE);
      }
    }
  };
  const uint32_t n = std::max(1u, std::min<uint32_t>(std::thread::hardware_concurrency(), bh));
  std::vector<std::thread> threads;
  for (uint32_t i = 1; i < n; ++i) threads.emplace_back(worker);
  worker();
  for (auto& t : threads) t.join();
  return out;
}

// Decodes mip 0 of a BC6H_UF16/SF16 DX10 DDS to an RGBAF32 file (used by the
// Toolkit to read BC6H sources, which FreeImage cannot).
int decodeDds(const std::string& input, const std::string& output) {
  std::ifstream f(input, std::ios::binary);
  std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  auto u32 = [&](size_t o) { uint32_t v; std::memcpy(&v, &d[o], 4); return v; };
  if (d.size() < 148 || std::memcmp(d.data(), "DDS ", 4) != 0 || std::memcmp(&d[84], "DX10", 4) != 0) {
    std::fprintf(stderr, "rtx_bc6h: %s is not a DX10 DDS\n", input.c_str());
    return 1;
  }
  const uint32_t height = u32(12), width = u32(16), dxgi = u32(128);
  if ((dxgi != 95 && dxgi != 96) || width == 0 || height == 0 || width > 32768 || height > 32768) {
    std::fprintf(stderr, "rtx_bc6h: %s is not BC6H (DXGI %u)\n", input.c_str(), dxgi);
    return 1;
  }
  const uint32_t bw = (width + 3) / 4, bh = (height + 3) / 4;
  if (d.size() < 148 + size_t(bw) * bh * 16) {
    std::fprintf(stderr, "rtx_bc6h: %s is truncated\n", input.c_str());
    return 1;
  }
  std::vector<float> rgba(size_t(width) * height * 4);
  for (uint32_t by = 0; by < bh; ++by) {
    for (uint32_t bx = 0; bx < bw; ++bx) {
      DirectX::XMVECTOR px[NUM_PIXELS_PER_BLOCK];
      const uint8_t* block = &d[148 + (size_t(by) * bw + bx) * 16];
      if (dxgi == 95) DirectX::D3DXDecodeBC6HU(px, block);
      else DirectX::D3DXDecodeBC6HS(px, block);
      for (uint32_t i = 0; i < 16; ++i) {
        const uint32_t x = bx * 4 + (i % 4), y = by * 4 + (i / 4);
        if (x >= width || y >= height) continue;
        DirectX::XMFLOAT4 v;
        DirectX::XMStoreFloat4(&v, px[i]);
        float* o = &rgba[(size_t(y) * width + x) * 4];
        o[0] = v.x; o[1] = v.y; o[2] = v.z; o[3] = 1.0f;
      }
    }
  }
  std::ofstream out(output, std::ios::binary | std::ios::trunc);
  const uint32_t wh[2] = {width, height};
  out.write(kMagic, 8);
  out.write(reinterpret_cast<const char*>(wh), 8);
  out.write(reinterpret_cast<const char*>(rgba.data()), std::streamsize(rgba.size() * sizeof(float)));
  if (!out) {
    std::fprintf(stderr, "rtx_bc6h: cannot write %s\n", output.c_str());
    return 1;
  }
  std::printf("rtx_bc6h: decoded %s (%ux%u)\n", input.c_str(), width, height);
  return 0;
}

void usage() {
  std::fprintf(stderr,
    "usage: rtx_bc6h --decode <input.dds> <output.rgbaf>\n"
    "       rtx_bc6h <input.rgbaf> -o <output.dds> [--mip-filter box|triangle|kaiser|mitchell|min|max] [--no-mips] [--verify]\n"
    "Encodes linear float RGBA (RGBAF32 raw file) to a mipmapped BC6H_UF16 DDS.\n");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 4 && std::string(argv[1]) == "--decode") {
    return decodeDds(argv[2], argv[3]);
  }
  std::string input, output;
  Filter filter = Filter::Box;
  bool mips = true;
  bool verify = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if ((a == "-o" || a == "--output") && i + 1 < argc) output = argv[++i];
    else if (a == "--mip-filter" && i + 1 < argc) {
      const std::string f = argv[++i];
      // Triangle/Kaiser/Mitchell fall back to box over the 2x2 footprint,
      // like rtx_texconv's 8-bit pipeline.
      filter = f == "min" ? Filter::Min : f == "max" ? Filter::Max : Filter::Box;
    } else if (a == "--no-mips") mips = false;
    else if (a == "--verify") verify = true;
    else if (a == "-h" || a == "--help") { usage(); return 0; }
    else if (!a.empty() && a[0] != '-' && input.empty()) input = a;
    else { usage(); return 2; }
  }
  if (input.empty() || output.empty()) { usage(); return 2; }

  std::vector<Level> levels(1);
  std::string error;
  if (!readInput(input, levels[0], error)) {
    std::fprintf(stderr, "rtx_bc6h: %s\n", error.c_str());
    return 1;
  }
  while (mips && (levels.back().width > 1 || levels.back().height > 1)) {
    levels.push_back(downsample(levels.back(), filter));
  }

  std::vector<uint8_t> data;
  std::vector<uint8_t> level0;
  writeU32(data, 0x20534444u);  // "DDS "
  writeU32(data, 124);
  writeU32(data, 0x1u | 0x2u | 0x4u | 0x1000u | 0x20000u | 0x80000u);
  writeU32(data, levels[0].height);
  writeU32(data, levels[0].width);
  writeU32(data, ((levels[0].width + 3) / 4) * ((levels[0].height + 3) / 4) * 16);
  writeU32(data, 1);
  writeU32(data, uint32_t(levels.size()));
  for (int i = 0; i < 11; ++i) writeU32(data, 0);
  writeU32(data, 32);
  writeU32(data, 0x4);           // DDPF_FOURCC
  writeU32(data, 0x30315844u);   // "DX10"
  for (int i = 0; i < 5; ++i) writeU32(data, 0);
  writeU32(data, 0x1000u | (levels.size() > 1 ? 0x400008u : 0u));
  for (int i = 0; i < 4; ++i) writeU32(data, 0);
  writeU32(data, kDxgiBc6hUf16);
  writeU32(data, 3);  // TEXTURE2D
  writeU32(data, 0);
  writeU32(data, 1);
  writeU32(data, 0);
  for (const Level& level : levels) {
    const auto encoded = encodeLevel(level);
    if (level0.empty()) level0 = encoded;
    data.insert(data.end(), encoded.begin(), encoded.end());
  }
  if (verify) {
    // Decode level 0 and report the relative RGB error against the input.
    const Level& l = levels[0];
    const uint32_t bw = (l.width + 3) / 4;
    double sumErr = 0.0, maxErr = 0.0;
    size_t n = 0;
    for (uint32_t by = 0; by < (l.height + 3) / 4; ++by) {
      for (uint32_t bx = 0; bx < bw; ++bx) {
        DirectX::XMVECTOR px[NUM_PIXELS_PER_BLOCK];
        DirectX::D3DXDecodeBC6HU(px, &level0[(size_t(by) * bw + bx) * 16]);
        for (uint32_t i = 0; i < 16; ++i) {
          const uint32_t x = bx * 4 + (i % 4), y = by * 4 + (i / 4);
          if (x >= l.width || y >= l.height) continue;
          const float* p = &l.rgba[(size_t(y) * l.width + x) * 4];
          DirectX::XMFLOAT4 d;
          DirectX::XMStoreFloat4(&d, px[i]);
          const float ref[3] = {p[0], p[1], p[2]};
          const float got[3] = {d.x, d.y, d.z};
          for (int c = 0; c < 3; ++c) {
            const double e = std::fabs(double(got[c]) - ref[c]) / std::max(1.0, double(ref[c]));
            sumErr += e; maxErr = std::max(maxErr, e); ++n;
          }
        }
      }
    }
    std::printf("rtx_bc6h: verify mean_rel_err=%.5f max_rel_err=%.5f\n", n ? sumErr / n : 0.0, maxErr);
  }
  std::ofstream f(output, std::ios::binary | std::ios::trunc);
  f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
  if (!f) {
    std::fprintf(stderr, "rtx_bc6h: cannot write %s\n", output.c_str());
    return 1;
  }
  std::printf("rtx_bc6h: %s -> %s (%ux%u, BC6H_UF16, mipmaps=%zu)\n", input.c_str(), output.c_str(),
              levels[0].width, levels[0].height, levels.size());
  return 0;
}
