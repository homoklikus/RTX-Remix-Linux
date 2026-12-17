# RTXDI temporal reuse reads and writes `ReprojectionConfidence` in the same dispatch (data race)

Local draft, not published.

## Component and files

- `src/dxvk/shaders/rtx/algorithm/rtxdi/rtxdi_temporal_history.slangh`,
  `rtxdiStoreTemporalReprojection()` (called by `rtxdi_temporal_reuse.comp.slang`)
- Consumers: `src/dxvk/shaders/rtx/pass/rtxdi/rtxdi_spatial_reuse.comp.slang` (sample count
  selection) and the spatial selection prepass.
- Host side: `src/dxvk/rtx_render/rtx_rtxdi_rayquery.cpp`, `rtx_resources.{h,cpp}`.

## Cause

Each thread of the temporal reuse dispatch does

```
current = ReprojectionConfidence[temporalSamplePixelPos];   // last frame, reprojected pixel
ReprojectionConfidence[pixelCoordinate] = min(current + 1/16, 1);
```

on the same `RWTexture2D`. `temporalSamplePixelPos` is another pixel whenever there is motion
or a jittered reprojection, and that pixel may already have been written by another thread of
this dispatch. Whether a thread reads last frame's value or this frame's (already incremented)
value depends on GPU scheduling. There is no barrier that could order threads inside one
dispatch, so this is not a Vulkan synchronization error that validation can report; it is a
data race in the algorithm's storage scheme. The intended semantics (a per-pixel history
length carried along the reprojection, as the name and the `+ 1/kReprojectionConfidenceHistoryLength`
step show) require last frame's value.

## When it changes the image

`rtxdi_spatial_reuse` reads the confidence (3x3 average) only when
`rtx.di.spatialSamples != rtx.di.disocclusionSamples`. The Ray Reconstruction path tracer preset
sets both to 2, so the image is unaffected there. The default/NRD preset uses 2 and 4, so the
race changes the number of spatial samples per pixel and therefore the direct lighting.

## Evidence (RTX 5090, driver 620.70.10, Linux port; the shader code is identical to upstream)

- Raw dumps of 47 intermediate images after frames 1/2/10/40: in repeated runs of the same
  binary, only `m_reprojectionConfidence` differs (from frame 2, values in steps of 1/16) when
  the image is otherwise deterministic (DLSS-RR preset, equal sample counts).
- With unequal sample counts (NRD / no denoiser / reference accumulation): the first image that
  differs between identical runs is `m_primaryDirectDiffuseRadiance` /
  `m_primaryDirectSpecularRadiance` already in frame 1 (4–26 pixels); every G-buffer image is
  bit-identical. The difference propagates to the final image.

## Introduced

Present since the first public release (`98314db1` "RTX Remix!", 2023-04-05); the line was last
touched by `8b31054d` (REMIX-3500, 2026-10-26). Still present in `origin/main` `0c86b585`
(2026-12-16).

## Impact

Linux and Windows alike (same shaders): non-deterministic direct lighting with the NRD /
default presets and in reference (accumulation) mode, double-counted history length, and
regression tests that cannot compare images exactly in those modes.

## Minimal fix

`patches/0014-rtxdi-temporal-confidence-read-previous-frame-copy.patch` (applies to
`origin/main` 0c86b585): temporal reuse reads a copy of last frame's confidence
(`ReprojectionConfidencePrevious`, new binding 69) taken with `copyImage` right before the
dispatch; it writes the current values as before. A copy (not swapping two images) keeps last
frame's values for pixels the dispatch does not write (sparse rendering), which is the original
behavior for those pixels. Cost: one R16F image at the downscaled resolution and one copy per
frame.

## Reproducer and regression test

`tools/diag/rtxdi_fix_determinism.sh <out> 20 name=<binary>` renders each configuration 20 times
with a constant frame time (`RTX_FRAME_TIME_DELTA_MS=16.667`) and counts distinct images; raw
buffer comparison with `OFFSCREEN_DUMP_RAW_DIR/FRAMES` (offscreen renderer of the Linux port).
Criterion: configurations without other non-deterministic stages give one distinct image in
20 runs.

## Confidence

High for the race itself (code inspection plus buffer-level measurements). Results after the
fix: see the stage-5 report.
