# NVIDIA Wayland Vulkan FIFO present stalls in vkQueuePresentKHR on first frame

**Status:** draft, not published (external driver/WSI finding, not an rtx-remix patch)  
**Component:** NVIDIA Linux Vulkan Wayland WSI (`libnvidia-glcore.so`, driver 620.70.10)  
**Environment:** KDE Plasma Wayland, RTX 5090, Wayland `xdg-shell` surface created from `wl_display`/`wl_surface`  
**Confidence:** reproducible 100% with the native windowed demo; workaround verified

## Summary

When the Linux windowed RTX Remix demo (`tools/native/remix_windowed_render`)
creates a `VkSwapchainKHR` with `VK_PRESENT_MODE_FIFO_KHR` on a Wayland surface,
the first `vkQueuePresentKHR` never returns:

- main thread blocks in `DxvkDevice::waitForSubmission` (expected, waiting for present status);
- the DXVK submit thread blocks inside `vkQueuePresentKHR` ->
  `libnvidia-glcore` -> `wl_display_dispatch_queue` -> `poll()` on the Wayland fd;
- `WAYLAND_DEBUG=client` shows the driver creating the swapchain buffers
  (`zwp_linux_dmabuf_v1` / `wp_linux_drm_syncobj_manager_v1` imports) but
  no `wl_surface.attach`/`commit` before it blocks;
- forcing `VK_PRESENT_MODE_MAILBOX_KHR` (`RTX_WSI_VSYNC=0`) completes
  immediately and presents 30/30 frames, screenshots and clean shutdown work.

The same binary on X11/XWayland with FIFO works (30+ frames, resize, screenshot,
clean shutdown), so the issue is specific to NVIDIA's Wayland FIFO present path.

## Reproduction

```bash
# hangs (timeout 25s, backtrace captured with run_with_backtrace.py)
tools/native/run_with_backtrace.py --timeout 25 --bt /tmp/wl-fifo --log /tmp/wl-fifo.log -- \
  .data/native/dxvk-core/remix_windowed_render 640 360 30 --wayland
# backtrace: DxvkSubmissionQueue::submitCmdLists -> Presenter::presentImage
#            -> vkQueuePresentKHR -> libnvidia-glcore -> wl_display_dispatch_queue
```

## Port workaround

`remix_windowed_render` selects `MAILBOX` by default on Wayland (with explicit
app-side 60 Hz pacing for interactive mode) and keeps FIFO on X11; the env
override `RTX_WSI_VSYNC=1` still requests FIFO for testing.
`docs/etap-vi.md` documents this as a driver limitation. This appears related to
the known Wayland FIFO frame-callback stall (see NVIDIA developer forum
threads on `vkQueuePresentKHR` waiting for frame callbacks), but was reproduced
here on KDE Plasma Wayland and captured with full thread stacks.

No upstream RTX Remix patch is proposed for this external driver issue.
