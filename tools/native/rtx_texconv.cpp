// rtx_texconv - natywny konwerter tekstur Linuksa dla RTX Remix.
//
// Zastepuje nvtt_export.exe w cyklu remasteru bez Wine: koduje PNG/TGA/BMP/JPG
// (stb_image), DDS (BC4/BC5/BC7/RGBA8) oraz KMG (RGBA8) do mipmapowanych DDS
// (DX10: BC4_UNORM, BC5_UNORM, BC7_UNORM, R8G8B8A8_UNORM/SRGB) lub KMG100
// (RGBA8). Obsluguje mipmapy BOX/MIN/MAX, korekcje gamma mipmap (sRGB),
// normalne (renormalizacja BC5) oraz kolor liniowy/sRGB.
//
// Enkodery blokowe pochodza z bc7enc_rdo (Richard Geldreich, MIT/public domain):
// bc7enc.cpp (BC7) i rgbcx.cpp (BC4/BC5). Dekoder DDS BC7: bc7decomp.cpp.

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include "bc7enc.h"
#include "rgbcx.h"
#include "bc7decomp.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kDdsMagic = 0x20534444; // "DDS "
constexpr uint8_t kKmgMagic[12] = {
  0xAB, 0x4B, 0x49, 0x4D, 0x20, 0x31, 0x31, 0xBB,
  0x0D, 0x0A, 0x1A, 0x0A};
constexpr uint32_t kKmgFormatRgba8Unorm = 37;
constexpr uint32_t kKmgFormatRgba8Srgb = 43;

enum class Format {
  Bc4,
  Bc5,
  Bc7,
  Rgba8,
  Kmg,
};

enum class MipFilter {
  Box,
  Triangle,
  Kaiser,
  Mitchell,
  Min,
  Max,
};

struct Options {
  std::string input;
  std::string output;
  Format format = Format::Bc7;
  bool formatSet = false;
  bool srgb = false;
  bool srgbSet = false;
  bool gammaCorrectMipmaps = true;
  bool gammaFlagSet = false;
  bool generateMipmaps = true;
  bool normalMap = false;
  MipFilter mipFilter = MipFilter::Box;
  std::string formatName;
};

struct Image {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;
  bool sourceSrgb = false;
  uint32_t sourceDxgi = 0;
};

void fail(const std::string& message) {
  std::fprintf(stderr, "rtx_texconv: %s\n", message.c_str());
}

uint16_t readU16(const uint8_t* p) {
  return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

uint32_t readU32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

void writeU32(std::vector<uint8_t>& out, uint32_t value) {
  out.push_back(uint8_t(value & 0xFF));
  out.push_back(uint8_t((value >> 8) & 0xFF));
  out.push_back(uint8_t((value >> 16) & 0xFF));
  out.push_back(uint8_t((value >> 24) & 0xFF));
}

std::string lowerExtension(const std::string& path) {
  std::string ext = std::filesystem::path(path).extension().string();
  for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
  return ext;
}

bool readFile(const std::string& path, std::vector<uint8_t>& data) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) return false;
  const std::streamsize size = file.tellg();
  if (size < 0) return false;
  data.resize(static_cast<size_t>(size));
  file.seekg(0, std::ios::beg);
  return size == 0 || static_cast<bool>(file.read(reinterpret_cast<char*>(data.data()), size));
}

void srgbToLinear(uint8_t v, float& out) {
  const float c = float(v) / 255.0f;
  out = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

uint8_t linearToSrgb(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  const float c = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
  return uint8_t(std::clamp(int(std::lround(c * 255.0f)), 0, 255));
}

bool decodeDds(const std::vector<uint8_t>& data, Image& image, std::string& error) {
  if (data.size() < 148 || readU32(data.data()) != kDdsMagic) {
    error = "invalid DDS file";
    return false;
  }
  const uint32_t height = readU32(data.data() + 12);
  const uint32_t width = readU32(data.data() + 16);
  const uint32_t fourCC = readU32(data.data() + 84);
  if (width == 0 || height == 0 || width > 32768 || height > 32768) {
    error = "unsupported DDS dimensions";
    return false;
  }
  uint32_t dxgi = 0;
  size_t dataOffset = 128;
  if (fourCC == 0x30315844u) { // "DX10"
    dxgi = readU32(data.data() + 128);
    dataOffset = 148;
  } else if (fourCC == 0x31545844u) { // DXT1
    dxgi = 71;
  } else if (fourCC == 0x33545844u) { // DXT3
    dxgi = 77;
  } else if (fourCC == 0x35545844u) { // DXT5
    dxgi = 77;
  }
  if (data.size() < dataOffset) {
    error = "truncated DDS file";
    return false;
  }

  image.width = int(width);
  image.height = int(height);
  image.rgba.assign(size_t(width) * height * 4, 0);
  image.sourceDxgi = dxgi;
  image.sourceSrgb = dxgi == 29 || dxgi == 91 || dxgi == 99 || dxgi == 72;

  auto decodeBlocks = [&](uint32_t blockBytes, auto&& decodeBlock) -> bool {
    const uint32_t bw = (width + 3) / 4;
    const uint32_t bh = (height + 3) / 4;
    if (data.size() < dataOffset + size_t(bw) * bh * blockBytes) {
      error = "truncated DDS block data";
      return false;
    }
    for (uint32_t by = 0; by < bh; ++by) {
      for (uint32_t bx = 0; bx < bw; ++bx) {
        uint8_t pixels[16 * 4] = {};
        decodeBlock(data.data() + dataOffset + (size_t(by) * bw + bx) * blockBytes, pixels);
        for (uint32_t y = 0; y < 4; ++y) {
          for (uint32_t x = 0; x < 4; ++x) {
            const uint32_t px = bx * 4 + x;
            const uint32_t py = by * 4 + y;
            if (px >= width || py >= height) continue;
            std::memcpy(&image.rgba[(size_t(py) * width + px) * 4], &pixels[(y * 4 + x) * 4], 4);
          }
        }
      }
    }
    return true;
  };

  if (dxgi == 98 || dxgi == 99) { // BC7
    return decodeBlocks(16, [](const uint8_t* src, uint8_t* dst) {
      bc7decomp::color_rgba out[16];
      bc7decomp::unpack_bc7(src, out);
      std::memcpy(dst, out, 16 * 4);
    });
  }
  if (dxgi == 80) { // BC4_UNORM
    return decodeBlocks(8, [](const uint8_t* src, uint8_t* dst) {
      uint8_t channel[16] = {};
      rgbcx::unpack_bc4(src, channel, 1);
      for (int i = 0; i < 16; ++i) {
        dst[i * 4 + 0] = channel[i];
        dst[i * 4 + 1] = channel[i];
        dst[i * 4 + 2] = channel[i];
        dst[i * 4 + 3] = 255;
      }
    });
  }
  if (dxgi == 83) { // BC5_UNORM
    return decodeBlocks(16, [](const uint8_t* src, uint8_t* dst) {
      rgbcx::unpack_bc5(src, dst, 0, 1, 4);
      for (int i = 0; i < 16; ++i) {
        dst[i * 4 + 2] = 0;
        dst[i * 4 + 3] = 255;
      }
    });
  }
  if (dxgi == 28 || dxgi == 29 || dxgi == 87 || dxgi == 91) {
    const bool bgr = dxgi == 87 || dxgi == 91;
    const size_t pixelBytes = size_t(width) * height * 4;
    if (data.size() < dataOffset + pixelBytes) {
      error = "truncated DDS RGBA data";
      return false;
    }
    for (size_t i = 0; i < size_t(width) * height; ++i) {
      const uint8_t* src = &data[dataOffset + i * 4];
      uint8_t* dst = &image.rgba[i * 4];
      dst[0] = bgr ? src[2] : src[0];
      dst[1] = src[1];
      dst[2] = bgr ? src[0] : src[2];
      dst[3] = src[3];
    }
    return true;
  }
  error = "unsupported DDS DXGI format " + std::to_string(dxgi);
  return false;
}

bool decodeKmg(const std::vector<uint8_t>& data, Image& image, std::string& error) {
  if (data.size() < 76 || std::memcmp(data.data(), kKmgMagic, sizeof(kKmgMagic)) != 0) {
    error = "invalid KMG file";
    return false;
  }
  const uint32_t endian = readU32(data.data() + 12);
  if (endian != 0x04030201u) {
    error = "unsupported KMG byte order";
    return false;
  }
  const uint32_t format = readU32(data.data() + 16);
  const uint32_t width = readU32(data.data() + 40);
  const uint32_t height = readU32(data.data() + 44);
  const uint32_t levels = readU32(data.data() + 56);
  if (width == 0 || height == 0 || width > 32768 || height > 32768 || levels != 1) {
    error = "unsupported KMG dimensions/levels";
    return false;
  }
  if (format != kKmgFormatRgba8Unorm && format != kKmgFormatRgba8Srgb) {
    error = "unsupported KMG format " + std::to_string(format);
    return false;
  }
  const size_t pixelBytes = size_t(width) * height * 4;
  if (data.size() < 76 + pixelBytes) {
    error = "truncated KMG data";
    return false;
  }
  image.width = int(width);
  image.height = int(height);
  image.sourceSrgb = format == kKmgFormatRgba8Srgb;
  image.rgba.assign(data.begin() + 76, data.begin() + 76 + pixelBytes);
  return true;
}

bool decodeInput(const std::string& path, Image& image, std::string& error) {
  std::vector<uint8_t> data;
  if (!readFile(path, data)) {
    error = "cannot read " + path;
    return false;
  }
  if (data.size() >= 4 && readU32(data.data()) == kDdsMagic) {
    return decodeDds(data, image, error);
  }
  if (data.size() >= 12 && std::memcmp(data.data(), kKmgMagic, sizeof(kKmgMagic)) == 0) {
    return decodeKmg(data, image, error);
  }
  int w = 0, h = 0, channels = 0;
  unsigned char* pixels = stbi_load_from_memory(data.data(), int(data.size()), &w, &h, &channels, STBI_rgb_alpha);
  if (!pixels || w <= 0 || h <= 0) {
    error = std::string("cannot decode image: ") + (stbi_failure_reason() ? stbi_failure_reason() : "unknown error");
    if (pixels) stbi_image_free(pixels);
    return false;
  }
  image.width = w;
  image.height = h;
  image.rgba.assign(pixels, pixels + size_t(w) * h * 4);
  stbi_image_free(pixels);
  // Radiance HDR has a linear header; 8-bit stb_image output preserves raw bytes.
  if (data.size() >= 10 && (std::memcmp(data.data(), "#?RADIANCE", 10) == 0 || std::memcmp(data.data(), "#?RGBE", 6) == 0)) {
    image.sourceSrgb = false;
  }
  return true;
}

void normalizeNormalPixels(Image& image) {
  for (size_t i = 0; i < size_t(image.width) * image.height; ++i) {
    uint8_t* p = &image.rgba[i * 4];
    float x = (float(p[0]) / 255.0f) * 2.0f - 1.0f;
    float y = (float(p[1]) / 255.0f) * 2.0f - 1.0f;
    float z = (float(p[2]) / 255.0f) * 2.0f - 1.0f;
    const float len = std::sqrt(x * x + y * y + z * z);
    if (len > 1e-6f) {
      x /= len; y /= len; z /= len;
      p[0] = uint8_t(std::clamp(int(std::lround((x * 0.5f + 0.5f) * 255.0f)), 0, 255));
      p[1] = uint8_t(std::clamp(int(std::lround((y * 0.5f + 0.5f) * 255.0f)), 0, 255));
      p[2] = uint8_t(std::clamp(int(std::lround((z * 0.5f + 0.5f) * 255.0f)), 0, 255));
    }
  }
}

Image downsample(const Image& src, MipFilter filter, bool gammaCorrect, bool normalMap) {
  Image dst;
  dst.width = std::max(1, src.width / 2);
  dst.height = std::max(1, src.height / 2);
  dst.rgba.resize(size_t(dst.width) * dst.height * 4);
  dst.sourceSrgb = src.sourceSrgb;

  for (int y = 0; y < dst.height; ++y) {
    for (int x = 0; x < dst.width; ++x) {
      const int sx0 = std::min(x * 2, src.width - 1);
      const int sy0 = std::min(y * 2, src.height - 1);
      const int sx1 = std::min(x * 2 + 1, src.width - 1);
      const int sy1 = std::min(y * 2 + 1, src.height - 1);
      const uint8_t* p00 = &src.rgba[(size_t(sy0) * src.width + sx0) * 4];
      const uint8_t* p10 = &src.rgba[(size_t(sy0) * src.width + sx1) * 4];
      const uint8_t* p01 = &src.rgba[(size_t(sy1) * src.width + sx0) * 4];
      const uint8_t* p11 = &src.rgba[(size_t(sy1) * src.width + sx1) * 4];
      uint8_t* out = &dst.rgba[(size_t(y) * dst.width + x) * 4];

      if (filter == MipFilter::Min || filter == MipFilter::Max) {
        for (int c = 0; c < 4; ++c) {
          uint8_t v0 = p00[c], v1 = p10[c], v2 = p01[c], v3 = p11[c];
          if (filter == MipFilter::Min) {
            out[c] = std::min(std::min(v0, v1), std::min(v2, v3));
          } else {
            out[c] = std::max(std::max(v0, v1), std::max(v2, v3));
          }
        }
      } else if (gammaCorrect && src.sourceSrgb) {
        for (int c = 0; c < 3; ++c) {
          float a, b, cc, d;
          srgbToLinear(p00[c], a);
          srgbToLinear(p10[c], b);
          srgbToLinear(p01[c], cc);
          srgbToLinear(p11[c], d);
          out[c] = linearToSrgb((a + b + cc + d) * 0.25f);
        }
        out[3] = uint8_t((int(p00[3]) + p10[3] + p01[3] + p11[3] + 2) / 4);
      } else {
        for (int c = 0; c < 4; ++c) {
          out[c] = uint8_t((int(p00[c]) + p10[c] + p01[c] + p11[c] + 2) / 4);
        }
      }
      if (normalMap) {
        float x0 = (float(out[0]) / 255.0f) * 2.0f - 1.0f;
        float y0 = (float(out[1]) / 255.0f) * 2.0f - 1.0f;
        float z0 = (float(out[2]) / 255.0f) * 2.0f - 1.0f;
        const float len = std::sqrt(x0 * x0 + y0 * y0 + z0 * z0);
        if (len > 1e-6f) {
          x0 /= len; y0 /= len; z0 /= len;
          out[0] = uint8_t(std::clamp(int(std::lround((x0 * 0.5f + 0.5f) * 255.0f)), 0, 255));
          out[1] = uint8_t(std::clamp(int(std::lround((y0 * 0.5f + 0.5f) * 255.0f)), 0, 255));
          out[2] = uint8_t(std::clamp(int(std::lround((z0 * 0.5f + 0.5f) * 255.0f)), 0, 255));
        }
      }
    }
  }
  return dst;
}

std::vector<uint8_t> encodeLevel(const Image& level, Format format, bool srgb) {
  std::vector<uint8_t> out;
  if (format == Format::Rgba8 || format == Format::Kmg) {
    out = level.rgba;
    return out;
  }
  const int bw = (level.width + 3) / 4;
  const int bh = (level.height + 3) / 4;
  const size_t blockBytes = format == Format::Bc7 ? 16 : (format == Format::Bc5 ? 16 : 8);
  out.resize(size_t(bw) * bh * blockBytes);

  static bool s_encodersInitialized = false;
  if (!s_encodersInitialized) {
    rgbcx::init(rgbcx::bc1_approx_mode::cBC1Ideal);
    bc7enc_compress_block_init();
    s_encodersInitialized = true;
  }

  bc7enc_compress_block_params bc7Params;
  bc7enc_compress_block_params_init(&bc7Params);
  if (srgb) {
    bc7enc_compress_block_params_init_perceptual_weights(&bc7Params);
  } else {
    bc7enc_compress_block_params_init_linear_weights(&bc7Params);
  }

  uint8_t block[16 * 4];
  for (int by = 0; by < bh; ++by) {
    for (int bx = 0; bx < bw; ++bx) {
      for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
          const int px = std::min(bx * 4 + x, level.width - 1);
          const int py = std::min(by * 4 + y, level.height - 1);
          std::memcpy(&block[(y * 4 + x) * 4], &level.rgba[(size_t(py) * level.width + px) * 4], 4);
        }
      }
      const size_t blockIndex = size_t(by) * bw + bx;
      if (format == Format::Bc4) {
        rgbcx::encode_bc4_hq(&out[blockIndex * 8], block, 4, rgbcx::BC4_DEFAULT_SEARCH_RAD,
                             rgbcx::BC4_USE_ALL_MODES);
      } else if (format == Format::Bc5) {
        rgbcx::encode_bc5_hq(&out[blockIndex * 16], block, 0, 1, 4,
                             rgbcx::BC4_DEFAULT_SEARCH_RAD, rgbcx::BC4_USE_ALL_MODES);
      } else {
        bc7enc_compress_block(&out[blockIndex * 16], block, &bc7Params);
      }
    }
  }
  return out;
}

bool writeDds(const std::string& path, const Image& image, const std::vector<Image>& levels,
              Format format, bool srgb, std::string& error) {
  uint32_t dxgi = 0;
  bool compressed = false;
  size_t blockBytes = 0;
  switch (format) {
    case Format::Bc4: dxgi = 80; compressed = true; blockBytes = 8; break;
    case Format::Bc5: dxgi = 83; compressed = true; blockBytes = 16; break;
    case Format::Bc7: dxgi = 98; compressed = true; blockBytes = 16; break;
    case Format::Rgba8: dxgi = srgb ? 29 : 28; break;
    default: error = "DDS output requires bc4/bc5/bc7/rgba8"; return false;
  }

  std::vector<uint8_t> data;
  // DDS_HEADER (124 bytes)
  writeU32(data, kDdsMagic);
  writeU32(data, 124);
  writeU32(data, 0x00000001u | 0x00000002u | 0x00000004u | 0x00001000u | 0x00020000u | 0x00080000u);
  writeU32(data, uint32_t(image.height));
  writeU32(data, uint32_t(image.width));
  const uint32_t topSize = compressed
    ? uint32_t(((image.width + 3) / 4) * ((image.height + 3) / 4) * blockBytes)
    : uint32_t(image.width * 4);
  writeU32(data, topSize);
  writeU32(data, 1); // depth
  writeU32(data, uint32_t(levels.size()));
  for (int i = 0; i < 11; ++i) writeU32(data, 0); // reserved1
  // DDS_PIXELFORMAT (32 bytes)
  writeU32(data, 32);
  writeU32(data, 0x4); // DDPF_FOURCC
  writeU32(data, 0x30315844u); // "DX10"
  for (int i = 0; i < 5; ++i) writeU32(data, 0);
  // caps
  writeU32(data, 0x00001000u | (levels.size() > 1 ? 0x00400008u : 0u));
  writeU32(data, 0); // caps2
  writeU32(data, 0); // caps3
  writeU32(data, 0); // caps4
  writeU32(data, 0); // reserved2
  // DDS_HEADER_DXT10 (20 bytes)
  writeU32(data, dxgi);
  writeU32(data, 3); // D3D10_RESOURCE_DIMENSION_TEXTURE2D
  writeU32(data, 0);
  writeU32(data, 1); // arraySize
  writeU32(data, 0);

  for (const auto& level : levels) {
    std::vector<uint8_t> encoded = encodeLevel(level, format, srgb);
    data.insert(data.end(), encoded.begin(), encoded.end());
  }

  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (!file) {
    error = "cannot write " + path;
    return false;
  }
  file.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
  if (!file) {
    error = "write failed for " + path;
    return false;
  }
  return true;
}

bool writeKmg(const std::string& path, const Image& image, bool srgb, std::string& error) {
  std::vector<uint8_t> data;
  data.insert(data.end(), std::begin(kKmgMagic), std::end(kKmgMagic));
  writeU32(data, 0x04030201u);
  writeU32(data, srgb ? kKmgFormatRgba8Srgb : kKmgFormatRgba8Unorm);
  writeU32(data, 3); // gli::TARGET_2D
  writeU32(data, 0); // SWIZZLE_RED
  writeU32(data, 1); // SWIZZLE_GREEN
  writeU32(data, 2); // SWIZZLE_BLUE
  writeU32(data, 3); // SWIZZLE_ALPHA
  writeU32(data, uint32_t(image.width));
  writeU32(data, uint32_t(image.height));
  writeU32(data, 1);
  writeU32(data, 1);
  writeU32(data, 1);
  writeU32(data, 1);
  writeU32(data, 0);
  writeU32(data, 0);
  writeU32(data, 0);
  data.insert(data.end(), image.rgba.begin(), image.rgba.end());

  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (!file) {
    error = "cannot write " + path;
    return false;
  }
  file.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
  return static_cast<bool>(file);
}

bool parseFormat(const std::string& text, Format& format) {
  if (text == "bc4" || text == "bc4u" || text == "BC4") { format = Format::Bc4; return true; }
  if (text == "bc5" || text == "bc5u" || text == "BC5") { format = Format::Bc5; return true; }
  if (text == "bc7" || text == "BC7") { format = Format::Bc7; return true; }
  if (text == "rgba8" || text == "rgba" || text == "BGRA8") { format = Format::Rgba8; return true; }
  if (text == "kmg" || text == "KMG") { format = Format::Kmg; return true; }
  return false;
}

bool parseMipFilter(const std::string& text, MipFilter& filter) {
  if (text == "box" || text == "0") { filter = MipFilter::Box; return true; }
  if (text == "triangle" || text == "1") { filter = MipFilter::Triangle; return true; }
  if (text == "kaiser" || text == "2") { filter = MipFilter::Kaiser; return true; }
  if (text == "mitchell" || text == "3") { filter = MipFilter::Mitchell; return true; }
  if (text == "min" || text == "4") { filter = MipFilter::Min; return true; }
  if (text == "max" || text == "5") { filter = MipFilter::Max; return true; }
  return false;
}

void printUsage() {
  std::printf(
    "rtx_texconv - natywny konwerter tekstur RTX Remix (Linux)\n"
    "Uzycie: rtx_texconv <wejscie> [opcje] -o <wyjscie>\n"
    "Opcje:\n"
    "  -o, --output <plik>            plik wyjsciowy (.dds lub .kmg)\n"
    "  -f, --format <fmt>             bc4 | bc5 | bc7 | rgba8 | kmg\n"
    "      --srgb | --linear          przestrzen koloru (mipmapy/KMG/DXGI RGBA8)\n"
    "      --gamma-correct-mipmaps    korekcja gamma mipmap dla sRGB (domyslnie)\n"
    "      --no-mip-gamma-correct     mipmapy bez korekcji gamma\n"
    "      --no-mips                  tylko poziom 0\n"
    "      --mip-filter <filtr>       box|triangle|kaiser|mitchell|min|max\n"
    "      --normal                   renormalizacja normalnych (BC5) i bez sRGB\n"
    "  -h, --help                     ta pomoc\n");
}

bool parseArgs(int argc, char** argv, Options& options) {
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    auto takeValue = [&](std::string& out) -> bool {
      const size_t eq = arg.find('=');
      if (eq != std::string::npos) {
        out = arg.substr(eq + 1);
        return true;
      }
      if (i + 1 >= argc) return false;
      out = argv[++i];
      return true;
    };
    const std::string key = arg.substr(0, arg.find('='));
    if (key == "-h" || key == "--help") {
      printUsage();
      std::exit(0);
    } else if (key == "-o" || key == "--output") {
      if (!takeValue(options.output)) return false;
    } else if (key == "-f" || key == "--format") {
      std::string value;
      if (!takeValue(value)) return false;
      if (!parseFormat(value, options.format)) {
        fail("nieznany format: " + value);
        return false;
      }
      options.formatSet = true;
      options.formatName = value;
    } else if (key == "--srgb") {
      options.srgb = true;
      options.srgbSet = true;
    } else if (key == "--linear") {
      options.srgb = false;
      options.srgbSet = true;
    } else if (key == "--gamma-correct-mipmaps") {
      options.gammaCorrectMipmaps = true;
      options.gammaFlagSet = true;
    } else if (key == "--no-mip-gamma-correct") {
      options.gammaCorrectMipmaps = false;
      options.gammaFlagSet = true;
    } else if (key == "--no-mips") {
      options.generateMipmaps = false;
    } else if (key == "--mip-filter") {
      std::string value;
      if (!takeValue(value)) return false;
      if (!parseMipFilter(value, options.mipFilter)) {
        fail("nieznany filtr mipmap: " + value);
        return false;
      }
    } else if (key == "--normal") {
      options.normalMap = true;
      if (!options.srgbSet) options.srgb = false;
    } else if (!arg.empty() && arg[0] != '-') {
      if (options.input.empty()) options.input = arg;
      else if (options.output.empty()) options.output = arg;
      else {
        fail("nadmiarowy argument: " + arg);
        return false;
      }
    } else {
      fail("nieznany argument: " + arg);
      return false;
    }
  }
  if (options.input.empty() || options.output.empty()) {
    fail("wymagane: wejscie i wyjscie (-o)");
    return false;
  }
  return true;
}

} // namespace

int main(int argc, char** argv) {
  Options options;
  if (!parseArgs(argc, argv, options)) {
    return 2;
  }

  if (!options.formatSet) {
    const std::string ext = lowerExtension(options.output);
    if (ext == ".kmg") options.format = Format::Kmg;
    else if (ext == ".dds") options.format = Format::Bc7;
    else {
      fail("nie mozna rozpoznac formatu z rozszerzenia; uzyj -f");
      return 2;
    }
  }
  if (options.format == Format::Kmg) {
    options.srgb = options.srgbSet ? options.srgb : false;
  } else if (!options.srgbSet) {
    options.srgb = options.format == Format::Bc7 || options.format == Format::Rgba8;
  }
  if (!options.gammaFlagSet) {
    options.gammaCorrectMipmaps = options.srgb;
  }

  Image source;
  std::string error;
  if (!decodeInput(options.input, source, error)) {
    fail(error);
    return 1;
  }

  if (!options.srgbSet) {
    options.srgb = source.sourceSrgb;
  }
  if (options.normalMap) {
    options.srgb = false;
  }
  // Piksele wejsciowe sa w przestrzeni wyjsciowej (sRGB), wiec mipmapy musza
  // byc budowane w tej samej przestrzeni, inaczej korekcja gamma byla pomijana.
  source.sourceSrgb = options.srgb;
  if (!options.gammaFlagSet) {
    options.gammaCorrectMipmaps = options.srgb && !options.normalMap;
  }
  if (options.normalMap) {
    normalizeNormalPixels(source);
  }

  std::vector<Image> levels;
  levels.push_back(source);
  if (options.generateMipmaps && options.format != Format::Kmg) {
    while (levels.back().width > 1 || levels.back().height > 1) {
      const Image next = downsample(levels.back(), options.mipFilter,
                                    options.gammaCorrectMipmaps, options.normalMap);
      levels.push_back(next);
    }
  }

  if (options.format == Format::Kmg) {
    if (!writeKmg(options.output, source, options.srgb, error)) {
      fail(error);
      return 1;
    }
  } else {
    if (!writeDds(options.output, source, levels, options.format, options.srgb, error)) {
      fail(error);
      return 1;
    }
  }

  const char* formatName = options.format == Format::Bc4 ? "BC4_UNORM" :
                           options.format == Format::Bc5 ? "BC5_UNORM" :
                           options.format == Format::Bc7 ? "BC7_UNORM" :
                           options.format == Format::Rgba8 ? (options.srgb ? "RGBA8_SRGB" : "RGBA8_UNORM") : "KMG";
  std::printf("rtx_texconv: %s -> %s (%dx%d, %s, mipmapy=%zu, sRGB=%s)\n",
    options.input.c_str(), options.output.c_str(), source.width, source.height, formatName,
    levels.size(), options.srgb ? "tak" : "nie");
  return 0;
}
