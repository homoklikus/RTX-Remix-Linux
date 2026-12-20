# Sky compositor leaves the stencil state uninitialised: endless pipeline variants and state cache growth

**Status:** draft, not published  
**Component:** `src/dxvk/rtx_render/rtx_sky_compositor.cpp` (introduced in `25d06ac6`, "Remix API 0.7 ... API sky layers"; same code in upstream `0c86b585`)  
**Affected:** every platform (the code is platform independent); found and verified on the Linux port  
**Confidence:** high

## Summary

The common pipeline setup of the sky compositor declares `DxvkDepthStencilState depthStencil;`
without an initialiser and sets only the depth fields. `stencilOpFront` and `stencilOpBack` keep
whatever is on the stack. DXVK stores the full depth-stencil state in the graphics pipeline key,
also when the stencil test is disabled, so the sky pass asks for a new pipeline whenever the stack
contents differ. Each new variant is compiled at run time and written to the DXVK state cache, and
every later device creation prewarms all of them.

## Evidence

- Toolkit (HdRemix) state cache `kit.dxvk-cache`: 35,409 of 35,483 entries belong to one
  vertex/fragment shader pair (the sky compositor) and differ only in the stencil bytes; the file
  grew from about 9,600 to 35,483 entries in two days of tests.
- Windowed test renderer cache: all 1,395 entries are this pair; about 4 new entries per start with
  the same binary and scene.
- While a new variant compiles, `RtxContext` skips path tracing (`asyncShaderCompilationActive`);
  in two Toolkit test runs the shader compilation count stayed at 1 for more than 3,000 frames and
  the viewport showed a stale image.
- With the fix (one line): the windowed renderer cache stays at 1 entry over 19 starts; a fresh
  Toolkit cache stays at 57 entries over 3 test sessions (147 devices); the Toolkit test session
  time dropped from about 311 s to 153 s and no capture had to wait for shader compilation.
  Rendered images are bit-identical (offscreen regression, 20 runs, Vulkan validation clean).

## Proposed fix

Value-initialise the state (`DxvkDepthStencilState depthStencil = {};`), patch
`patches/0017-sky-compositor-value-initialise-depth-stencil-state.patch`. Existing state cache
files keep the stale entries; they could be invalidated by a cache version bump or simply deleted.
DXVK could additionally normalise the stencil state in the pipeline key when the stencil test is
off, which would make such bugs harmless.
