# MSVC-only `sizeof type` syntax breaks GCC/Clang builds

**Status:** draft, not published  
**Component:** `public/include/remix/remix.h`, `src/d3d9/d3d9_rtx.cpp`, `src/dxso/dxso_compiler.cpp`, `src/dxvk/rtx_render/rtx_asset_replacer.cpp`, `src/dxvk/rtx_render/rtx_remix_api.cpp`, `bridge/src/util/util_remixapi.cpp`  
**Affected:** baseline `a64c875` and main `99ef323`; public header occurrence introduced `178d48f1` (2026-02-20) and present in `remix-1.5.0` through `remix-1.6.1`; internal occurrences already present in `remix-1.0.0`  
**Confidence:** high

## Summary

Standard C++ requires parentheses around a type-id operand of `sizeof`, e.g.
`sizeof(uint64_t)`. MSVC accepts `sizeof type` as an extension; GCC and Clang
reject it. Upstream contains multiple such occurrences:

- `public/include/remix/remix.h:731`: `static_assert(sizeof remixapi_InstanceInfoGpuInstancingEXT == 32);`
- `src/d3d9/d3d9_rtx.cpp:174`: `sizeof CapturedVertex`
- `src/dxso/dxso_compiler.cpp:575,605`: `sizeof CapturedVertex`
- `src/dxvk/rtx_render/rtx_asset_replacer.cpp:222,226`: `sizeof uint64_t`
- `src/dxvk/rtx_render/rtx_remix_api.cpp:147,571`: `sizeof uint64_t`, `sizeof float4x4`
- `bridge/src/util/util_remixapi.cpp`: 24 `sizeof remixapi_*` static assertions

(`sizeof h` and `sizeof result.viewToProjection` are valid expression forms and are left unchanged.)

## Port status

Internal occurrences were fixed in `8c452c9` and following commits; the
remaining public header and Bridge occurrences were fixed in `86fc7bb`.

## Reproduction

Compile any of the affected translation units or include
`public/include/remix/remix.h` with GCC/Clang; the compiler emits errors such as
`expected ')' before 'CapturedVertex'` / `invalid use of a type`. The Linux port
fixed internal occurrences and the bridging helpers; the public header line
remains to be fixed in this checkout.

## Proposed fix

`patches/0010-cpp-use-parentheses-for-type-sizeof.patch` wraps every type-id
operand in parentheses. Purely syntactic, Windows/MSVC and GCC/Clang compatible.

## Milestone-1 verification (2026-12-14)

Milestone-1: public header and Bridge fixed in `86fc7bb` (plus earlier internal fixes in `8c452c9`); native Linux build compiles consumers of the public header. Bridge translation unit itself was not built by the native harness; no MSVC run. Status: awaiting independent review.
