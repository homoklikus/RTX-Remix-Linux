# A3 — Host memory from ray tracing pipeline compilation is not released by vkDestroyDevice (Linux 620.70.10) — DRAFT

> Status: DRAFT prepared for the project owner, **not submitted**. No core dump is attached; core
> dumps contain process memory and are shared only after the owner has reviewed them. Part of a
> set of three separate reports (A1, A3, A7); see `README.md` in this folder.

## Summary

Memory that the driver allocates while compiling ray tracing pipelines stays allocated after
`vkDestroyPipeline` and `vkDestroyDevice`: +6.4 MB per create/compile/destroy cycle in a plain
Vulkan program, 6.5 GB after 1000 cycles. Applications that recreate their Vulkan device (an editor
restarting its renderer, such as Omniverse Kit opening another project) grow without bound.

## How to reproduce (short)

```
g++ -std=c++17 -O2 rt_pipeline_leak_repro.cpp -o rt_pipeline_leak_repro -lvulkan -lpthread -ldl
./rt_pipeline_leak_repro --recipe recipe --cycles 300 --threads 4              # new device per cycle
./rt_pipeline_leak_repro --recipe recipe --cycles 300 --threads 4 --keep-device  # control
```
The program prints glibc heap in use and RSS after every cycle. `recipe/` holds the 12 SPIR-V
modules and the layouts of the 4 ray tracing pipelines (extracted from a GFXReconstruct capture of
the open-source RTX Remix runtime by `gfxr_rt_recipe.py`).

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

## Effect on the RTX Remix Toolkit and the port's mitigation

Every project open/close in the Toolkit destroyed and recreated the HdRemix Vulkan device. The
port now keeps one device alive between projects (HdRemix device pool, stage 8–9), which avoids the
repeated cycles; the leak itself is in the driver.
