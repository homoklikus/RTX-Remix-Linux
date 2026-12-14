# `-Denable_rtxio=false` does not compile and does not start the texture manager

**Status:** draft, not published  
**Component:** `src/dxvk/rtx_render/rtx_initializer.cpp`, `src/dxvk/rtx_render/rtx_texture_manager.cpp`  
**Affected:** baseline `a64c875` and main `99ef323`; release tags `remix-1.0.0` through `remix-1.6.1`  
**Introduced:** `e1b727c9` (2025-03-05)  
**Confidence:** high

## Summary

`meson_options.txt:55` exposes `option('enable_rtxio', type : 'boolean', value : true)`.
When it is set to `false`, `WITH_RTXIO` is not defined (`meson.build:114-117`).
There are two defects:

1. **Compile break in `RtxInitializer::initialize()`**
   (`rtx_initializer.cpp:72-79`): the declaration
   `DxvkObjects* pCommon = m_device->getCommon();` and
   `pCommon->getTextureManager().startAsync();` are inside
   `#ifdef WITH_RTXIO`, but `pCommon` is used unconditionally later (lines
   117-143). With RTXIO disabled the file does not compile.
2. **Incomplete RTXIO guards in `RtxTextureManager`**
   (`rtx_texture_manager.cpp:942-970, 1010-1017, 1045-1050`): even after moving
   the declaration, `AsyncRunner_RTXIO` is only defined under `WITH_RTXIO`
   (`rtx_texture_manager.cpp:608-808`), while `startAsync()`, the destructor,
   `scheduleTextureLoad()` and `submitTexturesToDeviceLocal()` reference it
   unconditionally and therefore still fail to compile without RTXIO.
3. **Runtime regression if only `pCommon` is moved**: `startAsync()` remains
   inside `#ifdef WITH_RTXIO`. With RTXIO disabled no async runner is created,
   `scheduleTextureLoad()` leaves textures in `kQueuedForUpload`, and the
   queue assertion fires; no replacement textures reach GPU memory.

## Reproduction

Configure with `-Denable_rtxio=false` and build `dxvk`/`d3d9`. The build fails at
`rtx_initializer.cpp` because `pCommon` is undeclared. Moving only the
declaration exposes the `AsyncRunner_RTXIO` incomplete-type errors; moving
`pCommon` and leaving `startAsync()` under the guard reproduces the runtime
`assert(0)` / unqueued textures.

## Proposed fix

`patches/0003-rtx-initializer-support-enable_rtxio-false.patch`:

- hoists `DxvkObjects* pCommon = m_device->getCommon();` before the `#ifdef`;
- moves `pCommon->getTextureManager().startAsync();` outside the `#ifdef`;
- guards every `AsyncRunner_RTXIO` member reference with `#ifdef WITH_RTXIO`
  in `rtx_texture_manager.cpp`.

Windows and Linux compatible, no change for the default `enable_rtxio=true`
configuration.

## Milestone-1 verification (2026-12-14)

Milestone-1 Linux runtime: native build without `WITH_RTXIO` compiled all 232 modules; lifecycle tests start and stop the non-RTXIO texture runner in 100 cycles. Full Meson `-Denable_rtxio=false` Windows build not run. Status: awaiting independent review.
