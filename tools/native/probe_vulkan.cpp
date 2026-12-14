// Natywna sonda Vulkan oparta na loaderze z dxvk-remix (bez D3D9/Wine).
// Tworzy VkInstance i wypisuje wykryte fizyczne urzadzenia.
#include <cstdio>
#include <vector>

#include "vulkan/vulkan_loader.h"

int main() {
  dxvk::Rc<dxvk::vk::LibraryLoader> loader = new dxvk::vk::LibraryLoader();

  auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(loader->sym("vkCreateInstance"));
  if (createInstance == nullptr) {
    std::fprintf(stderr, "Nie mozna zaladowac vkCreateInstance\n");
    return 1;
  }

  VkApplicationInfo appInfo = {};
  appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  appInfo.pApplicationName = "RTX Remix Linux native probe";
  appInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
  appInfo.pEngineName = "dxvk-remix";
  appInfo.engineVersion = VK_MAKE_VERSION(0, 1, 0);
  appInfo.apiVersion = VK_API_VERSION_1_3;

  VkInstanceCreateInfo createInfo = {};
  createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  createInfo.pApplicationInfo = &appInfo;

  VkInstance instance = VK_NULL_HANDLE;
  VkResult result = createInstance(&createInfo, nullptr, &instance);
  if (result != VK_SUCCESS) {
    std::fprintf(stderr, "vkCreateInstance failed: %d\n", int(result));
    return 2;
  }

  // Funkcje zalezne od instancji pobieramy przez vkGetInstanceProcAddr.
  auto enumeratePhysicalDevices = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
      vkGetInstanceProcAddr(instance, "vkEnumeratePhysicalDevices"));
  auto getDeviceProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
      vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties"));
  auto destroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(
      vkGetInstanceProcAddr(instance, "vkDestroyInstance"));
  if (enumeratePhysicalDevices == nullptr || getDeviceProperties == nullptr) {
    std::fprintf(stderr, "Nie mozna zaladowac funkcji instancji Vulkan\n");
    if (destroyInstance != nullptr) { destroyInstance(instance, nullptr); }
    return 4;
  }

  uint32_t count = 0;
  enumeratePhysicalDevices(instance, &count, nullptr);
  std::vector<VkPhysicalDevice> devices(count);
  enumeratePhysicalDevices(instance, &count, devices.data());

  std::printf("Vulkan devices: %u\n", count);
  std::fflush(stdout);
  for (uint32_t i = 0; i < count; ++i) {
    VkPhysicalDeviceProperties props = {};
    getDeviceProperties(devices[i], &props);
    std::printf("device[%u]: %s (vendor 0x%04x, device 0x%04x, api %u.%u.%u)\n",
                i, props.deviceName, props.vendorID, props.deviceID,
                VK_VERSION_MAJOR(props.apiVersion),
                VK_VERSION_MINOR(props.apiVersion),
                VK_VERSION_PATCH(props.apiVersion));
  }

  if (destroyInstance != nullptr) { destroyInstance(instance, nullptr); }
  return count > 0 ? 0 : 3;
}
