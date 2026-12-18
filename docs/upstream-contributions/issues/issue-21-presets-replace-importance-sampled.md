# Graphics presets silently replace the Importance Sampled indirect integrator with SHaRC

**Status:** draft, not published  
**Component:** `src/dxvk/rtx_render/rtx_options.cpp` (`applyIndirectPreset` in the graphics preset code)  
**Affected:** stage-6 tree based on upstream `0c86b585` (same code in `0c86b585`); Linux port verified, Windows not tested (the code path is platform independent)  
**Confidence:** high that it happens; medium that it is unintended (see below)

## Summary

`rtx.integrateIndirectMode` documents mode 0 (Importance Sampled) as the reference integration mode
for validating the other modes. `applyIndirectPreset()` keeps ReSTIR GI and NRC when a graphics
preset other than Custom is applied, but sets every other mode to SHaRC (or to ReSTIR GI when SHaRC
is not supported). So with any preset except Custom, a configuration that selects Importance
Sampled renders with SHaRC, and nothing in the log says that the mode was changed.

## How we found it

In our Linux NRC study the "Importance Sampled" baseline gave almost the same images as SHaRC.
Reading the preset code explained it: the study used a preset other than Custom. With
`rtx.graphicsPreset = 4` (Custom), or with the patch, the baseline is really Importance Sampled: in
the interior scene it reaches 40.7 dB PSNR against the converged reference, SHaRC 44.8 dB.

## Is it intended?

Presets are meant to choose the integrator for the user, so replacing the default could be by
design. The default is already SHaRC, though, so the replacement only matters when someone has
picked another mode on purpose; ReSTIR GI and NRC are already kept for that reason. A user who
selects the reference mode to validate the other modes gets SHaRC without notice.

## Proposed fix

Keep an explicitly selected Importance Sampled mode, like ReSTIR GI (patch
`patches/0016-presets-keep-importance-sampled-indirect.patch`, 6 lines). An alternative is to log a
warning when a preset changes the integrator.
