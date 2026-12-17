# Verification status of upstream contribution materials

**Status:** local drafts only; nothing has been published or sent to NVIDIA.
**Date:** 2026-12-14.

This file distinguishes explicitly between:

- **executed on Linux** — actually compiled and run on this machine (Linux
  x86_64, NVIDIA RTX 5090, driver 620.70.10);
- **static analysis only** — source/type/preprocessor review, patch
  application check, or model compilation, but no execution of that code path;
- **executed on Windows** — none of these fixes was built or run on Windows in
  this environment (MSVC/WinSDK unavailable); Windows compatibility was kept
  by review only;
- **awaiting independent review** — every patch remains a draft for the later
  independent audit.

## Verification environment

- Native runtime baseline: `a64c875`; applied fixes are local port commits
  `30c646d`, `86fc7bb`, `8d46214`, `b2b8260`, `3d657ea`, `9dd6721`, `83f9192`
  in `sources/dxvk-remix` on top of `568bbd1`.
- Normal build: `NATIVE_BUILD_JOBS=6 tools/native/build_dxvk_native.sh` —
  232 modules compiled, 0 errors, 27 Windows-only modules skipped.
- Lifecycle tests: `tools/native/run_runtime_lifecycle_tests.sh` with
  `VALIDATION=1` — cycles 100 + warmup, active-workers 5 iterations,
  concurrent-shutdown (8 threads + second device) all passed; 0 validation
  errors/VUID; 0 leaked file descriptors; 100 cycles produced 101 teardowns
  for 100+1 devices (call_once/idempotence), and 18 device-address reuses were
  exercised (normal build; 17 reuses in the sanitizer build). Under
  ASan+LSan+UBSan the same 100-cycle/active/concurrent suite passed with 0 UB
  reports; only explicit third-party LSan suppressions were used
  (`libusd_tf`, `libcuda`/`libnvidia-glcore`, `_M_mutate` from libusd_tf static
  init).
- Offscreen regression: `tools/native/run_offscreen_regression.sh` — 20/20
  independent 640×360×40 renders identical (SHA-256
  `805a1bb85a87e78dea2dcf8e6341146c3ec765bbb0631df8892379ff33006202`);
  main/camera/lighting images are pixel-identical to the stage III
  references; full 640×360×40 validation render has 0 errors/VUID.
- Sanitizer build (ASan + LSan + UBSan): 232 modules compiled in
  `.data/native/dxvk-core-san`; full lifecycle suite (100 cycles + warmup,
  active-workers 5, concurrent-shutdown) passed with 0 UBSan errors, 0 ASan
  reports, 0 validation errors, 0 FD leak, and only explicitly documented
  external-library LSan suppressions (`libusd_tf`, `libcuda`/`libnvidia-glcore`,
  `_M_mutate` from `libusd_tf` static init). UBSan found and the port fixed two
  additional upstream defects: `RtxOption::getOptionType` UB (patch `0012`,
  `8b97f43`) and `SHA1Update(nullptr, 0)` UB (patch `0013`, `0ad8cdc`).

## Patch / issue matrix

| Patch / finding | Local implementation | Executed on Linux | Static analysis only | Executed on Windows | Status |
|---|---|---|---|---|---|
| `0001` / issue-01 (`DxvkRaytracingPipeline::m_isCompiled`) | `c2162ad` | Yes: C++17/20 model tests, 100 lifecycle cycles with RtxContext, 20+ renders; no nondeterministic output | MSVC C++17 behavior not run | No | Draft; awaiting review |
| `0002` / issue-02 (`m_workerCompilingRemixShaders`) | `d844530` | Yes: C++17/20 model test, lifecycle cycles, rendering | MSVC C++17 behavior not run | No | Draft; awaiting review |
| `0003` / issue-03 (`enable_rtxio=false`) | `8c452c9` + `568bbd1` | Yes: native Linux build without `WITH_RTXIO` (232 modules), lifecycle calls `startAsync()` and shuts down texture worker | Full Meson `-Denable_rtxio=false` Windows build not run | No | Draft; awaiting review |
| `0004` / issue-04 (FileWatch destruction order) | `8d46214` | Yes: 100 lifecycle cycles + clean process exits, no hang/UAF; model test abort/control | Windows FileWatch implementation not run | No | Draft; awaiting review |
| `0005` / issue-05 (texture async runner device cycle) | `568bbd1` | Yes: 100 lifecycle cycles, active-workers shutdown, 0 `common device objects were not disposed of` diagnostics | Windows D3D9 path not run | No | Draft; awaiting review |
| `0006` / issue-06 (D3D9 shaderDrawParameters) | `b2b8260` | SPIR-V capability scan yes (3 modules); D3D9 device-feature path is **not built/executed** on Linux | Yes: source/feature consistency, `checkFeatureSupport` path, patch apply on base/main | No | Draft; awaiting review; needs Windows/D3D9 validation |
| `0007` / issue-07 (D3D11 feature field) | `3d657ea` | **Not executed**: D3D11 backend is not part of the native Linux build | Yes: `DxvkDeviceFeatures` has `vulkan11Features.shaderDrawParameters`, no member `shaderDrawParameters` | No | Draft; awaiting review; needs Windows/D3D11 build |
| `0008` / issue-08 (SER feature struct) | `9dd6721` | Yes: native runtime logs `Shader Execution Reordering: supported/enabled`; validation layers 0 errors on lifecycle/render | MSVC/WDK build not run | No | Draft; awaiting review |
| `0011` / issue-11 (extension array without `_WIN64`) | `7377f2c` (vector + x86_64 guard) | Yes: native Linux device creation 100 cycles + model test `null_entries=3` without `WIN64`, `0` with | Official Windows x64 behavior unchanged by inspection | No | Draft; awaiting review |
| `0009` / issue-09 (`WorkerThreadPool::m_numTasks`) | `30c646d` | Yes: in-tree test with `EXPECT_FIXED=1` rc=0; lifecycle cycles exercise worker pool | MSVC C++17 behavior not run | No | Draft; awaiting review |
| `0010` / issue-10 (`sizeof(type)`) | `86fc7bb` (+ `8c452c9` earlier internal fixes) | Yes: native Linux build compiles `public/include/remix/remix.h` consumers; GCC syntax check | Bridge source not built by native harness; static patch inspection; no MSVC | No | Draft; awaiting review |
| `0012` / issue-12 (`RtxOption::getOptionType` UB before base construction) | `8b97f43` | Yes: UBSan lifecycle/static-init execution (100 cycles + active workers + concurrency, 0 UBSan errors) | MSVC behavior not run | No | Draft; awaiting review |
| `0013` / issue-13 (`SHA1Update` null pointer with `len==0`) | `0ad8cdc` | Yes: UBSan lifecycle/static-init execution (100 cycles, 0 UBSan errors) | MSVC behavior not run | No | Draft; awaiting review |
| Port fix N (`g_shutdownDevices` registry) | `83f9192` (per-device `std::once_flag` in `DxvkDevice`) | Yes: 100 cycles (13 address reuses), 8 concurrent shutdown threads, repeated calls, active workers; teardown log exactly once per device | Windows/MSVC compatibility by standard C++17 `<mutex>` review | No | Local port fix; not an upstream contribution |

## Notes for reviewers

1. The `DxvkDevice` shutdown state is intentionally a member (`std::once_flag`)
   instead of a global pointer set. No API is called after the last `Rc` is
   released; repeated/concurrent calls happen while the object is alive and
   are serialized by `std::call_once`.
2. Linux verification used the actual runtime build and Vulkan Validation
   Layers (`.data/vulkan-validation`), including full 640×360×40 render
   validation.
3. Windows verification is **not available** in this environment. All patches
   preserve Windows compilation style and use only standard C++17/MSVC-safe
   constructs; D3D9/D3D11 patches are explicitly marked static-only and need
   Windows runtime/CI verification before upstream submission.
4. No issue or pull request has been published. These drafts remain for
   independent review.

## Re-running the checks

```bash
# Normal native build (parallel option added for reproducibility)
NATIVE_BUILD_JOBS=6 tools/native/build_dxvk_native.sh

# Lifecycle tests (100 cycles + warmup, active workers, concurrent shutdown)
tools/native/run_runtime_lifecycle_tests.sh

# Offscreen 20-run regression + reference comparison + validation
tools/native/run_offscreen_regression.sh

# Upstream patch application checks (base and main worktrees)
for p in docs/upstream-contributions/patches/*.patch; do
  git -C .data/audit-upstream/upstream.git/verify-base apply --check "$PWD/$p"
  git -C .data/audit-upstream/upstream.git/verify-main apply --check "$PWD/$p"
done

# Audit reproduction tests (on patched tree invert only the in-tree pool test)
EXPECT_FIXED=1 docs/upstream-contributions/tests/run_tests.sh
```

## Etap VI verification (2026-12-15)

Environment: Linux x86_64, NVIDIA GeForce RTX 5090, driver 620.70.10,
KDE Plasma Wayland + XWayland, native Vulkan runtime built from
`sources/dxvk-remix` branch `stage-vi-nvidia-stability`.

| Item | Status in this environment |
| --- | --- |
| `issue-14` / NRDContext destructor | Fixed in port (`destroyResources`, `destroyPipelines`, `DestroyInstance`, then unload); lifecycle 100 cycles + active workers + concurrent shutdown passed with `fd_delta=0`, `101/101` teardowns; plugin test 5 render cycles passed. Windows path not built. |
| `issue-15` / NVTT Linux portability | Ported with native `rtx_texconv` fallback and explicit BC6H/EXR errors; `tools/native/tests/texture_tools_test.py` and `tools/tests/texture_tools_test.py` PASS. Windows NVTT/FreeImage path unchanged by review. |
| `issue-16` / NRD v4.14 + MathLib v11 | Patch applied in `sources/nrd`; `build_nrd.sh` built embedded-SPIR-V `libNRD.so`; offscreen/benchmark/plugin runs loaded it and rendered real NRD; 4 mode images distinct. |
| `issue-17` / Wayland FIFO stall | Reproduced 100% with native windowed demo on Wayland FIFO (backtrace: `vkQueuePresentKHR` -> `wl_display_dispatch_queue`); MAILBOX workaround verified (5 frames, fullscreen 2991x1252, screenshot, clean shutdown); X11 FIFO resize/close verified. External driver issue. |
| `issue-18` / Linux NGX eventfd leak | Reproduced with `strace` + lifecycle counter (`6 fd/cycle`, 100 cycles `fd_delta=600`); lazy NGX initialization on Linux eliminated leak in no-render lifecycle cycles (`fd_delta=0`, RSS growth 23.8 MiB/100 cycles); render paths still initialize NGX (plugin/offscreen/benchmarks). External driver/SDK issue. |
| Native NGX/DLSS | Official SDK + Linux feature libs v310.9.16; SR/RR available and distinct images; FG library loads but presentation not integrated (frames_generated=0); DLSS-NR/Reflex/NRC/RTXIO/Aftermath/XeSS unavailable with concrete reasons in UI/report. |
| Toolkit AI/GPU status | `tools/tests/ai_settings_test.py` PASS (GPU detection, statuses, settings persistence, runtime mapping, PL/EN, panel, bridge). l10n audit: 0 missing Toolkit strings, 98.2% total. |
| Regression | POSIX 155/155; offscreen 20/20 identical + validation 0 errors; HdRemix plugin PASS; Toolkit integration/scene/backends/ComfyUI/REST/MCP/USDG assets PASS (one transient Kit startup crash in libnvidia-glcore on first integration launch, clean rerun PASS; scene alpha thresholds recalibrated for native NRD/DLSS output). |

## Stage 5 verification (2026-12-17)

Current upstream checked: `origin/main = 0c86b585` (2026-12-17). Every patch was run
through `git apply --check` (and `--check -R`, `--3way`) in a clean worktree.

| Item | Status in this environment |
| --- | --- |
| `0014` / issue-19 (RTXDI reprojection confidence read/write race) | Port commit `b63add38` (`sources/dxvk-remix`). Executed on Linux: 20 offscreen renders per configuration with a fixed frame time, before and after the fix. The `m_reprojectionConfidence` raw buffer is bit-identical across runs after the fix (it varied before). The NRD orbit run went from 8.2 % to 1.7 % varying pixels and from 0.0108 to 0.0021 per-pixel std. RR configurations were already deterministic and are unchanged. Patch applies to `0c86b585`. Windows: not built; uses only existing `copyImage`/binding APIs. Draft; awaiting review. |
| `0005` (texture manager async runners) | **Superseded upstream** by `d4181f42` (2026-12-15, `RtxTextureManager::onDestroy()` deletes both runners). Should not be submitted. |
| `0003` (`enable_rtxio=false`) | Still needed. Does not apply to `0c86b585` because `~RtxTextureManager` became `onDestroy()` in `d4181f42` (context conflict). Must be refreshed before any submission. |
| `0004` (FileWatch / AssetDataManager order) | Applies. Upstream `b5376509` (2026-12-16) changed the `FileWatch` thread lifecycle. The destruction-order defect must be re-verified on the new code before submission. |
| `0001`, `0002`, `0006`–`0013` | Apply unchanged to `0c86b585`; the defects are still present. |
| issue-14 (NRDContext destructor) | Still present in `0c86b585` (destructor unchanged since `a3379f90`). |
| NRC training-iteration heuristic | `calculateNumTrainingIterations()` (upstream, `e1b727c9`) returns 0 below 8192 smoothed records. Only the independent Linux NRC library was changed (minimum 1 iteration, `1a75aa33`). Not proposed as an upstream patch: at typical resolutions there are enough records and the effect on Windows has not been measured. |
| Not yet attributed | `libnvidia-eglcore`/`glcore` start-up crashes, the `ld.so` `.fini_array` crash with `libNRD.so`, and the in-process Monado shutdown crash. These are documented in `docs/audyt-bledow-upstream.md` §7.3–7.4 and are **not** claimed to be driver bugs. |
