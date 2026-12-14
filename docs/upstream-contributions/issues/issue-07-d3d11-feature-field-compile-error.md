# D3D11 build fails: `enabled.shaderDrawParameters` field does not exist

**Status:** draft, not published  
**Component:** `src/d3d11/d3d11_device.cpp:1930`  
**Affected:** baseline `a64c875` and main `99ef323`; release tags `remix-1.0.0` through `remix-1.6.1`  
**Confidence:** high

## Summary

`D3D11Device::GetDeviceFeatures()` contains:

```cpp
enabled.shaderDrawParameters.shaderDrawParameters = VK_TRUE;
```

But `DxvkDeviceFeatures` (`dxvk_device_info.h:41-64`) has no
`shaderDrawParameters` member; the field lives inside
`VkPhysicalDeviceVulkan11Features`:

```cpp
enabled.vulkan11Features.shaderDrawParameters = VK_TRUE;
```

The D3D11 backend therefore fails to compile whenever it is enabled
(`-Denable_d3d11=true`), which is not covered by the default D3D9-only CI build.
The stale field name is also inconsistent with the D3D9 patch above.

## Reproduction

Configure with `-Denable_d3d11=true` and compile `d3d11_device.cpp`. The compiler
reports `'struct dxvk::DxvkDeviceFeatures' has no member named
'shaderDrawParameters'`. The audit's Linux port did not build D3D11, and the
line remains unchanged there.

## Port status

Applied in the Linux port commit `3d657ea`; D3D11 is not built in the native
Linux harness, so this change is verified statically (field/type consistency)
and remains untested on Windows/D3D11.

## Proposed fix

`patches/0007-d3d11-fix-shader-draw-parameters-feature-field.patch` changes the
line to `enabled.vulkan11Features.shaderDrawParameters = VK_TRUE;`. Trivial,
Windows/MSVC safe.

## Milestone-1 verification (2026-12-14)

Milestone-1: patch applied locally in `3d657ea`; D3D11 is not built on Linux. Remains static-only until Windows D3D11 build. Status: awaiting independent review.
