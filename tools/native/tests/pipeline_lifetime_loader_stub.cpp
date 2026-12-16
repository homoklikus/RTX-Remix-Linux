// Stand-in for src/vulkan/vulkan_loader.cpp in the ThreadSanitizer build of
// pipeline_lifetime_test (PIPELINE_LIFETIME_FAKE_DEVICE=1): no Vulkan library is
// loaded, every device function pointer is null except the one the test sets.
// The NVIDIA driver cannot run under ThreadSanitizer (SEGV in a driver thread
// during instance/device creation), so the module is checked without it.
#include "vulkan/vulkan_loader.h"

namespace dxvk::vk {
  DeviceLoader::DeviceLoader(bool owned, VkInstance, VkDevice device)
  : m_getDeviceProcAddr(nullptr), m_device(device), m_owned(owned) { }

  PFN_vkVoidFunction DeviceLoader::sym(const char*) const {
    return nullptr;
  }

  DeviceFn::DeviceFn(bool owned, VkInstance instance, VkDevice device)
  : DeviceLoader(owned, instance, device) { }

  DeviceFn::~DeviceFn() { }
}
