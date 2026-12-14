# D3D9 device does not enable Vulkan 1.1 `shaderDrawParameters` required by Remix sky/dust shaders

**Status:** draft, not published  
**Component:** `src/d3d9/d3d9_device.cpp` (`D3D9DeviceEx::GetDeviceFeatures`, lines 4311-4388)  
**Affected:** baseline `a64c875` and main `99ef323`; release tags `remix-1.0.0` through `remix-1.6.1`  
**Confidence:** high

## Summary

`D3D9DeviceEx::GetDeviceFeatures()` initializes `DxvkDeviceFeatures enabled = {}`
and enables the Vulkan 1.2 fields it needs, but never sets
`enabled.vulkan11Features.shaderDrawParameters`. The field stays `VK_FALSE`,
and `DxvkAdapter::createDevice()` chains `vulkan11Features` into the device
pNext chain with that zero value.

Three compiled Remix SPIR-V vertex shaders declare
`CapabilityDrawParameters` (SPIR-V capability 4427):

- `dust_particles_vertex.spv`
- `sky_dome_raster_vertex.spv`
- `sky_mesh_projected_vertex.spv`

They are used by `RtxSkyCompositor` / `rasterizeSky`. Vulkan Validation Layers
report `VUID-VkShaderModuleCreateInfo-pCode-08740`: module uses
`DrawParameters` capability but the device was created without
`shaderDrawParameters`.

## Reproduction

Scan the generated shader directory:

```bash
python3 docs/upstream-contributions/tests/scan_shader_capability.py .data/native/dxvk-shaders
# SPIR-V modules declaring CapabilityDrawParameters: 3
```

Run RTX Remix with Vulkan Validation Layers enabled
(`DXVK_ENABLE_VALIDATION_LAYERS=1`) on the D3D9 path; validation reports
`VUID-VkShaderModuleCreateInfo-pCode-08740` when the sky/dust pipelines are
created.

## Port status

Applied in the Linux port commit `b2b8260`. The D3D9 backend is not compiled
or executed by the native Linux test harness, so validation of this patch is
static (upstream source/feature consistency) plus the SPIR-V capability scan;
Windows/D3D9 execution was not available.

## Proposed fix

`patches/0006-d3d9-enable-shader-draw-parameters.patch` adds
`enabled.vulkan11Features.shaderDrawParameters = VK_TRUE;` in
`D3D9DeviceEx::GetDeviceFeatures()`, matching D3D11's intent
(`d3d11_device.cpp:1930`). Windows-compatible; feature support is checked by
`DxvkAdapter::checkFeatureSupport` (`dxvk_adapter.cpp:301-302`).

## Milestone-1 verification (2026-12-14)

Milestone-1: patch applied locally in `b2b8260`; SPIR-V scan still confirms 3 DrawParameters modules. D3D9 path is not built on Linux, so this remains static-only until Windows validation. Status: awaiting independent review.
