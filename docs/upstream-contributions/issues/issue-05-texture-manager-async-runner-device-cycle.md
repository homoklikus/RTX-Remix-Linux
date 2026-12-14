# Texture manager async runners keep `Rc<DxvkDevice>` alive after `DxvkObjects::onDestroy()`

**Status:** draft, not published  
**Component:** `src/dxvk/rtx_render/rtx_texture_manager.{h,cpp}`, `src/dxvk/dxvk_device.cpp`  
**Affected:** baseline `a64c875` and main `99ef323`; release tags `remix-1.0.0` through `remix-1.6.1`  
**Introduced:** `e1b727c9` (2025-03-05)  
**Confidence:** high

## Summary

`RtxTextureManager::startAsync()` creates `AsyncRunner` or `AsyncRunner_RTXIO`.
Both hold a reference to the device:

- `AsyncRunner` contains `DxvkStagingBuffer m_synchronousAlloc`, and
  `DxvkStagingBuffer` holds `Rc<DxvkDevice> m_device`
  (`dxvk_staging.h:54`, `rtx_texture_manager.cpp:958-964`);
- `AsyncRunner_RTXIO` stores `Rc<DxvkDevice> m_device` directly.

`DxvkObjects::onDestroy()` (`dxvk_device.cpp:605-627`) destroys scene objects,
geometry initializer, denoisers and NGX, but never stops the texture manager's
async runners. The runner thread and its `DxvkStagingBuffer` keep an
`Rc<DxvkDevice>` reference, forming a reference cycle. Consequently the
`DxvkDevice` is not destroyed, worker threads outlive static objects, and
teardown can hang or leak; the `[N] common device objects were not disposed of`
message is emitted. Upstream commit `9c9097e0` fixed a shutdown hang inside
`~AsyncRunner`, but not this device-retention cycle.

## Reproduction

Create a native or D3D9 device, start RTX (calls `RtxInitializer::initialize()`
-> `startAsync()`), shut down the device, and observe that `DxvkDevice` is never
destroyed / `CommonDeviceObject` count remains non-zero at exit. In the Linux
port this was seen as retained contexts and worker threads accessing statics
after destruction (also connected to the AddressSanitizer UAF in finding F of
the audit report).

## Proposed fix

`patches/0005-rtx-texture-manager-stop-async-runners-on-destroy.patch` adds
`RtxTextureManager::onDestroy()` to delete and null both runners (with the
`WITH_RTXIO` guard), keeps the destructor working without duplicate deletion,
and calls `m_textureManager->onDestroy()` from `DxvkObjects::onDestroy()` before
denoiser shutdown. Windows-safe and independent of the RTXIO build option.

## Milestone-1 verification (2026-12-14)

Milestone-1 Linux runtime: adopted in local commit `568bbd1`; 100 lifecycle cycles and active-worker shutdowns produced no `common device objects were not disposed of` diagnostics. Upstream `9c9097e0` shutdown-hang path not re-executed on Windows. Status: awaiting independent review.
