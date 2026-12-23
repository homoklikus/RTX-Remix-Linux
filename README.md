# RTX Remix on Linux (native port)

*Polska wersja: [README.pl.md](README.pl.md)*

An unofficial native Linux port of the NVIDIA RTX Remix Toolkit and the RTX Remix runtime. Both
run natively, without Wine or Proton. The project keeps the Toolkit's interface and features, and
stays compatible with remaster projects made on Windows.

This repository holds the tools, the port patches and the documentation. It does not contain any
NVIDIA source code or binaries. `tools/bootstrap.sh` fetches the upstream sources at pinned
commits and applies the patches.

> **Status: work in progress.** The port is tested on one machine: Debian 13, KDE Plasma on
> Wayland and X11, an NVIDIA GeForce RTX 5090 with driver 620.70.10. Other setups have not been
> verified.

## What works

- **RTX Remix Toolkit** on Kit SDK 110 for Linux: GUI and headless start, project creation, import
  and export, REST API and MCP, ComfyUI integration, and the English and Polish user interface.
- **Native HdRemix viewport** (`HdRemix.so`): a Hydra render delegate for the open-source Remix
  runtime. It supports MDL materials (AperturePBR, Translucent), UsdSkel skinning, particles,
  PointInstancer and a depth AOV.
  - **Device pool (on by default since stage 9):** one Vulkan device is reused when a project is
    reopened or another project is opened. Reopening takes 0.22 s instead of 2.9 s, and the
    NVIDIA driver leak per device (see Known issues) no longer adds up. Turn it off in
    *Preferences → HdRemix Renderer → Device Pool* (after a restart), with
    `--/exts/lightspeed.hydra.remix/devicePool=false` or with `RTX_HDREMIX_DEVICE_POOL=0`.
- **Interface frame rate (Linux only, stage 9):** the Toolkit's main loop is limited to 60 Hz by
  default. *Preferences → HdRemix Renderer → Interface Frame Rate* offers 30 Hz, 60 Hz, 120 Hz and Unlimited. The
  Windows build is unchanged. Measurements of each setting are in `docs/etap-9.md`.
- **Native runtime** (dxvk-remix built for Linux) with:
  - NRD;
  - DLSS Super Resolution, Ray Reconstruction and Frame Generation, using the official NGX
    libraries for Linux;
  - Reflex (`VK_NV_low_latency2`);
  - OpenXR, and OpenVR through `libopenvr_api.so` (SteamVR, or OpenComposite on an OpenXR
    runtime; stage 9);
  - RTX IO, through its own GDeflate path;
  - SHaRC;
  - an **independent Neural Radiance Cache** implementation, with an FP32 backend and a Tensor
    Core backend.
- **Remix API on Linux:** `remixapi_Startup`, `Present` and `Shutdown` with a native X11 or
  Wayland window (`remixapi_LinuxWindow`), presenting into another window through
  `hwndOverride`, and a mode without a swapchain whose image `dxvk_GetExternalSwapchain` returns.
  Hosts can also register their own device (`remixapi_dxvk_RegisterNativeDevice`). The D3D9-only
  entry points (`dxvk_CreateD3D9`, `dxvk_RegisterD3D9Device`, `dxvk_GetVkImage`,
  `dxvk_CopyRenderingOutput` with a D3D9 surface) have no meaning without D3D9; native
  equivalents are listed in `docs/etap-9.md`.
- **Native USD plugins**: `usdg`, `RemixCategories` and `RemixParticleSystem`.
- **Games**: the Windows runtime captures Direct3D 9 games under Wine; the captures open in the
  native Toolkit, where they are edited and packaged as a mod. Tested with RemixSample and with
  two freely available games, Unreal Tournament GOTY and Unreal Gold (OldUnreal patches with the
  Direct3D 9 renderer, `tools/game/`). Whether the mod changes the image in these two games could not be shown (their intro camera
  depends on time), see `docs/etap-9.md`. Proton does not work yet, see Known issues.
- **Test tooling**:
  - an offscreen and a windowed test renderer;
  - a full regression suite;
  - a statistical image reference for NRD;
  - diagnostics for driver issues.

For the full feature comparison with Windows, see `docs/etap-9.md` (stage 9) and
`docs/etap-7.md`, section 7.

## Not available

- **DLSS-NR** (NVIDIA's generative 3D-guided neural rendering): a closed model with no Linux SDK.
  An independent research prototype is described in `docs/neuronowe-ulepszanie-obrazu.md`; it
  does not reach its goal and is not part of the runtime.
- **Native capture of Windows games** without Wine: game capture needs the Windows runtime.

## Repository layout

| Path | Contents |
|---|---|
| `tools/bootstrap.sh` | rebuilds the whole project from scratch: sources, dependencies, build, quick check |
| `tools/port/sources.conf` | pinned upstream repositories, base commits and port branches |
| `patches/dxvk-remix/`, `patches/toolkit-remix/` | the port as `git am` patch series on top of the pinned upstream commits |
| `tools/native/` | build scripts for the native runtime, the shaders, HdRemix and the USD plugins, plus native tests |
| `tools/tests/` | Toolkit and runtime regression tests (`run_full_regression.sh`) |
| `tools/game/` | running Windows games with the Remix runtime under Wine or Proton; OldUnreal game installer |
| `tools/neural/` | the neural image enhancement study (stage 9) |
| `tools/diag/` | diagnostic and statistics scripts, and the builder of the driver report package |
| `docs/` | stage reports, the port report and audits (mostly in Polish) |
| `docs/nvidia/` | driver issue drafts for NVIDIA (English), one per issue; not submitted |
| `docs/upstream-contributions/` | unpublished issue drafts and patches for upstream RTX Remix |

## Building

Requirements:

- git, curl and python3;
- g++ 13 or newer, cmake, ninja and meson;
- glslangValidator and patchelf;
- the Vulkan loader and an NVIDIA driver with ray tracing support;
- Wine, used only as a build-time tool to run NVIDIA's shader compiler. A native Slang build is
  also supported, see `docs/etap-7.md`, section 6.

```bash
tools/bootstrap.sh            # all stages: sources, deps, build, check
tools/bootstrap.sh sources    # clone the pinned upstream repositories and apply the patches
tools/run-toolkit.sh          # start the Toolkit
tools/tests/run_full_regression.sh
```

All large data stays in `./.data` inside the project directory: packages, builds, caches and test
results. The bootstrap downloads the NVIDIA components through NVIDIA's own channels (packman,
NGX). You are responsible for accepting their licence terms. This repository redistributes none
of them.

User documentation (Polish and English): `docs/uzytkownik.md`.

## Known issues

- **NVIDIA driver crash (A1).** A sporadic SIGSEGV happens in a driver-created thread
  (`libnvidia-glcore`) when a device starts. It appears in the Toolkit and in the test renderers.
  Limiting pipeline-compile concurrency in the Toolkit (`compileSafety`) lowers the rate but does
  not remove the crash. Report draft: `docs/nvidia/A1-driver-thread-crash-en.md`.
- **NVIDIA driver leak at device destruction (A3).** Ray tracing pipelines are not freed by
  `vkDestroyDevice`, about 20 MB per destroyed device. With the device pool on, a project reopen
  no longer destroys the device. Report draft: `docs/nvidia/A3-device-destroy-leak-en.md`.
- **NVIDIA driver memory per queue submission (A7).** About 19 bytes of host memory per
  `vkQueueSubmit` stay allocated until the device is destroyed. The Toolkit's growth follows its
  submission rate; the 60 Hz interface limit lowers it (stage 8: 280 MB/h of heap without a limit,
  107 MB/h at 60 Hz). Report draft:
  `docs/nvidia/A7-submit-memory-en.md`.
- **Proton.** Under GE-Proton the Remix bridge starts and the server creates its device, but no
  frame reaches the game window (details in `docs/etap-9.md`). Use Wine for capture.
- **Upstream sky compositor bug, fixed in the port.** The upstream sky compositor left its stencil
  state uninitialised. This made the DXVK state cache grow without limit. Existing
  `*.dxvk-cache` files keep the stale entries and can be deleted.

## Licence

The tools, scripts and documentation in this repository are released under the MIT licence, see
`LICENSE`.

The patches in `patches/` modify third-party code and are distributed under the licence of the
project they apply to:

- `patches/dxvk-remix/`: dxvk-remix, zlib/libpng-style licence (DXVK) and MIT (NVIDIA);
- `patches/toolkit-remix/`: toolkit-remix, Apache License 2.0.

The upstream licence texts are part of those repositories, which `tools/bootstrap.sh` clones.
Optional third-party tools that the tests fetch into `.data` (Monado, the OpenXR SDK,
OpenComposite, Valve's `libopenvr_api.so`, OldUnreal patches) keep their own licences and are not
redistributed.

## Disclaimer

This is an independent community project. It is not affiliated with or endorsed by NVIDIA.
NVIDIA, RTX, RTX Remix, DLSS and Omniverse are trademarks of NVIDIA Corporation. This project
does not circumvent any licence protection. Closed-source NVIDIA components are used only through
their official Linux distributions.
