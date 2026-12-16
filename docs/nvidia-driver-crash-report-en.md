# DRAFT — NVIDIA Linux driver report (not submitted)

> Status: draft prepared for the project owner. It has **not** been sent to NVIDIA, and no core
> dump has been shared. Core dumps contain process memory (paths, environment, scene data) and
> must only be attached after the owner reviews them. Sections marked *[to fill]* need a decision
> by the owner before submission.

## Summary

Sporadic `SIGSEGV` inside `libnvidia-glcore.so.620.70.10` (offset `0xe7234b`) in a driver worker
thread, a few seconds after an application creates its Vulkan device and starts compiling ray
tracing and compute pipelines on several threads. Observed while running the RTX Remix runtime
(a DXVK-based Vulkan renderer) as a Hydra render delegate inside NVIDIA Omniverse Kit 110.1 on
Linux. Frequency: 3 crashes out of roughly 40 Kit start-ups on 15–16 Dec 2026. The faulting
instruction reads through a NULL pointer stored at offset `0x2a8` of a driver object.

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

Results on the machine above *[to fill from summary.txt]*:

RESULTS_TABLE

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
* `summary.txt` and per-run logs of the reproducer.
