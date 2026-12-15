# NVIDIA Linux NGX leaks eventfd handles across repeated Init/Shutdown1 cycles

**Status:** draft, not published (external NVIDIA driver/SDK finding)  
**Component:** `libnvidia-ngx.so.1` / `libnvidia-ml.so.1` loaded by `NVSDK_NGX_VULKAN_Init` (driver 620.70.10)  
**Environment:** Linux x86_64, RTX 5090, 620.70.10, static `libnvsdk_ngx.a` + NGX feature libs 310.9.16  
**Confidence:** reproduced by `strace` and lifecycle counter; workaround verified

## Summary

When an application creates and destroys a Vulkan device repeatedly in one process
and calls `NVSDK_NGX_VULKAN_Init` / `NVSDK_NGX_VULKAN_Shutdown1` per device, the
NVIDIA Linux NGX runtime creates six `eventfd(0, EFD_CLOEXEC)` descriptors per
initialization and does not close them on `Shutdown1` (which returns
`NVSDK_NGX_Result_Success`). The lifecycle test `--scenario cycles` with a
`RtxContext` (no rendered frame) measured:

```text
3 cycles: fd_baseline=28 fd_final=46 fd_delta=18  (6 fds / cycle)
100 cycles: fd_delta=600, RSS growth ~206 MiB
```

`strace -f -e trace=openat,close,eventfd2,...` attributes the descriptors to the
`rtx-initialize-ngx` initialization thread: after `openat(.../libnvidia-ngx.so.1)`,
`openat(.../libnvidia-ml.so.1)`, the driver creates `eventfd2(0, EFD_CLOEXEC)`
and never closes it. When the feature libraries next to the executable were
absent, the leak dropped (2 fds/cycle), confirming it is tied to the NGX
capability/feature library initialization inside the driver rather than to
`rtx_file_watch_linux.cpp` (`FileWatch` uses `eventfd(..., EFD_NONBLOCK |
EFD_CLOEXEC)`, which closes cleanly).

## Port workaround

`NGXContext` in `rtx_ngx_wrapper_linux.cpp` now starts NGX initialization lazily
inside `waitForInitialization()` (called on the first ray-traced frame or
explicit feature use) instead of in the constructor. Device creation/destruction
without rendering no longer invokes the driver NGX allocation, so:

```text
3 cycles: fd_baseline=18 fd_final=18 fd_delta=0 RSS growth 17.7 MiB
```

Rendering paths (offscreen NRD/DLSS SR/DLSS RR, HdRemix plugin, windowed demo)
still initialize NGX on first frame and were verified to produce distinct
images. An application that repeatedly renders with a new device in the same
process can still observe the external driver leak; the clean fix is on the
driver/SDK side (release the internal eventfds in `NVSDK_NGX_VULKAN_Shutdown1`).
