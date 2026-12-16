// Isolated native HdRemix plugin test: loads HdRemix.so via USD Plug registry,
// renders a UsdPreviewSurface scene through UsdImagingDelegate + HdxTaskController,
// and writes the color AOV to a PNG file.
#include <pxr/pxr.h>
#include <pxr/base/plug/registry.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/base/tf/registryManager.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/gf/rect2i.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/imaging/cameraUtil/framing.h>
#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/engine.h>
#include <pxr/imaging/hd/pluginRenderDelegateUniqueHandle.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/taskController.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usdImaging/usdImaging/delegate.h>

#include <zlib.h>
#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

void pushU32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(uint8_t(value >> 24));
    out.push_back(uint8_t(value >> 16));
    out.push_back(uint8_t(value >> 8));
    out.push_back(uint8_t(value));
}

bool writePng(const char* path, uint32_t width, uint32_t height,
              const uint8_t* rgba) {
    const size_t stride = size_t(width) * 4;
    std::vector<uint8_t> raw(stride * height + height);
    for (uint32_t y = 0; y < height; ++y) {
        raw[size_t(y) * (stride + 1)] = 0;
        std::memcpy(&raw[size_t(y) * (stride + 1) + 1],
                    rgba + size_t(y) * stride, stride);
    }
    uLongf compressedSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> compressed(compressedSize);
    if (compress2(compressed.data(), &compressedSize, raw.data(),
                  static_cast<uLong>(raw.size()), 6) != Z_OK) {
        return false;
    }
    compressed.resize(compressedSize);

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    auto writeChunk = [&png](const char type[4],
                             const std::vector<uint8_t>& data) {
        pushU32(png, static_cast<uint32_t>(data.size()));
        const size_t typeOffset = png.size();
        png.insert(png.end(), type, type + 4);
        png.insert(png.end(), data.begin(), data.end());
        const uint32_t crc = static_cast<uint32_t>(
            crc32(0, png.data() + typeOffset,
                  static_cast<uInt>(4 + data.size())));
        pushU32(png, crc);
    };
    std::vector<uint8_t> ihdr;
    pushU32(ihdr, width);
    pushU32(ihdr, height);
    ihdr.push_back(8);
    ihdr.push_back(6);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    writeChunk("IHDR", ihdr);
    writeChunk("IDAT", compressed);
    writeChunk("IEND", {});
    FILE* file = std::fopen(path, "wb");
    if (!file) return false;
    const size_t written = std::fwrite(png.data(), 1, png.size(), file);
    std::fclose(file);
    return written == png.size();
}

std::atomic<bool> g_worldPosDone{false};
int g_worldPosRequestId = -1;
int g_worldPosX = 0, g_worldPosY = 0;
float g_worldPos[3] = {0, 0, 0};

void onWorldPosition(int32_t requestId, int32_t pixX, int32_t pixY,
                     float wx, float wy, float wz) {
    g_worldPosRequestId = requestId;
    g_worldPosX = pixX;
    g_worldPosY = pixY;
    g_worldPos[0] = wx;
    g_worldPos[1] = wy;
    g_worldPos[2] = wz;
    g_worldPosDone.store(true);
}

std::mutex g_pickMutex;
std::atomic<bool> g_pickDone{false};
std::vector<std::string> g_pickPaths;

void onObjectPicking(const char* const* selectedPaths, uint32_t count) {
    std::lock_guard<std::mutex> lock(g_pickMutex);
    g_pickPaths.clear();
    for (uint32_t i = 0; i < count; ++i) {
        if (selectedPaths && selectedPaths[i]) {
            g_pickPaths.emplace_back(selectedPaths[i]);
        }
    }
    g_pickDone.store(true);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <plugin-dir> <scene.usda> <out.png> [frames] [width] [height] [cycles] [queries]\n", argv[0]);
        return 2;
    }
    const std::string pluginDir = argv[1];
    const std::string sceneFile = argv[2];
    const std::string outFile = argv[3];
    const int frames = argc > 4 ? std::atoi(argv[4]) : 3;
    const int width = argc > 5 ? std::atoi(argv[5]) : 640;
    const int height = argc > 6 ? std::atoi(argv[6]) : 360;
    const int cycles = argc > 7 ? std::atoi(argv[7]) : 1;
    const int queries = argc > 8 ? std::atoi(argv[8]) : 0;

    TfErrorMark mark;

    const auto notices = PlugRegistry::GetInstance().RegisterPlugins(pluginDir);
    std::printf("PROBE plugins=%zu\n", notices.size());
    if (notices.empty()) {
        std::fprintf(stderr, "no USD plugins found in %s\n", pluginDir.c_str());
        return 1;
    }

    TfToken pluginName("HdRemixRendererPlugin");
    HdRendererPluginRegistry& registry = HdRendererPluginRegistry::GetInstance();
    const TfToken defaultPlugin = registry.GetDefaultPluginId(true);
    std::printf("PROBE defaultPlugin=%s\n", defaultPlugin.GetText());

    for (int cycle = 0; cycle < cycles; ++cycle) {
        HdPluginRenderDelegateUniqueHandle delegate =
            registry.CreateRenderDelegate(pluginName);
        if (!delegate) {
            std::fprintf(stderr, "failed to create HdRemix delegate\n");
            return 1;
        }
        std::printf("PROBE cycle=%d pluginId=%s\n", cycle,
                    delegate.GetPluginId().GetText());

        HdRenderIndex* renderIndex = nullptr;
        UsdStageRefPtr stage;
        {
            renderIndex = HdRenderIndex::New(delegate.Get(), {});
            if (!renderIndex) {
                std::fprintf(stderr, "failed to create render index\n");
                return 1;
            }
            stage = UsdStage::Open(sceneFile);
            if (!stage) {
                std::fprintf(stderr, "failed to open %s\n", sceneFile.c_str());
                return 1;
            }
            UsdImagingDelegate* sceneDelegate =
                new UsdImagingDelegate(renderIndex, SdfPath("/"));
            sceneDelegate->Populate(stage->GetPseudoRoot());

            std::vector<uint8_t> topDown;
            {
                HdxTaskController taskController(renderIndex, SdfPath("/hdxtc"), false);
                taskController.SetRenderOutputs({HdAovTokens->color});
                taskController.SetCameraPath(SdfPath("/World/Camera"));
                taskController.SetRenderBufferSize(GfVec2i(width, height));
                taskController.SetFraming(CameraUtilFraming(
                    GfRect2i(GfVec2i(0), GfVec2i(width, height))));

                HdEngine engine;
                for (int frame = 0; frame < frames; ++frame) {
                    HdTaskSharedPtrVector tasks = taskController.GetRenderingTasks();
                    engine.Execute(renderIndex, &tasks);
                }

                // HDREMIX_TEST_TEXTURE_OPS=<file>: texture hot reload test. Each
                // line is "<op>\t<path>[\t<source>]" with op modify (overwrite in
                // place), atomic (write <path>.tmp, rename over <path>), rename
                // (<path> -> <source>), create (copy <source> to <path>) or delete.
                // After every operation the scene keeps rendering (no reload of
                // the stage) and a capture <out>.stepN.png is written.
                if (const char* opsFile = std::getenv("HDREMIX_TEST_TEXTURE_OPS"); opsFile && cycle == cycles - 1) {
                    auto capture = [&](const std::string& png, const char* label) {
                        for (int frame = 0; frame < frames; ++frame) {
                            HdTaskSharedPtrVector tasks = taskController.GetRenderingTasks();
                            engine.Execute(renderIndex, &tasks);
                        }
                        HdRenderBuffer* rb = taskController.GetRenderOutput(HdAovTokens->color);
                        if (!rb) return;
                        rb->Resolve();
                        const uint8_t* px = static_cast<const uint8_t*>(rb->Map());
                        if (!px) return;
                        std::vector<uint8_t> img(size_t(width) * height * 4);
                        for (int y = 0; y < height; ++y)
                            std::memcpy(img.data() + size_t(y) * width * 4, px + size_t(height - 1 - y) * width * 4, size_t(width) * 4);
                        rb->Unmap();
                        writePng(png.c_str(), width, height, img.data());
                        std::printf("PROBE hotreload %s capture=%s\n", label, png.c_str());
                        std::fflush(stdout);
                    };
                    capture(outFile + ".step0.png", "initial");
                    std::ifstream ops(opsFile);
                    std::string line;
                    int step = 0;
                    while (std::getline(ops, line)) {
                        if (line.empty() || line[0] == '#') continue;
                        std::vector<std::string> f;
                        size_t start = 0;
                        for (size_t tab; (tab = line.find('\t', start)) != std::string::npos; start = tab + 1)
                            f.push_back(line.substr(start, tab - start));
                        f.push_back(line.substr(start));
                        std::error_code ec;
                        namespace fs = std::filesystem;
                        const std::string& op = f[0];
                        const fs::path target = f.size() > 1 ? fs::u8path(f[1]) : fs::path();
                        const fs::path source = f.size() > 2 ? fs::u8path(f[2]) : fs::path();
                        if (op == "modify") {
                            std::ifstream in(source, std::ios::binary);
                            std::ofstream out(target, std::ios::binary | std::ios::trunc);
                            out << in.rdbuf();
                        } else if (op == "atomic") {
                            fs::path tmp = target;
                            tmp += ".tmp";
                            fs::copy_file(source, tmp, fs::copy_options::overwrite_existing, ec);
                            fs::rename(tmp, target, ec);
                        } else if (op == "rename") {
                            fs::rename(target, source, ec);
                        } else if (op == "create") {
                            fs::copy_file(source, target, fs::copy_options::overwrite_existing, ec);
                        } else if (op == "delete") {
                            fs::remove(target, ec);
                        }
                        ++step;
                        std::printf("PROBE hotreload step=%d op=%s ok=%d\n", step, op.c_str(), ec ? 0 : 1);
                        capture(outFile + ".step" + std::to_string(step) + ".png", op.c_str());
                    }
                }

                HdRenderBuffer* color =
                    taskController.GetRenderOutput(HdAovTokens->color);
                if (!color) {
                    std::fprintf(stderr, "no color render output\n");
                    return 1;
                }
                color->Resolve();
                const uint8_t* pixels =
                    static_cast<const uint8_t*>(color->Map());
                if (!pixels) {
                    std::fprintf(stderr, "failed to map color buffer\n");
                    return 1;
                }
                topDown.resize(size_t(width) * height * 4);
                for (int y = 0; y < height; ++y) {
                    const uint8_t* src =
                        pixels + size_t(height - 1 - y) * width * 4;
                    std::memcpy(topDown.data() + size_t(y) * width * 4, src,
                                size_t(width) * 4);
                }
                color->Unmap();

                if (queries && cycle == cycles - 1) {
                    using SetWorldPosCallback = void (*)(
                        void (*)(int32_t, int32_t, int32_t, float, float, float));
                    using RequestWorldPos = void (*)(int32_t, int32_t, int32_t);
                    using SetPickCallback = void (*)(
                        void (*)(const char* const*, uint32_t));
                    using RequestPick = void (*)(uint32_t, uint32_t, uint32_t, uint32_t);
                    using HighlightPaths = void (*)(const char**, uint32_t);
                    using SetConfigVar = void (*)(const char*, const char*);

                    const std::string pluginLib = pluginDir + "/HdRemix.so";
                    void* pluginHandle = dlopen(pluginLib.c_str(), RTLD_NOW | RTLD_NOLOAD);
                    if (!pluginHandle) {
                        pluginHandle = dlopen(pluginLib.c_str(), RTLD_NOW);
                    }
                    auto setWorldPosCb = reinterpret_cast<SetWorldPosCallback>(
                        dlsym(pluginHandle, "findworldposition_setcallback"));
                    auto requestWorldPos = reinterpret_cast<RequestWorldPos>(
                        dlsym(pluginHandle, "findworldposition_request"));
                    auto setPickCb = reinterpret_cast<SetPickCallback>(
                        dlsym(pluginHandle, "objectpicking_setcallback_oncomplete"));
                    auto requestPick = reinterpret_cast<RequestPick>(
                        dlsym(pluginHandle, "objectpicking_request"));
                    auto highlightPaths = reinterpret_cast<HighlightPaths>(
                        dlsym(pluginHandle, "objectpicking_highlight"));
                    auto setConfig = reinterpret_cast<SetConfigVar>(
                        dlsym(pluginHandle, "hdremix_setconfigvariable"));

                    bool queryOk = setWorldPosCb && requestWorldPos && setPickCb &&
                                   requestPick && highlightPaths && setConfig;
                    if (!queryOk) {
                        std::fprintf(stderr, "PROBE queries missing exported symbols\n");
                    } else {
                        setWorldPosCb(onWorldPosition);
                        setPickCb(onObjectPicking);

                        const int centerX = width / 2;
                        const int centerY = static_cast<int>(height * 0.89);
                        g_worldPosDone.store(false);
                        requestWorldPos(4321, centerX, centerY);
                        for (int spin = 0; spin < 100 && !g_worldPosDone.load(); ++spin) {
                            std::this_thread::sleep_for(std::chrono::milliseconds(10));
                        }
                        if (!g_worldPosDone.load()) {
                            queryOk = false;
                            std::fprintf(stderr,
                                         "PROBE worldpos timeout\n");
                        } else {
                            const bool finite =
                                std::isfinite(g_worldPos[0]) &&
                                std::isfinite(g_worldPos[1]) &&
                                std::isfinite(g_worldPos[2]);
                            std::printf("PROBE worldpos id=%d pix=(%d,%d) pos=(%.4f,%.4f,%.4f) finite=%d\n",
                                        g_worldPosRequestId, g_worldPosX,
                                        g_worldPosY, g_worldPos[0],
                                        g_worldPos[1], g_worldPos[2],
                                        finite ? 1 : 0);
                            std::fflush(stdout);
                            // The test scene cube front face is near z=0.75.
                            if (g_worldPosRequestId != 4321 || !finite ||
                                g_worldPos[2] < 0.2f || g_worldPos[2] > 1.2f) {
                                queryOk = false;
                            }
                        }

                        g_pickDone.store(false);
                        {
                            std::lock_guard<std::mutex> lock(g_pickMutex);
                            g_pickPaths.clear();
                        }
                        requestPick(centerX, centerY, centerX + 1, centerY + 1);
                        for (int queryFrame = 0;
                             queryFrame < 6 && !g_pickDone.load();
                             ++queryFrame) {
                            HdTaskSharedPtrVector tasks =
                                taskController.GetRenderingTasks();
                            engine.Execute(renderIndex, &tasks);
                            std::this_thread::sleep_for(
                                std::chrono::milliseconds(30));
                        }
                        if (!g_pickDone.load()) {
                            queryOk = false;
                            std::fprintf(stderr,
                                         "PROBE pick timeout\n");
                        } else {
                            std::string joined;
                            {
                                std::lock_guard<std::mutex> lock(g_pickMutex);
                                for (const std::string& path : g_pickPaths) {
                                    if (!joined.empty()) joined += ",";
                                    joined += path;
                                }
                                if (!g_pickPaths.empty()) {
                                    const char* hint =
                                        g_pickPaths.front().c_str();
                                    const char* arr[1] = {hint};
                                    highlightPaths(arr, 1);
                                }
                            }
                            std::printf("PROBE pick paths=%s count=%zu\n",
                                        joined.empty() ? "<none>" : joined.c_str(),
                                        g_pickPaths.size());
                            std::fflush(stdout);
                            if (joined != "/World/Cube") {
                                queryOk = false;
                            }
                        }

                        // Config writes after initialization and before a
                        // queue flush must not crash and must be accepted.
                        setConfig("rtx.autoExposure.enabled", "0");

                        if (!queryOk) {
                            std::fprintf(stderr, "PROBE queries FAILED\n");
                        } else {
                            std::printf("PROBE queries OK\n");
                            std::fflush(stdout);
                        }
                    }
                }
            }

            uint64_t nonBlack = 0;
            uint64_t sum = 0;
            for (size_t i = 0; i < size_t(width) * height; ++i) {
                if (topDown[i * 4] || topDown[i * 4 + 1] || topDown[i * 4 + 2]) {
                    ++nonBlack;
                }
                sum += topDown[i * 4] + topDown[i * 4 + 1] + topDown[i * 4 + 2];
            }
            std::printf("PROBE render cycle=%d frames=%d nonBlack=%llu mean=%.2f\n",
                        cycle, frames,
                        static_cast<unsigned long long>(nonBlack),
                        double(sum) / double(size_t(width) * height * 3));
            std::fflush(stdout);
            if (cycle == cycles - 1) {
                if (!writePng(outFile.c_str(), width, height, topDown.data())) {
                    std::fprintf(stderr, "failed to write %s\n", outFile.c_str());
                    return 1;
                }
                std::printf("PROBE captured=%s\n", outFile.c_str());
                std::fflush(stdout);
            }
            delete sceneDelegate;
            delete renderIndex;
        }
    }

    const bool clean = mark.IsClean();
    std::printf("PROBE errors_clean=%d\n", clean ? 1 : 0);
    if (!clean) {
        std::fprintf(stderr, "USD errors were emitted during the test\n");
    }
    return clean ? 0 : 1;
}
