# PR draft: Enable required Vulkan features (shaderDrawParameters, SER, D3D11 fix)

**Status:** draft, not published  
**Issues:** `issues/issue-06-d3d9-shader-draw-parameters.md`,
`issues/issue-07-d3d11-feature-field-compile-error.md`,
`issues/issue-08-ser-feature-not-enabled.md`  
**Patches:** `0006`, `0007`, `0008`  
**Confidence:** high

## Summary

Three related Vulkan device-feature defects:

1. D3D9 never enables `vulkan11Features.shaderDrawParameters`, but Remix sky
   and dust vertex shaders use SPIR-V `DrawParameters` (`VUID-VkShaderModuleCreateInfo-pCode-08740`).
2. D3D11 references removed field `enabled.shaderDrawParameters`, so
   `-Denable_d3d11=true` fails to compile.
3. `VK_NV_ray_tracing_invocation_reorder` is added to device extensions and its
   properties are queried, but `VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV`
   is never queried/chained, so `rayTracingInvocationReorder` remains disabled
   even though runtime code enables SER shaders based on extension presence.

## Changes

- `src/d3d9/d3d9_device.cpp`: enable
  `enabled.vulkan11Features.shaderDrawParameters = VK_TRUE`.
- `src/d3d11/d3d11_device.cpp`: fix field to
  `enabled.vulkan11Features.shaderDrawParameters = VK_TRUE`.
- `src/dxvk/dxvk_device_info.h`: add
  `VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV nvRayTracingInvocationReorder`.
- `src/dxvk/dxvk_adapter.cpp`: query the SER feature when supported, copy the
  supported value in `createDevice()`, and chain the feature struct into pNext
  when the extension is enabled.

## Testing

- `tests/scan_shader_capability.py` finds 3 SPIR-V modules with
  `CapabilityDrawParameters` (`dust_particles_vertex`, `sky_dome_raster_vertex`,
  `sky_mesh_projected_vertex`).
- D3D9 + Validation Layers: no `VUID-VkShaderModuleCreateInfo-pCode-08740`.
- D3D11 build with `-Denable_d3d11=true` compiles.
- SER-capable driver with Validation Layers: no feature-not-enabled error for
  `HitObject`/`ReorderThread`; behavior unchanged if extension is absent.

## Compatibility

Windows/MSVC and GCC/Clang; no behavior change on unsupported hardware.
