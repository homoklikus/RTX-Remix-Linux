# NRD denoises in place: RELAX pre-pass reads texels that the same dispatch overwrites

**Status:** draft, not published  
**Component:** `src/dxvk/rtx_render/rtx_nrd_context.cpp` (`NRDContext::dispatch`), caller `RtxContext::dispatchDenoise`  
**Affected:** stage-5 tree based on upstream `0c86b585`; Linux port verified, Windows not tested (the code path is platform independent)  
**Confidence:** high

## Summary

Remix passes the same image as NRD input and output: `IN_DIFF_RADIANCE_HITDIST` and
`OUT_DIFF_RADIANCE_HITDIST` (and the specular pair) are bound to one texture. NRD dispatches
that read neighbouring input texels while writing the output, such as the RELAX pre-pass with a
non-zero blur radius, then read values that other threads of the same dispatch have already
replaced. The result depends on GPU thread scheduling.

In the default settings the direct-light denoiser has `diffusePrepassBlurRadius = 0` and a
non-zero specular pre-pass radius, so only the specular result of the direct denoiser varies
from run to run; with one combined denoiser instance the output is deterministic.

## Evidence

* A diagnostic log of the resource types bound per NRD dispatch (our option
  `RTX_DIAG_NRD_ALIAS_LOG=1`) reports, for `RELAX_DiffuseSpecular - Pre-pass`, reads of resource
  types 7/8 (`IN_DIFF/IN_SPEC_RADIANCE_HITDIST`) and writes of types 19/20
  (`OUT_DIFF/OUT_SPEC_RADIANCE_HITDIST`) of the same images.
* 20 independent runs of the same frame (fixed frame time, empty history, NRD at native
  resolution): 20 distinct images, 0.26 % of pixels vary. With the inputs copied before the NRD
  dispatches: 3 distinct images, 0.002 % of pixels vary. Distance to a converged path-traced
  reference improves from 35.07 to 35.33 dB PSNR (DLSS-SR + NRD: 35.98 to 36.49 dB).
* The copy costs two image copies per denoiser per frame; at 1920x1080 the frame-time change was
  within run-to-run noise (4.35-4.43 ms without, 4.21-4.57 ms with).

## Proposed fix

Before the NRD dispatches, copy every radiance input whose image is also the corresponding
output into a scratch image and bind the copy as the input (patch
`patches/0015-nrd-copy-in-place-radiance-inputs.patch`). The copy has to be made after
`prepareResources()`, because a resolution change there calls `destroyResources()`.

The patch keeps the copy behind `RTX_NRD_COPY_INPUT=1` because enabling it changes the
reference images of our tests; an upstream version should make it unconditional (or allocate
separate output images, which avoids the copy but needs changes in the callers).
