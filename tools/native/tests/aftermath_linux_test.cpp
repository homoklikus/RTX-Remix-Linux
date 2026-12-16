/*
* Linux Aftermath integration test (no GPU fault is provoked).
*
*   aftermath_linux_test <work_dir>
*
* Checks, in a process where no Aftermath library is loaded and
* RTX_AFTERMATH_LIB is unset:
*   1. the loader reports the library unavailable and every entry point fails
*      cleanly (no crash, status "unknown");
*   2. shader registration is a no-op while Aftermath is not enabled;
*   3. the crash dump callback writes the dump it is given byte for byte to
*      DXVK_AFTERMATH_DUMP_PATH and survives an undecodable dump;
*   4. the shader debug info callback stores data it cannot identify under a
*      content hash instead of dropping it;
*   5. a DxvkInstance and device come up with DXVK_ENABLE_AFTERMATH=1: the
*      request is refused with a warning and Aftermath stays off.
* The callbacks are the runtime's own (dxvk_instance.cpp), driven with
* synthetic data. Exit code 0 when every check passes.
*/
#include "dxvk_instance.h"
#include "dxvk_adapter.h"
#include "dxvk_device.h"
#include "dxvk_native_runtime.h"
#include "../util/util_aftermath.h"
#include "../util/util_aftermath_linux.h"

#include <vulkan/vulkan.h>
#include "GFSDK_Aftermath_GpuCrashDump.h"
#include "GFSDK_Aftermath_GpuCrashDumpDecoding.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace dxvk {
  void aftermathCrashCallback(const void* pGpuCrashDump, const uint32_t gpuCrashDumpSize, void* pUserData);
  void aftermathShaderDebugInfoCallback(const void* pShaderDebugInfo, const uint32_t shaderDebugInfoSize, void* pUserData);
}

namespace fs = std::filesystem;

namespace {
  int g_failures = 0;

  void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "OK  " : "FAIL", what);
    if (!ok) ++g_failures;
  }

  std::vector<uint8_t> readAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
  }

  std::vector<fs::path> filesIn(const fs::path& dir, const std::string& suffix) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (const auto& e : fs::recursive_directory_iterator(dir, ec)) {
      if (e.is_regular_file() && e.path().string().size() >= suffix.size() &&
          e.path().string().compare(e.path().string().size() - suffix.size(), suffix.size(), suffix) == 0) {
        out.push_back(e.path());
      }
    }
    return out;
  }
}

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <work_dir>\n", argv[0]);
    return 2;
  }
  const fs::path work = argv[1];
  fs::create_directories(work);
  setenv("DXVK_AFTERMATH_DUMP_PATH", work.string().c_str(), 1);

  // 1. No library.
  const dxvk::AftermathLinuxInfo info = dxvk::getAftermathLinuxInfo();
  check(!info.available && !info.error.empty(), "library reported unavailable without RTX_AFTERMATH_LIB or a loaded copy");
  std::printf("     reason: %s\n", info.error.c_str());
  check(info.headerVersion == static_cast<uint32_t>(GFSDK_Aftermath_Version_API), "header version recorded");
  const GFSDK_Aftermath_Result enable = GFSDK_Aftermath_EnableGpuCrashDumps(GFSDK_Aftermath_Version_API,
    GFSDK_Aftermath_GpuCrashDumpWatchedApiFlags_Vulkan, GFSDK_Aftermath_GpuCrashDumpFeatureFlags_Default,
    nullptr, nullptr, nullptr, nullptr, nullptr);
  check(!GFSDK_Aftermath_SUCCEED(enable), "EnableGpuCrashDumps fails cleanly");
  GFSDK_Aftermath_CrashDump_Status status = GFSDK_Aftermath_CrashDump_Status_NotStarted;
  const GFSDK_Aftermath_Result st = GFSDK_Aftermath_GetCrashDumpStatus(&status);
  check(!GFSDK_Aftermath_SUCCEED(st) && status == GFSDK_Aftermath_CrashDump_Status_Unknown,
        "GetCrashDumpStatus reports unknown (device-lost waits end at once)");
  GFSDK_Aftermath_GpuCrashDump_Decoder decoder = nullptr;
  const uint8_t junk[64] = { 1, 2, 3 };
  check(!GFSDK_Aftermath_SUCCEED(GFSDK_Aftermath_GpuCrashDump_CreateDecoder(GFSDK_Aftermath_Version_API, junk, sizeof(junk), &decoder))
        && decoder == nullptr, "decoder refused");

  // 2. Shader registration while disabled.
  const uint32_t spirv[] = { 0x07230203u, 0x00010000u, 0u, 1u, 0u, 0x00020011u, 1u, 0x0003000Eu, 0u, 1u };
  dxvk::registerAftermathShader(spirv, sizeof(spirv), "test shader");
  dxvk::setAftermathShaderRegistrationEnabled(true);
  dxvk::registerAftermathShader(spirv, sizeof(spirv), "test shader");  // hash call fails cleanly
  dxvk::setAftermathShaderRegistrationEnabled(false);
  check(true, "shader registration without a library does not crash");

  // 3. Crash dump writer with an undecodable dump.
  std::vector<uint8_t> dump(4096);
  for (size_t i = 0; i < dump.size(); ++i) dump[i] = uint8_t(i * 31 + 7);
  dxvk::aftermathCrashCallback(dump.data(), uint32_t(dump.size()), nullptr);
  const auto dumps = filesIn(work, "_aftermath.nv-gpudmp");
  check(dumps.size() == 1 && readAll(dumps.front()) == dump, "crash dump written byte for byte");
  if (!dumps.empty()) std::printf("     %s\n", dumps.front().string().c_str());

  // 4. Shader debug info that cannot be identified.
  std::vector<uint8_t> sdi(1000, 0x5a);
  dxvk::aftermathShaderDebugInfoCallback(sdi.data(), uint32_t(sdi.size()), nullptr);
  const auto sdis = filesIn(work / "shaderDebugInfo", ".nvdbg");
  check(sdis.size() == 1 && readAll(sdis.front()) == sdi, "shader debug info kept under a content hash");
  if (!sdis.empty()) std::printf("     %s\n", sdis.front().string().c_str());

  // 5. Instance and device with Aftermath requested.
  setenv("DXVK_ENABLE_AFTERMATH", "1", 1);
  try {
    dxvk::Rc<dxvk::DxvkInstance> instance = new dxvk::DxvkInstance();
    check(!instance->options().enableAftermath, "Aftermath request refused without a library");
    dxvk::Rc<dxvk::DxvkAdapter> adapter = instance->enumAdapters(0);
    dxvk::DxvkDeviceFeatures features = dxvk::createNativeDeviceFeatures(*adapter);
    dxvk::Rc<dxvk::DxvkDevice> device = adapter->createDevice(instance, features);
    check(device != nullptr && !device->extensions().nvDeviceDiagnostics, "device created without diagnostics config");
    device->waitForIdle();
  } catch (const dxvk::DxvkError& e) {
    std::printf("FAIL exception: %s\n", e.message().c_str());
    ++g_failures;
  }

  std::printf(g_failures == 0 ? "RESULT OK\n" : "RESULT FAIL (%d)\n", g_failures);
  std::fflush(stdout);
  std::_Exit(g_failures == 0 ? 0 : 1);  // see rtxio_load_benchmark.cpp: no driver exit handlers with live threads
}
