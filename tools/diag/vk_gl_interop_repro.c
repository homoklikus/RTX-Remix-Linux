// Minimal reproducer for host memory growth in Vulkan/OpenGL interop (stage 8, Toolkit memory).
// No Kit, no Remix: plain Vulkan + EGL/OpenGL on the NVIDIA driver.
//
// Modes (argv[1]):
//   submit  per iteration: reset a command pool, record an empty command buffer, submit, wait
//   export  per iteration: allocate 8 MiB exportable device memory, vkGetMemoryFdKHR, close fd, free
//   import  per iteration: vkGetMemoryFdKHR of one long-lived exportable allocation, import it into
//           OpenGL (glImportMemoryFdEXT, GL owns the fd), create a texture on it, delete both
//   import-keep-texture  like import, but texture and memory object are created once and the
//           import path is not used per iteration (control for "import")
// argv[2]: iterations per second (default 100); argv[3]: seconds (default 180).
// Prints every 10 s: RSS and glibc heap in use (mallinfo2), and the iteration count.
// A growth proportional to the iterations that stays after the objects are destroyed is memory the
// driver keeps; this program frees everything it creates.
// Build: gcc -O2 -o vk_gl_interop_repro vk_gl_interop_repro.c -lvulkan -lEGL -lOpenGL
#define GL_GLEXT_PROTOTYPES 0
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#define CHECK(x)                                                        \
  do {                                                                  \
    VkResult r_ = (x);                                                  \
    if (r_ != VK_SUCCESS) {                                             \
      fprintf(stderr, "%s failed: %d (line %d)\n", #x, r_, __LINE__);   \
      exit(2);                                                          \
    }                                                                   \
  } while (0)

static VkInstance inst;
static VkPhysicalDevice pd;
static VkDevice dev;
static VkQueue queue;
static uint32_t qfam;
static PFN_vkGetMemoryFdKHR pGetMemoryFd;

static PFNGLCREATEMEMORYOBJECTSEXTPROC pCreateMemoryObjects;
static PFNGLDELETEMEMORYOBJECTSEXTPROC pDeleteMemoryObjects;
static PFNGLIMPORTMEMORYFDEXTPROC pImportMemoryFd;
static PFNGLTEXTURESTORAGEMEM2DEXTPROC pTextureStorageMem2D;
static PFNGLCREATETEXTURESPROC pCreateTextures;

static double now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static long rss_kb(void) {
  FILE* f = fopen("/proc/self/status", "r");
  char line[256];
  long v = -1;
  while (f && fgets(line, sizeof line, f))
    if (!strncmp(line, "VmRSS:", 6)) v = atol(line + 6);
  if (f) fclose(f);
  return v;
}

static void vk_init(void) {
  VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "interop-repro", 1, NULL, 0, VK_API_VERSION_1_2};
  VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL};
  CHECK(vkCreateInstance(&ici, NULL, &inst));
  uint32_t n = 1;
  vkEnumeratePhysicalDevices(inst, &n, &pd);
  uint32_t nq = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, NULL);
  VkQueueFamilyProperties qp[16];
  if (nq > 16) nq = 16;
  vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
  for (qfam = 0; qfam < nq; qfam++)
    if (qp[qfam].queueFlags & VK_QUEUE_GRAPHICS_BIT) break;
  float prio = 1.0f;
  VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, qfam, 1, &prio};
  const char* exts[] = {VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME};
  VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qci, 0, NULL, 1, exts, NULL};
  CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
  vkGetDeviceQueue(dev, qfam, 0, &queue);
  pGetMemoryFd = (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(dev, "vkGetMemoryFdKHR");
}

static VkDeviceMemory alloc_exportable(VkDeviceSize size) {
  VkPhysicalDeviceMemoryProperties mp;
  vkGetPhysicalDeviceMemoryProperties(pd, &mp);
  uint32_t type = 0;
  for (; type < mp.memoryTypeCount; type++)
    if (mp.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) break;
  VkExportMemoryAllocateInfo ex = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, NULL,
                                   VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
  VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ex, size, type};
  VkDeviceMemory m;
  CHECK(vkAllocateMemory(dev, &ai, NULL, &m));
  return m;
}

static int get_fd(VkDeviceMemory m) {
  VkMemoryGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, m, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
  int fd = -1;
  CHECK(pGetMemoryFd(dev, &gi, &fd));
  return fd;
}

static void gl_init(void) {
  PFNEGLQUERYDEVICESEXTPROC qd = (PFNEGLQUERYDEVICESEXTPROC)eglGetProcAddress("eglQueryDevicesEXT");
  PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
  EGLDeviceEXT devs[8];
  EGLint nd = 0;
  if (!qd || !gpd || !qd(8, devs, &nd) || nd < 1) {
    fprintf(stderr, "no EGL device\n");
    exit(2);
  }
  EGLDisplay d = gpd(EGL_PLATFORM_DEVICE_EXT, devs[0], NULL);
  if (!eglInitialize(d, NULL, NULL)) exit(2);
  eglBindAPI(EGL_OPENGL_API);
  EGLint cfga[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
  EGLConfig cfg;
  EGLint nc;
  eglChooseConfig(d, cfga, &cfg, 1, &nc);
  EGLint ctxa[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5, EGL_NONE};
  EGLContext c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, ctxa);
  if (c == EGL_NO_CONTEXT || !eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c)) {
    fprintf(stderr, "no GL context\n");
    exit(2);
  }
  pCreateMemoryObjects = (PFNGLCREATEMEMORYOBJECTSEXTPROC)eglGetProcAddress("glCreateMemoryObjectsEXT");
  pDeleteMemoryObjects = (PFNGLDELETEMEMORYOBJECTSEXTPROC)eglGetProcAddress("glDeleteMemoryObjectsEXT");
  pImportMemoryFd = (PFNGLIMPORTMEMORYFDEXTPROC)eglGetProcAddress("glImportMemoryFdEXT");
  pTextureStorageMem2D = (PFNGLTEXTURESTORAGEMEM2DEXTPROC)eglGetProcAddress("glTextureStorageMem2DEXT");
  pCreateTextures = (PFNGLCREATETEXTURESPROC)eglGetProcAddress("glCreateTextures");
  if (!pCreateMemoryObjects || !pImportMemoryFd || !pTextureStorageMem2D || !pCreateTextures) {
    fprintf(stderr, "GL_EXT_memory_object_fd missing\n");
    exit(2);
  }
  printf("GL %s\n", (const char*)glGetString(GL_RENDERER));
}

int main(int argc, char** argv) {
  const char* mode = argc > 1 ? argv[1] : "import";
  double rate = argc > 2 ? atof(argv[2]) : 100.0;
  double secs = argc > 3 ? atof(argv[3]) : 180.0;
  vk_init();
  const VkDeviceSize size = 8u << 20;  // 1024 x 2048 RGBA8
  VkDeviceMemory shared = VK_NULL_HANDLE;
  VkCommandPool pool = VK_NULL_HANDLE;
  VkCommandBuffer cb = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  GLuint keep_tex = 0, keep_mem = 0;
  if (!strncmp(mode, "import", 6)) {
    gl_init();
    shared = alloc_exportable(size);
    if (!strcmp(mode, "import-keep-texture")) {
      pCreateMemoryObjects(1, &keep_mem);
      pImportMemoryFd(keep_mem, size, GL_HANDLE_TYPE_OPAQUE_FD_EXT, get_fd(shared));
      pCreateTextures(GL_TEXTURE_2D, 1, &keep_tex);
      pTextureStorageMem2D(keep_tex, 1, GL_RGBA8, 1024, 2048, keep_mem, 0);
    }
  }
  if (!strcmp(mode, "submit")) {
    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, 0, qfam};
    CHECK(vkCreateCommandPool(dev, &pci, NULL, &pool));
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    CHECK(vkAllocateCommandBuffers(dev, &cai, &cb));
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, 0};
    CHECK(vkCreateFence(dev, &fci, NULL, &fence));
  }
  printf("mode %s rate %.0f/s seconds %.0f\n", mode, rate, secs);
  double t0 = now(), next_report = t0;
  long it = 0;
  while (now() - t0 < secs) {
    if (!strcmp(mode, "submit")) {
      CHECK(vkResetCommandPool(dev, pool, 0));
      VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
      CHECK(vkBeginCommandBuffer(cb, &bi));
      CHECK(vkEndCommandBuffer(cb));
      VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb, 0, NULL};
      CHECK(vkQueueSubmit(queue, 1, &si, fence));
      CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, ~0ull));
      CHECK(vkResetFences(dev, 1, &fence));
    } else if (!strcmp(mode, "export")) {
      VkDeviceMemory m = alloc_exportable(size);
      close(get_fd(m));
      vkFreeMemory(dev, m, NULL);
    } else if (!strcmp(mode, "import")) {
      GLuint mem = 0, tex = 0;
      pCreateMemoryObjects(1, &mem);
      pImportMemoryFd(mem, size, GL_HANDLE_TYPE_OPAQUE_FD_EXT, get_fd(shared));
      pCreateTextures(GL_TEXTURE_2D, 1, &tex);
      pTextureStorageMem2D(tex, 1, GL_RGBA8, 1024, 2048, mem, 0);
      glDeleteTextures(1, &tex);
      pDeleteMemoryObjects(1, &mem);
      glFinish();
    } else if (!strcmp(mode, "import-keep-texture")) {
      glBindTexture(GL_TEXTURE_2D, keep_tex);
      glFinish();
    }
    it++;
    double t = now();
    if (t >= next_report) {
      struct mallinfo2 mi = mallinfo2();
      printf("REPRO t=%.0f it=%ld rss_kb=%ld heap_kb=%zu gl_error=0x%x\n", t - t0, it, rss_kb(),
             (mi.uordblks + mi.hblkhd) / 1024, strncmp(mode, "import", 6) ? 0 : glGetError());
      fflush(stdout);
      next_report += 10.0;
    }
    double target = t0 + it / rate;
    if (target > t) usleep((useconds_t)((target - t) * 1e6));
  }
  struct mallinfo2 mi = mallinfo2();
  printf("REPRO END it=%ld rss_kb=%ld heap_kb=%zu\n", it, rss_kb(), (mi.uordblks + mi.hblkhd) / 1024);
  if (fence) vkDestroyFence(dev, fence, NULL);
  if (pool) vkDestroyCommandPool(dev, pool, NULL);
  if (shared) vkFreeMemory(dev, shared, NULL);
  vkDestroyDevice(dev, NULL);
  mi = mallinfo2();
  printf("REPRO AFTER vkDestroyDevice rss_kb=%ld heap_kb=%zu\n", rss_kb(), (mi.uordblks + mi.hblkhd) / 1024);
  vkDestroyInstance(inst, NULL);
  mi = mallinfo2();
  printf("REPRO AFTER vkDestroyInstance rss_kb=%ld heap_kb=%zu\n", rss_kb(), (mi.uordblks + mi.hblkhd) / 1024);
  return 0;
}
