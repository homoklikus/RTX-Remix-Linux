# RTX Remix upstream contributions (local drafts, not published)

This directory contains audit materials for confirmed upstream defects in
NVIDIA RTX Remix (`NVIDIAGameWorks/rtx-remix`, runtime `NVIDIAGameWorks/dxvk-remix`). Nothing here has been published to
GitHub or sent to NVIDIA. The Polish audit report is
[`../audyt-bledow-upstream.md`](../audyt-bledow-upstream.md). Per-patch
verification status (executed on Linux vs static-only vs untested on Windows)
is tracked in [`VERIFICATION.md`](VERIFICATION.md).

## Baselines

- Port baseline: `a64c875458d05553cc050b740ca989a930dd0b3b` (2026-12-14 snapshot).
- Current upstream `origin/main`: `99ef3236bbb03c2a0ed37c672a0ddbc077dc1545` (2026-12-14).
- Every source file touched by the patches is identical between these two
  revisions, so each patch applies cleanly to both.

## Patch series

Each patch is an independent, minimal fix intended to be Windows-compatible
(MSVC and Clang/GCC). All patches were checked individually and sequentially
with `git apply --check` against both `a64c875` and `99ef323`.

| Patch | Finding | Issue | PR draft | Regression test |
|---|---|---|---|---|
| `patches/0001-dxvk-raytracing-initialize-m_isCompiled.patch` | A: uninitialized `DxvkRaytracingPipeline::m_isCompiled` | `issues/issue-01-*.md` | `prs/pr-01-*.md` | `tests/test_uninitialized_atomics.cpp` |
| `patches/0002-dxvk-state-cache-initialize-remix-shader-counter.patch` | B: uninitialized `DxvkStateCache::m_workerCompilingRemixShaders` | `issues/issue-02-*.md` | `prs/pr-01-*.md` | `tests/test_uninitialized_atomics.cpp` |
| `patches/0003-rtx-initializer-support-enable_rtxio-false.patch` | E: `-Denable_rtxio=false` build/runtime break | `issues/issue-03-*.md` | `prs/pr-02-*.md` | build matrix `enable_rtxio=false`; source inspection |
| `patches/0004-rtx-asset-data-manager-filewatch-destruction-order.patch` | G: `AssetDataManager`/`FileWatch` static destruction order | `issues/issue-04-*.md` | `prs/pr-03-*.md` | `tests/test_singleton_destruction_order.cpp` |
| `patches/0005-rtx-texture-manager-stop-async-runners-on-destroy.patch` | H: async runner holds `Rc<DxvkDevice>` cycle | `issues/issue-05-*.md` | `prs/pr-04-*.md` | teardown run with `[N] common device objects` check |
| `patches/0006-d3d9-enable-shader-draw-parameters.patch` | I: D3D9 does not enable `shaderDrawParameters` | `issues/issue-06-*.md` | `prs/pr-05-*.md` | `tests/scan_shader_capability.py` + Validation Layers |
| `patches/0007-d3d11-fix-shader-draw-parameters-feature-field.patch` | I: D3D11 compile error after feature-struct change | `issues/issue-07-*.md` | `prs/pr-05-*.md` | `-Denable_d3d11=true` compile |
| `patches/0008-dxvk-enable-ray-tracing-invocation-reorder-feature.patch` | I: SER extension enabled without Vulkan feature | `issues/issue-08-*.md` | `prs/pr-05-*.md` | Vulkan Validation Layers with HitObject/ReorderThread |
| `patches/0009-util-threadpool-initialize-m_numTasks.patch` | extra: uninitialized `WorkerThreadPool::m_numTasks` | `issues/issue-09-*.md` | `prs/pr-01-*.md` | `tests/test_threadpool_num_tasks.cpp` |
| `patches/0010-cpp-use-parentheses-for-type-sizeof.patch` | extra: MSVC-only `sizeof type` syntax | `issues/issue-10-*.md` | `prs/pr-06-*.md` | GCC/Clang compile |
| `patches/0011-dxvk-adapter-use-vector-for-extension-list.patch` | J: null entries in 43-slot extension table without `_WIN64` | `issues/issue-11-*.md` | `prs/pr-07-*.md` | `tests/test_extension_array_null.cpp` |
| `patches/0012-rtx-option-static-getOptionType.patch` | extra: UB member call before base construction (UBSan) | `issues/issue-12-*.md` | `prs/pr-08-*.md` | UBSan runtime startup/render |
| `patches/0013-util-sha1-skip-empty-update.patch` | extra: `memcpy` null pointer for zero-length SHA1 update (UBSan) | `issues/issue-13-*.md` | `prs/pr-09-*.md` | UBSan runtime startup |
| `patches/0014-rtxdi-temporal-confidence-read-previous-frame-copy.patch` | stage 5: RTXDI temporal reuse reads and writes `ReprojectionConfidence` in one dispatch (cross-pixel race) | `issues/issue-19-*.md` | — | `tools/diag/rtxdi_fix_determinism.sh` (20 runs, raw buffer comparison) |
| `patches/0015-nrd-copy-in-place-radiance-inputs.patch` | stage 5: NRD radiance inputs alias the outputs (RELAX pre-pass reads texels the same dispatch overwrites) | `issues/issue-20-*.md` | — | `tools/diag/rtxdi_fix_determinism.sh` with `RTX_NRD_COPY_INPUT=0/1` (20 runs), `RTX_DIAG_NRD_ALIAS_LOG`, `tools/diag/nrd_copy_lifecycle.sh` (stage 6: default on) |
| `patches/0016-presets-keep-importance-sampled-indirect.patch` | stage 6: graphics presets other than Custom replace an explicitly selected Importance Sampled integrator with SHaRC | `issues/issue-21-*.md` | — | NRC study / `tools/diag/nrc_backend_study.sh` with and without `rtx.graphicsPreset = 4` |

## Stage VI findings (2026-12-15, local drafts only)

Stage VI added four further audit notes (not patches; drafts only, not published):

- `issues/issue-14-nrd-context-instance-destroy.md` — `NRDContext::~NRDContext()`
  did not destroy the NRD instance before unloading the module; fixed in the
  Linux port (device-resource cleanup and plugin/lifecycle shutdown verified).
- `issues/issue-15-nvtt-linux-portability.md` — `omni.flux.nvtt.core` hard-codes
  Windows NVTT/FreeImage DLL loading (`os.add_dll_directory`, `FreeImage.dll`,
  `nvcuda.dll`); Linux port adds native `rtx_texconv` backend and explicit
  BC6H/EXR errors.
- `issues/issue-16-nrd-mathlib-v11-compat.md` — NRD v4.14.0 does not compile
  against official MathLib v11 (`col2` / `GetRow0`); compatibility patch is in
  `tools/patches/nrd-4.14.0-mathlib-compat.patch`.
- `issues/issue-18-ngx-linux-reinit-eventfd-leak.md` — external NVIDIA Linux NGX
  driver leak of six `eventfd` handles per repeated Init/Shutdown1 cycle;
  mitigated by lazy NGX initialization on Linux (lifecycle no-render cycles now
  report `fd_delta=0`).
- `issues/issue-17-wayland-fifo-present-stall.md` — external NVIDIA driver
  620.70.10 Wayland FIFO `vkQueuePresentKHR` stall (reproduced on KDE Plasma
  Wayland; MAILBOX workaround implemented in the native windowed demo).

These remain local drafts for later independent review; nothing was published.

## Tests

Run the reproductions against this checkout:

```bash
docs/upstream-contributions/tests/run_tests.sh
```

Expected on unpatched upstream sources/in-tree headers: 10 passed, 0 failed
(the C++17 uninitialized-atomic, non-Win64 extension table, singleton abort
and in-tree `m_numTasks` tests reproduce the bugs; C++20/`_WIN64`/fixed-model
runs are controls). In this port, patch `0009` is already applied to
`sources/dxvk-remix`, so the default run is expected to show 9 passed, 1 failed
(the in-tree `m_numTasks` test observes the fixed `0` value); use
`EXPECT_FIXED=1` there to expect 10 passed, 0 failed. The standalone model
tests always reproduce their upstream model/control.

For patch application verification:

```bash
for p in docs/upstream-contributions/patches/*.patch; do
  git -C .data/audit-upstream/upstream.git/verify-base apply --check "$PWD/$p"
  git -C .data/audit-upstream/upstream.git/verify-main apply --check "$PWD/$p"
done
```

## Publication status

All files are local drafts. Do not publish them without explicit user approval.

## Stage 5 (2026-12-17, local drafts only)

- `issues/issue-19-rtxdi-reprojection-confidence-race.md` + patch `0014`: a race in
  RTXDI temporal reuse, present since `98314db1` and still in `origin/main 0c86b585`.
- `issues/issue-20-nrd-in-place-denoising-race.md` + patch `0015`: NRD denoises in place;
  the RELAX pre-pass reads neighbouring texels of the image it writes (run-to-run differences of
  the direct specular result). Copying the aliased inputs: 20 → 3 distinct images of 20 runs.
- Status against `0c86b585`: `0005` is superseded by upstream `d4181f42`;
  `0003` needs refreshing (context conflict after the same commit); all
  other patches apply unchanged. Details are in `VERIFICATION.md` ("Stage 5
  verification") and in `../audyt-bledow-upstream.md` §7.

## Stage 6 (2026-12-18, local drafts only)

- `issues/issue-20-*` + patch `0015` updated: the copy is on by default in the port
  (`RTX_NRD_COPY_INPUT=0` disables it); lifecycle verification with validation added.
- `issues/issue-21-presets-replace-importance-sampled.md` + patch `0016`: graphics presets other
  than Custom silently replace an explicitly selected Importance Sampled indirect integrator with
  SHaRC. Applies to `0c86b585` (`git apply --check`).
- Not upstream material: the RTXDI initial-sampling nondeterminism of stage 5 (§3.2 of
  `docs/determinizm-etap5.md`) did not reproduce in stage 6 (164 runs, also with the stage-5
  binary), so no patch is proposed.
