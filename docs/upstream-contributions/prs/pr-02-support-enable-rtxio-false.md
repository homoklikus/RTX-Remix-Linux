# PR draft: Support building and running with `-Denable_rtxio=false`

**Status:** draft, not published  
**Issue:** `issues/issue-03-enable-rtxio-false-build-and-startup.md`  
**Patch:** `0003`  
**Confidence:** high

## Summary

`meson_options.txt:55` offers `enable_rtxio=false`, but the tree does not
compile in that configuration: `pCommon` and `startAsync()` are inside
`#ifdef WITH_RTXIO` although used/needed outside it, and `AsyncRunner_RTXIO`
references are not guarded. If only `pCommon` is hoisted, the texture manager
is never started, leaving textures in `kQueuedForUpload` and hitting the assert
in `scheduleTextureLoad()`.

## Changes

- `src/dxvk/rtx_render/rtx_initializer.cpp`: declare `pCommon` before the
  `#ifdef`; always call `getTextureManager().startAsync()` before asset loading.
- `src/dxvk/rtx_render/rtx_texture_manager.cpp`: guard `m_asyncThread_rtxio`
  initialization, startup, destruction, queueAdd and upload paths with
  `#ifdef WITH_RTXIO`.

## Testing

Build matrix with `-Denable_rtxio=false` (previously failed compilation) and
default `enable_rtxio=true` regression build. Runtime smoke test: ensure
`startAsync()` creates the non-RTXIO `AsyncRunner`, textures leave
`kQueuedForUpload`, and the queue assertion is not hit.

## Compatibility

Windows/MSVC and Linux/GCC/Clang; no behavior change for default builds.
