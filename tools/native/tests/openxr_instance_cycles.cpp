// Minimal reproducer outside RTX Remix: the OpenXR sequence of DxvkXrProvider
// (dxvk_openxr_linux.cpp) repeated in a loop.
//   xrCreateInstance(XR_KHR_vulkan_enable) -> xrGetSystem(HMD)
//   -> xrGetVulkanInstanceExtensionsKHR -> [wait] -> xrDestroyInstance
// No session is created, so no Vulkan device of the application is involved.
// This is valid OpenXR usage; a crash inside the runtime here is a runtime defect.
//
// Build: g++ -O1 -g -std=c++17 -I<openxr-sdk>/install/include openxr_instance_cycles.cpp -ldl
// Run:   XR_RUNTIME_JSON=<monado manifest> SIMULATED_ENABLE=1 ./a.out <cycles> <wait ms> [loader.so]
//        (XRT_COMPOSITOR_NULL=1 selects Monado's null compositor for comparison)
#include <dlfcn.h>
#include <openxr/openxr.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

// XR_KHR_vulkan_enable entry point (declared in openxr_platform.h, which needs Vulkan headers).
typedef XrResult(XRAPI_PTR* PFN_GetVulkanInstanceExtensions)(XrInstance, XrSystemId, uint32_t, uint32_t*, char*);

int main(int argc, char** argv) {
  const int cycles = argc > 1 ? std::atoi(argv[1]) : 20;
  const int waitMs = argc > 2 ? std::atoi(argv[2]) : 0;
  const char* loaderPath = argc > 3 ? argv[3] : "libopenxr_loader.so.1";

  void* loader = dlopen(loaderPath, RTLD_NOW | RTLD_LOCAL);
  if (!loader) {
    std::fprintf(stderr, "dlopen %s: %s\n", loaderPath, dlerror());
    return 2;
  }
  auto getProc = reinterpret_cast<PFN_xrGetInstanceProcAddr>(dlsym(loader, "xrGetInstanceProcAddr"));
  if (!getProc) {
    std::fprintf(stderr, "no xrGetInstanceProcAddr\n");
    return 2;
  }
  PFN_xrCreateInstance createInstance = nullptr;
  getProc(XR_NULL_HANDLE, "xrCreateInstance", reinterpret_cast<PFN_xrVoidFunction*>(&createInstance));

  for (int i = 0; i < cycles; ++i) {
    const char* exts[] = { "XR_KHR_vulkan_enable" };
    XrInstanceCreateInfo info{};
    info.type = XR_TYPE_INSTANCE_CREATE_INFO;
    std::strncpy(info.applicationInfo.applicationName, "openxr_instance_cycles", XR_MAX_APPLICATION_NAME_SIZE - 1);
    std::strncpy(info.applicationInfo.engineName, "repro", XR_MAX_ENGINE_NAME_SIZE - 1);
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    info.enabledExtensionCount = 1;
    info.enabledExtensionNames = exts;

    XrInstance instance = XR_NULL_HANDLE;
    XrResult res = createInstance(&info, &instance);
    if (XR_FAILED(res)) {
      std::fprintf(stderr, "cycle %d: xrCreateInstance %d\n", i, int(res));
      return 3;
    }

    PFN_xrGetSystem getSystem = nullptr;
    PFN_xrDestroyInstance destroyInstance = nullptr;
    PFN_xrVoidFunction fn = nullptr;
    getProc(instance, "xrGetSystem", &fn); getSystem = reinterpret_cast<PFN_xrGetSystem>(fn);
    getProc(instance, "xrDestroyInstance", &fn); destroyInstance = reinterpret_cast<PFN_xrDestroyInstance>(fn);
    getProc(instance, "xrGetVulkanInstanceExtensionsKHR", &fn);
    auto getVkExts = reinterpret_cast<PFN_GetVulkanInstanceExtensions>(fn);

    XrSystemGetInfo sys{};
    sys.type = XR_TYPE_SYSTEM_GET_INFO;
    sys.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    const XrResult sysRes = getSystem(instance, &sys, &systemId);
    if (XR_SUCCEEDED(sysRes) && getVkExts) {
      uint32_t len = 0;
      getVkExts(instance, systemId, 0, &len, nullptr);
      std::vector<char> list(len + 1, '\0');
      getVkExts(instance, systemId, len, &len, list.data());
    }
    if (waitMs > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(waitMs));
    }
    res = destroyInstance(instance);
    std::printf("cycle %d: getSystem %d destroy %d\n", i, int(sysRes), int(res));
    std::fflush(stdout);
  }
  dlclose(loader);
  std::printf("OK %d cycles\n", cycles);
  return 0;
}
