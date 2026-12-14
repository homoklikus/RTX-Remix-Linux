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
#include "dxvk_objects.h"
#include "dxvk_native_runtime.h"
#include "rtx_initializer.h"
#include "util/log/log.h"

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
      mesh.addTriangle(a, b, a + 1);
      mesh.addTriangle(a + 1, b, b + 1);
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
  return writePng(path, extent.width, extent.height, rgba.data());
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
  transform.matrix[3][3] = 1.f;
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

bool setupCamera(Scene& scene, float width, float height) {
  const float px = 5.5f, py = 3.2f, pz = 7.5f;
  const float tx = 0.f, ty = 1.f, tz = 0.f;

  // Kierunek patrzenia (od kamery do celu), normalizowany.
  float fx = tx - px, fy = ty - py, fz = tz - pz;
  {
    const float len = std::sqrt(fx * fx + fy * fy + fz * fz);
    fx /= len; fy /= len; fz /= len;
  }

  // right = forward x worldUp (LH), up = right x forward
  float rx = fy * 0.f - fz * 1.f;
  float ry = fz * 0.f - fx * 0.f;
  float rz = fx * 1.f - fy * 0.f;
  {
    const float len = std::sqrt(rx * rx + ry * ry + rz * rz);
    rx /= len; ry /= len; rz /= len;
  }
  const float ux = ry * fz - rz * fy;
  const float uy = rz * fx - rx * fz;
  const float uz = rx * fy - ry * fx;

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

bool createLights(Scene& scene) {
  remixapi_LightInfoDistantEXT distant = {};
  distant.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT;
  {
    float dx = 0.35f, dy = -1.f, dz = 0.45f;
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
  sunInfo.radiance = makeFloat3D(40.0f, 36.0f, 31.0f);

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
  domeTransform.matrix[3][3] = 1.f;

  remixapi_LightInfoDomeEXT dome = {};
  dome.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT;
  dome.transform = domeTransform;
  dome.opacity = 1.f;

  remixapi_LightInfo domeInfo = {};
  domeInfo.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
  domeInfo.pNext = &dome;
  domeInfo.hash = 0xD0DE0001ull;
  domeInfo.radiance = makeFloat3D(0.25f, 0.32f, 0.5f);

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

int main(int argc, char** argv) {
  uint32_t width = 640;
  uint32_t height = 360;
  uint32_t frameCount = 40;
  const char* outputPath = "rtx-remix/captures/offscreen.png";

  if (argc > 1) width = uint32_t(std::atoi(argv[1]));
  if (argc > 2) height = uint32_t(std::atoi(argv[2]));
  if (argc > 3) frameCount = uint32_t(std::atoi(argv[3]));
  if (argc > 4) outputPath = argv[4];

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
    dxvk::DxvkDeviceFeatures features = {};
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

    if (!createLights(scene)) {
      return 7;
    }

    // Docelowy obraz w formacie zgodnym z backbufferem D3D9.
    dxvk::DxvkImageCreateInfo imageInfo = {};
    imageInfo.type = VK_IMAGE_TYPE_2D;
    // Format sRGB: tone mapper Remix zapisuje wartosci liniowe, a blit do
    // obrazu sRGB wykonuje transfer sRGB (tak jak swapchain w grze).
    imageInfo.format = VK_FORMAT_B8G8R8A8_SRGB;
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
    imageInfo.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    dxvk::Rc<dxvk::DxvkImage> target = device->createImage(imageInfo,
      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
      dxvk::DxvkMemoryStats::Category::RTXBuffer,
      "Offscreen Target");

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

    for (uint32_t frame = 0; frame < frameCount; ++frame) {
      // Zwieksza numer klatki tak jak prezentacja w prawdziwej aplikacji:
      // RtxContext pomija klatke, ktora juz zostala wstrzyknieta, a kamera
      // jest wazna tylko dla biezacego numeru klatki.
      device->incrementPresentCount();

      if (!setupCamera(scene, float(width), float(height))) {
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

      // Ostatnia klatka: zrzut obrazow diagnostycznych RTX (albedo, normalne).
      if (frame + 1 == frameCount) {
        dxvk::RtxContext::triggerScreenshot();
      }

      context->endFrame(frame, target, true);
      context->flushCommandList();
      device->waitForIdle();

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

    if (std::getenv("OFFSCREEN_DUMP_RTX") != nullptr) {
      auto& rt = context->getResourceManager().getRaytracingOutput();
      dumpRtxImage(device, context, "/tmp/rtx_final.png", rt.m_finalOutput.resource(dxvk::Resources::AccessType::Read).image, 1.f);
      dumpRtxImage(device, context, "/tmp/rtx_albedo.png", rt.m_primaryAlbedo.image, 1.f);
      dumpRtxImage(device, context, "/tmp/rtx_normal.png", rt.m_primaryWorldShadingNormal.image, 1.f);
      dumpRtxImage(device, context, "/tmp/rtx_linearz.png", rt.m_primaryLinearViewZ.image, 0.01f);
      dumpRtxImage(device, context, "/tmp/rtx_diffuse.png", rt.m_primaryDirectDiffuseRadiance.image(dxvk::Resources::AccessType::Read), 1.f);
      dumpRtxImage(device, context, "/tmp/rtx_specular.png", rt.m_primaryDirectSpecularRadiance.image(dxvk::Resources::AccessType::Read), 1.f);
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
