/*
* Renderer offscreen dla natywnego RTX Remix (Linux, bez WSI).
*
* Tworzy DxvkInstance/DxvkDevice, rejestruje RtxContext w publicznym API Remix
* (remixapi_dxvk_RegisterNativeDevice), buduje scene przez API (siatki,
* materialy, swiatla, kamera), renderuje klatke do obrazu Vulkan i zapisuje
* wynik jako PNG.
*
* Uzycie:
*   remix_offscreen_render [szerokosc] [wysokosc] [liczba_klatek] [plik.png]
*                          [kamera:domyslna|alternatywna]
*                          [swiatlo:domyslne|alternatywne]
*/
#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <zlib.h>

#include "dxvk_instance.h"
#include "dxvk_adapter.h"
#include "dxvk_device.h"
#include "dxvk_image.h"
#include "dxvk_buffer.h"
#include "rtx_context.h"
#include "rtx_reflex.h"
#include "rtx_dlfg.h"
#include "dxvk_objects.h"
#include "dxvk_native_runtime.h"
#include "rtx_initializer.h"
#include "util/log/log.h"
#include "util/util_string.h"
#include "dxvk_context.h"
#include "dxvk_swapchain_blitter.h"
#include "vulkan/vulkan_presenter.h"
#include "linux_window.h"

#include <remix/remix_c.h>

extern "C" bool remixapi_dxvk_RegisterNativeDevice(void* dxvkDevice, void* rtxContext);

namespace {

// ----------------------------------------------------------------- PNG

void pushU32(std::vector<uint8_t>& out, uint32_t value) {
  out.push_back(uint8_t(value >> 24));
  out.push_back(uint8_t(value >> 16));
  out.push_back(uint8_t(value >> 8));
  out.push_back(uint8_t(value));
}

uint32_t crc32Of(const uint8_t* data, size_t size, uint32_t seed = 0) {
  return static_cast<uint32_t>(::crc32(seed, data, static_cast<uInt>(size)));
}

bool writePng(const char* path, uint32_t width, uint32_t height, const uint8_t* rgba) {
  const size_t stride = size_t(width) * 4;
  std::vector<uint8_t> raw(stride * height + height);
  for (uint32_t y = 0; y < height; ++y) {
    raw[size_t(y) * (stride + 1)] = 0;  // filtr None
    std::memcpy(&raw[size_t(y) * (stride + 1) + 1], rgba + size_t(y) * stride, stride);
  }

  uLongf compressedSize = compressBound(static_cast<uLong>(raw.size()));
  std::vector<uint8_t> compressed(compressedSize);
  if (compress2(compressed.data(), &compressedSize, raw.data(), static_cast<uLong>(raw.size()), 9) != Z_OK) {
    return false;
  }
  compressed.resize(compressedSize);

  std::vector<uint8_t> png;
  const uint8_t signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
  png.insert(png.end(), signature, signature + 8);

  auto writeChunk = [&png](const char type[4], const std::vector<uint8_t>& data) {
    pushU32(png, static_cast<uint32_t>(data.size()));
    const size_t typeOffset = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), data.begin(), data.end());
    const uint32_t crc = crc32Of(png.data() + typeOffset, 4 + data.size());
    pushU32(png, crc);
  };

  std::vector<uint8_t> ihdr;
  pushU32(ihdr, width);
  pushU32(ihdr, height);
  ihdr.push_back(8);  // bit depth
  ihdr.push_back(6);  // RGBA
  ihdr.push_back(0);
  ihdr.push_back(0);
  ihdr.push_back(0);
  writeChunk("IHDR", ihdr);
  writeChunk("IDAT", compressed);
  writeChunk("IEND", {});

  FILE* file = std::fopen(path, "wb");
  if (file == nullptr) {
    return false;
  }
  const size_t written = std::fwrite(png.data(), 1, png.size(), file);
  std::fclose(file);
  return written == png.size();
}

// ------------------------------------------------------------- geometria

struct MeshBuilder {
  std::vector<remixapi_HardcodedVertex> vertices;
  std::vector<uint32_t> indices;

  uint32_t addVertex(float x, float y, float z, float nx, float ny, float nz, float u, float v) {
    remixapi_HardcodedVertex vertex = {};
    vertex.position[0] = x;
    vertex.position[1] = y;
    vertex.position[2] = z;
    vertex.normal[0] = nx;
    vertex.normal[1] = ny;
    vertex.normal[2] = nz;
    vertex.texcoord[0] = u;
    vertex.texcoord[1] = v;
    vertex.color = 0xFFFFFFFFu;
    vertices.push_back(vertex);
    return static_cast<uint32_t>(vertices.size() - 1);
  }

  void addTriangle(uint32_t a, uint32_t b, uint32_t c) {
    indices.push_back(a);
    indices.push_back(b);
    indices.push_back(c);
  }
};

MeshBuilder makeGround(float halfSize) {
  MeshBuilder mesh;
  const uint32_t v0 = mesh.addVertex(-halfSize, 0.f, -halfSize, 0.f, 1.f, 0.f, 0.f, 0.f);
  const uint32_t v1 = mesh.addVertex( halfSize, 0.f, -halfSize, 0.f, 1.f, 0.f, 1.f, 0.f);
  const uint32_t v2 = mesh.addVertex( halfSize, 0.f,  halfSize, 0.f, 1.f, 0.f, 1.f, 1.f);
  const uint32_t v3 = mesh.addVertex(-halfSize, 0.f,  halfSize, 0.f, 1.f, 0.f, 0.f, 1.f);
  mesh.addTriangle(v0, v2, v1);
  mesh.addTriangle(v0, v3, v2);
  return mesh;
}

MeshBuilder makeBox(float size) {
  MeshBuilder mesh;
  const float h = size * 0.5f;

  struct Face {
    float normal[3];
    float corners[4][3];
  };

  const Face faces[6] = {
    { { 0, 1, 0 },  { { -h, h, -h }, { -h, h, h }, { h, h, h }, { h, h, -h } } },
    { { 0, -1, 0 }, { { -h, -h, h }, { -h, -h, -h }, { h, -h, -h }, { h, -h, h } } },
    { { 0, 0, 1 },  { { -h, -h, h }, { h, -h, h }, { h, h, h }, { -h, h, h } } },
    { { 0, 0, -1 }, { { h, -h, -h }, { -h, -h, -h }, { -h, h, -h }, { h, h, -h } } },
    { { 1, 0, 0 },  { { h, -h, h }, { h, -h, -h }, { h, h, -h }, { h, h, h } } },
    { { -1, 0, 0 }, { { -h, -h, -h }, { -h, -h, h }, { -h, h, h }, { -h, h, -h } } },
  };

  for (const Face& face : faces) {
    const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
    mesh.addVertex(face.corners[0][0], face.corners[0][1], face.corners[0][2], face.normal[0], face.normal[1], face.normal[2], 0.f, 0.f);
    mesh.addVertex(face.corners[1][0], face.corners[1][1], face.corners[1][2], face.normal[0], face.normal[1], face.normal[2], 1.f, 0.f);
    mesh.addVertex(face.corners[2][0], face.corners[2][1], face.corners[2][2], face.normal[0], face.normal[1], face.normal[2], 1.f, 1.f);
    mesh.addVertex(face.corners[3][0], face.corners[3][1], face.corners[3][2], face.normal[0], face.normal[1], face.normal[2], 0.f, 1.f);
    mesh.addTriangle(base + 0, base + 1, base + 2);
    mesh.addTriangle(base + 0, base + 2, base + 3);
  }
  return mesh;
}

MeshBuilder makeSphere(float radius, int slices, int stacks) {
  MeshBuilder mesh;
  for (int stack = 0; stack <= stacks; ++stack) {
    const float phi = float(M_PI) * float(stack) / float(stacks);
    for (int slice = 0; slice <= slices; ++slice) {
      const float theta = 2.f * float(M_PI) * float(slice) / float(slices);
      const float x = std::sin(phi) * std::cos(theta);
      const float y = std::cos(phi);
      const float z = std::sin(phi) * std::sin(theta);
      mesh.addVertex(x * radius, y * radius, z * radius, x, y, z,
        float(slice) / float(slices), float(stack) / float(stacks));
    }
  }
  const int rowSize = slices + 1;
  for (int stack = 0; stack < stacks; ++stack) {
    for (int slice = 0; slice < slices; ++slice) {
      const uint32_t a = uint32_t(stack * rowSize + slice);
      const uint32_t b = uint32_t((stack + 1) * rowSize + slice);
      // Kolejnosc zgodna z konwencja Remix API (przod = zgodnie z ruchem
      // wskazowek zegara patrzac z zewnatrz; normalna wierzcholka na zewnatrz).
      mesh.addTriangle(a, a + 1, b);
      mesh.addTriangle(a + 1, b + 1, b);
    }
  }
  return mesh;
}


// ------------------------------------------------- diagnostyka RTX

float halfToFloat(uint16_t h) {
  const uint32_t sign = (h >> 15) & 1u;
  const uint32_t exp = (h >> 10) & 0x1Fu;
  const uint32_t mant = h & 0x3FFu;
  uint32_t bits;
  if (exp == 0) {
    if (mant == 0) {
      bits = sign << 31;
    } else {
      uint32_t e = 127 - 15 + 1;
      uint32_t m = mant;
      while ((m & 0x400u) == 0) { m <<= 1; --e; }
      m &= 0x3FFu;
      bits = (sign << 31) | (e << 23) | (m << 13);
    }
  } else if (exp == 31) {
    bits = (sign << 31) | 0x7F800000u | (mant << 13);
  } else {
    bits = (sign << 31) | ((exp + 127 - 15) << 23) | (mant << 13);
  }
  float f;
  std::memcpy(&f, &bits, sizeof(f));
  return f;
}

bool dumpRtxImage(dxvk::Rc<dxvk::DxvkDevice> device, dxvk::Rc<dxvk::RtxContext> context,
                  const char* path, const dxvk::Rc<dxvk::DxvkImage>& image, float scale) {
  if (image == nullptr) {
    return false;
  }
  const VkExtent3D extent = image->info().extent;
  const VkFormat format = image->info().format;
  const uint32_t bpp = (format == VK_FORMAT_R16G16B16A16_SFLOAT) ? 8
                     : (format == VK_FORMAT_R32G32B32A32_SFLOAT) ? 16
                     : (format == VK_FORMAT_R32_SFLOAT) ? 4 : 4;

  const VkDeviceSize rowPitch = VkDeviceSize(extent.width) * bpp;
  const VkDeviceSize slicePitch = rowPitch * extent.height;

  dxvk::DxvkBufferCreateInfo bufferInfo = {};
  bufferInfo.size = slicePitch;
  bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  bufferInfo.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
  bufferInfo.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
  dxvk::Rc<dxvk::DxvkBuffer> buffer = device->createBuffer(bufferInfo,
    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
    dxvk::DxvkMemoryStats::Category::RTXBuffer, "dump");

  VkImageSubresourceLayers subresource = {};
  subresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  subresource.layerCount = 1;

  context->copyImageToBuffer(buffer, 0, rowPitch, slicePitch, image, subresource, VkOffset3D{0, 0, 0}, extent);
  context->emitMemoryBarrier(0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
    VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
  context->flushCommandList();
  device->waitForIdle();

  const uint8_t* src = static_cast<const uint8_t*>(buffer->mapPtr(0));
  std::vector<uint8_t> rgba(size_t(extent.width) * extent.height * 4);
  double sumR = 0.0, sumG = 0.0, sumB = 0.0, maxV = 0.0;
  uint64_t nonZero = 0;
  for (uint32_t y = 0; y < extent.height; ++y) {
    for (uint32_t x = 0; x < extent.width; ++x) {
      float r = 0, g = 0, b = 0;
      const uint8_t* px = src + y * rowPitch + x * bpp;
      if (format == VK_FORMAT_R16G16B16A16_SFLOAT) {
        const auto* h = reinterpret_cast<const uint16_t*>(px);
        r = halfToFloat(h[0]); g = halfToFloat(h[1]); b = halfToFloat(h[2]);
      } else if (format == VK_FORMAT_R32G32B32A32_SFLOAT) {
        const auto* f = reinterpret_cast<const float*>(px);
        r = f[0]; g = f[1]; b = f[2];
      } else if (format == VK_FORMAT_R32_SFLOAT) {
        r = g = b = *reinterpret_cast<const float*>(px);
      } else if (format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB) {
        r = px[2] / 255.f; g = px[1] / 255.f; b = px[0] / 255.f;
      } else {
        r = px[0] / 255.f; g = px[1] / 255.f; b = px[2] / 255.f;
      }
      sumR += r; sumG += g; sumB += b;
      maxV = std::max(maxV, double(std::max({ r, g, b })));
      if (r != 0.f || g != 0.f || b != 0.f) ++nonZero;
      auto enc = [scale](float v) -> uint8_t {
        if (!(v == v)) return 0;
        v = v * scale;
        if (v < 0.f) v = 0.f;
        if (v > 1.f) v = 1.f;
        v = std::pow(v, 1.f / 2.2f);
        return uint8_t(v * 255.f + 0.5f);
      };
      const size_t o = (size_t(y) * extent.width + x) * 4;
      rgba[o + 0] = enc(r);
      rgba[o + 1] = enc(g);
      rgba[o + 2] = enc(b);
      rgba[o + 3] = 255;
    }
  }
  const double count = double(size_t(extent.width) * extent.height);
  std::printf("dump %s: %ux%u fmt=%u srednie=(%.5f, %.5f, %.5f) max=%.5f niezerowe=%llu/%llu\n",
    path, extent.width, extent.height, uint32_t(format),
    sumR / count, sumG / count, sumB / count, maxV,
    static_cast<unsigned long long>(nonZero), static_cast<unsigned long long>(size_t(count)));

  // Probki pikseli (u,v) w ulamkach rozmiaru obrazu.
  const float sampleUV[][2] = {
    { 0.62f, 0.55f },  // szescian
    { 0.50f, 0.42f },  // metaliczna kula
    { 0.36f, 0.50f },  // mala kula
    { 0.50f, 0.85f },  // podloze
  };
  for (const auto& uv : sampleUV) {
    const uint32_t x = std::min(extent.width - 1, uint32_t(uv[0] * float(extent.width)));
    const uint32_t y = std::min(extent.height - 1, uint32_t(uv[1] * float(extent.height)));
    float r = 0, g = 0, b = 0;
    const uint8_t* px = src + y * rowPitch + x * bpp;
    if (format == VK_FORMAT_R16G16B16A16_SFLOAT) {
      const auto* h = reinterpret_cast<const uint16_t*>(px);
      r = halfToFloat(h[0]); g = halfToFloat(h[1]); b = halfToFloat(h[2]);
    } else if (format == VK_FORMAT_R32G32B32A32_SFLOAT) {
      const auto* f = reinterpret_cast<const float*>(px);
      r = f[0]; g = f[1]; b = f[2];
    } else if (format == VK_FORMAT_R32_SFLOAT) {
      r = g = b = *reinterpret_cast<const float*>(px);
    } else if (format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB) {
      r = px[2] / 255.f; g = px[1] / 255.f; b = px[0] / 255.f;
    } else {
      r = px[0] / 255.f; g = px[1] / 255.f; b = px[2] / 255.f;
    }
    std::printf("  probka (%u,%u): %.5f %.5f %.5f\n", x, y, r, g, b);
  }
  return writePng(path, extent.width, extent.height, rgba.data());
}


// Prosty gradient nieba (gora ciemniejszy blekit, horyzont jasny) do swiatla
// kopulowego. Zapisujemy jako nieskompresowany DDS BGRA8, ktory loaduje
// GliTextureData (PNG nie jest obslugiwany bez kodeka w GLI).
void pushU32Le(std::vector<uint8_t>& out, uint32_t v) {
  out.push_back(uint8_t(v));
  out.push_back(uint8_t(v >> 8));
  out.push_back(uint8_t(v >> 16));
  out.push_back(uint8_t(v >> 24));
}

bool writeSkyDds(const char* path) {
  const uint32_t width = 128, height = 64;
  std::vector<uint8_t> dds;
  dds.insert(dds.end(), { 'D', 'D', 'S', ' ' });
  pushU32Le(dds, 124);                       // dwSize
  pushU32Le(dds, 0x1 | 0x2 | 0x4 | 0x8 | 0x1000);  // CAPS|HEIGHT|WIDTH|PITCH|PIXELFORMAT
  pushU32Le(dds, height);
  pushU32Le(dds, width);
  pushU32Le(dds, width * 4);                 // pitch
  pushU32Le(dds, 0);                         // depth
  pushU32Le(dds, 1);                         // mipMapCount
  for (int i = 0; i < 11; ++i) pushU32Le(dds, 0);
  pushU32Le(dds, 32);                        // pixelformat size
  pushU32Le(dds, 0x4);                       // DDPF_FOURCC
  dds.insert(dds.end(), { 'D', 'X', '1', '0' });  // fourCC DX10
  pushU32Le(dds, 0);                         // bit count
  pushU32Le(dds, 0);                         // R
  pushU32Le(dds, 0);                         // G
  pushU32Le(dds, 0);                         // B
  pushU32Le(dds, 0);                         // A
  pushU32Le(dds, 0x1000);                    // caps TEXTURE
  for (int i = 0; i < 4; ++i) pushU32Le(dds, 0);  // caps2..caps4, reserved2
  // Naglowek DX10 (20 bajtow): DXGI_FORMAT_B8G8R8A8_UNORM = 87.
  pushU32Le(dds, 87);
  pushU32Le(dds, 3);                         // D3D10_RESOURCE_DIMENSION_TEXTURE2D
  pushU32Le(dds, 0);                         // miscFlag
  pushU32Le(dds, 1);                         // arraySize
  pushU32Le(dds, 0);                         // miscFlags2

  for (uint32_t y = 0; y < height; ++y) {
    const float t = float(y) / float(height - 1);  // 0 = gora, 1 = dol
    const float r = 0.22f + 0.55f * t;
    const float g = 0.36f + 0.50f * t;
    const float b = 0.78f + 0.18f * t;
    for (uint32_t x = 0; x < width; ++x) {
      dds.push_back(uint8_t(std::min(1.f, b) * 255.f + 0.5f));
      dds.push_back(uint8_t(std::min(1.f, g) * 255.f + 0.5f));
      dds.push_back(uint8_t(std::min(1.f, r) * 255.f + 0.5f));
      dds.push_back(255);
    }
  }

  FILE* file = std::fopen(path, "wb");
  if (file == nullptr) {
    return false;
  }
  const size_t written = std::fwrite(dds.data(), 1, dds.size(), file);
  std::fclose(file);
  return written == dds.size();
}

// -------------------------------------------------------------- macierze

remixapi_Transform makeTransform(float x, float y, float z, float scale = 1.f) {
  remixapi_Transform transform = {};
  std::memset(&transform, 0, sizeof(transform));
  transform.matrix[0][0] = scale;
  transform.matrix[1][1] = scale;
  transform.matrix[2][2] = scale;
  // remixapi_Transform: translacja w czwartej kolumnie (m[0..2][3]).
  transform.matrix[0][3] = x;
  transform.matrix[1][3] = y;
  transform.matrix[2][3] = z;
  return transform;
}

remixapi_Float3D makeFloat3D(float x, float y, float z) {
  remixapi_Float3D value = {};
  value.x = x;
  value.y = y;
  value.z = z;
  return value;
}

struct Scene {
  remixapi_Interface api = {};

  remixapi_MaterialHandle materials[4] = {};
  remixapi_MeshHandle meshes[4] = {};
  remixapi_LightHandle sun = nullptr;
  remixapi_LightHandle dome = nullptr;
  uint32_t meshCount = 0;
  uint32_t materialCount = 0;
};

remixapi_MaterialHandle createMaterial(
  Scene&                  scene,
  uint64_t                hash,
  const remixapi_Float3D& albedo,
  float                   roughness,
  float                   metallic) {
  remixapi_MaterialInfoOpaqueEXT opaque = {};
  opaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
  opaque.albedoConstant = albedo;
  opaque.roughnessConstant = roughness;
  opaque.metallicConstant = metallic;
  opaque.opacityConstant = 1.f;
  // alphaTestType to VkCompareOp (7 = VK_COMPARE_OP_ALWAYS). Wartosc 0 (NEVER)
  // powoduje, ze kazde trafienie promienia jest odrzucane przez alpha test.
  opaque.alphaTestType = 7;
  opaque.alphaReferenceValue = 0;

  remixapi_MaterialInfo info = {};
  info.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
  info.pNext = &opaque;
  info.hash = hash;
  info.emissiveIntensity = 0.f;
  info.filterMode = 1;  // liniowe
  info.wrapModeU = 1;
  info.wrapModeV = 1;

  remixapi_MaterialHandle handle = nullptr;
  const remixapi_ErrorCode result = scene.api.CreateMaterial(&info, &handle);
  if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
    std::fprintf(stderr, "CreateMaterial nie powiodlo sie: %d\n", int(result));
    return nullptr;
  }
  scene.materials[scene.materialCount++] = handle;
  return handle;
}

remixapi_MeshHandle createMesh(Scene& scene, const MeshBuilder& mesh, remixapi_MaterialHandle material) {
  remixapi_MeshInfoSurfaceTriangles surface = {};
  surface.vertices_values = mesh.vertices.data();
  surface.vertices_count = mesh.vertices.size();
  surface.indices_values = mesh.indices.data();
  surface.indices_count = mesh.indices.size();
  surface.material = material;

  remixapi_MeshInfo info = {};
  info.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
  info.surfaces_values = &surface;
  info.surfaces_count = 1;

  remixapi_MeshHandle handle = nullptr;
  const remixapi_ErrorCode result = scene.api.CreateMesh(&info, &handle);
  if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
    std::fprintf(stderr, "CreateMesh nie powiodlo sie: %d\n", int(result));
    return nullptr;
  }
  scene.meshes[scene.meshCount++] = handle;
  return handle;
}

bool setupCamera(Scene& scene, float width, float height, bool alternateCamera, float orbitAngle = 0.f) {
  // Drugi wariant kamery: inny punkt widzenia (lewa strona, nizej i blizej),
  // ten sam cel, aby weryfikowac geometrie, cienie i odbicia z innej strony.
  const float px0 = alternateCamera ? -5.2f : 5.5f;
  const float py = alternateCamera ? 2.35f : 3.2f;
  const float pz0 = alternateCamera ? 6.8f : 7.5f;
  const float tx = alternateCamera ? 0.35f : 0.f;
  const float ty = alternateCamera ? 0.85f : 1.f;
  const float tz = alternateCamera ? 0.35f : 0.f;
  // Optional orbit around the target (image-quality tests of frame generation):
  // the camera position is rotated about the vertical axis through the target.
  float px = px0, pz = pz0;
  if (orbitAngle != 0.f) {
    const float c = std::cos(orbitAngle), s = std::sin(orbitAngle);
    const float dx = px0 - tx, dz = pz0 - tz;
    px = tx + c * dx - s * dz;
    pz = tz + s * dx + c * dz;
  }

  // Kierunek patrzenia (od kamery do celu), normalizowany.
  float fx = tx - px, fy = ty - py, fz = tz - pz;
  {
    const float len = std::sqrt(fx * fx + fy * fy + fz * fz);
    fx /= len; fy /= len; fz /= len;
  }

  // Uklad lewoskretny (Remix/D3D9: X w prawo, Y w gore, Z w glab):
  // right = up x forward, up = forward x right. Odwrotna kolejnosc dawalaby
  // odbicie lustrzane (right = -X), ktore Remix wykrywa jako mirror transform
  // i odwraca front face instancji (TRIANGLE_FLIP_FACING), co przy culling
  // usuwa cala geometrie.
  float rx = 1.f * fz - 0.f * fy;
  float ry = 0.f * fx - 0.f * fz;
  float rz = 0.f * fy - 1.f * fx;
  {
    const float len = std::sqrt(rx * rx + ry * ry + rz * rz);
    rx /= len; ry /= len; rz /= len;
  }
  const float ux = fy * rz - fz * ry;
  const float uy = fz * rx - fx * rz;
  const float uz = fx * ry - fy * rx;

  const float fovY = 55.f * float(M_PI) / 180.f;
  const float aspect = width / height;
  const float nearPlane = 0.1f;
  const float farPlane = 500.f;
  const float t = std::tan(fovY * 0.5f);

  // World -> view (wektory wierszowe, konwencja DXVK/D3D9).
  remixapi_CameraInfo camera = {};
  camera.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO;
  camera.pNext = nullptr;
  camera.type = REMIXAPI_CAMERA_TYPE_WORLD;

  const float view[4][4] = {
    { rx, ux, fx, 0.f },
    { ry, uy, fy, 0.f },
    { rz, uz, fz, 0.f },
    { -(px * rx + py * ry + pz * rz), -(px * ux + py * uy + pz * uz), -(px * fx + py * fy + pz * fz), 1.f },
  };
  const float projection[4][4] = {
    { 1.f / (aspect * t), 0.f, 0.f, 0.f },
    { 0.f, 1.f / t, 0.f, 0.f },
    { 0.f, 0.f, farPlane / (farPlane - nearPlane), 1.f },
    { 0.f, 0.f, -(nearPlane * farPlane) / (farPlane - nearPlane), 0.f },
  };
  std::memcpy(camera.view, view, sizeof(view));
  std::memcpy(camera.projection, projection, sizeof(projection));

  const remixapi_ErrorCode result = scene.api.SetupCamera(&camera);
  if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
    std::fprintf(stderr, "SetupCamera nie powiodlo sie: %d\n", int(result));
    return false;
  }
  return true;
}

bool createLights(Scene& scene, remixapi_TextureHandle skyTexture, bool alternateLighting) {
  remixapi_LightInfoDistantEXT distant = {};
  distant.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT;
  {
    // Trzeci wariant: inne polorzenie i barwa slonca oraz inna radiancja
    // kopuly (chlodniejszy, slabszy ambient) — zmienia cienie i odbicia.
    float dx = alternateLighting ? 0.85f : 0.35f;
    float dy = alternateLighting ? -0.55f : -1.f;
    float dz = alternateLighting ? 0.25f : 0.45f;
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    dx /= len; dy /= len; dz /= len;
    distant.direction = makeFloat3D(dx, dy, dz);
  }
  distant.angularDiameterDegrees = 1.2f;
  distant.volumetricRadianceScale = 1.f;

  remixapi_LightInfo sunInfo = {};
  sunInfo.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
  sunInfo.pNext = &distant;
  sunInfo.hash = 0x5A17C0DEull;
  sunInfo.radiance = alternateLighting
    ? makeFloat3D(3.4f, 2.0f, 1.1f)
    : makeFloat3D(3.0f, 2.7f, 2.3f);

  {
    const remixapi_ErrorCode code = scene.api.CreateLight(&sunInfo, &scene.sun);
    if (code != REMIXAPI_ERROR_CODE_SUCCESS || scene.sun == nullptr) {
      std::fprintf(stderr, "CreateLight (sun) nie powiodlo sie: kod %d\n", int(code));
      return false;
    }
  }

  remixapi_Transform domeTransform = {};
  domeTransform.matrix[0][0] = 1.f;
  domeTransform.matrix[1][1] = 1.f;
  domeTransform.matrix[2][2] = 1.f;

  remixapi_LightInfoDomeEXT dome = {};
  dome.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT;
  dome.transform = domeTransform;
  dome.colorTexture = skyTexture;
  dome.opacity = 1.f;
  dome.blendType = 0;

  remixapi_LightInfo domeInfo = {};
  domeInfo.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
  domeInfo.pNext = &dome;
  domeInfo.hash = 0xD0DE0001ull;
  domeInfo.radiance = alternateLighting
    ? makeFloat3D(0.16f, 0.22f, 0.42f)
    : makeFloat3D(0.3f, 0.36f, 0.45f);

  {
    const remixapi_ErrorCode code = scene.api.CreateLight(&domeInfo, &scene.dome);
    if (code != REMIXAPI_ERROR_CODE_SUCCESS || scene.dome == nullptr) {
      std::fprintf(stderr, "CreateLight (dome) nie powiodlo sie: kod %d\n", int(code));
      return false;
    }
  }

  return true;
}

}


// -----------------------------------------------------------------------------
// Demo WSI: natywne okno Wayland/X11 + VkSurface + VkSwapchain + RTX Remix.
//
// Renderuje te sama scene co remix_offscreen_render do obrazu docelowego,
// a nastepnie prezentuje go w oknie przez vk::Presenter i DxvkSwapchainBlitter.
// Obsluguje resize (konfiguracja okna), pelny ekran, zamykanie okna i (opcjonalnie)
// zapis zrzutu ostatniej klatki. Tryb bezokienkowy pozostaje w osobnym narzedziu.
// -----------------------------------------------------------------------------

namespace {

struct WindowArgs {
  uint32_t width = 1280;
  uint32_t height = 720;
  uint32_t frames = 0;  // 0 = do zamkniecia okna
  bool fullscreen = false;
  bool alternateCamera = false;
  bool alternateLighting = false;
  rtxwsi::LinuxWindow::Backend backend = rtxwsi::LinuxWindow::Backend::Auto;
  std::string title = "RTX Remix Linux - WSI";
  std::string screenshotPath;
  bool dlfg = false;              // present through DxvkDLFGPresenter (DLSS Frame Generation)
  uint32_t generatedFrames = 1;   // generated frames per rendered frame (2+ = Multi Frame Generation)
  float orbitStep = 0.f;          // camera orbit per rendered frame (radians)
  std::string captureDir;         // save rendered frames captureFrom..captureFrom+captureCount-1 (1-based)
  uint32_t captureFrom = 1;
  uint32_t captureCount = 0;
};

bool parseWindowArgs(int argc, char** argv, WindowArgs& args) {
  bool gotWidth = false, gotHeight = false, gotFrames = false;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--x11") {
      args.backend = rtxwsi::LinuxWindow::Backend::X11;
    } else if (arg == "--wayland") {
      args.backend = rtxwsi::LinuxWindow::Backend::Wayland;
    } else if (arg == "--fullscreen") {
      args.fullscreen = true;
    } else if (arg == "--dlfg") {
      args.dlfg = true;
    } else if (arg == "--dlfg-frames" && i + 1 < argc) {
      args.dlfg = true;
      args.generatedFrames = uint32_t(std::max<long>(std::atol(argv[++i]), 1));
    } else if (arg == "--orbit-step" && i + 1 < argc) {
      args.orbitStep = float(std::atof(argv[++i]));
    } else if (arg == "--capture-dir" && i + 1 < argc) {
      args.captureDir = argv[++i];
    } else if (arg == "--capture-from" && i + 1 < argc) {
      args.captureFrom = uint32_t(std::max<long>(std::atol(argv[++i]), 1));
    } else if (arg == "--capture-count" && i + 1 < argc) {
      args.captureCount = uint32_t(std::max<long>(std::atol(argv[++i]), 0));
    } else if (arg == "--screenshot" && i + 1 < argc) {
      args.screenshotPath = argv[++i];
    } else if (arg == "--title" && i + 1 < argc) {
      args.title = argv[++i];
    } else if (arg == "domyslna") {
      args.alternateCamera = false;
    } else if (arg == "alternatywna") {
      args.alternateCamera = true;
    } else if (arg == "domyslne") {
      args.alternateLighting = false;
    } else if (arg == "alternatywne") {
      args.alternateLighting = true;
    } else if (!arg.empty() && arg[0] != '-') {
      const long value = std::atol(arg.c_str());
      if (!gotWidth) { args.width = uint32_t(std::max<long>(value, 1)); gotWidth = true; }
      else if (!gotHeight) { args.height = uint32_t(std::max<long>(value, 1)); gotHeight = true; }
      else if (!gotFrames) { args.frames = uint32_t(std::max<long>(value, 0)); gotFrames = true; }
      else {
        std::fprintf(stderr, "Nieznany argument pozycyjny: %s\n", arg.c_str());
        return false;
      }
    } else {
      std::fprintf(stderr, "Nieznany argument: %s\n", arg.c_str());
      return false;
    }
  }
  return true;
}

dxvk::Rc<dxvk::DxvkImage> createRenderTarget(
    const dxvk::Rc<dxvk::DxvkDevice>& device, uint32_t width, uint32_t height) {
  dxvk::DxvkImageCreateInfo imageInfo = {};
  imageInfo.type = VK_IMAGE_TYPE_2D;
  imageInfo.format = VK_FORMAT_B8G8R8A8_SRGB;
  // Mutable format: the blit into the (UNORM) swapchain reads the target through a
  // UNORM view, so the sRGB-encoded bytes reach the window unchanged.
  imageInfo.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
  imageInfo.sampleCount = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.extent = { width, height, 1 };
  imageInfo.numLayers = 1;
  imageInfo.mipLevels = 1;
  imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                  | VK_IMAGE_USAGE_SAMPLED_BIT
                  | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                  | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  imageInfo.stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
                   | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                   | VK_PIPELINE_STAGE_TRANSFER_BIT;
  imageInfo.access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT
                   | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                   | VK_ACCESS_SHADER_READ_BIT
                   | VK_ACCESS_TRANSFER_READ_BIT
                   | VK_ACCESS_TRANSFER_WRITE_BIT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  return device->createImage(imageInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                             dxvk::DxvkMemoryStats::Category::RTXBuffer,
                             "Windowed Offscreen Target");
}

dxvk::Rc<dxvk::DxvkImageView> createSampledView(
    const dxvk::Rc<dxvk::DxvkDevice>& device,
    const dxvk::Rc<dxvk::DxvkImage>& image,
    bool swapchainIsSrgb) {
  dxvk::DxvkImageViewCreateInfo viewInfo = {};
  viewInfo.type = VK_IMAGE_VIEW_TYPE_2D;
  // Sampling an *_SRGB view decodes to linear; the UNORM swapchain would then show
  // linear values as if they were sRGB (too dark). Read the bytes as they are.
  // (With an *_SRGB swapchain decode + encode cancel out, so the sRGB view is right there.)
  viewInfo.format = image->info().format == VK_FORMAT_B8G8R8A8_SRGB && !swapchainIsSrgb
    ? VK_FORMAT_B8G8R8A8_UNORM : image->info().format;
  viewInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
  viewInfo.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
  viewInfo.minLevel = 0;
  viewInfo.numLevels = 1;
  viewInfo.minLayer = 0;
  viewInfo.numLayers = 1;
  return device->createImageView(image, viewInfo);
}

dxvk::Rc<dxvk::DxvkImageView> createSwapchainView(
    const dxvk::Rc<dxvk::DxvkDevice>& device,
    VkImage image, VkFormat format, VkExtent2D extent) {
  dxvk::DxvkImageCreateInfo imageInfo = {};
  imageInfo.type = VK_IMAGE_TYPE_2D;
  imageInfo.format = format;
  imageInfo.flags = 0;
  imageInfo.sampleCount = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.extent = { extent.width, extent.height, 1 };
  imageInfo.numLayers = 1;
  imageInfo.mipLevels = 1;
  imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  imageInfo.stages = 0;
  imageInfo.access = 0;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  imageInfo.shared = VK_TRUE;

  dxvk::DxvkImageViewCreateInfo viewInfo = {};
  viewInfo.type = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = format;
  viewInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  viewInfo.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
  viewInfo.minLevel = 0;
  viewInfo.numLevels = 1;
  viewInfo.minLayer = 0;
  viewInfo.numLayers = 1;

  dxvk::Rc<dxvk::DxvkImage> wrapped = device->createImageFromVkImage(imageInfo, image);
  return device->createImageView(wrapped, viewInfo);
}

dxvk::vk::PresenterDesc makePresenterDesc(uint32_t width, uint32_t height, bool mailbox, uint32_t generatedFrames = 0) {
  dxvk::vk::PresenterDesc desc = {};
  desc.imageExtent = { std::max(width, 1u), std::max(height, 1u) };
  // Frame generation presents 1 + generatedFrames images per rendered frame.
  desc.imageCount = std::max(3u, generatedFrames + 2u);
  // Target jest juz w sRGB (format B8G8R8A8_SRGB), wiec preferujemy UNORM,
  // aby blit prezentacji nie wykonal podwojnej konwersji koloru.
  static const VkSurfaceFormatKHR formats[] = {
    { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
    { VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
    { VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
    { VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
  };
  desc.numFormats = uint32_t(sizeof(formats) / sizeof(formats[0]));
  for (uint32_t i = 0; i < desc.numFormats; ++i)
    desc.formats[i] = formats[i];
  static const VkPresentModeKHR presentModes[] = {
    VK_PRESENT_MODE_FIFO_KHR,
    VK_PRESENT_MODE_MAILBOX_KHR,
    VK_PRESENT_MODE_IMMEDIATE_KHR,
    VK_PRESENT_MODE_FIFO_RELAXED_KHR,
  };
  if (mailbox) {
    desc.presentModes[0] = VK_PRESENT_MODE_MAILBOX_KHR;
    desc.presentModes[1] = VK_PRESENT_MODE_IMMEDIATE_KHR;
    desc.presentModes[2] = VK_PRESENT_MODE_FIFO_KHR;
    desc.presentModes[3] = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
  } else {
    desc.presentModes[0] = VK_PRESENT_MODE_FIFO_KHR;
    desc.presentModes[1] = VK_PRESENT_MODE_MAILBOX_KHR;
    desc.presentModes[2] = VK_PRESENT_MODE_IMMEDIATE_KHR;
    desc.presentModes[3] = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
  }
  desc.numPresentModes = 4;
  desc.fullScreenExclusive = VK_FULL_SCREEN_EXCLUSIVE_DISALLOWED_EXT;
  return desc;
}

} // namespace

int main(int argc, char** argv) {
  WindowArgs args;
  if (!parseWindowArgs(argc, argv, args)) {
    std::fprintf(stderr, "Uzycie: %s [szerokosc] [wysokosc] [klatki] [--x11|--wayland] [--fullscreen] [--screenshot plik.png] [--title tekst] [--dlfg] [--dlfg-frames N] [--orbit-step rad] [--capture-dir dir --capture-from N --capture-count K]\n", argv[0]);
    return 2;
  }

  dxvk::Logger::initRtxLog();

  rtxwsi::LinuxWindow::CreateOptions winOptions;
  winOptions.width = args.width;
  winOptions.height = args.height;
  winOptions.title = args.title;
  winOptions.backend = args.backend;
  winOptions.fullscreen = args.fullscreen;

  std::string windowError;
  std::unique_ptr<rtxwsi::LinuxWindow> window = rtxwsi::LinuxWindow::create(winOptions, &windowError);
  if (!window) {
    std::fprintf(stderr, "Nie udalo sie utworzyc okna: %s\n", windowError.c_str());
    return 3;
  }
  dxvk::Logger::info(dxvk::str::format("[WSI] Okno utworzone (", window->backendName(), "): ",
    window->width(), "x", window->height(), " fullscreen=", window->fullscreen() ? "tak" : "nie"));

  auto windowHandle = std::make_unique<dxvk::linux_wsi::WindowHandle>(window->windowHandle());

  struct RuntimeGuard {
    dxvk::Rc<dxvk::DxvkDevice> device;
    ~RuntimeGuard() {
      if (device != nullptr) {
        remixapi_dxvk_RegisterNativeDevice(nullptr, nullptr);
        dxvk::shutdownNativeRuntime(device);
      }
    }
  } guard;

  try {
    dxvk::Rc<dxvk::DxvkInstance> instance = new dxvk::DxvkInstance();
    if (instance->adapterCount() == 0) {
      std::fprintf(stderr, "Brak adapterow Vulkan\n");
      return 1;
    }
    dxvk::Rc<dxvk::DxvkAdapter> adapter = instance->enumAdapters(0);
    dxvk::DxvkDeviceFeatures features = dxvk::createNativeDeviceFeatures(*adapter);
    dxvk::Rc<dxvk::DxvkDevice> device = adapter->createDevice(instance, features);
    if (device == nullptr) {
      std::fprintf(stderr, "Nie udalo sie utworzyc DxvkDevice\n");
      return 2;
    }
    guard.device = device;

    dxvk::Rc<dxvk::RtxContext> context = new dxvk::RtxContext(device);
    context->beginRecording(device->createCommandList());
    uint32_t width = window->width();
    uint32_t height = window->height();
    context->resetScreenResolution({ width, height, 1 });

    if (!remixapi_dxvk_RegisterNativeDevice(device.ptr(), static_cast<dxvk::DxvkContext*>(context.ptr()))) {
      std::fprintf(stderr, "Rejestracja natywnego urzadzenia w API Remix nie powiodla sie\n");
      return 3;
    }

    Scene scene;
    remixapi_InitializeLibraryInfo initInfo = {};
    initInfo.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
    initInfo.version = REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH);
    if (remixapi_InitializeLibrary(&initInfo, &scene.api) != REMIXAPI_ERROR_CODE_SUCCESS) {
      std::fprintf(stderr, "remixapi_InitializeLibrary nie powiodlo sie\n");
      return 4;
    }

    const remixapi_MaterialHandle groundMaterial = createMaterial(scene, 0x1001, makeFloat3D(0.55f, 0.55f, 0.58f), 0.75f, 0.0f);
    const remixapi_MaterialHandle metalMaterial = createMaterial(scene, 0x1002, makeFloat3D(0.95f, 0.93f, 0.88f), 0.08f, 1.0f);
    const remixapi_MaterialHandle redMaterial = createMaterial(scene, 0x1003, makeFloat3D(0.75f, 0.12f, 0.10f), 0.45f, 0.0f);
    const remixapi_MaterialHandle emissiveMaterial = createMaterial(scene, 0x1004, makeFloat3D(0.1f, 0.8f, 0.2f), 0.6f, 0.0f);
    if (!groundMaterial || !metalMaterial || !redMaterial || !emissiveMaterial) return 5;

    const MeshBuilder groundMesh = makeGround(12.f);
    const MeshBuilder sphereMesh = makeSphere(1.f, 48, 32);
    const MeshBuilder boxMesh = makeBox(1.6f);
    const MeshBuilder smallMesh = makeSphere(0.45f, 24, 16);

    const remixapi_MeshHandle ground = createMesh(scene, groundMesh, groundMaterial);
    const remixapi_MeshHandle sphere = createMesh(scene, sphereMesh, metalMaterial);
    const remixapi_MeshHandle box = createMesh(scene, boxMesh, redMaterial);
    const remixapi_MeshHandle small = createMesh(scene, smallMesh, emissiveMaterial);
    if (!ground || !sphere || !box || !small) return 6;

    scene.api.SetConfigVariable("rtx.autoExposure.enabled", "0");
    scene.api.SetConfigVariable("rtx.userBrightness.userBrightness", "50");

    remixapi_TextureHandle skyTexture = nullptr;
    const char* skyPath = "rtx-remix/captures/sky_gradient.dds";
    if (writeSkyDds(skyPath)) {
      const std::wstring wideSkyPath(skyPath, skyPath + std::strlen(skyPath));
      scene.api.CreateTextureFromFile(wideSkyPath.c_str(), &skyTexture);
    }

    if (!createLights(scene, skyTexture, args.alternateLighting)) return 7;

    // Prezenter + swapchain
    dxvk::vk::PresenterDevice presenterDevice;
    presenterDevice.queueFamily = device->queues().graphics.queueFamily;
    presenterDevice.queue = device->queues().graphics.queueHandle;
    presenterDevice.adapter = adapter->handle();
    presenterDevice.features.fullScreenExclusive = false;
    // Reflex (VK_NV_low_latency2): the swapchain must be created with latency
    // mode enabled and presents must carry the Reflex frame id.
    dxvk::RtxReflex& reflex = device->getCommon()->metaReflex();
    presenterDevice.features.lowLatency = reflex.reflexInitialized();
    dxvk::Logger::info(dxvk::str::format("[Reflex] initialized=", reflex.reflexInitialized() ? 1 : 0));

    // Na Waylandzie domyslnie wybieramy MAILBOX: sterownik NVIDIA 620.70
    // w trybie FIFO potrafi zablokowac vkQueuePresentKHR w wl_display_dispatch_queue
    // przed pierwsza prezentacja (czekajac na frame callback dla niezmapowanej
    // powierzchni). MAILBOX prezentuje w rytmie kompozytora, a glowna petla
    // dba o pacing. RTX_WSI_VSYNC=1 wymusza FIFO, =0 wymusza MAILBOX.
    bool mailbox = (std::strcmp(window->backendName(), "wayland") == 0);
    if (const char* vsync = std::getenv("RTX_WSI_VSYNC")) {
      mailbox = (std::strcmp(vsync, "0") == 0);
    }
    dxvk::Logger::info(dxvk::str::format("[WSI] Tryb prezentacji: ",
      mailbox ? "MAILBOX" : "FIFO", " (backend ", window->backendName(), ")"));
    // DLSS Frame Generation: DxvkDLFGPresenter owns the swapchain, runs DLSS-G on
    // the present queue and presents the generated frames before each rendered one.
    dxvk::DxvkDLFGPresenter* dlfgPresenter = nullptr;
    uint32_t dlfgFrames = 0;
    if (args.dlfg) {
      // NGX is initialised lazily (first ray-traced frame); query its capabilities now.
      device->getCommon()->metaNGXContext().waitForInitialization();
      if (!context->isDLFGEnabled()) {
        std::fprintf(stderr, "DLFG RESULT: unavailable (%s)\n",
                     device->getCommon()->metaDLFG().getDLFGNotSupportedReason().c_str());
        return 10;
      }
      const uint32_t maxFrames = context->dlfgMaxSupportedInterpolatedFrameCount();
      dlfgFrames = std::min(args.generatedFrames, std::max(maxFrames, 1u));
      dxvk::DxvkDLFG::maxInterpolatedFrames.setDeferred(dlfgFrames);
      presenterDevice.queueFamily = device->queues().present.queueFamily;
      presenterDevice.queue = device->queues().present.queueHandle;
      // Frame generation requires vsync off (MAILBOX/IMMEDIATE).
      mailbox = true;
      dxvk::Logger::info(dxvk::str::format("[DLFG] Frame generation: ", dlfgFrames,
        " generated frame(s) per rendered frame (driver maximum ", maxFrames, ")"));
    }
    dxvk::Rc<dxvk::vk::Presenter> presenter;
    if (args.dlfg) {
      dlfgPresenter = new dxvk::DxvkDLFGPresenter(device, context,
        static_cast<HWND>(windowHandle.get()), instance->vki(), device->vkd(), presenterDevice,
        makePresenterDesc(width, height, mailbox, dlfgFrames));
      presenter = dlfgPresenter;
    } else {
      presenter = new dxvk::vk::Presenter(
        static_cast<HWND>(windowHandle.get()),
        instance->vki(), device->vkd(), presenterDevice,
        makePresenterDesc(width, height, mailbox));
    }

    dxvk::Rc<dxvk::DxvkSwapchainBlitter> blitter = new dxvk::DxvkSwapchainBlitter(device);
    dxvk::Rc<dxvk::DxvkContext> blitContext = new dxvk::DxvkContext(device);

    dxvk::Rc<dxvk::DxvkImage> target;
    dxvk::Rc<dxvk::DxvkImageView> targetView;
    std::vector<dxvk::Rc<dxvk::DxvkImageView>> swapViews;

    auto rebuildSwapchainViews = [&]() {
      swapViews.clear();
      if (!presenter->hasSwapChain())
        return;
      const dxvk::vk::PresenterInfo info = presenter->info();
      if (info.imageCount == 0)
        return;
      swapViews.resize(info.imageCount);
      for (uint32_t i = 0; i < info.imageCount; ++i) {
        swapViews[i] = createSwapchainView(device, presenter->getImage(i).image,
                                           info.format.format, info.imageExtent);
      }
    };

    auto rebuildTarget = [&](uint32_t newWidth, uint32_t newHeight) {
      width = newWidth;
      height = newHeight;
      targetView = nullptr;
      target = createRenderTarget(device, width, height);
      context->changeImageLayout(target, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
      {
        const VkFormat swapFormat = presenter->info().format.format;
        targetView = createSampledView(device, target,
          swapFormat == VK_FORMAT_B8G8R8A8_SRGB || swapFormat == VK_FORMAT_R8G8B8A8_SRGB);
      }
      context->resetScreenResolution({ width, height, 1 });
    };

    rebuildSwapchainViews();
    {
      const auto info = presenter->info();
      if (info.imageExtent.width > 0 && info.imageExtent.height > 0) {
        width = info.imageExtent.width;
        height = info.imageExtent.height;
      }
      rebuildTarget(width, height);
    }

    // Czekamy na prewarming shaderow (analogicznie do renderera offscreen).
    device->getCommon()->getRtxInitializer().waitForShaderPrewarm();
    {
      const auto start = std::chrono::steady_clock::now();
      while (context->getCommonObjects()->pipelineManager().remixShaderCompilationCount() > 0) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
          std::chrono::steady_clock::now() - start).count();
        if (elapsed > 300) break;
        std::this_thread::sleep_for(std::chrono::seconds(1));
      }
    }

    uint64_t renderedFrames = 0;
    uint64_t loopIteration = 0;
    const auto frameInterval = std::chrono::nanoseconds(1000000000ull / 60ull);
    auto nextFrameTime = std::chrono::steady_clock::now();
    auto recreateForResize = [&]() {
      device->waitForIdle();
      swapViews.clear();
      targetView = nullptr;
      target = nullptr;

      // Konsumujemy ewentualne kolejne zdarzenia okna, aby znac aktualny rozmiar.
      window->pollEvents(false);
      const uint32_t requestedWidth = window->width();
      const uint32_t requestedHeight = window->height();

      dxvk::vk::PresenterDesc desc = makePresenterDesc(requestedWidth, requestedHeight, mailbox, dlfgFrames);
      VkResult result = presenter->recreateSwapChain(desc);
      if (result == VK_SUCCESS && presenter->hasSwapChain()) {
        const dxvk::vk::PresenterInfo info = presenter->info();
        if (info.imageExtent.width > 0 && info.imageExtent.height > 0) {
          rebuildSwapchainViews();
          rebuildTarget(info.imageExtent.width, info.imageExtent.height);
          dxvk::Logger::info(dxvk::str::format("[WSI] Resize: ", info.imageExtent.width, "x", info.imageExtent.height));
        }
      } else {
        dxvk::Logger::warn(dxvk::str::format("[WSI] recreateSwapChain po resize zwrocil ", result));
      }
    };

    // Readback of the rendered frame (target) to a PNG: final screenshot and capture series.
    auto saveTarget = [&](const char* path) -> bool {
      device->waitForIdle();
      const VkDeviceSize rowPitch = VkDeviceSize(width) * 4;
      const VkDeviceSize slicePitch = rowPitch * height;
      dxvk::DxvkBufferCreateInfo bufferInfo = {};
      bufferInfo.size = slicePitch;
      bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      bufferInfo.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
      bufferInfo.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
      dxvk::Rc<dxvk::DxvkBuffer> readback = device->createBuffer(bufferInfo,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        dxvk::DxvkMemoryStats::Category::RTXBuffer, "Windowed Readback");
      VkImageSubresourceLayers subresource = {};
      subresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      subresource.mipLevel = 0;
      subresource.baseArrayLayer = 0;
      subresource.layerCount = 1;
      context->copyImageToBuffer(readback, 0, rowPitch, slicePitch, target, subresource,
                                 VkOffset3D{0, 0, 0}, VkExtent3D{width, height, 1});
      context->emitMemoryBarrier(0,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
      context->flushCommandList();
      device->waitForIdle();
      const uint8_t* pixels = static_cast<const uint8_t*>(readback->mapPtr(0));
      if (pixels != nullptr) {
        std::vector<uint8_t> rgba(size_t(width) * height * 4);
        for (size_t i = 0; i < size_t(width) * height; ++i) {
          rgba[i * 4 + 0] = pixels[i * 4 + 2];
          rgba[i * 4 + 1] = pixels[i * 4 + 1];
          rgba[i * 4 + 2] = pixels[i * 4 + 0];
          rgba[i * 4 + 3] = 255;
        }
        return writePng(path, width, height, rgba.data());
      }
      return false;
    };

    while (!window->shouldClose()) {
      if (args.frames > 0 && renderedFrames >= args.frames)
        break;

      window->pollEvents(args.frames == 0);
      if (window->shouldClose())
        break;
      if (window->consumeResized()) {
        recreateForResize();
        if (!presenter->hasSwapChain() || swapViews.empty() || target == nullptr) {
          // Zminimalizowane okno (0x0): poczekaj na kolejne zdarzenie.
          std::this_thread::sleep_for(std::chrono::milliseconds(16));
          continue;
        }
      }

      if (!presenter->hasSwapChain() || swapViews.empty() || target == nullptr || targetView == nullptr) {
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        continue;
      }

      const uint64_t reflexFrameId = renderedFrames + 1;
      reflex.updateMode();
      reflex.sleep();
      reflex.beginSimulation(reflexFrameId);
      // Input is sampled at the start of the simulation (PCL ping equivalent on Linux).
      reflex.latencyPing(reflexFrameId);
      if (!setupCamera(scene, float(width), float(height), args.alternateCamera, args.orbitStep * float(renderedFrames))) {
        std::fprintf(stderr, "SetupCamera nie powiodlo sie\n");
        return 8;
      }
      scene.api.DrawLightInstance(scene.sun);
      scene.api.DrawLightInstance(scene.dome);
      const remixapi_Transform groundTransform = makeTransform(0.f, 0.f, 0.f);
      const remixapi_Transform sphereTransform = makeTransform(0.f, 1.f, 0.f);
      const remixapi_Transform boxTransform = makeTransform(2.6f, 0.8f, 0.6f, 1.f);
      const remixapi_Transform smallTransform = makeTransform(-2.2f, 0.45f, 1.4f);
      remixapi_InstanceInfo instanceInfo = {};
      instanceInfo.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      instanceInfo.categoryFlags = 0;
      auto draw = [&](remixapi_MeshHandle mesh, const remixapi_Transform& transform, bool doubleSided) {
        instanceInfo.mesh = mesh;
        instanceInfo.transform = transform;
        instanceInfo.doubleSided = doubleSided ? 1 : 0;
        return scene.api.DrawInstance(&instanceInfo);
      };
      draw(ground, groundTransform, false);
      draw(sphere, sphereTransform, false);
      draw(box, boxTransform, false);
      draw(small, smallTransform, false);

      reflex.endSimulation(reflexFrameId);
      reflex.beginRendering(reflexFrameId);
      context->endFrame(device->getCurrentFrameId(), target, true);
      context->flushCommandList();
      reflex.endRendering(reflexFrameId);
      device->waitForIdle();
      if (!args.captureDir.empty() && reflexFrameId >= args.captureFrom &&
          reflexFrameId < uint64_t(args.captureFrom) + args.captureCount) {
        char name[64];
        std::snprintf(name, sizeof(name), "/rendered_%llu.png", (unsigned long long) reflexFrameId);
        saveTarget((args.captureDir + name).c_str());
      }

      dxvk::vk::PresenterSync sync = {};
      uint32_t imageIndex = 0;
      VkResult acquireResult = presenter->acquireNextImage(sync, imageIndex, false);
      // The DLFG presenter reports a suboptimal present through the next acquire
      // and drops frames until its swapchain is recreated.
      if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR ||
          (dlfgPresenter != nullptr && acquireResult == VK_SUBOPTIMAL_KHR)) {
        if (dlfgPresenter != nullptr) {
          dxvk::Logger::info(dxvk::str::format("[DLFG] swapchain recreated after ", acquireResult));
        }
        recreateForResize();
        continue;
      }
      if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR) {
        dxvk::Logger::err(dxvk::str::format("[WSI] acquireNextImage: ", acquireResult));
        window->pollEvents(false);
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        continue;
      }
      if (imageIndex >= swapViews.size()) {
        recreateForResize();
        continue;
      }

      const auto swapInfo = presenter->info();
      blitContext->beginRecording(device->createCommandList());
      blitter->presentImage(blitContext.ptr(), swapViews[imageIndex],
        { {0, 0}, { swapInfo.imageExtent.width, swapInfo.imageExtent.height } },
        targetView,
        { {0, 0}, { width, height } });
      dxvk::Rc<dxvk::DxvkCommandList> recorded = blitContext->endRecording();
      if (std::getenv("RTX_DLFG_TRACE")) {
        dxvk::Logger::info(dxvk::str::format("[DLFG trace] app blit into backbuffer ", imageIndex, " wait ", (void*) sync.acquire, " signal ", (void*) sync.present));
      }
      device->submitCommandList(recorded, sync.acquire, sync.present);

      dxvk::DxvkSubmitStatus presentStatus;
      // In-band present markers bracket the application's present call, also with
      // frame generation; the DLFG presenter adds out-of-band markers for its queue.
      device->presentImage(reflexFrameId, reflex.reflexInitialized(), imageIndex, presenter, &presentStatus);
      VkResult presentResult = device->waitForSubmission(&presentStatus);
      // VK_EVENT_SET: the DLFG presenter queued the frame for its present thread.
      if (presentResult != VK_SUCCESS && presentResult != VK_SUBOPTIMAL_KHR &&
          !(dlfgPresenter != nullptr && presentResult == VK_EVENT_SET)) {
        dxvk::Logger::warn(dxvk::str::format("[WSI] present: ", presentResult));
      }
      // Prezentacja w naszym demo jest synchroniczna: target i swapchain images
      // nie moga byc nadpisane, zanim GPU zakonczy blit/present.
      device->waitForIdle();

      renderedFrames++;
      loopIteration++;
      if (dlfgPresenter != nullptr && renderedFrames % 60 == 0) {
        std::printf("[DLFG] rendered=%llu presented: rendered=%llu generated=%llu\n",
          (unsigned long long) renderedFrames,
          (unsigned long long) dlfgPresenter->presentedRenderedFrames(),
          (unsigned long long) dlfgPresenter->presentedGeneratedFrames());
        std::fflush(stdout);
      }
      if (std::getenv("RTX_REFLEX_STATS") && reflex.reflexInitialized() && renderedFrames % 60 == 0) {
        const dxvk::LatencyStats stats = reflex.getLatencyStats();
        std::printf("[Reflex] frames=%llu ids=[%llu..%llu] gpuRender=%.3f..%.3f ms renderSubmit=%.3f..%.3f ms present=%.3f..%.3f ms gameToRender=%.3f..%.3f ms inputSample=%llu inputToPresentEnd=%.3f ms\n",
          (unsigned long long) renderedFrames, (unsigned long long) stats.frameIDMin, (unsigned long long) stats.frameIDMax,
          stats.gpuRenderDurationMin, stats.gpuRenderDurationMax,
          stats.renderSubmitDurationMin, stats.renderSubmitDurationMax,
          stats.presentDurationMin, stats.presentDurationMax,
          stats.gameToRenderDurationMin, stats.gameToRenderDurationMax,
          (unsigned long long) stats.inputSampleCurrentTime,
          stats.presentCurrentEndTime > stats.inputSampleCurrentTime && stats.inputSampleCurrentTime != 0
            ? double(stats.presentCurrentEndTime - stats.inputSampleCurrentTime) / 1000.0 : 0.0);
        std::fflush(stdout);
      }
      if (args.frames == 0) {
        if (mailbox) {
          // MAILBOX nie blokuje w vkQueuePresentKHR, wiec sami ograniczamy
          // tempo do 60 Hz (interaktywne demo nie powinno palic GPU na 100%).
          nextFrameTime += frameInterval;
          const auto now = std::chrono::steady_clock::now();
          if (nextFrameTime < now)
            nextFrameTime = now + frameInterval;
          std::this_thread::sleep_until(nextFrameTime);
        } else {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      }
    }

    if (!args.screenshotPath.empty()) {
      if (saveTarget(args.screenshotPath.c_str())) {
        std::printf("Zapisano zrzut okna: %s (%ux%u)\n", args.screenshotPath.c_str(), width, height);
      }
    }

    std::printf("WSI demo: backend=%s, klatki=%llu, rozmiar=%ux%u, pelny_ekran=%s\n",
      window->backendName(), static_cast<unsigned long long>(renderedFrames),
      width, height, window->fullscreen() ? "tak" : "nie");

    int exitCode = 0;
    if (dlfgPresenter != nullptr) {
      device->waitForIdle();
      presenter->synchronize();
      const uint64_t presentedRendered = dlfgPresenter->presentedRenderedFrames();
      const uint64_t presentedGenerated = dlfgPresenter->presentedGeneratedFrames();
      std::printf("DLFG RESULT: backend=%s rendered=%llu presented_rendered=%llu presented_generated=%llu "
                  "generated_per_rendered=%.2f (requested %u) failed=%d\n",
        window->backendName(), (unsigned long long) renderedFrames,
        (unsigned long long) presentedRendered, (unsigned long long) presentedGenerated,
        presentedRendered ? double(presentedGenerated) / double(presentedRendered) : 0.0, dlfgFrames,
        device->getCommon()->metaDLFG().hasDLFGFailed() ? 1 : 0);
      if (presentedGenerated == 0 || device->getCommon()->metaDLFG().hasDLFGFailed()) {
        exitCode = 11;
      }
    }

    // Kolejnosc zwalniania: najpierw zasoby korzystajace z urzadzenia i
    // prezentera, potem shutdown natywnego runtime, na koncu urzadzenie i okno.
    device->waitForIdle();
    swapViews.clear();
    targetView = nullptr;
    target = nullptr;
    blitter = nullptr;
    blitContext = nullptr;
    presenter = nullptr;

    remixapi_dxvk_RegisterNativeDevice(nullptr, nullptr);
    dxvk::shutdownNativeRuntime(device);
    guard.device = nullptr;
    context = nullptr;
    device = nullptr;
    windowHandle.reset();
    window.reset();
    return exitCode;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "wyjatek: %s\n", e.what());
    return 11;
  } catch (const dxvk::DxvkError& e) {
    std::fprintf(stderr, "wyjatek DXVK: %s\n", e.message().c_str());
    return 12;
  } catch (...) {
    std::fprintf(stderr, "nieznany wyjatek\n");
    return 12;
  }
}
