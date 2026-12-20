# RTX Remix on Linux (native port)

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
- **Native runtime** (dxvk-remix built for Linux) with:
  - NRD;
  - DLSS Super Resolution, Ray Reconstruction and Frame Generation, using the official NGX
    libraries for Linux;
  - Reflex (`VK_NV_low_latency2`);
  - OpenXR;
  - RTX IO, through its own GDeflate path;
  - SHaRC;
  - an **independent Neural Radiance Cache** implementation, with an FP32 backend and a Tensor
    Core backend.
- **Native USD plugins**: `usdg`, `RemixCategories` and `RemixParticleSystem`.
- **Test tooling**:
  - an offscreen and a windowed test renderer;
  - a full regression suite;
  - a statistical image reference for NRD;
  - diagnostics for driver issues.

For the full feature comparison with Windows, see `docs/etap-7.md`, section 7. For the remaining
gaps, see the same section: DLSS-NR, OpenVR (OpenXR works) and native game capture without Wine.

## Repository layout

| Path | Contents |
|---|---|
| `tools/bootstrap.sh` | rebuilds the whole project from scratch: sources, dependencies, build, quick check |
| `tools/port/sources.conf` | pinned upstream repositories, base commits and port branches |
| `patches/dxvk-remix/`, `patches/toolkit-remix/` | the port as `git am` patch series on top of the pinned upstream commits |
| `tools/native/` | build scripts for the native runtime, the shaders, HdRemix and the USD plugins, plus native tests |
| `tools/tests/` | Toolkit and runtime regression tests (`run_full_regression.sh`) |
| `tools/diag/` | diagnostic and statistics scripts, and the builder of the driver report package |
| `docs/` | stage reports, the port report and audits (mostly in Polish), and the driver report (English) |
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

## Known issues

- **NVIDIA driver crash (A1).** A sporadic SIGSEGV happens in a driver-created thread
  (`libnvidia-glcore`) when a device starts. It appears in the Toolkit and in the test renderers.
  Limiting pipeline-compile concurrency in the Toolkit (`compileSafety`) lowers the rate but does
  not remove the crash. Details and a reproducer: `docs/nvidia-driver-crash-report-en.md`.
- **NVIDIA driver memory leak.** Ray tracing pipelines are not freed by `vkDestroyDevice`, which
  costs about 20 MB per project reopen. A plain Vulkan reproducer is included.
- **Toolkit memory growth.** Memory keeps growing during long sessions, mostly in Kit and the
  Toolkit themselves.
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

## Disclaimer

This is an independent community project. It is not affiliated with or endorsed by NVIDIA.
NVIDIA, RTX, RTX Remix, DLSS and Omniverse are trademarks of NVIDIA Corporation. This project
does not circumvent any licence protection. Closed-source NVIDIA components are used only through
their official Linux distributions.
