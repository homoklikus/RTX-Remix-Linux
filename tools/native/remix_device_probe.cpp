// Sonda tworzenia DxvkDevice przez natywny rdzen dxvk-remix (bez D3D9).
#include <cstdio>

#include "dxvk_instance.h"
#include "dxvk_adapter.h"
#include "dxvk_device.h"
#include "dxvk_native_runtime.h"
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
    dxvk::DxvkDeviceFeatures features = dxvk::createNativeDeviceFeatures(*adapter);
    dxvk::Rc<dxvk::DxvkDevice> device = adapter->createDevice(instance, features);
    if (device == nullptr) {
      return -3;
    }
    std::printf("DxvkDevice created\n");

    // Deterministyczne zamkniecie: bez tego watki kompilacji shaderow moga
    // przezyc urzadzenie i wyscig z destruktorami statykow przy wyjsciu.
    // To samo, co D3D9DeviceEx::~D3D9DeviceEx na Windows: zamyka podsystemy
    // RTX (watki, zachowane konteksty) przed zwolnieniem urzadzenia.
    dxvk::shutdownNativeRuntime(device);
    device = dxvk::Rc<dxvk::DxvkDevice>();
    adapter = dxvk::Rc<dxvk::DxvkAdapter>();
    instance = dxvk::Rc<dxvk::DxvkInstance>();
    std::printf("DxvkDevice destroyed\n");
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "exception: %s\n", e.what());
    return -4;
  } catch (...) {
    std::fprintf(stderr, "unknown exception\n");
    return -5;
  }
}
