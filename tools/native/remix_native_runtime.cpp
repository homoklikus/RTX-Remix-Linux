// Natywny runtime dxvk-remix: eksport C dla biblioteki .so.
//
// Etap 1: instancja Vulkan, wybor urzadzenia (RTX 5090), weryfikacja rozszerzen,
// utworzenie VkDevice i kolejki. Wszystko przez loader Vulkan z dxvk-remix.
// Brak D3D9, Wine i Protona.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "vulkan/vulkan_loader.h"

namespace {

struct DeviceSelection {
  VkPhysicalDevice device = VK_NULL_HANDLE;
  VkPhysicalDeviceProperties properties = {};
  uint32_t queueFamily = 0;
};

bool pickDevice(VkInstance instance,
                PFN_vkEnumeratePhysicalDevices enumerate,
                PFN_vkGetPhysicalDeviceProperties getProperties,
                PFN_vkGetPhysicalDeviceQueueFamilyProperties getQueueProps,
                DeviceSelection& out) {
  uint32_t count = 0;
  if (enumerate(instance, &count, nullptr) != VK_SUCCESS || count == 0) {
    return false;
  }
  std::vector<VkPhysicalDevice> devices(count);
  if (enumerate(instance, &count, devices.data()) != VK_SUCCESS) {
    return false;
  }

  bool found = false;
  for (VkPhysicalDevice device : devices) {
    VkPhysicalDeviceProperties props = {};
    getProperties(device, &props);
    if (props.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
      continue;
    }
    uint32_t queueCount = 0;
    getQueueProps(device, &queueCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(queueCount);
    getQueueProps(device, &queueCount, families.data());
    for (uint32_t i = 0; i < queueCount; ++i) {
      if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) {
        out.device = device;
        out.properties = props;
        out.queueFamily = i;
        found = true;
        break;
      }
    }
    if (found) {
      break;
    }
  }
  return found;
}

} // namespace

extern "C" int remixNativeProbe(bool createVkDevice) {
  dxvk::Rc<dxvk::vk::LibraryLoader> loader = new dxvk::vk::LibraryLoader();

  auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(loader->sym("vkCreateInstance"));
  if (createInstance == nullptr) {
    std::fprintf(stderr, "remixNativeProbe: vkCreateInstance unavailable\n");
    return -1;
  }

  VkApplicationInfo appInfo = {};
  appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  appInfo.pApplicationName = "RTX Remix Linux native runtime";
  appInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
  appInfo.pEngineName = "dxvk-remix";
  appInfo.engineVersion = VK_MAKE_VERSION(0, 1, 0);
  appInfo.apiVersion = VK_API_VERSION_1_3;

  VkInstanceCreateInfo instanceInfo = {};
  instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  instanceInfo.pApplicationInfo = &appInfo;

  VkInstance instance = VK_NULL_HANDLE;
  if (createInstance(&instanceInfo, nullptr, &instance) != VK_SUCCESS) {
    std::fprintf(stderr, "remixNativeProbe: vkCreateInstance failed\n");
    return -2;
  }

  auto getInstanceProc = [instance](const char* name) {
    return vkGetInstanceProcAddr(instance, name);
  };
  auto destroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(getInstanceProc("vkDestroyInstance"));
  auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(getInstanceProc("vkEnumeratePhysicalDevices"));
  auto getProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(getInstanceProc("vkGetPhysicalDeviceProperties"));
  auto getQueueProps = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(getInstanceProc("vkGetPhysicalDeviceQueueFamilyProperties"));
  auto enumerateExtensions = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(getInstanceProc("vkEnumerateDeviceExtensionProperties"));
  auto createDevice = reinterpret_cast<PFN_vkCreateDevice>(getInstanceProc("vkCreateDevice"));
  auto destroyDevice = reinterpret_cast<PFN_vkDestroyDevice>(getInstanceProc("vkDestroyDevice"));
  auto getDeviceQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(getInstanceProc("vkGetDeviceQueue"));

  if (enumerate == nullptr || getProperties == nullptr || getQueueProps == nullptr) {
    std::fprintf(stderr, "remixNativeProbe: instance functions unavailable\n");
    destroyInstance(instance, nullptr);
    return -3;
  }

  DeviceSelection selection;
  if (!pickDevice(instance, enumerate, getProperties, getQueueProps, selection)) {
    std::fprintf(stderr, "remixNativeProbe: no discrete GPU with graphics queue\n");
    destroyInstance(instance, nullptr);
    return -4;
  }

  std::printf("device: %s (vendor 0x%04x, device 0x%04x, api %u.%u.%u, queue family %u)\n",
              selection.properties.deviceName,
              selection.properties.vendorID,
              selection.properties.deviceID,
              VK_VERSION_MAJOR(selection.properties.apiVersion),
              VK_VERSION_MINOR(selection.properties.apiVersion),
              VK_VERSION_PATCH(selection.properties.apiVersion),
              selection.queueFamily);

  // Wymagane rozszerzenia dla renderera RTX Remix.
  const char* required[] = {
    VK_KHR_SWAPCHAIN_EXTENSION_NAME,
    VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
    VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
    VK_KHR_RAY_QUERY_EXTENSION_NAME,
    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
    VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
  };

  uint32_t extCount = 0;
  enumerateExtensions(selection.device, nullptr, &extCount, nullptr);
  std::vector<VkExtensionProperties> extensions(extCount);
  enumerateExtensions(selection.device, nullptr, &extCount, extensions.data());

  std::vector<std::string> missing;
  for (const char* name : required) {
    bool present = false;
    for (const auto& ext : extensions) {
      if (std::strcmp(ext.extensionName, name) == 0) {
        present = true;
        break;
      }
    }
    std::printf("extension %s: %s\n", name, present ? "OK" : "MISSING");
    if (!present) {
      missing.push_back(name);
    }
  }

  if (!missing.empty()) {
    destroyInstance(instance, nullptr);
    return -5;
  }

  if (!createDevice || !getDeviceQueue) {
    std::fprintf(stderr, "remixNativeProbe: device functions unavailable\n");
    destroyInstance(instance, nullptr);
    return -6;
  }

  const float priority = 1.0f;
  VkDeviceQueueCreateInfo queueInfo = {};
  queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  queueInfo.queueFamilyIndex = selection.queueFamily;
  queueInfo.queueCount = 1;
  queueInfo.pQueuePriorities = &priority;

  VkPhysicalDeviceFeatures features = {};
  features.samplerAnisotropy = VK_TRUE;
  features.shaderInt64 = VK_TRUE;

  VkDeviceCreateInfo deviceInfo = {};
  deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  deviceInfo.queueCreateInfoCount = 1;
  deviceInfo.pQueueCreateInfos = &queueInfo;
  deviceInfo.pEnabledFeatures = &features;
  deviceInfo.enabledExtensionCount = static_cast<uint32_t>(sizeof(required) / sizeof(required[0]));
  deviceInfo.ppEnabledExtensionNames = required;

  VkDevice device = VK_NULL_HANDLE;
  VkResult result = createDevice(selection.device, &deviceInfo, nullptr, &device);
  if (result != VK_SUCCESS) {
    std::fprintf(stderr, "remixNativeProbe: vkCreateDevice failed: %d\n", int(result));
    destroyInstance(instance, nullptr);
    return -7;
  }

  VkQueue queue = VK_NULL_HANDLE;
  getDeviceQueue(device, selection.queueFamily, 0, &queue);
  std::printf("VkDevice: OK, graphics queue: %s\n", queue != VK_NULL_HANDLE ? "OK" : "NULL");

  if (createVkDevice) {
    destroyDevice(device, nullptr);
  }
  destroyInstance(instance, nullptr);
  return static_cast<int>(selection.properties.deviceID);
}
