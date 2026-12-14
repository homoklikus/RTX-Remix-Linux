// Sonda tworzenia DxvkDevice przez natywny rdzen dxvk-remix (bez D3D9).
#include <cstdio>

#include "dxvk_instance.h"
#include "dxvk_adapter.h"
#include "dxvk_device.h"
#include "util/log/log.h"

extern "C" int remixNativeCreateDevice() {
  dxvk::Logger::initRtxLog();
  try {
    dxvk::Rc<dxvk::DxvkInstance> instance = new dxvk::DxvkInstance();
    if (instance->adapterCount() == 0) {
      std::fprintf(stderr, "remixNativeCreateDevice: no adapters\n");
      return -1;
    }
    dxvk::Rc<dxvk::DxvkAdapter> adapter = instance->enumAdapters(0);
    if (adapter == nullptr) {
      return -2;
    }
    dxvk::DxvkDeviceFeatures features = {};
    dxvk::Rc<dxvk::DxvkDevice> device = adapter->createDevice(instance, features);
    if (device == nullptr) {
      return -3;
    }
    std::printf("DxvkDevice created\n");
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "exception: %s\n", e.what());
    return -4;
  } catch (...) {
    std::fprintf(stderr, "unknown exception\n");
    return -5;
  }
}
