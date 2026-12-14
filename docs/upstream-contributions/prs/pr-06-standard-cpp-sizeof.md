# PR draft: Use standard C++ `sizeof(type)` syntax

**Status:** draft, not published  
**Issue:** `issues/issue-10-msvc-sizeof-type-extension.md`  
**Patch:** `0010`  
**Confidence:** high

## Summary

The codebase uses MSVC's non-standard `sizeof type` form for type operands in
the public C++ header, D3D9/vertex-capture code, asset replacement, Remix C API
and Bridge static assertions. GCC/Clang reject these forms, blocking portable
builds.

## Change

Wrap every type-id operand in parentheses (`sizeof T` -> `sizeof(T)`) across
`public/include/remix/remix.h`, `src/d3d9/d3d9_rtx.cpp`,
`src/dxso/dxso_compiler.cpp`, `rtx_asset_replacer.cpp`, `rtx_remix_api.cpp` and
`bridge/src/util/util_remixapi.cpp`. Expression forms such as `sizeof h` are
left as-is.

## Testing

Compile affected translation units and include `public/include/remix/remix.h`
with GCC and Clang (`-std=c++17`); previously syntax errors, now clean. MSVC
accepts parenthesized form identically.

## Compatibility

No ABI/API change; Windows and non-Windows compilers.
