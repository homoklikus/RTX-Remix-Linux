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
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <zlib.h>

#include "dxvk_instance.h"
#include "dxvk_adapter.h"
#include "dxvk_device.h"
#include "dxvk_image.h"
#include "dxvk_buffer.h"
#include "rtx_context.h"
#include "dxvk_objects.h"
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

// -------------------------------------------------------------- macierze

remixapi_Transform makeTransform(float x, float y, float z, float scale = 1.f) {
  remixapi_Transform transform = {};
  std::memset(&transform, 0, sizeof(transform));
  transform.matrix[0][0] = scale;
  transform.matrix[1][1] = scale;
  transform.matrix[2][2] = scale;
  transform.matrix[3][0] = x;
  transform.matrix[3][1] = y;
  transform.matrix[3][2] = z;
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
  const remixapi_Float3D position = makeFloat3D(5.5f, 3.2f, 7.5f);
  // Kierunek na srodek sceny (0, 1, 0).
  float forward[3] = { -position.x, 1.f - position.y, -position.z };
  const float length = std::sqrt(forward[0] * forward[0] + forward[1] * forward[1] + forward[2] * forward[2]);
  for (float& component : forward) {
    component /= length;
  }

  remixapi_CameraInfoParameterizedEXT params = {};
  params.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT;
  params.position = position;
  params.forward = makeFloat3D(forward[0], forward[1], forward[2]);
  params.up = makeFloat3D(0.f, 1.f, 0.f);
  params.right = makeFloat3D(-forward[2], 0.f, forward[0]);
  params.fovYInDegrees = 55.f;
  params.aspect = width / height;
  params.nearPlane = 0.1f;
  params.farPlane = 500.f;

  remixapi_CameraInfo camera = {};
  camera.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO;
  camera.pNext = &params;
  camera.type = REMIXAPI_CAMERA_TYPE_WORLD;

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
  distant.direction = makeFloat3D(0.35f, -1.f, 0.45f);
  distant.angularDiameterDegrees = 1.2f;
  distant.volumetricRadianceScale = 1.f;

  remixapi_LightInfo sunInfo = {};
  sunInfo.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
  sunInfo.pNext = &distant;
  sunInfo.hash = 0x5A17C0DEull;
  sunInfo.radiance = makeFloat3D(6.0f, 5.4f, 4.6f);

  if (scene.api.CreateLight(&sunInfo, &scene.sun) != REMIXAPI_ERROR_CODE_SUCCESS || scene.sun == nullptr) {
    std::fprintf(stderr, "CreateLight (sun) nie powiodlo sie\n");
    return false;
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
  domeInfo.radiance = makeFloat3D(0.35f, 0.45f, 0.65f);

  if (scene.api.CreateLight(&domeInfo, &scene.dome) != REMIXAPI_ERROR_CODE_SUCCESS || scene.dome == nullptr) {
    std::fprintf(stderr, "CreateLight (dome) nie powiodlo sie\n");
    return false;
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
    imageInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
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

    for (uint32_t frame = 0; frame < frameCount; ++frame) {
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
      instanceInfo.categoryFlags = REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_UI;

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

      context->endFrame(frame, target, true);
      context->flushCommandList();
      device->waitForIdle();

      std::printf("klatka %u/%u\n", frame + 1, frameCount);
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

    std::printf("Zapisano %s (%ux%u), nieczarnych pikseli: %llu/%llu\n",
      outputPath, width, height,
      static_cast<unsigned long long>(nonBlack),
      static_cast<unsigned long long>(size_t(width) * height));

    remixapi_dxvk_RegisterNativeDevice(nullptr, nullptr);
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "wyjatek: %s\n", e.what());
    return 11;
  } catch (...) {
    std::fprintf(stderr, "nieznany wyjatek\n");
    return 12;
  }
}
