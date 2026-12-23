# A7 — Host memory grows with every vkQueueSubmit until vkDestroyDevice (Linux 620.70.10) — DRAFT

Status: draft prepared during stage 8 of the RTX Remix Linux port. Nothing has been sent.
Classification: finding A7 in `nvidia-findings-classification-en.md`.

## Summary

On the NVIDIA Linux driver 620.70.10 (RTX 5090, Debian 13), each `vkQueueSubmit` leaves a small
amount of host memory allocated inside the driver (`libnvidia-eglcore` / `libnvidia-glcore`). The
memory is not returned while the `VkDevice` exists; `vkDestroyDevice` returns most of it.
The growth depends only on the number of submits, not on time, and it does not level off.
An application that keeps one device for hours and submits often (Omniverse Kit / RTX Remix
Toolkit: about 2,000 submits per second while idle) grows by hundreds of MB per hour.

## Minimal reproducer (no Kit, no RTX Remix, no DXVK)

`tools/diag/vk_gl_interop_repro.c`, mode `submit`. One device, one command pool, one primary
command buffer and one fence, all created once. Per iteration:

1. `vkResetCommandPool(pool, 0)`
2. `vkBeginCommandBuffer` (ONE_TIME_SUBMIT) / `vkEndCommandBuffer` (empty)
3. `vkQueueSubmit(queue, 1, {cb}, fence)`
4. `vkWaitForFences`, `vkResetFences`

Every object is destroyed at the end. Build: `gcc -O2 -o repro vk_gl_interop_repro.c -lvulkan -lEGL -lOpenGL`,
run: `./repro submit <submits per second> <seconds>`. It prints RSS and the glibc heap in use
(`mallinfo2`) every 10 seconds, and again after `vkDestroyDevice` and `vkDestroyInstance`.

## Results (`.data/diag/stage8-20261220/driver-repro/`)

| Run | Submits | glibc heap in use | RSS |
|---|---|---|---|
| 2,000/s for 20 min | 2,400,000 | 11.8 → 67.2 MB | 153 → 199 MB |
| 200/s for 20 min | 240,000 | 11.8 → 16.7 MB | 153 → 165 MB |
| 2,000/s, at 220,000 submits | 220,000 | 16.7 MB | 165 MB |
| 5,000/s for 60 s, then destroy | 300,000 | 16.7 MB → 8.3 MB after `vkDestroyDevice` → 3.5 MB after `vkDestroyInstance` | 166 → 150 → 133 MB |

- About 19 bytes of host memory per submit (RSS), linear over 2.4 million submits, no plateau.
- The heap value at a given submit count is the same at 200/s and at 2,000/s: the growth follows
  the number of submits, not elapsed time or the number of waits per second.
- The heap grows in steps that become about 1.5 times larger each time, as a growing array would.
- Allocation owner (jemalloc heap profile, 150,000 submits): all growth (+2.75 MiB) is allocated
  inside `libnvidia-eglcore.so.620.70.10`, from a single call chain inside the driver.
- Control in the same program, mode `import` (Vulkan memory exported as an opaque fd and imported
  into OpenGL, a texture created on it, both deleted, 100 times per second for 10 minutes): no
  growth at all. Mode `export` (allocate, export, close, free): no growth.

## The same pattern in Omniverse Kit (RTX Remix Toolkit, Linux)

- An idle Toolkit with an empty stage (Storm renderer, no edits) grows by 280 MB/h of heap
  (558 MB/h RSS). A jemalloc heap profile attributes all growth to allocations inside
  `libnvidia-glcore.so.620.70.10`, called from Kit's `libcarb.graphics-vulkan.plugin.so`. The
  Python heap grows by about 2 MB in 20 minutes.
- A Vulkan layer that counts object creation and destruction (`tools/diag/vk_object_count/`) shows
  a constant number of live Vulkan objects of every type for the whole run, while Kit submits
  about 2,000 times per second.
- With Kit's main loop limited to 60 Hz the submit rate falls to 852/s and the heap growth to
  107 MB/h: the growth follows the submit rate (about 37 bytes per submit in Kit, about 19 bytes in
  the reproducer).

## Expected behaviour

Host memory used for a submit is released or reused once the submit has completed (the fence has
signalled and the command pool has been reset), so a long-running application with a constant set
of objects keeps a constant footprint.

## Environment

- GPU: NVIDIA GeForce RTX 5090 (32 GB); driver 620.70.10, open kernel module; kernel 6.12.121+deb13-amd64.
- OS: Debian 13, Wayland session (Xwayland for Kit). Vulkan loader 1.4.309 (system), 1.4.313 (Kit).
- The reproducer uses no OpenGL in `submit` mode; the Vulkan ICD is the NVIDIA driver.

## Stage 9 observations

- Two native renderers of the same application that use Vulkan only (no Vulkan-OpenGL interop)
  ran 2 hours each at 337 and 278 `vkQueueSubmit` per second: resident memory did not grow
  (-0.6 and -1.1 MB/h, `memory-stage9/renderer-*.txt`). The growth per submission is seen in the
  Omniverse Kit process, which shares images and semaphores between Vulkan and OpenGL, and in the
  interop reproducer (`reproducer/vk_gl_interop_repro.c`).
- In the Kit process the growth follows the submission rate: limiting the application's main loop
  to 60 Hz (1062 submits/s instead of 3496) lowers the heap growth during editing from about 313
  to 136-142 MB/h (`main-loop-limit-stage9/`, `memory-stage9/`).

## Not claimed

- Whether Windows drivers behave the same was not tested.
- The internal purpose of the retained memory is unknown; the report only states that it grows
  with submits and is released by `vkDestroyDevice`.
