# NRD v4.14.0 does not compile with MathLib v1.3+ (v11) without a compatibility patch

**Status:** draft, not published  
**Component:** `sources/nrd` (NVIDIA-RTX/NRD v4.14.0)  
**Affected:** NRD tag `v4.14.0` with MathLib tag `v11` / ShaderMake commit `674e713`  
**Confidence:** high (reproduced during native Linux build)

## Summary

Building official NRD `v4.14.0` on Linux with the current official MathLib
(`v11`, which provides vector/matrix `operator[]` and `Row(i)` instead of older
`col2`/`GetRow0()` helpers) fails to compile:

- `Source/InstanceImpl.cpp` uses `m_ViewToClip.col2` / `m_WorldToView.col2`;
- `Source/Relax.cpp` uses `float3(m_WorldToView.GetRow0().xyz)` and `GetRow1()`.

MathLib v1.3+ removed/renamed those helpers, so a fresh build of the official
tag with the current MathLib fails. The repository ships
`tools/patches/nrd-4.14.0-mathlib-compat.patch`, which applies on top of
`sources/nrd` v4.14.0 and changes:

```text
col2        -> [2]
GetRow0()   -> Row(0)
GetRow1()   -> Row(1)
```

## Verification on Linux

Reproduced with:

```bash
sources/nrd at v4.14.0
MathLib v11 (official GitHub)
DXC v1.10.2611 linux tarball
ShaderMake 674e713091cf76b4b9c9c67eb094ba3fd440f306
```

After applying the patch, `tools/native/build_nrd.sh` compiles NRD with embedded
SPIR-V (`NRD_EMBEDS_SPIRV_SHADERS=ON`) and installs
`.data/native/nrd/libNRD.so` (SHA-256
`3c7cccdf070a5705c19bdb34b436609dc5254344f4e8620d90f09fb83621c698`).
The runtime loads it via `dlopen` and renders with real NRD dispatch (see
`docs/etap-vi.md`).

## Proposed upstream fix

Update the NRD source to the MathLib v1.3+ APIs (or pin compatible MathLib in
CMake FetchContent) and/or document the required MathLib version range.
