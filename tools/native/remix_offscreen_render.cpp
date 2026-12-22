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
#include "dxvk_format.h"
#include "dxvk_buffer.h"
#include "rtx_context.h"
#include "dxvk_objects.h"
#include "dxvk_native_runtime.h"
#include "rtx_initializer.h"
#include "util/log/log.h"

#include <remix/remix_c.h>

extern "C" bool remixapi_dxvk_RegisterNativeDevice(void* dxvkDevice, void* rtxContext);
// Stage 8: native counterpart of remixapi_dxvk_CopyRenderingOutput (rtx_remix_api.cpp).
extern "C" remixapi_ErrorCode remixapi_native_CopyRenderingOutput(void* destinationDxvkImage,
                                                                  remixapi_dxvk_CopyRenderingOutputType type);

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

// Camera orbit around the target (radians), set per frame from OFFSCREEN_CAMERA_ORBIT
// (degrees per frame) to test reprojection and disocclusion.
float g_cameraOrbit = 0.f;

bool setupCamera(Scene& scene, float width, float height, bool alternateCamera) {
  // Drugi wariant kamery: inny punkt widzenia (lewa strona, nizej i blizej),
  // ten sam cel, aby weryfikowac geometrie, cienie i odbicia z innej strony.
  const float px0 = alternateCamera ? -5.2f : 5.5f;
  const float py = alternateCamera ? 2.35f : 3.2f;
  const float pz0 = alternateCamera ? 6.8f : 7.5f;
  const float tx = alternateCamera ? 0.35f : 0.f;
  const float ty = alternateCamera ? 0.85f : 1.f;
  const float tz = alternateCamera ? 0.35f : 0.f;
  float px = px0, pz = pz0;
  if (g_cameraOrbit != 0.f) {
    const float c = std::cos(g_cameraOrbit), s = std::sin(g_cameraOrbit);
    px = tx + (px0 - tx) * c - (pz0 - tz) * s;
    pz = tz + (px0 - tx) * s + (pz0 - tz) * c;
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

// OFFSCREEN_SCENE=manylights|interior (NRC study, stage 5): additional sphere lights.
// manylights: OFFSCREEN_LIGHT_COUNT (default 64) small coloured sphere lights in a grid above the
//             ground, no sun and no sky (many-light direct and indirect lighting at night);
// interior:   four sphere lights under the ceiling of a closed room (the box mesh scaled to a
//             room around the camera, drawn double-sided), no sun and no sky; light reaches most
//             surfaces only after one or more bounces.
std::vector<remixapi_LightHandle> createSceneLights(Scene& scene, const std::string& kind, int count) {
  std::vector<remixapi_LightHandle> lights;
  auto add = [&](float x, float y, float z, float radius, float r, float g, float b, uint64_t hash) {
    remixapi_LightInfoSphereEXT sphere = {};
    sphere.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT;
    sphere.position = makeFloat3D(x, y, z);
    sphere.radius = radius;
    sphere.shaping_hasvalue = 0;
    sphere.volumetricRadianceScale = 1.f;
    remixapi_LightInfo info = {};
    info.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
    info.pNext = &sphere;
    info.hash = hash;
    info.radiance = makeFloat3D(r, g, b);
    remixapi_LightHandle handle = nullptr;
    if (scene.api.CreateLight(&info, &handle) == REMIXAPI_ERROR_CODE_SUCCESS && handle) {
      lights.push_back(handle);
    }
  };
  if (kind == "manylights") {
    const int side = std::max(1, int(std::ceil(std::sqrt(double(count)))));
    for (int i = 0; i < count; ++i) {
      const int ix = i % side, iz = i / side;
      const float x = -6.f + 12.f * (ix + 0.5f) / side;
      const float z = -6.f + 12.f * (iz + 0.5f) / side;
      const float hue = float(i) / float(count);
      const float r = 0.5f + 0.5f * std::cos(6.2831853f * hue);
      const float g = 0.5f + 0.5f * std::cos(6.2831853f * (hue - 0.333f));
      const float b = 0.5f + 0.5f * std::cos(6.2831853f * (hue - 0.667f));
      add(x, 0.35f + 0.25f * float((i * 7) % 5), z, 0.06f, 60.f * r, 60.f * g, 60.f * b, 0x11170000ull + uint64_t(i));
    }
  } else if (kind == "interior") {
    add(-4.f, 9.f, -4.f, 0.4f, 40.f, 36.f, 30.f, 0x1A7E0001ull);
    add(4.f, 9.f, -4.f, 0.4f, 40.f, 36.f, 30.f, 0x1A7E0002ull);
    add(-4.f, 9.f, 4.f, 0.4f, 40.f, 36.f, 30.f, 0x1A7E0003ull);
    add(4.f, 9.f, 4.f, 0.4f, 40.f, 36.f, 30.f, 0x1A7E0004ull);
  }
  return lights;
}

}

// Reads the offscreen target back and writes it as PNG (used for extra frames).
bool saveTarget(const dxvk::Rc<dxvk::DxvkDevice>& device, const dxvk::Rc<dxvk::RtxContext>& context,
                const dxvk::Rc<dxvk::DxvkImage>& target, uint32_t width, uint32_t height, const char* path) {
  const VkDeviceSize rowPitch = VkDeviceSize(width) * 4;
  const VkDeviceSize slicePitch = rowPitch * height;
  dxvk::DxvkBufferCreateInfo bufferInfo = {};
  bufferInfo.size = slicePitch;
  bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  bufferInfo.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
  bufferInfo.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
  dxvk::Rc<dxvk::DxvkBuffer> readback = device->createBuffer(bufferInfo,
    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
    dxvk::DxvkMemoryStats::Category::RTXBuffer, "Offscreen Frame Readback");
  VkImageSubresourceLayers subresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
  context->copyImageToBuffer(readback, 0, rowPitch, slicePitch, target, subresource, VkOffset3D{ 0, 0, 0 }, VkExtent3D{ width, height, 1 });
  context->emitMemoryBarrier(0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
    VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
  context->flushCommandList();
  device->waitForIdle();
  const uint8_t* pixels = static_cast<const uint8_t*>(readback->mapPtr(0));
  if (!pixels)
    return false;
  std::vector<uint8_t> rgba(size_t(width) * height * 4);
  for (size_t i = 0; i < size_t(width) * height; ++i) {
    rgba[i * 4 + 0] = pixels[i * 4 + 2];
    rgba[i * 4 + 1] = pixels[i * 4 + 1];
    rgba[i * 4 + 2] = pixels[i * 4 + 0];
    rgba[i * 4 + 3] = 255;
  }
  return writePng(path, width, height, rgba.data());
}


// OFFSCREEN_DUMP_RAW_DIR=<dir> OFFSCREEN_DUMP_RAW_FRAMES=1,40: raw copies (mip 0, layer 0,
// unconverted texel bytes) of the ray tracing output images after the given frames, for
// buffer-by-buffer comparison of runs (diagnostics only; changes nothing in the render).
// Aliased resources are written only while they own their memory; their content is
// whatever the last pass of the frame left there.
// OFFSCREEN_DUMP_RAW_ONLY=name,name: dump only these images/buffers (stage 9, training data for the
// neural appearance study: final output, albedo, normals, depth and motion vectors of every frame).
static bool rawDumpSelected(const char* name) {
  const char* only = std::getenv("OFFSCREEN_DUMP_RAW_ONLY");
  if (only == nullptr || *only == 0)
    return true;
  const std::string list = std::string(",") + only + ",";
  return list.find(std::string(",") + name + ",") != std::string::npos;
}

bool dumpRawImage(const dxvk::Rc<dxvk::DxvkDevice>& device, const dxvk::Rc<dxvk::RtxContext>& context,
                  const std::string& dir, uint32_t frame, const char* name, const dxvk::Rc<dxvk::DxvkImage>& image) {
  if (image == nullptr || !rawDumpSelected(name))
    return false;
  const VkFormat format = image->info().format;
  const dxvk::DxvkFormatInfo* fi = dxvk::imageFormatInfo(format);
  if (fi == nullptr || fi->elementSize == 0 || fi->aspectMask != VK_IMAGE_ASPECT_COLOR_BIT ||
      fi->blockSize.width != 1 || fi->blockSize.height != 1)
    return false;
  const VkExtent3D extent = image->info().extent;
  const VkDeviceSize rowPitch = VkDeviceSize(extent.width) * fi->elementSize;
  const VkDeviceSize slicePitch = rowPitch * extent.height;
  const VkDeviceSize size = slicePitch * extent.depth;
  dxvk::DxvkBufferCreateInfo bufferInfo = {};
  bufferInfo.size = size;
  bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  bufferInfo.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
  bufferInfo.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
  dxvk::Rc<dxvk::DxvkBuffer> buffer = device->createBuffer(bufferInfo,
    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
    dxvk::DxvkMemoryStats::Category::RTXBuffer, "raw dump");
  VkImageSubresourceLayers subresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
  context->copyImageToBuffer(buffer, 0, rowPitch, slicePitch, image, subresource, VkOffset3D{ 0, 0, 0 }, extent);
  context->emitMemoryBarrier(0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
    VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
  context->flushCommandList();
  device->waitForIdle();
  const void* data = buffer->mapPtr(0);
  if (data == nullptr)
    return false;
  char file[1024];
  std::snprintf(file, sizeof(file), "%s/f%03u_%s.raw", dir.c_str(), frame, name);
  FILE* f = std::fopen(file, "wb");
  if (f == nullptr)
    return false;
  std::fwrite(data, 1, size_t(size), f);
  std::fclose(f);
  std::snprintf(file, sizeof(file), "%s/index.tsv", dir.c_str());
  if (FILE* idx = std::fopen(file, "a")) {
    std::fprintf(idx, "%u\t%s\t%d\t%u\t%u\t%u\t%u\n", frame, name, int(format),
      extent.width, extent.height, extent.depth, unsigned(fi->elementSize));
    std::fclose(idx);
  }
  return true;
}

// Raw copy of a GPU buffer slice (stage 6 RTXDI study: reservoir buffer), same index file.
bool dumpRawBuffer(const dxvk::Rc<dxvk::DxvkDevice>& device, const dxvk::Rc<dxvk::RtxContext>& context,
                   const std::string& dir, uint32_t frame, const char* name, const dxvk::DxvkBufferSlice& src) {
  if (!src.defined() || src.length() == 0)
    return false;
  dxvk::DxvkBufferCreateInfo bufferInfo = {};
  bufferInfo.size = src.length();
  bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  bufferInfo.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
  bufferInfo.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
  dxvk::Rc<dxvk::DxvkBuffer> buffer = device->createBuffer(bufferInfo,
    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
    dxvk::DxvkMemoryStats::Category::RTXBuffer, "raw buffer dump");
  context->copyBuffer(buffer, 0, src.buffer(), src.offset(), src.length());
  context->emitMemoryBarrier(0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
    VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
  context->flushCommandList();
  device->waitForIdle();
  const void* data = buffer->mapPtr(0);
  if (data == nullptr)
    return false;
  char file[1024];
  std::snprintf(file, sizeof(file), "%s/f%03u_%s.raw", dir.c_str(), frame, name);
  FILE* f = std::fopen(file, "wb");
  if (f == nullptr)
    return false;
  std::fwrite(data, 1, size_t(src.length()), f);
  std::fclose(f);
  std::snprintf(file, sizeof(file), "%s/index.tsv", dir.c_str());
  if (FILE* idx = std::fopen(file, "a")) {
    std::fprintf(idx, "%u\t%s\tbuffer\t%zu\t1\t1\t1\n", frame, name, size_t(src.length()));
    std::fclose(idx);
  }
  return true;
}

void dumpRawFrame(const dxvk::Rc<dxvk::DxvkDevice>& device, const dxvk::Rc<dxvk::RtxContext>& context,
                  const std::string& dir, uint32_t frame) {
  auto& rt = context->getResourceManager().getRaytracingOutput();
  using AT = dxvk::Resources::AccessType;
#define DUMP_R(m) dumpRawImage(device, context, dir, frame, #m, rt.m.image)
#define DUMP_A(m) if (rt.m.ownsResource()) dumpRawImage(device, context, dir, frame, #m, rt.m.image(AT::Read, false))
  DUMP_R(m_sharedFlags); DUMP_R(m_sharedRadianceRG); DUMP_R(m_sharedRadianceB);
  DUMP_R(m_primarySkyAttenuation); DUMP_R(m_sharedMediumMaterialIndex); DUMP_R(m_sharedSubsurfaceData);
  DUMP_R(m_primaryAttenuation); DUMP_R(m_primaryWorldShadingNormal); DUMP_R(m_primaryPerceptualRoughness);
  DUMP_R(m_primaryLinearViewZ); DUMP_R(m_primaryDepth); DUMP_R(m_primaryAlbedo);
  DUMP_R(m_primaryAlbedoDLSSRR); DUMP_R(m_primarySpecularAlbedoDLSSRR); DUMP_R(m_primaryScreenSpaceMotionVector);
  DUMP_R(m_primaryVirtualWorldShadingNormalPerceptualRoughness); DUMP_R(m_primaryHitDistance);
  DUMP_R(m_primaryViewDirection); DUMP_R(m_primaryConeRadius); DUMP_R(m_primaryPositionError);
  DUMP_R(m_primarySurfaceFlags); DUMP_R(m_primaryDisocclusionThresholdMix);
  DUMP_R(m_secondaryAttenuation); DUMP_R(m_secondaryWorldShadingNormal); DUMP_R(m_secondaryLinearViewZ);
  DUMP_R(m_secondaryAlbedo); DUMP_R(m_secondaryHitDistance); DUMP_R(m_alphaBlendGBuffer);
  DUMP_R(m_primaryScreenSpaceMotionVectorDLSSRR); DUMP_R(m_controlMask); DUMP_R(m_bsdfFactor);
  DUMP_R(m_gbufferLast); DUMP_R(m_reprojectionConfidence); DUMP_R(m_rtxdiGradients);
  DUMP_A(m_primaryDirectDiffuseRadiance); DUMP_A(m_primaryDirectSpecularRadiance);
  DUMP_A(m_primaryIndirectDiffuseRadiance); DUMP_A(m_primaryIndirectSpecularRadiance);
  DUMP_A(m_secondaryCombinedDiffuseRadiance); DUMP_A(m_secondaryCombinedSpecularRadiance);
  DUMP_A(m_indirectRadianceHitDistance); DUMP_A(m_rayReconstructionHitDistance);
  DUMP_A(m_primaryDepthDLSSRR); DUMP_A(m_primaryWorldShadingNormalDLSSRR);
  DUMP_A(m_primaryVirtualMotionVector); DUMP_A(m_primaryBaseReflectivity); DUMP_A(m_primarySpecularAlbedo);
  DUMP_A(m_primaryDisocclusionMaskForRR); DUMP_A(m_compositeOutput); DUMP_A(m_finalOutput);
  DUMP_A(m_postFxIntermediateTexture);
  if (rawDumpSelected("m_rtxdiReservoirBuffer")) dumpRawBuffer(device, context, dir, frame, "m_rtxdiReservoirBuffer", rt.m_rtxdiReservoirBuffer.slice(AT::Read, false));
#undef DUMP_R
#undef DUMP_A
}

int main(int argc, char** argv) {
  uint32_t width = 640;
  uint32_t height = 360;
  uint32_t frameCount = 40;
  uint32_t warmupFrames = 0;
  const char* outputPath = "rtx-remix/captures/offscreen.png";

  std::vector<std::string> positional;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--warmup" && i + 1 < argc) {
      warmupFrames = uint32_t(std::max(0, std::atoi(argv[++i])));
    } else if (arg == "--help" || arg == "-h") {
      std::printf("Uzycie: %s [szerokosc] [wysokosc] [klatki] [plik.png] "
                  "[kamera:domyslna|alternatywna] [swiatlo:domyslne|alternatywne] [--warmup N]\n", argv[0]);
      return 0;
    } else if (!arg.empty() && arg[0] == '-' && arg[1] == '-') {
      std::fprintf(stderr, "Nieznana opcja: %s\n", arg.c_str());
      return 13;
    } else {
      positional.push_back(arg);
    }
  }

  if (positional.size() > 0) width = uint32_t(std::atoi(positional[0].c_str()));
  if (positional.size() > 1) height = uint32_t(std::atoi(positional[1].c_str()));
  if (positional.size() > 2) frameCount = uint32_t(std::atoi(positional[2].c_str()));
  if (positional.size() > 3) outputPath = positional[3].c_str();

  bool alternateCamera = false;
  bool alternateLighting = false;
  if (positional.size() > 4) {
    if (positional[4] == "alternatywna") {
      alternateCamera = true;
    } else if (positional[4] != "domyslna") {
      std::fprintf(stderr, "Nieznany wariant kamery: %s\n", positional[4].c_str());
      return 13;
    }
  }
  if (positional.size() > 5) {
    if (positional[5] == "alternatywne") {
      alternateLighting = true;
    } else if (positional[5] != "domyslne") {
      std::fprintf(stderr, "Nieznany wariant oswietlenia: %s\n", positional[5].c_str());
      return 13;
    }
  }
  if (warmupFrames > frameCount) warmupFrames = frameCount;

  dxvk::Logger::initRtxLog();

  // Zamkniecie runtime musi nastapic na kazdej sciezce wyjscia (takze bledu).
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
    if (!groundMaterial || !metalMaterial || !redMaterial || !emissiveMaterial) {
      return 5;
    }

    const MeshBuilder groundMesh = makeGround(12.f);
    const MeshBuilder sphereMesh = makeSphere(1.f, 48, 32);
    const MeshBuilder boxMesh = makeBox(1.6f);
    const MeshBuilder smallMesh = makeSphere(0.45f, 24, 16);

    const remixapi_MeshHandle ground = createMesh(scene, groundMesh, groundMaterial);
    const remixapi_MeshHandle sphere = createMesh(scene, sphereMesh, metalMaterial);
    const remixapi_MeshHandle box = createMesh(scene, boxMesh, redMaterial);
    const remixapi_MeshHandle small = createMesh(scene, smallMesh, emissiveMaterial);
    if (!ground || !sphere || !box || !small) {
      return 6;
    }

    // Determinowana ekspozycja (bez adaptacji auto-ekspozycji) na czas testow.
    scene.api.SetConfigVariable("rtx.autoExposure.enabled", "0");
    // Uwaga: makro RTX_OPTION_ARGS("rtx.userBrightness", ..., userBrightness) tworzy
    // pelna nazwe "rtx.userBrightness.userBrightness".
    scene.api.SetConfigVariable("rtx.userBrightness.userBrightness", "50");

    remixapi_TextureHandle skyTexture = nullptr;
    const char* skyPath = "rtx-remix/captures/sky_gradient.dds";
    if (writeSkyDds(skyPath)) {
      // remixapi_Path to const wchar_t* (UTF-32 na Linuksie, ASCII wystarcza).
      const std::wstring wideSkyPath(skyPath, skyPath + std::strlen(skyPath));
      const remixapi_ErrorCode texResult = scene.api.CreateTextureFromFile(wideSkyPath.c_str(), &skyTexture);
      if (texResult != REMIXAPI_ERROR_CODE_SUCCESS) {
        std::fprintf(stderr, "CreateTextureFromFile nie powiodlo sie: %d\n", int(texResult));
      }
    }

    if (!createLights(scene, skyTexture, alternateLighting)) {
      return 7;
    }

    // OFFSCREEN_LIGHT_SWITCH_FRAME=K: from frame K on, the other lighting set (sun direction,
    // colour and dome radiance) is drawn instead, to test how caches adapt to a light change.
    const int lightSwitchFrame = std::getenv("OFFSCREEN_LIGHT_SWITCH_FRAME") ? std::atoi(std::getenv("OFFSCREEN_LIGHT_SWITCH_FRAME")) : -1;
    remixapi_LightHandle firstSun = scene.sun, firstDome = scene.dome;
    remixapi_LightHandle switchedSun = nullptr, switchedDome = nullptr;
    if (lightSwitchFrame >= 0) {
      if (!createLights(scene, skyTexture, !alternateLighting)) {
        return 7;
      }
      switchedSun = scene.sun;
      switchedDome = scene.dome;
      scene.sun = firstSun;
      scene.dome = firstDome;
    }
    // OFFSCREEN_GEOMETRY_MOVE_FRAME=K: from frame K on, the box is moved by 1.5 m (geometry change).
    const int geometryMoveFrame = std::getenv("OFFSCREEN_GEOMETRY_MOVE_FRAME") ? std::atoi(std::getenv("OFFSCREEN_GEOMETRY_MOVE_FRAME")) : -1;
    const std::string sceneKind = std::getenv("OFFSCREEN_SCENE") ? std::getenv("OFFSCREEN_SCENE") : "";
    const int sceneLightCount = std::getenv("OFFSCREEN_LIGHT_COUNT") ? std::max(1, std::atoi(std::getenv("OFFSCREEN_LIGHT_COUNT"))) : 64;
    const std::vector<remixapi_LightHandle> sceneLights = createSceneLights(scene, sceneKind, sceneLightCount);
    const bool skyAndSun = sceneKind != "manylights" && sceneKind != "interior";
    if (!sceneKind.empty()) {
      std::printf("scene %s: %zu extra lights, sun and sky %s\n", sceneKind.c_str(), sceneLights.size(), skyAndSun ? "on" : "off");
    }

    // Docelowy obraz w formacie zgodnym z backbufferem D3D9.
    dxvk::DxvkImageCreateInfo imageInfo = {};
    imageInfo.type = VK_IMAGE_TYPE_2D;
    // Format sRGB: tone mapper Remix zapisuje wartosci liniowe, a blit do
    // obrazu sRGB wykonuje transfer sRGB (tak jak swapchain w grze).
    imageInfo.format = VK_FORMAT_B8G8R8A8_SRGB;
    // OFFSCREEN_UNORM_TARGET=1: UNORM target, as a D3D9 back buffer usually is, and no RTX
    // screenshot on the last frame. The runtime converts its output to sRGB itself
    // (dispatchSRGBDither), except on frames that take a screenshot (upstream workaround
    // TREX-553). With the default sRGB target every frame without a screenshot is therefore
    // sRGB-encoded twice (by the runtime and by the blit), and only the last frame, which
    // takes a screenshot, is encoded once. Frames saved with OFFSCREEN_SAVE_LAST/EVERY are
    // comparable with the final image only with this option. The default stays unchanged
    // so that the stage III references remain valid.
    const bool unormTarget = std::getenv("OFFSCREEN_UNORM_TARGET") != nullptr &&
                             std::string(std::getenv("OFFSCREEN_UNORM_TARGET")) == "1";
    if (unormTarget) {
      imageInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
    }
    imageInfo.flags = 0;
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
    // Obraz powstaje w VK_IMAGE_LAYOUT_UNDEFINED; przejscie do layoutu
    // docelowego wykonuje DXVK (inaczej walidacja zglasza niezgodnosc
    // rzeczywistego layoutu z zakladanym przez kontekst).
    imageInfo.layout = VK_IMAGE_LAYOUT_UNDEFINED;

    dxvk::Rc<dxvk::DxvkImage> target = device->createImage(imageInfo,
      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
      dxvk::DxvkMemoryStats::Category::RTXBuffer,
      "Offscreen Target");
    context->changeImageLayout(target, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    // Czekamy na prewarming shaderow, zeby pierwsza klatka nie byla pusta.
    device->getCommon()->getRtxInitializer().waitForShaderPrewarm();

    // Async kompilacja shaderow scene'u: RtxContext pomija klatki, dopoki
    // licznik zakolejkowanych shaderow Remix nie spadnie do zera.
    {
      const auto start = std::chrono::steady_clock::now();
      while (context->getCommonObjects()->pipelineManager().remixShaderCompilationCount() > 0) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
          std::chrono::steady_clock::now() - start).count();
        if (elapsed > 300) {
          std::fprintf(stderr, "Kompilacja shaderow nie zakonczyla sie w 300 s (pozostalo %u)\n",
            context->getCommonObjects()->pipelineManager().remixShaderCompilationCount());
          break;
        }
        if (elapsed % 10 == 0) {
          std::printf("kompilacja shaderow: pozostalo %u (%.0f s)\n",
            context->getCommonObjects()->pipelineManager().remixShaderCompilationCount(),
            double(elapsed));
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
      }
    }

    // OFFSCREEN_CONFIG_SWITCH="<frame>:<key>=<value>,...": sets Remix config variables through
    // remixapi_SetConfigVariable before the given frame (resolution, upscaler/denoiser or scene
    // changes during one run; stage 6 NRD resource lifecycle tests).
    struct ConfigSwitch { uint32_t frame; std::string key, value; };
    std::vector<ConfigSwitch> configSwitches;
    if (const char* sw = std::getenv("OFFSCREEN_CONFIG_SWITCH")) {
      std::string all(sw);
      size_t pos = 0;
      while (pos < all.size()) {
        size_t end = all.find(',', pos);
        if (end == std::string::npos) end = all.size();
        const std::string item = all.substr(pos, end - pos);
        const size_t colon = item.find(':'), eq = item.find('=');
        if (colon != std::string::npos && eq != std::string::npos && eq > colon) {
          configSwitches.push_back({ uint32_t(std::atoi(item.substr(0, colon).c_str())),
                                     item.substr(colon + 1, eq - colon - 1), item.substr(eq + 1) });
        } else {
          std::fprintf(stderr, "OFFSCREEN_CONFIG_SWITCH: ignored item '%s'\n", item.c_str());
        }
        pos = end + 1;
      }
    }

    std::vector<double> measuredFrameMs;
    // OFFSCREEN_NO_FRAME_STATS=1: keep no per-frame times (long memory runs, stage 9: the vector
    // would grow by 8 bytes per frame and be counted as renderer memory).
    const bool keepFrameStats = std::getenv("OFFSCREEN_NO_FRAME_STATS") == nullptr;
    if (keepFrameStats)
      measuredFrameMs.reserve(frameCount > warmupFrames ? frameCount - warmupFrames : 0);
    for (uint32_t frame = 0; frame < frameCount; ++frame) {
      const auto frameStart = std::chrono::steady_clock::now();
      for (const ConfigSwitch& c : configSwitches) {
        if (c.frame == frame) {
          const remixapi_ErrorCode code = scene.api.SetConfigVariable(c.key.c_str(), c.value.c_str());
          std::printf("frame %u: %s = %s (code %d)\n", frame, c.key.c_str(), c.value.c_str(), int(code));
        }
      }
      // Zwieksza numer klatki tak jak prezentacja w prawdziwej aplikacji:
      // RtxContext pomija klatke, ktora juz zostala wstrzyknieta, a kamera
      // jest wazna tylko dla biezacego numeru klatki.
      device->incrementPresentCount();

      // OFFSCREEN_TEST_CPU_CRASH=N: deliberate CPU crash (SIGSEGV) at frame N, to
      // test local crash reports. CPU only; nothing touches the GPU state.
      if (const char* crashAt = std::getenv("OFFSCREEN_TEST_CPU_CRASH")) {
        if (frame == uint32_t(std::atoi(crashAt))) {
          std::printf("OFFSCREEN_TEST_CPU_CRASH: raising SIGSEGV at frame %u\n", frame);
          std::fflush(stdout);
          *static_cast<volatile int*>(nullptr) = 0;
        }
      }
      if (const char* orbit = std::getenv("OFFSCREEN_CAMERA_ORBIT"))
        g_cameraOrbit = float(frame) * float(std::atof(orbit)) * 3.14159265f / 180.f;
      if (!setupCamera(scene, float(width), float(height), alternateCamera)) {
        return 8;
      }

      const bool lightSwitched = lightSwitchFrame >= 0 && int(frame) >= lightSwitchFrame;
      if (skyAndSun) {
        scene.api.DrawLightInstance(lightSwitched ? switchedSun : scene.sun);
        scene.api.DrawLightInstance(lightSwitched ? switchedDome : scene.dome);
      }
      for (remixapi_LightHandle l : sceneLights) {
        scene.api.DrawLightInstance(l);
      }

      const bool geometryMoved = geometryMoveFrame >= 0 && int(frame) >= geometryMoveFrame;
      const remixapi_Transform groundTransform = makeTransform(0.f, 0.f, 0.f);
      const remixapi_Transform sphereTransform = makeTransform(0.f, 1.f, 0.f);
      const remixapi_Transform boxTransform = makeTransform(2.6f, 0.8f, geometryMoved ? -0.9f : 0.6f, 1.f);
      const remixapi_Transform smallTransform = makeTransform(-2.2f, 0.45f, 1.4f);

      remixapi_InstanceInfo instanceInfo = {};
      instanceInfo.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      // Zwykla geometria swiata: bez flag kategorii (WorldMatte/WorldUI maja
      // osobne znaczenie w Remix i nie sa zwyklymi obiektami sceny).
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
      if (sceneKind == "interior") {
        // room 16 m x 16 m x 11 m around the camera: the box mesh (1.6 m) scaled by 10
        draw(box, makeTransform(0.f, 5.5f, 0.f, 10.f), true);
      }

      // Ostatnia klatka: zrzut obrazow diagnostycznych RTX (albedo, normalne).
      if (frame + 1 == frameCount) {
        if (!unormTarget) {
          dxvk::RtxContext::triggerScreenshot();
        }
      }

      context->endFrame(frame, target, true);
      context->flushCommandList();
      device->waitForIdle();
      const auto frameEnd = std::chrono::steady_clock::now();
      // OFFSCREEN_SAVE_LAST=N: also save the last N frames (temporal stability tests).
      if (const char* saveLast = std::getenv("OFFSCREEN_SAVE_LAST")) {
        const uint32_t n = uint32_t(std::max(0, std::atoi(saveLast)));
        if (n > 0 && frame + n >= frameCount && frame + 1 < frameCount) {
          std::string path(outputPath);
          const size_t dot = path.rfind(".png");
          char suffix[32];
          std::snprintf(suffix, sizeof(suffix), "_f%04u.png", frame + 1);
          path = (dot == std::string::npos ? path : path.substr(0, dot)) + suffix;
          saveTarget(device, context, target, width, height, path.c_str());
        }
      }
      // OFFSCREEN_SAVE_EVERY=N: also save every N-th frame (convergence curves).
      if (const char* saveEvery = std::getenv("OFFSCREEN_SAVE_EVERY")) {
        const uint32_t n = uint32_t(std::max(0, std::atoi(saveEvery)));
        if (n > 0 && (frame + 1) % n == 0 && frame + 1 < frameCount) {
          std::string path(outputPath);
          const size_t dot = path.rfind(".png");
          char suffix[32];
          std::snprintf(suffix, sizeof(suffix), "_f%04u.png", frame + 1);
          path = (dot == std::string::npos ? path : path.substr(0, dot)) + suffix;
          saveTarget(device, context, target, width, height, path.c_str());
        }
      }
      // OFFSCREEN_DUMP_RAW_DIR / OFFSCREEN_DUMP_RAW_FRAMES: see dumpRawFrame.
      if (const char* rawDir = std::getenv("OFFSCREEN_DUMP_RAW_DIR")) {
        const char* list = std::getenv("OFFSCREEN_DUMP_RAW_FRAMES");
        std::string frames = std::string(",") + (list ? list : "") + ",";
        // "every:N" dumps every N-th frame (stage 9).
        const bool every = list != nullptr && std::strncmp(list, "every:", 6) == 0 &&
          std::atoi(list + 6) > 0 && (frame + 1) % uint32_t(std::atoi(list + 6)) == 0;
        if (every || frames.find("," + std::to_string(frame + 1) + ",") != std::string::npos)
          dumpRawFrame(device, context, rawDir, frame + 1);
      }
      const double frameMs = std::chrono::duration<double, std::milli>(frameEnd - frameStart).count();
      if (frame >= warmupFrames) {
        if (keepFrameStats)
          measuredFrameMs.push_back(frameMs);
        if (std::getenv("OFFSCREEN_BENCHMARK_TRACE") != nullptr) {
          std::printf("BENCH_TRACE frame=%u ms=%.4f\n", frame + 1, frameMs);
        }
      }

      auto& sceneManager = context->getSceneManager();
      const bool cameraValid = sceneManager.getCamera().isValid(device->getCurrentFrameId());
      const uint32_t compiling = context->getCommonObjects()->pipelineManager().remixShaderCompilationCount();
      std::printf("klatka %u/%u: powierzchnie=%u, renderowalna=%s, kamera=%s, id=%u, kompilacja=%u\n",
        frame + 1, frameCount,
        sceneManager.getSurfaceCount(),
        sceneManager.hasRenderableScene() ? "tak" : "nie",
        cameraValid ? "ok" : "brak",
        device->getCurrentFrameId(),
        compiling);
    }

    if (!measuredFrameMs.empty()) {
      std::vector<double> sorted = measuredFrameMs;
      std::sort(sorted.begin(), sorted.end());
      double totalMs = 0.0;
      for (double ms : measuredFrameMs) totalMs += ms;
      const double meanMs = totalMs / double(measuredFrameMs.size());
      auto percentile = [&](double p) {
        const size_t index = std::min(sorted.size() - 1,
          size_t(std::ceil(p * double(sorted.size()))) - size_t(1));
        return sorted[index];
      };
      const double fps = meanMs > 0.0 ? 1000.0 / meanMs : 0.0;
      std::printf("BENCHMARK_JSON {\"width\":%u,\"height\":%u,\"frames_total\":%u,"
                  "\"warmup_frames\":%u,\"frames_rendered\":%zu,\"frames_generated\":0,"
                  "\"mean_ms\":%.4f,\"median_ms\":%.4f,\"p95_ms\":%.4f,\"p99_ms\":%.4f,"
                  "\"min_ms\":%.4f,\"max_ms\":%.4f,\"total_ms\":%.4f,\"fps\":%.3f,"
                  "\"rendered_frames_only\":true}\n",
        width, height, frameCount, warmupFrames, measuredFrameMs.size(),
        meanMs, percentile(0.50), percentile(0.95), percentile(0.99),
        sorted.front(), sorted.back(), totalMs, fps);
    }

    if (std::getenv("OFFSCREEN_DUMP_RTX") != nullptr) {
      auto& rt = context->getResourceManager().getRaytracingOutput();
      dumpRtxImage(device, context, "/tmp/rtx_final.png", rt.m_finalOutput.resource(dxvk::Resources::AccessType::Read).image, 1.f);
      dumpRtxImage(device, context, "/tmp/rtx_albedo.png", rt.m_primaryAlbedo.image, 1.f);
      dumpRtxImage(device, context, "/tmp/rtx_normal.png", rt.m_primaryWorldShadingNormal.image, 1.f);
      dumpRtxImage(device, context, "/tmp/rtx_linearz.png", rt.m_primaryLinearViewZ.image, 0.01f);
      dumpRtxImage(device, context, "/tmp/rtx_diffuse.png", rt.m_primaryDirectDiffuseRadiance.image(dxvk::Resources::AccessType::Read), 1.f);
      dumpRtxImage(device, context, "/tmp/rtx_specular.png", rt.m_primaryDirectSpecularRadiance.image(dxvk::Resources::AccessType::Read), 1.f);
      dumpRtxImage(device, context, "/tmp/rtx_cone.png", rt.m_primaryConeRadius.image, 100.f);
      dumpRtxImage(device, context, "/tmp/rtx_flags.png", rt.m_sharedFlags.image, 1.f);
      dumpRtxImage(device, context, "/tmp/rtx_composite.png", rt.m_compositeOutput.image(dxvk::Resources::AccessType::Read), 1.f);
    }

    // OFFSCREEN_REMIXAPI_COPY_TEST=<png>: copies the final output into a host-created image through
    // remixapi_native_CopyRenderingOutput and saves that image (stage 8 check of the native API).
    if (const char* copyPath = std::getenv("OFFSCREEN_REMIXAPI_COPY_TEST")) {
      dxvk::DxvkImageCreateInfo info = target->info();
      info.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
      dxvk::Rc<dxvk::DxvkImage> hostImage = device->createImage(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        dxvk::DxvkMemoryStats::Category::RTXRenderTarget, "Offscreen RemixAPI copy target");
      const remixapi_ErrorCode rc = remixapi_native_CopyRenderingOutput(hostImage.ptr(), REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_FINAL_COLOR);
      const bool saved = rc == REMIXAPI_ERROR_CODE_SUCCESS && saveTarget(device, context, hostImage, width, height, copyPath);
      std::printf("REMIXAPI_COPY_TEST rc=%d saved=%d %s\n", int(rc), int(saved), copyPath);
    }

    // Odczyt GPU -> CPU.
    const VkDeviceSize rowPitch = VkDeviceSize(width) * 4;
    const VkDeviceSize slicePitch = rowPitch * height;

    dxvk::DxvkBufferCreateInfo bufferInfo = {};
    bufferInfo.size = slicePitch;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bufferInfo.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
    bufferInfo.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;

    dxvk::Rc<dxvk::DxvkBuffer> readback = device->createBuffer(bufferInfo,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
      dxvk::DxvkMemoryStats::Category::RTXBuffer,
      "Offscreen Readback");

    VkImageSubresourceLayers subresource = {};
    subresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    subresource.mipLevel = 0;
    subresource.baseArrayLayer = 0;
    subresource.layerCount = 1;

    context->copyImageToBuffer(readback, 0, rowPitch, slicePitch, target, subresource, VkOffset3D{ 0, 0, 0 }, VkExtent3D{ width, height, 1 });
    context->emitMemoryBarrier(0,
      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
      VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    context->flushCommandList();
    device->waitForIdle();

    const uint8_t* pixels = static_cast<const uint8_t*>(readback->mapPtr(0));
    if (pixels == nullptr) {
      std::fprintf(stderr, "Nie udalo sie zmapowac bufora odczytu\n");
      return 9;
    }

    // BGRA -> RGBA
    std::vector<uint8_t> rgba(size_t(width) * height * 4);
    uint64_t nonBlack = 0;
    for (size_t i = 0; i < size_t(width) * height; ++i) {
      rgba[i * 4 + 0] = pixels[i * 4 + 2];
      rgba[i * 4 + 1] = pixels[i * 4 + 1];
      rgba[i * 4 + 2] = pixels[i * 4 + 0];
      rgba[i * 4 + 3] = 255;
      if (pixels[i * 4] != 0 || pixels[i * 4 + 1] != 0 || pixels[i * 4 + 2] != 0) {
        ++nonBlack;
      }
    }

    if (!writePng(outputPath, width, height, rgba.data())) {
      std::fprintf(stderr, "Nie udalo sie zapisac PNG: %s\n", outputPath);
      return 10;
    }

    uint32_t maxComponent = 0;
    uint64_t sum = 0;
    for (size_t i = 0; i < size_t(width) * height * 4; ++i) {
      maxComponent = std::max(maxComponent, uint32_t(rgba[i]));
      sum += rgba[i];
    }
    std::printf("Zapisano %s (%ux%u), nieczarnych pikseli: %llu/%llu, maks. skladowa: %u, srednia: %.2f\n",
      outputPath, width, height,
      static_cast<unsigned long long>(nonBlack),
      static_cast<unsigned long long>(size_t(width) * height),
      maxComponent,
      double(sum) / double(size_t(width) * height * 4));

    remixapi_dxvk_RegisterNativeDevice(nullptr, nullptr);
    dxvk::shutdownNativeRuntime(device);
    guard.device = dxvk::Rc<dxvk::DxvkDevice>();
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "wyjatek: %s\n", e.what());
    return 11;
  } catch (...) {
    std::fprintf(stderr, "nieznany wyjatek\n");
    return 12;
  }
}
