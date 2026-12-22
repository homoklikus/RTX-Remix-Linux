# DRAFT — NVIDIA Linux driver report (not submitted)

> Superseded for submission by the three separate reports in `docs/nvidia/` (A1, A3, A7). Kept as the
> historical combined draft.

> Status: draft prepared for the project owner. It has **not** been sent to NVIDIA, and no core
> dump has been shared. Core dumps contain process memory (paths, environment, scene data) and
> must only be attached after the owner reviews them. Sections marked *[to fill]* need a decision
> by the owner before submission.

## Summary

Sporadic `SIGSEGV` inside `libnvidia-glcore.so.620.70.10` (offset `0xe7234b`) in a driver worker
thread, a few seconds after an application creates its Vulkan device and starts compiling ray
tracing and compute pipelines on several threads. Observed while running the RTX Remix runtime
(a DXVK-based Vulkan renderer) as a Hydra render delegate inside NVIDIA Omniverse Kit 110.1 on
Linux. Frequency: 3 crashes in about 40 Kit start-ups on 15–16 Dec 2026 (2 of ~30 after an
application-side fix of deferred operation handling); 7 of 300 in a later scripted run with all
application-side workarounds in place (see "Long run"). The faulting instruction reads through a
NULL pointer stored at offset `0x2a8` of a driver object.

A stand-alone reproducer (Vulkan only) shows that **destroying pipelines on one thread while other
threads create ray tracing pipelines through one shared `VkPipelineCache`** corrupts driver
memory: 24 failed processes out of 150 (SIGSEGV in `libnvidia-glcore` at `+0xe38518` and
`+0xe72de9` — the same code area as the Kit crash at `+0xe7234b` —, in `libnvidia-rtcore`, in
`libnvidia-eglcore`, heap-corruption aborts, and one livelock). Without the shared pipeline cache:
1 of 150. With the same workload but `vkDestroyPipeline` excluded while a ray tracing pipeline is
being created: 0 of 150. As far as we can tell this usage is valid Vulkan (no external
synchronisation is required between creating pipelines through a cache and destroying an
unrelated, idle pipeline).

Separately (section "Host memory retained per device lifecycle"), a plain Vulkan reproducer shows
that memory allocated while compiling ray tracing pipelines is not released by `vkDestroyDevice`:
+6.4 MB per create/compile/destroy cycle, 6.5 GB after 1000 cycles.

## Environment

| Item | Value |
|---|---|
| GPU | NVIDIA GeForce RTX 5090 (32 GB) |
| Driver | 620.70.10, open kernel module (`NVIDIA UNIX Open Kernel Module for x86_64 620.70.10`) |
| Kernel | 6.12.121+deb13-amd64, `nvidia-drm.modeset=1` |
| Distribution | Debian GNU/Linux 13 (trixie) |
| Session | KDE Plasma (kwin_wayland) with Xwayland |
| Second GPU | AMD Radeon integrated GPU (RADV) present, skipped by the application |
| Application | Omniverse Kit 110.1.1 + RTX Remix runtime (native Linux build of dxvk-remix) |

## Crash signature (three cores)

| Core (systemd-coredump PID) | Time (CET) | Faulting thread |
|---|---|---|
| 2835891 | 2026-12-15 23:42:11 | LWP 2835965 |
| 3011934 | 2026-12-16 01:45:12 | LWP 3012026 |
| 3026869 | 2026-12-16 01:50:49 | LWP 3026945 |

Identical stack in all three:

```
#0  libnvidia-glcore.so.620.70.10 + 0xe7234b
#1  libnvidia-glcore.so.620.70.10 + 0xe428fc
#2  libnvidia-glcore.so.620.70.10 + 0xa024d4      (driver thread entry)
#3  libc.so.6 + 0x9273b                           (start_thread)
#4  libc.so.6 + 0x1104f8                          (clone3)
```

Registers and code at the fault (core 3026869):

```
   ...+0xe72344:  mov    0x2a8(%rbx),%rdi
=> ...+0xe7234b:  mov    (%rdi),%rax          ; rdi = 0, si_addr = 0x0
   ...+0xe7234e:  call   *0x60(%rax)
rbx = 0x7f76804be950 (driver object), rdi = 0
```

So a driver object reached by the worker has a NULL member at `+0x2a8`, which is then used as a
C++ object (virtual call through `+0x60`).

The faulting thread runs the same loop as the anonymous driver worker created during
`vkCreateDevice` (entry `+0xa024d4`, wait loop around `+0xe42441`). Next to it the driver creates
`[vkcf] Analysis`, `[vkrt] Analysis` and `[vkps] Update` threads.

State of the other threads:

* cores 2835891 and 3011934: several application threads were inside `vkCreateRayTracingPipelinesKHR`
  (in `libnvidia-gpucomp` / `libnvidia-rtcore`), i.e. parallel ray tracing pipeline compilation
  was in progress;
* core 3026869: no application thread was compiling; the main thread was in an unrelated
  `pthread_rwlock_wrlock` (Omniverse USD), the application's compiler threads were idle.

The application creates two `VkDevice`s on the same GPU in one process (Omniverse Kit's own
renderer and the RTX Remix device), uses `VK_KHR_deferred_host_operations` for ray tracing
pipelines, one `VkPipelineCache` per device shared by its compiler threads, and NGX (DLSS) is
initialised on a worker thread shortly after device creation.

## Long run: 300 Toolkit start-ups (16 Dec 2026)

A scripted loop started the Toolkit 300 times with the same remaster project (three camera/viewport
variants, each run opens the project, renders, closes with an uncancellable quit). The application
build already contained the workaround from the reproducer section: `vkDestroyPipeline` is deferred
while any ray tracing pipeline is being created.

| Result | Count |
|---|---|
| Clean exit | 293 |
| SIGSEGV | 7 (runs 45, 86, 126, 146, 254, 260, 265) |
| Hangs | 0 |

All seven crashes have exactly the stack shown above (`+0xe7234b` ← `+0xe428fc` ← `+0xa024d4`,
driver worker thread), during start-up, a few seconds after device creation, while other threads
create ray tracing pipelines and pipeline layouts. So the application-side workaround removes the
crashes seen in the reproducer, but **not** this one: 2.3 % of start-ups still fail. Per-run resource
figures do not grow over the loop (file descriptors at start 306–307, threads at start 108–109,
resident memory at start 3.3–3.7 GB), so no leak in the application builds up toward the crash.

## Same class without Omniverse Kit (16 Dec 2026)

The RTX Remix runtime alone (the offscreen test renderer: one process, one
`VkDevice`, no Kit, no second device, synchronous pipeline compilation) crashed
twice on 16 Dec 2026 (once in 32 start-ups of a render regression run, once
during a bisect build's first render), each time a few hundred milliseconds
after device creation while the first pipelines were compiled, with the same
stack:

```
#0  libnvidia-eglcore.so.620.70.10 + 0xd5441d
#1  libnvidia-eglcore.so.620.70.10 + 0xd04b22
#2  libnvidia-eglcore.so.620.70.10 + 0x98304a      (driver thread entry)
#3  libc.so.6 + 0x9273b                           (start_thread)
#4  libc.so.6 + 0x1104f8                          (clone3)
```

As in the Kit crashes, the fault is in a driver worker thread, not in an
application thread. This makes it unlikely that the second `VkDevice` created
by Omniverse Kit, or Kit itself, is a precondition. The application build used
the workaround of deferring `vkDestroyPipeline` while ray tracing pipelines are
created.

## Update 17 Dec 2026: four more offscreen cores, two contexts

Four more crashes of the offscreen renderer (one process, one `VkDevice`, no Kit) have the identical
stack `libnvidia-eglcore +0xd5441d <- +0xd04b22 <- +0x98304a (driver thread entry)`. They happened in
two different application states:

| Core (PID) | Time (CET) | Application threads at the time of the fault |
|---|---|---|
| 239247 | 17 Dec 07:09:36 | two compiler threads inside the driver at once: one in `vkCreateRayTracingPipelinesKHR`, one in `vkCreateComputePipelines` (same `VkPipelineCache`, created without the externally-synchronized flag) |
| 273460 | 17 Dec 07:46:51 | one compiler thread in `vkCreateComputePipelines` |
| 303570 | 17 Dec 15:38:48 | no application thread in a Vulkan call; the main thread waits for NGX initialisation; a thread is inside `NVSDK_NGX_VULKAN_Init_Ext2` |
| 353778 | 17 Dec 01:17 | same as 303570 |

The renders were part of statistics runs (1280×720, 160 frames, a new process for every run). That gives
3 crashes in about 250 start-ups, roughly 1 %. Two of the four cores have no application pipeline
creation in flight, so concurrent pipeline creation by the application is not a precondition. The RADV
ICD (AMD integrated GPU) is loaded in the process in three of the four cases. Its threads are idle, and
it is absent in core 353778, so it is not a precondition either.

Two more cores with the same stack were recorded later on 17 Dec:

* 758292 (20:35:47): offscreen start-up loop at 1280×720, in the NGX initialisation state.
* 716734 (20:30:45): our device lifecycle test running **with the Khronos validation layer enabled**.
  Four application threads were inside `vkCreateRayTracingPipelinesKHR` (shader pre-warm) while
  the main thread waited in device shutdown. The validation layer reported **no error or VUID**
  before the crash.

Isolation runs (fresh process per run):

| Loop | Default | Serialised (1 compiler thread, no deferred ops, no NGX) | NVIDIA ICD only |
|---|---|---|---|
| 320×180, 2 frames | 0 / 150 | 0 / 150 | 0 / 150 |
| 1280×720, 160 frames | 1 / 300 (core 758292, NGX initialisation state) | 0 / 300 | 0 / 300 |

A start-up that only renders 2 frames does not reach the phase in which the crash happens. With a
rate of about 1 % per start-up, 300 runs per configuration cannot separate the configurations
statistically: 1 of 300 against 0 of 300 is not significant. The serialised and NVIDIA-ICD-only
results therefore neither confirm nor exclude these ingredients. Across all runs on 17 Dec the
signature appeared 7 times (cores 353778, 239247, 273460, 303570, 399084, 716734,
758292), in three application states: concurrent pipeline creation, a single
pipeline creation, and NGX initialisation with no application thread in Vulkan.

## What was ruled out on the application side

* Pipelines are created only with valid create infos; deferred operations are joined to
  completion before the deferred operation handle is destroyed (fixed on our side, the crash
  still occurred afterwards: 2 crashes in ~30 runs).
* No object is destroyed while a pipeline that uses it is being compiled.
* The crash happens without any validation error we could observe; `VK_LAYER_KHRONOS_validation`
  is not installed on this machine *[to fill: re-run with the validation layer]*.

## Stand-alone reproducer

`tools/native/tests/driver_init_stress.cpp` (+ `tools/native/run_driver_init_stress.sh`) is a
small program using only Vulkan, EGL/OpenGL and the NGX SDK — no Omniverse, no DXVK. It recreates
the start-up pattern above with each ingredient switchable:

```
driver_init_stress [--devices N] [--parallel-devices] [--threads T] [--pipelines P]
                   [--no-rt] [--no-compute] [--no-cache] [--deferred] [--gl]
                   [--ngx | --ngx-first --ngx-path DIR] [--destroy-early]
                   [--loops L] [--exit-during-compile] [--seed S]
```

Build and run (Debian 13, packages: `glslc`, `libvulkan-dev`, `libegl-dev`, NGX SDK headers and
`libnvsdk_ngx.a` from the DLSS SDK):

```
tools/native/run_driver_init_stress.sh 50        # 50 processes per configuration
```

Results on the machine above (`.data/tmp/driver-stress/run-20261216-071505`, `run-20261216-073555`,
`run-20261216-074140`; 192 pipelines per device, 8 compiler threads unless stated; half of the
pipelines are ray tracing pipelines with distinct specialization constants):

| Configuration | Runs | OK | Crashed / hung |
|---|---|---|---|
| base (create only, shared cache) | 50 | 49 | 1 hang (livelock, see below) |
| two devices created in parallel | 50 | 50 | 0 |
| EGL/OpenGL context during compilation | 50 | 50 | 0 |
| NGX initialised before compilation | 50 | 50 | 0 |
| two devices + NGX + OpenGL concurrently | 50 | 50 | 0 |
| deferred host operations for RT pipelines | 50 | 50 | 0 |
| no pipeline cache, 16 threads | 50 | 50 | 0 |
| device create/destroy loops (2 devices × 5) | 50 | 50 | 0 |
| **destroy each pipeline right after creation (8 threads)** | 50 + 60 + 150 | 231 | **4 + 1 + 24 (SIGSEGV/SIGABRT/hang)** |
| same, ray tracing pipelines only | 60 | 59 | 1 SIGSEGV (`libnvidia-rtcore+0x4476fd`) |
| same, compute pipelines only | 60 | 60 | 0 |
| same, no pipeline cache | 60 + 150 | 209 | 1 |
| same, 1 thread (no concurrency) | 60 | 60 | 0 |
| same, destroy excluded during RT creation (`--serialize-destroy`) | 150 | 150 | **0** |

Typical stacks of the destroy-early failures (thread inside `vkCreateRayTracingPipelinesKHR`):

```
#0 libnvidia-glcore.so.620.70.10 + 0xe38518      or   #0 libnvidia-rtcore.so.620.70.10 + 0x4476fd
#1 libnvidia-glcore.so.620.70.10 + 0xe73027           #1 libnvidia-glcore.so.620.70.10 + 0xe72de9
#2 libnvidia-glcore.so.620.70.10 + 0xfb1a19           #2 libnvidia-glcore.so.620.70.10 + 0xfb1a19
#3 libnvidia-glcore.so.620.70.10 + 0xd3f4e1           #3 libnvidia-glcore.so.620.70.10 + 0xd3f4e1
#4 compilePipeline (reproducer)                       #4 compilePipeline (reproducer)
```

and `abort()` from `malloc()` called by `libnvidia-rtcore.so.620.70.10 + 0xd8b175` (heap
corruption detected by glibc).

**Livelock (base configuration, seed 16, not reproducible on demand):** all eight compiler
threads spun at 100 % CPU for more than 6 minutes in `libnvidia-gpucomp.so.620.70.10`, walking a
linked list whose predicate never matches (`+0x17f882e` calls `*0x8(%rbp)` on each node, the node
predicate at `+0x34b6220` is `cmp $0x2e,%edi`), i.e. a list that has become cyclic. A core
(`gcore`, 1.1 GB) is kept locally; it is not attached.

The same livelock appeared twice more on 2026-12-18 in a 6 x 250 run of the reproducer, both in
configurations that also create OpenGL contexts while compiling: `--gl` (run 186 of 250) and
`--devices 2 --parallel-devices --ngx --gl` (run 232 of 250). In both all compiler threads (8 and
16) sit in `libnvidia-gpucomp` at the same two addresses (`+0x34b6220` / `+0x34b6223` and
`+0x17f882e`, computed from the `gdb` thread stacks taken when the run timed out). The four
configurations without OpenGL contexts (base, two devices, deferred operations, device loops)
had 0 hangs and 0 signals in 250 runs each.

Reproduce:

```
tools/native/run_driver_init_stress.sh 150                                   # whole matrix
STRESS_ONLY="destroy-early destroy-early-serialized" tools/native/run_driver_init_stress.sh 150
# or directly:
driver_init_stress --threads 8 --pipelines 192 --destroy-early --seed N     # N = 1..150
```

Application-side workaround now used by the RTX Remix Linux runtime: pipelines are destroyed only
when no ray tracing pipeline creation is in flight (queued otherwise). Whether this also removes
the Kit start-up crash is not proven yet: the final regression with the workaround started Kit
15 times with the RTX Remix renderer plus 36 Kit unit-test processes without a crash, where the
earlier rate (2 in ~30 start-ups) would predict about one. *[to fill after more Kit runs]*

### Secondary observation: process exit while compiling

With `--exit-during-compile` the process calls `exit()` while compiler threads are inside
`vkCreateComputePipelines` / `vkCreateRayTracingPipelinesKHR`. This crashed in every run:

```
#4  __libc_free
#5  libnvidia-rtcore.so.620.70.10 + 0x85ee1a
...
#10 libnvidia-rtcore.so.620.70.10 + 0x862055      (exit handler)
#11 libc.so.6 + 0x42231 (__run_exit_handlers)
#12 exit
```

We understand that exiting while other threads still use the driver is not a supported
pattern, so this is reported only as context: the driver's exit handlers free compiler state
that running compiler threads still use. It is distinct from the start-up crash above (different
library, main thread, at exit).

## Interleaved 3 x 2000 run loop (2026-12-18)

Same scene, configuration and frame count in every run (offscreen renderer, 1280x720, 160 frames,
DLSS-RR, frozen binary `remix_offscreen_render.diag`, driver 620.70.10). The three variants were
interleaved run by run (default, serial, nvidiaonly, default, ...) so that time-dependent
conditions (temperature, other load) affect all of them equally. Per run we recorded exit code,
signal frame, GPU temperature/utilisation/memory/clock before the run, peak process RSS, peak
process VRAM and peak GPU temperature.

* `default` - default threading (async shader prewarming, deferred RT pipeline operations).
* `serial` - one compiler thread, no deferred operations (pipelines compiled one at a time).
* `nvidiaonly` - only the NVIDIA ICD visible to the Vulkan loader.

| variant | runs | failures | driver crash `eglcore+0xd5441d` | `VK_ERROR_DEVICE_LOST` at vkCreateDevice |
|---|---:|---:|---:|---:|
| default | 2000 | 2 | 1 | 1 |
| serial | 2000 | 1 | 0 | 1 |
| nvidiaonly | 2000 | 5 | 4 | 1 |

Failure rate (95 % Clopper-Pearson): default 0.10 % (0.01-0.36), serial 0.05 % (0.00-0.28),
nvidiaonly 0.25 % (0.08-0.58). Two-sided Fisher exact tests: default vs nvidiaonly p = 0.45,
default vs serial p = 1.0, nvidiaonly vs serial p = 0.22. **No variant differs significantly
from another.** Counting only the driver crash (5 of 6000 runs), its rate is about 0.08 % per
run; telling a 0.1 % rate from zero needs about 2000 runs per variant, telling it from half of
that needs about 23 000 runs per variant (alpha 0.05, power 0.8), which we do not consider
practical with a full renderer. The faster context below is preferable for such counts.

Two failure classes, not one:

1. **Driver crash** (5 runs): SIGSEGV in a **driver-owned thread** (frames #2..#0
   `libnvidia-eglcore.so.620.70.10 + 0x98304a -> +0xd04b22 -> +0xd5441d`, started by libc
   `start_thread`; no application frame on that stack). What the application threads were doing
   at that moment (systemd-coredump stack traces of all 29-32 threads):
   * in 4 of 5 crashes the main thread was in start-up: first frame, `RtxContext::
     prepareScreenResolution` waiting for an asynchronous task (`std::future::wait` ->
     `std::thread::join`); no application thread was inside `vkCreateRayTracingPipelinesKHR`;
   * in 1 of 5 crashes an application thread was inside `vkCreateRayTracingPipelinesKHR`
     (`DxvkRaytracingPipeline::createPipeline`, asynchronous shader prewarming) while the main
     thread slept.
   Peak RSS 1.76 GB, peak VRAM 203-247 MiB, GPU temperature 44-48 C, i.e. ordinary conditions;
   the crashes are spread over the whole 8.5 hours (02:30, 03:17, 05:43, 07:22, 08:26).
2. **`VK_ERROR_DEVICE_LOST` from vkCreateDevice** (3 runs, one per variant): the process stalled
   for 60-71 s before device creation failed; RSS stayed at 0.22-0.24 GB, no rendering had
   started. One occurrence per variant suggests a system-level event (another GPU client, power
   management) rather than an effect of the variant; we have no evidence either way and report it
   separately.

The same crashing stack (driver-owned thread, `eglcore+0xd5441d`) occurs in our device lifecycle
test (create device, render a few frames, destroy, repeat): it occurred again at cycle ~20 of a
300-cycle run on 2026-12-18 (core 623933). There, application threads were inside
`vkCreateRayTracingPipelinesKHR` (`DxvkRaytracingPipeline::createPipeline <- compilePipeline`,
one of them blocked in `ioctl` inside eglcore) while the device was being shut down. This is a much faster way to reproduce it than the full render loop.

### Same class in the Toolkit (HdRemix renderer start-up), 2026-12-18

The Toolkit tests that start the HdRemix renderer (`remix_features`, `scene_features`,
`rtx_remix`) were run 12 times on 2026-12-18 (one full regression plus three repetitions of the
Toolkit set); 3 runs ended with SIGSEGV at renderer start-up in a driver-owned thread:
`libnvidia-glcore.so.620.70.10 + 0xa024d4 -> +0xe428fc -> +0xe7234b` (cores 860808, 913087,
914661). The plugin binary and the driver were the same as on 2026-12-17, when the same set
passed. A 300-cycle device lifecycle run crashed again at cycle ~250 with the eglcore
`+0xd5441d` stack (core 824192).

**Start-up comparison (2026-12-18 evening).** Interleaved runs, same machine and driver
(`tools/diag/startup_backend_compare.sh`):

| Start-up path | Runs | SIGSEGV |
|---|---|---|
| Kit + HdRemix, `remix_features` + `scene_features` tests (Kit's OpenGL scene view active) | 27 | 6 |
| same, DXVK with one pipeline compiler thread (`dxvk.numCompilerThreads = 1`) | 12 | 0 |
| same, no pipeline prewarm from the state cache (`dxvk.enableStateCache = False`) | 12 | 0 |
| Kit + HdRemix, `rtx_scene_test` (Kit's OpenGL scene view nearly idle) | 30 | 0 |
| Kit + Omniverse RTX renderer / Kit + Storm, same test | 15 / 15 | 0 / 0 |
| HdRemix plugin tests without Kit | 15 | 0 |
| offscreen renderer start-up (no OpenGL) | 30 | 0 |

All six cores have the known signature (`libnvidia-glcore + 0xe7234b`, once `+0xe7224d`,
`<- +0xe428fc <- +0xa024d4`, driver-created thread). Each crash happened right after the
application loaded its pipeline state cache and started 10 compiler threads that create ray
tracing and compute pipelines, while Kit was rendering its OpenGL scene view in the same process.
Limiting that start-up compilation (one thread, or no prewarm) gave 0 crashes in 24 runs against
6 in 27 (one-sided Fisher exact p = 0.016). Together with the reproducer, where the
`libnvidia-gpucomp` livelock appeared only in configurations that create OpenGL contexts while
compiling, this points at concurrent OpenGL use and multi-threaded Vulkan pipeline creation in one
process. We have not identified the mechanism.

**Compile throttle study (stage 7, 2026-12-18/19).** The port now limits DXVK pipeline
compilation in Kit + HdRemix (`startup`: one compiling thread until the start-up queue has
drained, then all threads; `always`: one thread for the whole session). Results
(`startup/`, `startup/recheck-20261219/`):

| Series | Mode | Runs (Toolkit starts) | SIGSEGV (glcore) |
|---|---|---|---|
| 2026-12-18, state cache about 9,600 entries | `startup` | 50 (100) | 0 |
| 2026-12-18, same | `always` | 15 (30) | 0 |
| 2026-12-19, state cache 23,275 entries, rebuilt plugin | `startup` | 23 (46) | 1 |
| 2026-12-19, same | `always` | 20 (40) | 1 |
| stage 6, no limit | 10 threads | 27 (54) | 6 |

- In the 2026-12-18 `startup` series the throttle was released in only 458 of 2,450 devices
  (most test devices were destroyed before start-up compilation finished); on 2026-12-19 it was
  released in 888 of 946.
- The 2026-12-19 `always` crash (core 2222846) happened during the creation of a new device with
  a single compiling thread; the `startup` crash (core 2127698) shortly after the throttle was
  released. Same signature: `libnvidia-glcore + 0xe7224d <- +0xe428fc <- +0xa024d4`
  (`startup/recheck-20261219/crash-stacks.txt`).
- Conclusion: limiting pipeline-compilation concurrency lowers the crash rate but does not remove
  it, even with one compiler thread. The workaround is incomplete; the crash remains open.

**Update 2026-12-20: part of the start-up compile load was our bug.** The application's sky pass
left its stencil state uninitialised, so it requested new graphics pipeline variants all the time
(35,409 of 35,483 entries of the Toolkit state cache, 1,395 of 1,395 in the windowed renderer); each
device creation prewarmed all of them, which is the heavy multi-threaded pipeline creation during
which the crash occurs. With that fixed (one line in the application), 33 Toolkit test sessions
(1,617 device creations) had no crash, against 1 in 73 before; this is not statistically
significant, so we do not claim the crash is gone. The crash itself is still inside a
driver-created thread and remains a driver issue; the reproducer in `reproducer/` does not depend
on this application bug.

## Host memory retained per device lifecycle by ray tracing pipeline compilation (2026-12-18)

A separate issue from the crashes above, found while measuring memory in repeated device
lifecycles (create device, compile pipelines, render, destroy everything) of the RTX Remix runtime:
the process heap grows by 0.5–3.6 MB per lifecycle, and an allocation tracker (LD_PRELOAD,
48-frame stacks) attributes the growth to allocations made inside `vkCreateRayTracingPipelinesKHR`
that are still live after `vkDestroyPipeline` and `vkDestroyDevice`.

**Plain Vulkan reproducer** (`reproducer-memory/rt_pipeline_leak_repro.cpp`, no DXVK, no Remix
code). It recreates the 4 ray tracing pipelines that the runtime creates (same SPIR-V, 12 modules,
descriptor set layouts with binding flags, pipeline layouts, stages and groups; extracted from a
GFXReconstruct capture by `gfxr_rt_recipe.py`). Each cycle: create `VkDevice`, create layouts and
modules, compile the 4 pipelines on 4 threads, destroy pipelines, modules, layouts and the device.
Heap in use (glibc `mallinfo2`) and RSS are printed after every cycle. Khronos validation layer
(loaded, checked with `VK_LOADER_DEBUG=layer`): no messages.

| Variant (1000 cycles, values from cycle 20 to 1000) | Heap in use per cycle | RSS per cycle |
|---|---|---|
| New device every cycle (`base`) | +6.4 MB | +6.4 MB (332 MB → 6.57 GB) |
| One device, pipelines recreated every cycle (`--keep-device`) | no trend (oscillates 65–350 MB) | +0.3 MB (453 → 759 MB) |

100 and 300 cycles show the same picture (`results/`): one pipeline compiler thread grows more per
cycle than four (+3.8 MB vs +1.9 MB over 100 cycles); a shared `VkPipelineCache` (+5.9 MB) or
deferred host operations (+5.0 MB) do not remove it. The growth does not level off over 1000 cycles,
so it is not a cache with a size limit, and the tracker shows live allocations, so it is not heap
fragmentation.

Allocation owners between cycle 20 and 60 of the `base` variant (`results/allocation-owners.txt`):
+4.7 MB of live allocations per cycle, 99.7 % of them below `vkCreateRayTracingPipelinesKHR`
called from the reproducer's compile threads; by innermost driver library 41 % `libcuda`, 39 %
`libnvidia-rtcore`, 20 % `libnvidia-eglcore`. The largest stacks hold blocks of about 250 KB, one
more block every lifecycle per stack:

```
libcuda.so.1 + 0x4c9d73
libcuda.so.1 + 0x297d74
libnvidia-rtcore.so.620.70.10 + 0x4188ff / + 0x430a62 / + 0x430bfb / + 0x430cc4 / + 0x435e1a
libnvidia-eglcore.so.620.70.10 + 0xd4ce0c / + 0xd50556 / + 0xd55d4a / + 0xd569f7 / + 0xd56b9d
vkCreateRayTracingPipelinesKHR (reproducer compile thread)
```

In the full runtime (pipelines compiled through DXVK's state cache) the same tracker put 112 % of
the growth between cycle 20 and 120 (+513 kB per cycle) in one `libnvidia-gpucomp` stack below
`libnvidia-glvkspirv` and `vkCreateRayTracingPipelinesKHR`. The libraries differ between the two
programs, the pattern (allocations made while compiling ray tracing pipelines, kept after the
device is destroyed) is the same.

Expected behaviour: memory allocated by the driver for a device is released by `vkDestroyDevice`.
Applications that recreate devices (renderer restarts in an editor such as Omniverse Kit) grow
without bound. Build and run:

```
g++ -std=c++17 -O2 rt_pipeline_leak_repro.cpp -o rt_pipeline_leak_repro -lvulkan -lpthread -ldl
./rt_pipeline_leak_repro --recipe recipe --cycles 300 --threads 4            # new device per cycle
./rt_pipeline_leak_repro --recipe recipe --cycles 300 --threads 4 --keep-device
```

## Other driver observations from the same project (for information)

1. **VK_NV_memory_decompression with invalid input.** Passing a GDeflate page whose payload was
   deliberately corrupted (tile table intact) to `vkCmdDecompressMemoryNV` made the queue stop
   making progress: the batch's timeline semaphore was never signalled, `vkWaitSemaphores`
   kept returning `VK_TIMEOUT`, and no `VK_ERROR_DEVICE_LOST` was reported; killing the process
   recovered the GPU. We now never pass bytes to the decompression engine that were not decoded
   successfully on the CPU before. A bounded failure (device lost or a detectable error) would be
   preferable to an indefinite stall. We did not repeat this test.
2. **Present support per queue family.** On Linux the compute-only queue family reports no
   present support for X11 or Wayland surfaces (on Windows the same application presents from
   it). Not a bug, noted because it differs between platforms.

## Attachments (pending owner approval)

* Core dumps listed above — **not attached**; available on request after review.
* Reproducer source (MIT-style project code) — can be attached.
* Memory reproducer (`reproducer-memory/`): source, the extracted ray tracing pipeline recipe with
  its SPIR-V (compiled RTX Remix shaders, open source), results and allocation stacks.
* `summary.txt` and per-run logs of the reproducer.
