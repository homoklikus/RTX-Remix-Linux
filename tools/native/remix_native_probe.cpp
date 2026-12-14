// Eksport C dla sondy natywnego rdzenia: DxvkInstance + wykrywanie adapterow.
#include <cstdio>

#include "dxvk_instance.h"
#include "dxvk_adapter.h"

extern "C" int dxvkProbeAdapterCount() {
  try {
    dxvk::DxvkInstance instance;
    const size_t count = instance.adapterCount();
    std::printf("adapterCount: %zu\n", count);
    for (size_t i = 0; i < count; ++i) {
      dxvk::Rc<dxvk::DxvkAdapter> adapter = instance.enumAdapters(i);
      if (adapter == nullptr) {
        continue;
      }
      const VkPhysicalDeviceProperties& props = adapter->deviceProperties();
      std::printf("adapter[%zu]: %s (vendor 0x%04x, device 0x%04x)\n",
                  i, props.deviceName, props.vendorID, props.deviceID);
    }
    return static_cast<int>(count);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "exception: %s\n", e.what());
    return -1;
  }
}
