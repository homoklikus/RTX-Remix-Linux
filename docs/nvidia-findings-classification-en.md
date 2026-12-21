# Classification of findings (RTX Remix Linux port, status 2026-12-21) — DRAFT, not submitted

Each finding belongs to exactly one category. Only category A is addressed to the NVIDIA driver
team; B lists defects in the open-source RTX Remix code (drafts in `upstream-contributions/`,
not published); C and D are listed so that nothing from our side is mistaken for a driver issue.

## A. NVIDIA Linux driver 620.70.10 (closed source)

| # | Finding | Evidence | Workaround in the port | Status |
|---|---|---|---|---|
| A1 | Sporadic SIGSEGV in a driver-created thread at start-up: `libnvidia-glcore + 0xe7234b` (Kit + HdRemix) and `libnvidia-eglcore + 0xd5441d` (offscreen) | cores and backtraces in `backtraces/`, statistics in `statistics/`; stand-alone reproducer (destroy while creating ray tracing pipelines through a shared cache) | (1) deferred `vkDestroyPipeline` during ray tracing pipeline creation (stage 4); (2) HdRemix compile safety: one compiling thread during start-up in Kit (stage 7). With 10 compiling threads 6 of 27 Toolkit runs crashed, with one 0 of 24 (Fisher p = 0.016). Stage 7 (`startup/`, `startup/recheck-20261219/`): 0 of 65 runs in a first series, then 1 of 23 (`startup`) and 1 of 20 (`always`, one thread for the whole session) after the state cache grew: the limit lowers the rate but does not remove the crash. After the stage: much of the start-up compilation load came from an application bug (B, sky compositor, see section B); with that fix 0 crashes in 33 Toolkit sessions (not significant against 1 in 73) | open; mechanism unknown, correlated with OpenGL use in the same process |
| A2 | Livelock of all compiler threads in `libnvidia-gpucomp` (`+0x34b6220` / `+0x17f882e`, cyclic list) | reproducer 6 x 250 runs: 2 hangs, both in configurations with OpenGL contexts during compilation; `gdb` stacks | none needed in practice (not seen in the Toolkit) | open |
| A3 | Host memory allocated by `vkCreateRayTracingPipelinesKHR` is not released by `vkDestroyDevice` (+6.4 MB per create/compile/destroy cycle, 6.5 GB after 1000 cycles) | plain Vulkan reproducer `reproducer-memory/` (no DXVK, no Remix), validation clean, allocation stacks in `libcuda` / `libnvidia-rtcore` / `libnvidia-eglcore`; Toolkit soak in `memory/` | avoid recreating the device (analysed in the stage 7 report) | open |
| A4 | `vkCmdDecompressMemoryNV` with a corrupted GDeflate payload stalls the queue without `VK_ERROR_DEVICE_LOST` | single observation, not repeated | inputs are validated on the CPU first | for information |
| A5 | Wayland FIFO present blocks in `vkQueuePresentKHR` on the first frame | `upstream-contributions/issues/issue-17` | MAILBOX on Wayland | open |
| A6 | NGX `Init`/`Shutdown1` cycles leak 6 `eventfd` per cycle | `issue-18` | NGX initialised lazily once | open |
| A7 | Host memory grows with every `vkQueueSubmit` (about 19 bytes per submit in a minimal program, about 37 in Kit) and is released only by `vkDestroyDevice`; Omniverse Kit (one device per session, about 2,000 submits per second while idle) grows by about 280 MB/h | plain Vulkan reproducer `tools/diag/vk_gl_interop_repro.c` (`submit` mode): linear over 2.4 million submits, independent of rate, owner `libnvidia-eglcore` (jemalloc); Kit: owner `libnvidia-glcore` called from `libcarb.graphics-vulkan`, live Vulkan object counts constant (`tools/diag/vk_object_count/`); report draft `nvidia-driver-submit-memory-report-en.md` | optional: limit Kit's main loop (60 Hz: 2,003 → 852 submits/s, 280 → 107 MB/h) | open (stage 8) |

## B. Open-source RTX Remix code (dxvk-remix, toolkit-remix) — upstream drafts, not published

issue-01 … issue-14 and issue-19 … issue-21 in `upstream-contributions/issues/` (uninitialised
members, destruction order, D3D9/D3D11 feature handling, SER feature struct, RTXDI
`ReprojectionConfidence` race, NRD in-place denoising race, graphics presets replacing the
Importance Sampled integrator). Behaviour by design, noted for test authors: while Remix compiles
shader pipelines asynchronously it does not path trace and keeps the previous image, so an edit
becomes visible only after compilation (stage 7, Aftermath case; not a driver issue).
Open observation: the nrd_orbit output (NRD + ReSTIR GI, moving camera) depends on the GPU state
(PSNR against the reference mean 70–72 dB in renders started above 47 °C, about 79 dB below),
which points at a remaining scheduling-dependent race on the GPU; not located.

Stage 7 follow-up (B): the sky compositor left `stencilOpFront/Back` uninitialised, so its pass
created new pipeline variants without end (35,409 of 35,483 Toolkit state cache entries); every
device creation prewarmed them. Fixed in the port (`1a08f70b`), upstream draft `issue-22`.

## C. Linux port (our code)

Fixed defects of the port are listed in `docs/audyt-bledow-upstream.md` §7.5 and in the stage
reports (shutdown ordering, test renderer sRGB double encoding, script quoting, NRC independent
implementation training stall). Stage 7: tests of HdRemix now wait until shader compilation has
finished before comparing images; the HdRemix converted-texture cache moved from `/tmp`
(RAM-backed tmpfs, no size limit, 1.3 GB after the test series) to the user cache directory with
a size limit; the NRC viewport check compared whole images that contain a per-frame dither
pattern (fixed in the test).

## D. External libraries (not NVIDIA driver, not Remix)

| Library | Finding | Status |
|---|---|---|
| Slang (public 2026.24.1) | SIGSEGV in `SemanticsDeclBasesVisitor::visitStructDecl` on Remix volumetrics/particle shaders | patched locally for the native compiler build; NVIDIA's Remix fork (via Wine) is the reference |
| NRD v4.14.0 + MathLib v1.3+ | does not compile without a compatibility patch | `issue-16` |
| NVTT / FreeImage (Toolkit `omni.flux.nvtt.core`) | Windows-only assumptions | `issue-15`; native `rtx_texconv` |
| Monado (OpenXR runtime) | instance create/destroy cycles examined (stage 5) | no defect attributed |
