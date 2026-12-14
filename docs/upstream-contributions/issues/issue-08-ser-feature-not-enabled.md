# `VK_NV_ray_tracing_invocation_reorder` extension is enabled without its feature struct

**Status:** draft, not published  
**Component:** `src/dxvk/dxvk_adapter.cpp`, `src/dxvk/dxvk_device_info.h`  
**Affected:** baseline `a64c875` and main `99ef323`; release tags `remix-1.0.0` through `remix-1.6.1`  
**Confidence:** high

## Summary

`DxvkAdapter::createDevice()` includes
`devExtensions.nvRayTracingInvocationReorder` in the device extension list
(`dxvk_adapter.cpp:390`) and queries
`VkPhysicalDeviceRayTracingInvocationReorderPropertiesNV`
(`dxvk_adapter.cpp:1129-1132`). However, no
`VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV` struct is ever queried
in `queryDeviceFeatures()` or chained into `VkDeviceCreateInfo` in
`createDevice()`. The `rayTracingInvocationReorder` feature is therefore
disabled at the Vulkan device level even when the extension is present.

Runtime code checks only extension presence and the properties hint
(`rtx_context.cpp:1742-1746`) and enables SER shaders
(`HitObject`/`ReorderThread` builtins), causing a Vulkan feature-not-enabled
validation error and undefined behavior/unavailable SER on drivers that expose
the extension.

Related upstream PR #120 only handled explicit SER capability during shader
compilation; it did not add the device feature.

## Reproduction

Enable Vulkan Validation Layers on a driver supporting
`VK_NV_ray_tracing_invocation_reorder` with SER enabled in Remix options. The
extension is listed as enabled, but validation reports the used
`rayTracingInvocationReorder` feature was not enabled; shader modules using
`HitObject`/`ReorderThread` fail validation.

## Port status

The earlier local workaround from `8ea189e` (transient query inside
`createDevice`) was replaced by the upstream-style `DxvkDeviceFeatures` field,
query, copy and pNext chaining in commit `9dd6721`.

## Proposed fix

`patches/0008-dxvk-enable-ray-tracing-invocation-reorder-feature.patch`:

- adds `VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV nvRayTracingInvocationReorder`
  to `DxvkDeviceFeatures`;
- queries it in `DxvkAdapter::queryDeviceFeatures()` when the extension is
  supported;
- copies the supported boolean in `createDevice()` and chains the feature
  struct into `enabledFeatures.core.pNext` when the extension is enabled.

Windows-safe; preserves behavior when the extension is absent.

## Milestone-1 verification (2026-12-14)

Milestone-1 Linux runtime: upstream-style patch applied in `9dd6721` (replaces temporary `8ea189e`); runtime logs `Shader Execution Reordering: supported/enabled`, Vulkan Validation Layers report 0 errors/VUID across lifecycle tests and a full 640x360x40 render. Windows not executed. Status: awaiting independent review.
