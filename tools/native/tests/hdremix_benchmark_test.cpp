// Standalone benchmark for the native HdRemix runtime image transfer paths:
//   CPU readback (Vulkan -> host buffer -> GL upload)
//   GPU external memory (Vulkan VkImage fd -> GL memory object -> GPU flip blit)
//
// It creates an offscreen GLX context (same physical RTX device), builds a
// deterministic UsdPreviewSurface-like scene, and measures the runtime at the
// requested resolutions. The GL context is required for the GPU path; without
// it the runtime automatically falls back to CPU readback.
#include "hdremixRuntime.h"

#include <pxr/base/gf/rotation.h>

#include <GL/gl.h>
#include <GL/glx.h>
#include <X11/Xlib.h>

#include <dirent.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <sys/resource.h>
#include <unistd.h>
#include <malloc.h>

namespace hdremix_linux {
void hdremixPickingDispatch(const uint32_t*, uint32_t) {}
} // namespace hdremix_linux

using namespace hdremix_linux;

namespace {

struct GlContext {
    Display* display = nullptr;
    GLXContext context = nullptr;
    GLXPbuffer pbuffer = 0;

    bool create() {
        display = XOpenDisplay(nullptr);
        if (!display) return false;
        const int screen = DefaultScreen(display);
        static const int fbAttribs[] = {
            GLX_X_RENDERABLE, True,
            GLX_DRAWABLE_TYPE, GLX_PBUFFER_BIT,
            GLX_RENDER_TYPE, GLX_RGBA_BIT,
            GLX_RED_SIZE, 8,
            GLX_GREEN_SIZE, 8,
            GLX_BLUE_SIZE, 8,
            GLX_ALPHA_SIZE, 8,
            GLX_DEPTH_SIZE, 24,
            None
        };
        int count = 0;
        GLXFBConfig* configs = glXChooseFBConfig(display, screen, fbAttribs, &count);
        if (!configs || count <= 0) {
            if (configs) XFree(configs);
            return false;
        }
        GLXFBConfig config = configs[0];
        XFree(configs);
        const int pbAttribs[] = {
            GLX_PBUFFER_WIDTH, 16,
            GLX_PBUFFER_HEIGHT, 16,
            None
        };
        pbuffer = glXCreatePbuffer(display, config, pbAttribs);
        if (!pbuffer) return false;
        using CreateCtxFn = GLXContext (*)(Display*, GLXFBConfig, GLXContext,
                                           Bool, const int*);
        auto createCtx = reinterpret_cast<CreateCtxFn>(
            glXGetProcAddressARB(reinterpret_cast<const GLubyte*>(
                "glXCreateContextAttribsARB")));
        if (createCtx) {
            const int ctxAttribs[] = {
                GLX_CONTEXT_MAJOR_VERSION_ARB, 4,
                GLX_CONTEXT_MINOR_VERSION_ARB, 5,
                GLX_CONTEXT_PROFILE_MASK_ARB, GLX_CONTEXT_CORE_PROFILE_BIT_ARB,
                None
            };
            context = createCtx(display, config, nullptr, True, ctxAttribs);
        }
        if (!context) {
            context = glXCreateContext(display, nullptr, nullptr, True);
        }
        if (!context) return false;
        return glXMakeCurrent(display, pbuffer, context) == True;
    }

    ~GlContext() {
        if (display) {
            glXMakeCurrent(display, None, nullptr);
            if (context) glXDestroyContext(display, context);
            if (pbuffer) glXDestroyPbuffer(display, pbuffer);
            XCloseDisplay(display);
        }
    }
};

GfMatrix4d perspectiveMatrix(double fovYRadians, double aspect,
                             double nearPlane, double farPlane) {
    GfMatrix4d proj(1.0);
    const double t = std::tan(fovYRadians * 0.5);
    proj[0][0] = 1.0 / (aspect * t);
    proj[1][1] = 1.0 / t;
    proj[2][2] = -(farPlane + nearPlane) / (farPlane - nearPlane);
    proj[2][3] = -1.0;
    proj[3][2] = -2.0 * nearPlane * farPlane / (farPlane - nearPlane);
    proj[3][3] = 0.0;
    return proj;
}

void addQuad(std::vector<remixapi_HardcodedVertex>& vertices,
             std::vector<uint32_t>& indices,
             const GfVec3f& a, const GfVec3f& b,
             const GfVec3f& c, const GfVec3f& d,
             const GfVec3f& normal) {
    const uint32_t base = static_cast<uint32_t>(vertices.size());
    const GfVec3f pts[4] = {a, b, c, d};
    const GfVec2f uvs[4] = {GfVec2f(0, 0), GfVec2f(1, 0), GfVec2f(1, 1), GfVec2f(0, 1)};
    for (int i = 0; i < 4; ++i) {
        remixapi_HardcodedVertex v{};
        v.position[0] = pts[i][0];
        v.position[1] = pts[i][1];
        v.position[2] = pts[i][2];
        v.normal[0] = normal[0];
        v.normal[1] = normal[1];
        v.normal[2] = normal[2];
        v.texcoord[0] = uvs[i][0];
        v.texcoord[1] = uvs[i][1];
        v.color = 0xFFFFFFFFu;
        vertices.push_back(v);
    }
    indices.insert(indices.end(), {base, base + 1, base + 2,
                                   base, base + 2, base + 3});
}

std::shared_ptr<MeshData> makeGround() {
    auto mesh = std::make_shared<MeshData>();
    mesh->path = "/World/Ground";
    mesh->scenePath = mesh->path;
    mesh->revision = 1;
    mesh->pickingValue = 1;
    mesh->materialPath = "/World/Looks/Ground";
    mesh->materialRevision = 1;
    mesh->doubleSided = true;
    addQuad(mesh->vertices, mesh->indices,
            GfVec3f(-200, 0, 200), GfVec3f(200, 0, 200),
            GfVec3f(200, 0, -200), GfVec3f(-200, 0, -200),
            GfVec3f(0, 1, 0));
    mesh->transforms.push_back(GfMatrix4d(1.0));
    return mesh;
}

std::shared_ptr<MeshData> makeCube() {
    auto mesh = std::make_shared<MeshData>();
    mesh->path = "/World/Cube";
    mesh->scenePath = mesh->path;
    mesh->revision = 1;
    mesh->pickingValue = 2;
    mesh->materialPath = "/World/Looks/Blue";
    mesh->materialRevision = 1;
    mesh->doubleSided = true;
    const float s = 1.0f;
    // Six faces, y-up, centered on origin.
    addQuad(mesh->vertices, mesh->indices,
            {-s, -s, s}, {s, -s, s}, {s, s, s}, {-s, s, s}, {0, 0, 1});
    addQuad(mesh->vertices, mesh->indices,
            {s, -s, -s}, {-s, -s, -s}, {-s, s, -s}, {s, s, -s}, {0, 0, -1});
    addQuad(mesh->vertices, mesh->indices,
            {s, -s, s}, {s, -s, -s}, {s, s, -s}, {s, s, s}, {1, 0, 0});
    addQuad(mesh->vertices, mesh->indices,
            {-s, -s, -s}, {-s, -s, s}, {-s, s, s}, {-s, s, -s}, {-1, 0, 0});
    addQuad(mesh->vertices, mesh->indices,
            {-s, s, s}, {s, s, s}, {s, s, -s}, {-s, s, -s}, {0, 1, 0});
    addQuad(mesh->vertices, mesh->indices,
            {-s, -s, -s}, {s, -s, -s}, {s, -s, s}, {-s, -s, s}, {0, -1, 0});
    GfMatrix4d xf(1.0);
    xf.SetTranslate(GfVec3d(2.6, 1.0, 0.0));
    mesh->transforms.push_back(xf);
    return mesh;
}

std::shared_ptr<MeshData> makeSphere() {
    auto mesh = std::make_shared<MeshData>();
    mesh->path = "/World/Sphere";
    mesh->scenePath = mesh->path;
    mesh->revision = 1;
    mesh->pickingValue = 3;
    mesh->materialPath = "/World/Looks/Gold";
    mesh->materialRevision = 1;
    mesh->doubleSided = true;
    const int segments = 32;
    const int rings = 16;
    const float radius = 1.5f;
    for (int y = 0; y <= rings; ++y) {
        const float v = float(y) / float(rings);
        const float phi = v * float(M_PI);
        for (int x = 0; x <= segments; ++x) {
            const float u = float(x) / float(segments);
            const float theta = u * 2.0f * float(M_PI);
            const float nx = std::sin(phi) * std::cos(theta);
            const float ny = std::cos(phi);
            const float nz = std::sin(phi) * std::sin(theta);
            remixapi_HardcodedVertex vert{};
            vert.position[0] = nx * radius;
            vert.position[1] = ny * radius;
            vert.position[2] = nz * radius;
            vert.normal[0] = nx;
            vert.normal[1] = ny;
            vert.normal[2] = nz;
            vert.texcoord[0] = u;
            vert.texcoord[1] = v;
            vert.color = 0xFFFFFFFFu;
            mesh->vertices.push_back(vert);
        }
    }
    for (int y = 0; y < rings; ++y) {
        for (int x = 0; x < segments; ++x) {
            const uint32_t a = uint32_t(y * (segments + 1) + x);
            const uint32_t b = a + 1;
            const uint32_t c = a + (segments + 1);
            const uint32_t d = c + 1;
            mesh->indices.insert(mesh->indices.end(), {a, c, b, b, c, d});
        }
    }
    GfMatrix4d xf(1.0);
    xf.SetTranslate(GfVec3d(-2.8, 1.5, 0.0));
    mesh->transforms.push_back(xf);
    return mesh;
}

std::shared_ptr<MaterialData> makeMaterial(const std::string& path,
                                           const GfVec3f& color,
                                           float roughness, float metallic) {
    auto mat = std::make_shared<MaterialData>();
    mat->path = path;
    mat->scenePath = path;
    mat->revision = 1;
    mat->diffuseColor = color;
    mat->roughness = roughness;
    mat->metallic = metallic;
    mat->opacity = 1.0f;
    return mat;
}

std::shared_ptr<SceneSnapshot> makeScene() {
    auto scene = std::make_shared<SceneSnapshot>();
    scene->version = 1;
    scene->materials["/World/Looks/Ground"] =
        makeMaterial("/World/Looks/Ground", GfVec3f(0.35f, 0.35f, 0.38f), 0.6f, 0.0f);
    scene->materials["/World/Looks/Blue"] =
        makeMaterial("/World/Looks/Blue", GfVec3f(0.1f, 0.45f, 0.9f), 0.4f, 0.0f);
    scene->materials["/World/Looks/Gold"] =
        makeMaterial("/World/Looks/Gold", GfVec3f(0.9f, 0.75f, 0.4f), 0.15f, 1.0f);
    scene->meshes["/World/Ground"] = makeGround();
    scene->meshes["/World/Cube"] = makeCube();
    scene->meshes["/World/Sphere"] = makeSphere();

    auto dome = std::make_shared<LightData>();
    dome->path = "/World/Dome";
    dome->scenePath = dome->path;
    dome->revision = 1;
    dome->type = TfToken("domeLight");
    dome->isDome = true;
    dome->intensity = 8.0f;
    dome->color = GfVec3f(0.85f, 0.9f, 1.0f);
    dome->transform = GfMatrix4d(1.0);
    scene->lights[dome->path] = dome;

    auto sun = std::make_shared<LightData>();
    sun->path = "/World/Sun";
    sun->scenePath = sun->path;
    sun->revision = 1;
    sun->type = TfToken("distantLight");
    sun->isDome = false;
    sun->intensity = 4.0f;
    sun->angle = 0.53f * float(M_PI / 180.0);
    sun->color = GfVec3f(1.0f, 0.95f, 0.85f);
    GfMatrix4d sunXf(1.0);
    sunXf.SetRotate(GfRotation(GfVec3d(1, 0, 0), -55.0) *
                    GfRotation(GfVec3d(0, 1, 0), -30.0));
    sun->transform = sunXf;
    scene->lights[sun->path] = sun;

    auto fill = std::make_shared<LightData>();
    fill->path = "/World/Fill";
    fill->scenePath = fill->path;
    fill->revision = 1;
    fill->type = TfToken("sphereLight");
    fill->isDome = false;
    fill->intensity = 1500.0f;
    fill->radius = 0.6f;
    fill->color = GfVec3f(1.0f, 0.85f, 0.7f);
    GfMatrix4d fillXf(1.0);
    fillXf.SetTranslate(GfVec3d(4.0, 5.0, 4.0));
    fill->transform = fillXf;
    scene->lights[fill->path] = fill;
    return scene;
}

CameraState makeCamera(int width, int height) {
    CameraState cam{};
    cam.width = width;
    cam.height = height;
    GfMatrix4d view;
    view.SetLookAt(GfVec3d(0.0, 2.5, 6.0), GfVec3d(0.0, 0.8, 0.0),
                   GfVec3d(0.0, 1.0, 0.0));
    GfMatrix4d projection = perspectiveMatrix(45.0 * M_PI / 180.0,
                                              double(width) / double(height),
                                              0.1, 1000.0);
    // Remix expects D3D depth range [0,1]; OpenUSD Gf projects to [-1,1].
    for (int row = 0; row < 4; ++row) {
        projection[row][2] = 0.5 * (projection[row][2] + projection[row][3]);
    }
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            cam.view[r][c] = static_cast<float>(view[r][c]);
            cam.projection[r][c] = static_cast<float>(projection[r][c]);
        }
    }
    return cam;
}

long readRssKb() {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            std::istringstream in(line.substr(6));
            long kb = 0;
            in >> kb;
            return kb;
        }
    }
    return 0;
}

void printOpenFds(const char* tag) {
    std::printf("FDS %s:", tag);
    if (DIR* dir = opendir("/proc/self/fd")) {
        while (dirent* entry = readdir(dir)) {
            if (entry->d_name[0] == '.') continue;
            char path[512] = {};
            char link[64] = {};
            std::snprintf(link, sizeof(link), "/proc/self/fd/%s", entry->d_name);
            const ssize_t len = readlink(link, path, sizeof(path) - 1);
            if (len > 0) path[len] = 0;
            std::printf(" %s=%s", entry->d_name, path);
        }
        closedir(dir);
    }
    std::printf("\n");
}

long countOpenFds() {
    long count = 0;
    if (DIR* dir = opendir("/proc/self/fd")) {
        while (dirent* entry = readdir(dir)) {
            if (entry->d_name[0] != '.') ++count;
        }
        closedir(dir);
    }
    return count;
}

double processCpuMs() {
    timespec ts{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return double(ts.tv_sec) * 1000.0 + double(ts.tv_nsec) / 1e6;
}

struct GpuSample {
    double utilSum = 0.0;
    long utilCount = 0;
    long vramMaxMb = 0;
};

bool queryNvidiaSmi(double& util, long& vramMb) {
    FILE* pipe = popen(
        "nvidia-smi --query-gpu=utilization.gpu,memory.used "
        "--format=csv,noheader,nounits 2>/dev/null | head -1", "r");
    if (!pipe) return false;
    char line[256] = {};
    const bool ok = fgets(line, sizeof(line), pipe) != nullptr;
    pclose(pipe);
    if (!ok) return false;
    int u = 0;
    long m = 0;
    if (sscanf(line, "%d , %ld", &u, &m) == 2 ||
        sscanf(line, "%d, %ld", &u, &m) == 2) {
        util = double(u);
        vramMb = m;
        return true;
    }
    return false;
}

double percentile(std::vector<double> values, double p) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const size_t idx = std::min(values.size() - 1,
                                size_t(std::ceil(p * values.size())) - 1);
    return values[idx];
}

} // namespace

int main(int argc, char** argv) {
    int width = 1920;
    int height = 1080;
    int warmupFrames = 10;
    int frames = 60;
    std::string mode = "auto";
    std::string label;
    bool sampleGpu = false;
    bool dumpRaw = false;
    std::string dumpPath;
    int lifecycleCycles = 0;
    bool lifecycleTrace = false;
    bool lifecycleInitOnly = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&]() -> const char* {
            return i + 1 < argc ? argv[++i] : "";
        };
        if (arg == "--width") width = std::atoi(next());
        else if (arg == "--height") height = std::atoi(next());
        else if (arg == "--warmup") warmupFrames = std::atoi(next());
        else if (arg == "--frames") frames = std::atoi(next());
        else if (arg == "--mode") mode = next();
        else if (arg == "--label") label = next();
        else if (arg == "--sample-gpu") sampleGpu = true;
        else if (arg == "--dump-raw") { dumpRaw = true; dumpPath = next(); }
        else if (arg == "--lifecycle-cycles") lifecycleCycles = std::atoi(next());
        else if (arg == "--lifecycle-trace") lifecycleTrace = true;
        else if (arg == "--lifecycle-init-only") lifecycleInitOnly = true;
        else if (arg == "--help") {
            std::printf("usage: %s [--width W] [--height H] [--warmup N] "
                        "[--frames N] [--mode auto|cpu|gpu] [--label TEXT] "
                        "[--sample-gpu] [--dump-raw FILE] "
                        "[--lifecycle-cycles N] [--lifecycle-trace]\n", argv[0]);
            return 0;
        }
    }

    if (mode != "auto") {
        setenv("RTX_HDREMIX_IMAGE_TRANSFER", mode.c_str(), 1);
    }

    GlContext gl;
    if (!gl.create()) {
        std::fprintf(stderr, "BENCH ERROR: failed to create offscreen GLX context\n");
        return 2;
    }
    const char* glRenderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* glVersion = reinterpret_cast<const char*>(glGetString(GL_VERSION));

    auto scene = makeScene();

    if (lifecycleCycles > 0) {
        if (std::getenv("BENCH_PRINT_FDS")) printOpenFds("before");
        const long fdStart = countOpenFds();
        const long rssStart = readRssKb();
        int failures = 0;
        for (int cycle = 0; cycle < lifecycleCycles; ++cycle) {
            Runtime lifecycleRuntime;
            std::string initError;
            if (!lifecycleRuntime.initialize(&initError)) {
                std::fprintf(stderr, "LIFECYCLE cycle=%d init failed: %s\n",
                             cycle, initError.c_str());
                return 6;
            }
            if (!lifecycleInitOnly) {
                CameraState small = makeCamera(640, 360);
                std::vector<uint8_t> framePixels;
                std::string frameError;
                for (int i = 0; i < 2; ++i) {
                    if (!lifecycleRuntime.renderFrame(*scene, small, framePixels, &frameError)) {
                        std::fprintf(stderr, "LIFECYCLE cycle=%d small render failed: %s\n",
                                     cycle, frameError.c_str());
                        return 7;
                    }
                    glFinish();
                }
                CameraState large = makeCamera(800, 450);
                for (int i = 0; i < 2; ++i) {
                    if (!lifecycleRuntime.renderFrame(*scene, large, framePixels, &frameError)) {
                        std::fprintf(stderr, "LIFECYCLE cycle=%d resized render failed: %s\n",
                                     cycle, frameError.c_str());
                        return 8;
                    }
                    glFinish();
                }
                if ((mode == "gpu") != lifecycleRuntime.gpuTextureActive()) {
                    ++failures;
                }
            }
            lifecycleRuntime.shutdown();
            if (glGetError() != GL_NO_ERROR) ++failures;
            if (std::getenv("BENCH_MALLOC_TRIM")) malloc_trim(0);
            if (lifecycleTrace) {
                std::printf("LIFECYCLE_TRACE cycle=%d rss_kb=%ld fd=%ld\n",
                            cycle, readRssKb(), countOpenFds());
            }
        }
        if (std::getenv("BENCH_MALLOC_TRIM")) malloc_trim(0);
        const long fdEnd = countOpenFds();
        if (std::getenv("BENCH_PRINT_FDS")) printOpenFds("after");
        const long rssEnd = readRssKb();
        std::printf(
            "LIFECYCLE cycles=%d failures=%d fd_start=%ld fd_end=%ld "
            "rss_start_kb=%ld rss_end_kb=%ld\n",
            lifecycleCycles, failures, fdStart, fdEnd, rssStart, rssEnd);
        return failures == 0 ? 0 : 9;
    }

    Runtime runtime;
    std::string initError;
    if (!runtime.initialize(&initError)) {
        std::fprintf(stderr, "BENCH ERROR: runtime init failed: %s\n", initError.c_str());
        return 3;
    }

    CameraState camera = makeCamera(width, height);
    std::vector<uint8_t> pixels;

    // CPU-mode presentation analogue: HgiGL uploads the readback buffer into
    // a GL texture. This isolates the transfer cost in the CPU path.
    GLuint uploadTexture = 0;
    glGenTextures(1, &uploadTexture);
    glBindTexture(GL_TEXTURE_2D, uploadTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
    glFinish();

    auto renderOne = [&](std::string* error) -> bool {
        const bool ok = runtime.renderFrame(*scene, camera, pixels, error);
        if (!ok) return false;
        if (!runtime.gpuTextureActive()) {
            glBindTexture(GL_TEXTURE_2D, uploadTexture);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                            GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        return true;
    };

    std::string error;
    for (int i = 0; i < warmupFrames; ++i) {
        if (!renderOne(&error)) {
            std::fprintf(stderr, "BENCH ERROR: warmup failed: %s\n", error.c_str());
            return 4;
        }
        glFinish();
    }

    GpuSample gpuSample;
    std::atomic<bool> stopSampler{false};
    std::thread sampler;
    if (sampleGpu) {
        sampler = std::thread([&]() {
            while (!stopSampler.load()) {
                double util = 0.0;
                long vram = 0;
                if (queryNvidiaSmi(util, vram)) {
                    gpuSample.utilSum += util;
                    gpuSample.utilCount++;
                    gpuSample.vramMaxMb = std::max(gpuSample.vramMaxMb, vram);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        });
    }

    std::vector<double> frameTimes;
    frameTimes.reserve(size_t(frames));
    double sumRenderMs = 0.0;
    double sumTargetMs = 0.0;
    double sumSyncWaitMs = 0.0;
    double sumTransferMs = 0.0;
    double sumFinishMs = 0.0;
    double sumEnqueueMs = 0.0;
    double sumCpuMs = 0.0;
    bool gpuPath = false;
    const double cpuStart = processCpuMs();
    const auto wallStart = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i) {
        const auto start = std::chrono::steady_clock::now();
        if (!renderOne(&error)) {
            std::fprintf(stderr, "BENCH ERROR: frame %d failed: %s\n", i, error.c_str());
            return 5;
        }
        const auto afterRender = std::chrono::steady_clock::now();
        glFinish();
        const auto finish = std::chrono::steady_clock::now();
        const double totalMs = std::chrono::duration<double, std::milli>(finish - start).count();
        frameTimes.push_back(totalMs);
        const Runtime::FrameTimings timings = runtime.lastFrameTimings();
        gpuPath = timings.gpuInterop;
        sumRenderMs += timings.renderMs;
        sumTargetMs += timings.targetMs;
        sumSyncWaitMs += timings.syncWaitMs;
        sumTransferMs += timings.transferMs;
        sumFinishMs += std::chrono::duration<double, std::milli>(finish - afterRender).count();
        sumEnqueueMs += std::chrono::duration<double, std::milli>(afterRender - start).count();
        sumCpuMs += processCpuMs();
    }
    const double cpuDelta = processCpuMs() - cpuStart;
    const auto wallEnd = std::chrono::steady_clock::now();
    const double wallMs = std::chrono::duration<double, std::milli>(wallEnd - wallStart).count();
    stopSampler.store(true);
    if (sampler.joinable()) sampler.join();
    const double avgFrame = wallMs / std::max(frames, 1);
    const double fps = frames > 0 && wallMs > 0.0 ? 1000.0 * frames / wallMs : 0.0;
    const double cpuPct = wallMs > 0.0 ? (cpuDelta / wallMs) * 100.0 : 0.0;
    const long rssKb = readRssKb();

    if (dumpRaw) {
        std::vector<uint8_t> rgba;
        if (runtime.gpuTextureActive()) {
            const bool dumpSource = std::getenv("BENCH_DUMP_SOURCE") != nullptr;
            glBindTexture(GL_TEXTURE_2D, dumpSource ? runtime.gpuSourceTextureId()
                                                     : runtime.gpuTextureId());
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            rgba.resize(size_t(width) * height * 4);
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
            glBindTexture(GL_TEXTURE_2D, 0);
            glFinish();
        } else {
            rgba = pixels;
        }
        std::ofstream out(dumpPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(rgba.data()),
                  static_cast<std::streamsize>(rgba.size()));
    }

    std::printf(
        "BENCH label=%s mode=%s path=%s width=%d height=%d frames=%d "
        "gl='%s' version='%s' target_ms=%.4f render_ms=%.4f sync_wait_ms=%.4f "
        "transfer_ms=%.4f enqueue_ms=%.4f finish_ms=%.4f frame_ms=%.4f "
        "frame_p50_ms=%.4f frame_p95_ms=%.4f fps=%.2f cpu_pct=%.1f rss_kb=%ld",
        label.empty() ? mode.c_str() : label.c_str(), mode.c_str(),
        gpuPath ? "gpu" : "cpu", width, height, frames,
        glRenderer ? glRenderer : "?", glVersion ? glVersion : "?",
        sumTargetMs / std::max(frames, 1),
        sumRenderMs / std::max(frames, 1),
        sumSyncWaitMs / std::max(frames, 1),
        sumTransferMs / std::max(frames, 1),
        sumEnqueueMs / std::max(frames, 1),
        sumFinishMs / std::max(frames, 1),
        avgFrame, percentile(frameTimes, 0.50), percentile(frameTimes, 0.95),
        fps, cpuPct, rssKb);
    std::printf(" fd_count=%ld", countOpenFds());
    if (sampleGpu && gpuSample.utilCount > 0) {
        std::printf(" gpu_util_pct=%.1f vram_mb=%ld",
                    gpuSample.utilSum / double(gpuSample.utilCount),
                    gpuSample.vramMaxMb);
    }
    std::printf("\n");

    glDeleteTextures(1, &uploadTexture);
    runtime.shutdown();
    return 0;
}
