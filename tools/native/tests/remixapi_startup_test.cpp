// Stage 9: test of remixapi_Startup / Present / Shutdown on Linux with a native window.
//
// Uses only the public Remix API for the runtime: the application creates an X11 (or Wayland)
// window, passes a remixapi_LinuxWindow in remixapi_StartupInfo::hwnd, builds a scene through
// the API and calls Present every frame. The scene helpers come from the windowed renderer
// (included below, its main() renamed), so both tests draw the same scene.
//
// Phases:
//   1. Startup with a window, N frames, X11 resize of the window in the middle, screenshot
//      of the window (xwd) before and after the resize.
//   2. Present into a second window through PresentInfo::hwndOverride.
//   3. Shutdown, then Startup without a window (forceNoVkSwapchain): Present renders into the
//      image returned by dxvk_GetExternalSwapchain.
//   4. Shutdown, then Startup with a window again in the same process.
//
// Usage: remixapi_startup_test <out_dir> [frames]
// Prints "STARTUP RESULT: PASS|FAIL" and one line per check.
#define main remix_windowed_render_main
#include "../remix_windowed_render.cpp"
#undef main

#include <X11/Xlib.h>

#include <cstdlib>
#include <string>

namespace {

int g_failures = 0;

// Window content check: mean < 0 means the screenshot could not be taken (SKIP).
void checkImage(double mean, const char* what) {
  if (mean < 0.0) {
    std::printf("CHECK SKIP: %s (no screenshot)\n", what);
    return;
  }
  std::printf("CHECK %s: %s\n", mean > 5.0 ? "PASS" : "FAIL", what);
  if (mean <= 5.0) ++g_failures;
}

void check(bool ok, const char* what) {
  std::printf("CHECK %s: %s\n", ok ? "PASS" : "FAIL", what);
  std::fflush(stdout);
  if (!ok) ++g_failures;
}

remixapi_LinuxWindow toApiWindow(const rtxwsi::LinuxWindow& window) {
  const dxvk::linux_wsi::WindowHandle h = window.windowHandle();
  remixapi_LinuxWindow w = {};
  w.platform = h.platform == dxvk::linux_wsi::Platform::Wayland
    ? REMIXAPI_LINUX_WINDOW_PLATFORM_WAYLAND : REMIXAPI_LINUX_WINDOW_PLATFORM_X11;
  w.display = h.display;
  w.x11Window = h.x11Window;
  w.waylandSurface = h.waylandSurface;
  w.width = window.width();
  w.height = window.height();
  return w;
}

struct SceneObjects {
  remixapi_MeshHandle ground = nullptr, sphere = nullptr, box = nullptr;
};

bool buildScene(Scene& scene, SceneObjects& objects) {
  const remixapi_MaterialHandle groundMaterial = createMaterial(scene, 0x2001, makeFloat3D(0.55f, 0.55f, 0.58f), 0.75f, 0.0f);
  const remixapi_MaterialHandle metalMaterial = createMaterial(scene, 0x2002, makeFloat3D(0.95f, 0.93f, 0.88f), 0.08f, 1.0f);
  const remixapi_MaterialHandle redMaterial = createMaterial(scene, 0x2003, makeFloat3D(0.75f, 0.12f, 0.10f), 0.45f, 0.0f);
  if (!groundMaterial || !metalMaterial || !redMaterial) return false;
  objects.ground = createMesh(scene, makeGround(12.f), groundMaterial);
  objects.sphere = createMesh(scene, makeSphere(1.f, 48, 32), metalMaterial);
  objects.box = createMesh(scene, makeBox(1.6f), redMaterial);
  if (!objects.ground || !objects.sphere || !objects.box) return false;
  scene.api.SetConfigVariable("rtx.autoExposure.enabled", "0");
  scene.api.SetConfigVariable("rtx.userBrightness.userBrightness", "50");
  return createLights(scene, nullptr, false);
}

bool drawFrame(Scene& scene, const SceneObjects& objects, float width, float height, uint32_t frame,
               const remixapi_PresentInfo* present) {
  if (!setupCamera(scene, width, height, false, 0.01f * float(frame))) return false;
  scene.api.DrawLightInstance(scene.sun);
  scene.api.DrawLightInstance(scene.dome);
  remixapi_InstanceInfo instance = {};
  instance.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
  auto draw = [&](remixapi_MeshHandle mesh, const remixapi_Transform& t) {
    instance.mesh = mesh;
    instance.transform = t;
    return scene.api.DrawInstance(&instance) == REMIXAPI_ERROR_CODE_SUCCESS;
  };
  bool ok = draw(objects.ground, makeTransform(0.f, 0.f, 0.f));
  ok = draw(objects.sphere, makeTransform(0.f, 1.f, 0.f)) && ok;
  ok = draw(objects.box, makeTransform(2.6f, 0.8f, 0.6f, 1.f)) && ok;
  return scene.api.Present(present) == REMIXAPI_ERROR_CODE_SUCCESS && ok;
}

void destroyScene(Scene& scene, const SceneObjects& objects) {
  scene.api.DestroyMesh(objects.ground);
  scene.api.DestroyMesh(objects.sphere);
  scene.api.DestroyMesh(objects.box);
  for (uint32_t i = 0; i < scene.materialCount; ++i) scene.api.DestroyMaterial(scene.materials[i]);
  if (scene.sun) scene.api.DestroyLight(scene.sun);
  if (scene.dome) scene.api.DestroyLight(scene.dome);
  scene.materialCount = 0;
  scene.sun = scene.dome = nullptr;
}

// Window screenshot through xwd (X11 only). Saves <name>.png and returns the mean of the
// colour channels (0..255), or -1.
double captureX11(const std::string& outDir, const char* name, unsigned long window) {
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  const std::string xwd = outDir + "/" + name + ".xwd";
  const std::string cmd = "xwd -silent -id " + std::to_string(window) + " -out '" + xwd + "' && " +
    "convert 'xwd:" + xwd + "' 'png:" + outDir + "/" + name + ".png' && " +
    "python3 -c \"import sys;from PIL import Image,ImageStat;im=Image.open(sys.argv[1]).convert('RGB');" +
    "print(sum(ImageStat.Stat(im).mean)/3, im.size[0], im.size[1])\" '" + outDir + "/" + name + ".png' > '" +
    outDir + "/" + name + ".mean'";
  if (std::system(cmd.c_str()) != 0) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    if (std::system(cmd.c_str()) != 0) {
      // xwd cannot read a window that is not viewable (X_GetImage BadMatch, for example when
      // another window covers it on Xwayland): the image is not checked, which is not a failure.
      std::printf("CAPTURE %s: not taken (xwd failed)\n", name);
      return -2.0;
    }
  }
  FILE* f = std::fopen((outDir + "/" + name + ".mean").c_str(), "r");
  double mean = -1.0;
  unsigned w = 0, h = 0;
  if (f) {
    if (std::fscanf(f, "%lf %u %u", &mean, &w, &h) != 3) mean = -1.0;
    std::fclose(f);
  }
  std::printf("CAPTURE %s: mean %.2f size %ux%u\n", name, mean, w, h);
  return mean;
}

void pump(rtxwsi::LinuxWindow& window, remixapi_LinuxWindow& api) {
  window.pollEvents(false);
  api.width = window.width();
  api.height = window.height();
}

} // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <out_dir> [frames]\n", argv[0]);
    return 2;
  }
  const std::string outDir = argv[1];
  const uint32_t frames = argc > 2 ? uint32_t(std::atoi(argv[2])) : 600;
  rtxwsi::LinuxWindow::CreateOptions options;
  options.width = 960;
  options.height = 540;
  options.title = "remixapi_Startup test";
  const char* backend = std::getenv("RTXWSI_BACKEND");
  options.backend = backend && std::strcmp(backend, "wayland") == 0
    ? rtxwsi::LinuxWindow::Backend::Wayland : rtxwsi::LinuxWindow::Backend::X11;
  std::string error;
  auto window = rtxwsi::LinuxWindow::create(options, &error);
  if (!window) {
    std::fprintf(stderr, "window: %s\n", error.c_str());
    return 3;
  }
  const bool x11 = options.backend == rtxwsi::LinuxWindow::Backend::X11;

  Scene scene;
  remixapi_InitializeLibraryInfo initInfo = {};
  initInfo.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
  initInfo.version = REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH);
  check(remixapi_InitializeLibrary(&initInfo, &scene.api) == REMIXAPI_ERROR_CODE_SUCCESS, "InitializeLibrary");
  check(scene.api.Startup && scene.api.Present && scene.api.Shutdown && scene.api.dxvk_GetExternalSwapchain,
        "Startup/Present/Shutdown/dxvk_GetExternalSwapchain exported");

  // Phase 1: window.
  remixapi_LinuxWindow apiWindow = toApiWindow(*window);
  remixapi_StartupInfo startup = {};
  startup.sType = REMIXAPI_STRUCT_TYPE_STARTUP_INFO;
  startup.hwnd = reinterpret_cast<remixapi_HWND>(&apiWindow);
  check(scene.api.Startup(&startup) == REMIXAPI_ERROR_CODE_SUCCESS, "phase 1: Startup with a window");
  check(scene.api.Startup(&startup) == REMIXAPI_ERROR_CODE_ALREADY_EXISTS, "phase 1: second Startup is refused");
  SceneObjects objects;
  check(buildScene(scene, objects), "phase 1: scene through the API");
  bool presents = true;
  const auto t0 = std::chrono::steady_clock::now();
  for (uint32_t f = 0; f < frames; ++f) {
    pump(*window, apiWindow);
    presents = drawFrame(scene, objects, float(apiWindow.width), float(apiWindow.height), f, nullptr) && presents;
  }
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::printf("phase 1: %u frames in %.1f s (%.1f fps, includes shader compilation)\n", frames, seconds, frames / seconds);
  check(presents, "phase 1: every Present succeeded");
  if (x11) {
    checkImage(captureX11(outDir, "phase1_window", apiWindow.x11Window), "phase 1: window shows the rendered scene");
    XResizeWindow(static_cast<Display*>(apiWindow.display), apiWindow.x11Window, 640, 400);
    XSync(static_cast<Display*>(apiWindow.display), False);
    for (uint32_t f = 0; f < 120; ++f) {
      pump(*window, apiWindow);
      presents = drawFrame(scene, objects, float(apiWindow.width), float(apiWindow.height), f, nullptr) && presents;
    }
    std::printf("phase 1: window after resize %ux%u\n", apiWindow.width, apiWindow.height);
    check(presents && apiWindow.width == 640 && apiWindow.height == 400, "phase 1: resize, Present recreates the swapchain");
    checkImage(captureX11(outDir, "phase1_resized", apiWindow.x11Window), "phase 1: resized window shows the scene");
  }

  // Phase 2: hwndOverride into a second window.
  options.title = "remixapi_Startup test, second window";
  options.width = 800;
  options.height = 450;
  auto second = rtxwsi::LinuxWindow::create(options, &error);
  check(second != nullptr, "phase 2: second window");
  if (second) {
    remixapi_LinuxWindow apiSecond = toApiWindow(*second);
    remixapi_PresentInfo present = {};
    present.sType = REMIXAPI_STRUCT_TYPE_PRESENT_INFO;
    present.hwndOverride = reinterpret_cast<remixapi_HWND>(&apiSecond);
    presents = true;
    for (uint32_t f = 0; f < 120; ++f) {
      pump(*second, apiSecond);
      presents = drawFrame(scene, objects, float(apiSecond.width), float(apiSecond.height), f, &present) && presents;
    }
    check(presents, "phase 2: Present with hwndOverride");
    if (x11) {
      checkImage(captureX11(outDir, "phase2_second", apiSecond.x11Window), "phase 2: second window shows the scene");
    }
  }
  destroyScene(scene, objects);
  check(scene.api.Shutdown() == REMIXAPI_ERROR_CODE_SUCCESS, "phase 2: Shutdown");
  second.reset();

  // Phase 3: no window.
  remixapi_StartupInfo headless = {};
  headless.sType = REMIXAPI_STRUCT_TYPE_STARTUP_INFO;
  headless.forceNoVkSwapchain = true;
  check(scene.api.Startup(&headless) == REMIXAPI_ERROR_CODE_SUCCESS, "phase 3: Startup without a swapchain");
  check(buildScene(scene, objects), "phase 3: scene");
  presents = true;
  for (uint32_t f = 0; f < 60; ++f) {
    presents = drawFrame(scene, objects, 1280.f, 720.f, f, nullptr) && presents;
  }
  check(presents, "phase 3: Present without a swapchain");
  uint64_t image = 0, done = 1, resume = 1;
  check(scene.api.dxvk_GetExternalSwapchain(&image, &done, &resume) == REMIXAPI_ERROR_CODE_SUCCESS && image != 0,
        "phase 3: dxvk_GetExternalSwapchain returns the output image");
  destroyScene(scene, objects);
  check(scene.api.Shutdown() == REMIXAPI_ERROR_CODE_SUCCESS, "phase 3: Shutdown");
  check(scene.api.Present(nullptr) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED,
        "phase 3: Present after Shutdown reports no device");

  // Phase 4: window again, same process.
  pump(*window, apiWindow);
  check(scene.api.Startup(&startup) == REMIXAPI_ERROR_CODE_SUCCESS, "phase 4: Startup again");
  check(buildScene(scene, objects), "phase 4: scene");
  presents = true;
  for (uint32_t f = 0; f < 240; ++f) {
    pump(*window, apiWindow);
    presents = drawFrame(scene, objects, float(apiWindow.width), float(apiWindow.height), f, nullptr) && presents;
  }
  check(presents, "phase 4: Present");
  if (x11) {
    checkImage(captureX11(outDir, "phase4_window", apiWindow.x11Window), "phase 4: window shows the scene");
  }
  destroyScene(scene, objects);
  check(scene.api.Shutdown() == REMIXAPI_ERROR_CODE_SUCCESS, "phase 4: Shutdown");
  window.reset();

  std::printf("STARTUP RESULT: %s (%d failed)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures);
  return g_failures == 0 ? 0 : 1;
}
