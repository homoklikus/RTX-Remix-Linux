// VK_LAYER_RTXREMIX_object_count: diagnostic Vulkan layer (stage 8, memory investigation).
// Counts creations and destructions of Vulkan objects (and a few per-frame calls) per process and
// writes the totals every VK_COUNT_PERIOD_S seconds (default 30) to $VK_COUNT_OUT (default stderr).
// A count of live objects that grows with time shows objects the application does not destroy;
// flat counts with growing driver memory point at memory the driver keeps itself.
// Build: gcc -O2 -shared -fPIC -o libVkLayer_rtxremix_object_count.so vk_object_count_layer.c -lpthread
// Use:   see build.sh (explicit manifest for plain apps, implicit one for Kit)
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define EXPORT __attribute__((visibility("default")))

enum {
#define C(n) K_##n,
#include "vk_object_count_list.h"
#undef C
  K_COUNT
};
static const char* k_names[] = {
#define C(n) #n,
#include "vk_object_count_list.h"
#undef C
};
static _Atomic long long g_count[K_COUNT];
#define INC(k) atomic_fetch_add_explicit(&g_count[K_##k], 1, memory_order_relaxed)
#define ADD(k, n) atomic_fetch_add_explicit(&g_count[K_##k], (n), memory_order_relaxed)

// ---- dispatch -------------------------------------------------------------------------------
#define MAXD 32
typedef struct {
  void* key;
  PFN_vkGetInstanceProcAddr gipa;
  PFN_vkDestroyInstance destroy;
} InstEntry;
typedef struct {
  void* key;
  PFN_vkGetDeviceProcAddr gdpa;
#define F(n) PFN_vk##n n;
#include "vk_object_count_funcs.h"
#undef F
} DevEntry;
static InstEntry g_inst[MAXD];
static DevEntry g_dev[MAXD];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static void* key_of(const void* h) { return *(void* const*)h; }

static InstEntry* inst_of(const void* h) {
  void* k = key_of(h);
  for (int i = 0; i < MAXD; i++) if (g_inst[i].key == k) return &g_inst[i];
  return NULL;
}
static DevEntry* dev_of(const void* h) {
  void* k = key_of(h);
  for (int i = 0; i < MAXD; i++) if (g_dev[i].key == k) return &g_dev[i];
  return NULL;
}

// ---- reporter -------------------------------------------------------------------------------
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static void report(FILE* f) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  fprintf(f, "VKCOUNT t=%ld pid=%d", (long)ts.tv_sec, (int)getpid());
  for (int i = 0; i < K_COUNT; i++) {
    long long v = atomic_load(&g_count[i]);
    if (v) fprintf(f, " %s=%lld", k_names[i], v);
  }
  fprintf(f, "\n");
  fflush(f);
}
static void* reporter(void* arg) {
  (void)arg;
  const char* p = getenv("VK_COUNT_PERIOD_S");
  int period = p ? atoi(p) : 30;
  if (period < 1) period = 30;
  const char* out = getenv("VK_COUNT_OUT");
  FILE* f = out ? fopen(out, "a") : stderr;
  if (!f) f = stderr;
  for (;;) {
    sleep(period);
    report(f);
  }
  return NULL;
}
static void report_now(void) {
  const char* out = getenv("VK_COUNT_OUT");
  FILE* f = out ? fopen(out, "a") : stderr;
  if (!f) return;
  report(f);
  if (f != stderr) fclose(f);
}

static void start_reporter(void) {
  pthread_t t;
  pthread_create(&t, NULL, reporter, NULL);
  pthread_detach(t);
}

// ---- instance -------------------------------------------------------------------------------
static VKAPI_ATTR VkResult VKAPI_CALL cl_CreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* a,
                                                        VkInstance* out) {
  VkLayerInstanceCreateInfo* link = (VkLayerInstanceCreateInfo*)ci->pNext;
  while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO))
    link = (VkLayerInstanceCreateInfo*)link->pNext;
  if (!link) return VK_ERROR_INITIALIZATION_FAILED;
  PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
  link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  PFN_vkCreateInstance create = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
  VkResult r = create(ci, a, out);
  if (r != VK_SUCCESS) return r;
  pthread_once(&g_once, start_reporter);
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < MAXD; i++)
    if (!g_inst[i].key) {
      g_inst[i].key = key_of(*out);
      g_inst[i].gipa = gipa;
      g_inst[i].destroy = (PFN_vkDestroyInstance)gipa(*out, "vkDestroyInstance");
      break;
    }
  pthread_mutex_unlock(&g_lock);
  INC(Instance);
  return r;
}
static VKAPI_ATTR void VKAPI_CALL cl_DestroyInstance(VkInstance inst, const VkAllocationCallbacks* a) {
  InstEntry* e = inst_of(inst);
  if (!e) return;
  PFN_vkDestroyInstance d = e->destroy;
  pthread_mutex_lock(&g_lock);
  e->key = NULL;
  pthread_mutex_unlock(&g_lock);
  INC(DestroyInstance);
  d(inst, a);
  report_now();  // final counts at instance destruction (clean-shutdown checks)
}

static VKAPI_ATTR VkResult VKAPI_CALL cl_CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo* ci,
                                                      const VkAllocationCallbacks* a, VkDevice* out) {
  VkLayerDeviceCreateInfo* link = (VkLayerDeviceCreateInfo*)ci->pNext;
  while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO))
    link = (VkLayerDeviceCreateInfo*)link->pNext;
  if (!link) return VK_ERROR_INITIALIZATION_FAILED;
  PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
  PFN_vkGetDeviceProcAddr gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
  link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  PFN_vkCreateDevice create = (PFN_vkCreateDevice)gipa(VK_NULL_HANDLE, "vkCreateDevice");
  VkResult r = create(pd, ci, a, out);
  if (r != VK_SUCCESS) return r;
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < MAXD; i++)
    if (!g_dev[i].key) {
      DevEntry* e = &g_dev[i];
      memset(e, 0, sizeof(*e));
      e->key = key_of(*out);
      e->gdpa = gdpa;
#define F(n) e->n = (PFN_vk##n)gdpa(*out, "vk" #n);
#include "vk_object_count_funcs.h"
#undef F
      break;
    }
  pthread_mutex_unlock(&g_lock);
  INC(Device);
  return r;
}

// ---- counted device functions ---------------------------------------------------------------
#define D(dev) DevEntry* e = dev_of(dev)
#define PAIR(Obj, CreateT, Info)                                                                           \
  static VKAPI_ATTR VkResult VKAPI_CALL cl_Create##Obj(VkDevice d, const Info* ci, const VkAllocationCallbacks* a, \
                                                       Vk##Obj* out) {                                     \
    D(d);                                                                                                  \
    VkResult r = e->Create##Obj(d, ci, a, out);                                                            \
    if (r == VK_SUCCESS) INC(Obj);                                                                         \
    return r;                                                                                              \
  }                                                                                                        \
  static VKAPI_ATTR void VKAPI_CALL cl_Destroy##Obj(VkDevice d, Vk##Obj o, const VkAllocationCallbacks* a) { \
    D(d);                                                                                                  \
    if (o != VK_NULL_HANDLE) INC(Destroy##Obj);                                                            \
    e->Destroy##Obj(d, o, a);                                                                              \
  }
PAIR(Buffer, , VkBufferCreateInfo)
PAIR(BufferView, , VkBufferViewCreateInfo)
PAIR(Image, , VkImageCreateInfo)
PAIR(ImageView, , VkImageViewCreateInfo)
PAIR(Sampler, , VkSamplerCreateInfo)
PAIR(Fence, , VkFenceCreateInfo)
PAIR(Semaphore, , VkSemaphoreCreateInfo)
PAIR(Event, , VkEventCreateInfo)
PAIR(QueryPool, , VkQueryPoolCreateInfo)
PAIR(Framebuffer, , VkFramebufferCreateInfo)
PAIR(RenderPass, , VkRenderPassCreateInfo)
PAIR(ShaderModule, , VkShaderModuleCreateInfo)
PAIR(PipelineLayout, , VkPipelineLayoutCreateInfo)
PAIR(DescriptorSetLayout, , VkDescriptorSetLayoutCreateInfo)
PAIR(DescriptorPool, , VkDescriptorPoolCreateInfo)
PAIR(CommandPool, , VkCommandPoolCreateInfo)
PAIR(PipelineCache, , VkPipelineCacheCreateInfo)

static VKAPI_ATTR VkResult VKAPI_CALL cl_CreateRenderPass2(VkDevice d, const VkRenderPassCreateInfo2* ci,
                                                           const VkAllocationCallbacks* a, VkRenderPass* out) {
  D(d);
  VkResult r = e->CreateRenderPass2(d, ci, a, out);
  if (r == VK_SUCCESS) INC(RenderPass);
  return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_CreateGraphicsPipelines(VkDevice d, VkPipelineCache c, uint32_t n,
                                                                 const VkGraphicsPipelineCreateInfo* ci,
                                                                 const VkAllocationCallbacks* a, VkPipeline* out) {
  D(d);
  VkResult r = e->CreateGraphicsPipelines(d, c, n, ci, a, out);
  if (r == VK_SUCCESS) ADD(Pipeline, n);
  return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_CreateComputePipelines(VkDevice d, VkPipelineCache c, uint32_t n,
                                                                const VkComputePipelineCreateInfo* ci,
                                                                const VkAllocationCallbacks* a, VkPipeline* out) {
  D(d);
  VkResult r = e->CreateComputePipelines(d, c, n, ci, a, out);
  if (r == VK_SUCCESS) ADD(Pipeline, n);
  return r;
}
static VKAPI_ATTR void VKAPI_CALL cl_DestroyPipeline(VkDevice d, VkPipeline p, const VkAllocationCallbacks* a) {
  D(d);
  if (p != VK_NULL_HANDLE) INC(DestroyPipeline);
  e->DestroyPipeline(d, p, a);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_AllocateMemory(VkDevice d, const VkMemoryAllocateInfo* ai,
                                                        const VkAllocationCallbacks* a, VkDeviceMemory* out) {
  D(d);
  VkResult r = e->AllocateMemory(d, ai, a, out);
  if (r == VK_SUCCESS) {
    INC(DeviceMemory);
    for (const VkBaseInStructure* s = ai->pNext; s; s = s->pNext) {
      if (s->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR) INC(ImportMemoryFd);
      if (s->sType == VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO) INC(ExportMemory);
    }
  }
  return r;
}
static VKAPI_ATTR void VKAPI_CALL cl_FreeMemory(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks* a) {
  D(d);
  if (m != VK_NULL_HANDLE) INC(FreeMemory);
  e->FreeMemory(d, m, a);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_AllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo* ai,
                                                                VkCommandBuffer* out) {
  D(d);
  VkResult r = e->AllocateCommandBuffers(d, ai, out);
  if (r == VK_SUCCESS) ADD(CommandBuffer, ai->commandBufferCount);
  return r;
}
static VKAPI_ATTR void VKAPI_CALL cl_FreeCommandBuffers(VkDevice d, VkCommandPool p, uint32_t n, const VkCommandBuffer* b) {
  D(d);
  ADD(FreeCommandBuffer, n);
  e->FreeCommandBuffers(d, p, n, b);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_ResetCommandPool(VkDevice d, VkCommandPool p, VkCommandPoolResetFlags f) {
  D(d);
  if (f & VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT) INC(ResetCommandPoolRelease);
  else INC(ResetCommandPool);
  return e->ResetCommandPool(d, p, f);
}
static VKAPI_ATTR void VKAPI_CALL cl_TrimCommandPool(VkDevice d, VkCommandPool p, VkCommandPoolTrimFlags f) {
  D(d);
  INC(TrimCommandPool);
  e->TrimCommandPool(d, p, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_AllocateDescriptorSets(VkDevice d, const VkDescriptorSetAllocateInfo* ai,
                                                                VkDescriptorSet* out) {
  D(d);
  VkResult r = e->AllocateDescriptorSets(d, ai, out);
  if (r == VK_SUCCESS) ADD(DescriptorSet, ai->descriptorSetCount);
  return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_FreeDescriptorSets(VkDevice d, VkDescriptorPool p, uint32_t n,
                                                            const VkDescriptorSet* s) {
  D(d);
  ADD(FreeDescriptorSet, n);
  return e->FreeDescriptorSets(d, p, n, s);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_ResetDescriptorPool(VkDevice d, VkDescriptorPool p, VkDescriptorPoolResetFlags f) {
  D(d);
  INC(ResetDescriptorPool);
  return e->ResetDescriptorPool(d, p, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_GetMemoryFdKHR(VkDevice d, const VkMemoryGetFdInfoKHR* i, int* fd) {
  D(d);
  INC(GetMemoryFd);
  return e->GetMemoryFdKHR(d, i, fd);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_GetSemaphoreFdKHR(VkDevice d, const VkSemaphoreGetFdInfoKHR* i, int* fd) {
  D(d);
  INC(GetSemaphoreFd);
  return e->GetSemaphoreFdKHR(d, i, fd);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_ImportSemaphoreFdKHR(VkDevice d, const VkImportSemaphoreFdInfoKHR* i) {
  D(d);
  INC(ImportSemaphoreFd);
  return e->ImportSemaphoreFdKHR(d, i);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_BeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo* i) {
  D(c);
  INC(BeginCommandBuffer);
  return e->BeginCommandBuffer(c, i);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_ResetCommandBuffer(VkCommandBuffer c, VkCommandBufferResetFlags f) {
  D(c);
  INC(ResetCommandBuffer);
  return e->ResetCommandBuffer(c, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_QueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo* s, VkFence f) {
  D(q);
  INC(QueueSubmit);
  return e->QueueSubmit(q, n, s, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL cl_QueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2* s, VkFence f) {
  D(q);
  INC(QueueSubmit);
  return e->QueueSubmit2(q, n, s, f);
}
static VKAPI_ATTR void VKAPI_CALL cl_DestroyDevice(VkDevice d, const VkAllocationCallbacks* a) {
  D(d);
  if (!e) return;
  PFN_vkDestroyDevice dd = e->DestroyDevice;
  pthread_mutex_lock(&g_lock);
  e->key = NULL;
  pthread_mutex_unlock(&g_lock);
  INC(DestroyDevice);
  dd(d, a);
}

// ---- proc addr ------------------------------------------------------------------------------
static PFN_vkVoidFunction device_hook(const char* n, DevEntry* e) {
#define H(fn, field)                                                    \
  if (!strcmp(n, "vk" #fn)) return (e == NULL || e->field) ? (PFN_vkVoidFunction)cl_##fn : NULL;
#define HP(Obj) H(Create##Obj, Create##Obj) H(Destroy##Obj, Destroy##Obj)
  HP(Buffer) HP(BufferView) HP(Image) HP(ImageView) HP(Sampler) HP(Fence) HP(Semaphore) HP(Event) HP(QueryPool)
  HP(Framebuffer) HP(RenderPass) HP(ShaderModule) HP(PipelineLayout) HP(DescriptorSetLayout) HP(DescriptorPool)
  HP(CommandPool) HP(PipelineCache)
  H(CreateRenderPass2, CreateRenderPass2) H(CreateGraphicsPipelines, CreateGraphicsPipelines)
  H(CreateComputePipelines, CreateComputePipelines) H(DestroyPipeline, DestroyPipeline)
  H(AllocateMemory, AllocateMemory) H(FreeMemory, FreeMemory)
  H(AllocateCommandBuffers, AllocateCommandBuffers) H(FreeCommandBuffers, FreeCommandBuffers)
  H(ResetCommandPool, ResetCommandPool) H(TrimCommandPool, TrimCommandPool)
  H(AllocateDescriptorSets, AllocateDescriptorSets) H(FreeDescriptorSets, FreeDescriptorSets)
  H(ResetDescriptorPool, ResetDescriptorPool) H(GetMemoryFdKHR, GetMemoryFdKHR) H(GetSemaphoreFdKHR, GetSemaphoreFdKHR)
  H(ImportSemaphoreFdKHR, ImportSemaphoreFdKHR) H(BeginCommandBuffer, BeginCommandBuffer)
  H(ResetCommandBuffer, ResetCommandBuffer) H(QueueSubmit, QueueSubmit) H(QueueSubmit2, QueueSubmit2)
  H(DestroyDevice, DestroyDevice)
#undef HP
#undef H
  return NULL;
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL cl_GetDeviceProcAddr(VkDevice d, const char* n) {
  DevEntry* e = dev_of(d);
  if (!e) return NULL;
  PFN_vkVoidFunction h = device_hook(n, e);
  if (h) return h;
  return e->gdpa(d, n);
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL cl_GetInstanceProcAddr(VkInstance inst, const char* n) {
  if (!strcmp(n, "vkGetInstanceProcAddr")) return (PFN_vkVoidFunction)cl_GetInstanceProcAddr;
  if (!strcmp(n, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)cl_GetDeviceProcAddr;
  if (!strcmp(n, "vkCreateInstance")) return (PFN_vkVoidFunction)cl_CreateInstance;
  if (!strcmp(n, "vkDestroyInstance")) return (PFN_vkVoidFunction)cl_DestroyInstance;
  if (!strcmp(n, "vkCreateDevice")) return (PFN_vkVoidFunction)cl_CreateDevice;
  PFN_vkVoidFunction h = device_hook(n, NULL);
  if (h && inst) return h;
  if (!inst) return NULL;
  InstEntry* e = inst_of(inst);
  return e ? e->gipa(inst, n) : NULL;
}
