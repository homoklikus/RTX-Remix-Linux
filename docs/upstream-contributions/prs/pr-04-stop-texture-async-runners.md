# PR draft: Stop texture manager async runners during device teardown

**Status:** draft, not published  
**Issue:** `issues/issue-05-texture-manager-async-runner-device-cycle.md`  
**Patch:** `0005`  
**Confidence:** high

## Summary

`RtxTextureManager`'s async workers (`AsyncRunner` and `AsyncRunner_RTXIO`)
own `Rc<DxvkDevice>` references through `DxvkStagingBuffer`/members, while
`DxvkObjects::onDestroy()` never stops them. This reference cycle prevents
`DxvkDevice` destruction during shutdown and lets worker threads outlive static
data. Commit `9c9097e0` fixed a hang in `~AsyncRunner` but did not break the
cycle.

## Changes

- Add `RtxTextureManager::onDestroy()` deleting/null-ing both async runners
  (RTXIO guarded).
- Call `m_textureManager->onDestroy()` from `DxvkObjects::onDestroy()` before
  denoiser/NGX teardown.
- Keep destructor idempotent via the same helper.

## Testing

Device create/RTX init/shutdown test, checking that `DxvkDevice` refcount drops
to zero and the `[N] common device objects were not disposed of` diagnostic is
not emitted. On Linux this removed a shutdown hang/leak and complemented the
host shutdown fix.

## Compatibility

Windows/MSVC and Linux/GCC/Clang; works with `enable_rtxio=true/false`.
