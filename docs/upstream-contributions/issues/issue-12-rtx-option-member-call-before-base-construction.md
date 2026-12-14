# Calling non-static `RtxOption::getOptionType()` in base-class initializer is undefined behavior

**Status:** draft, not published  
**Component:** `src/dxvk/rtx_render/rtx_option.h` (lines 532, 629, 652, 672)  
**Affected:** baseline `a64c875` and main `99ef323`  
**Confidence:** high (reproduced under UBSan vptr check)

## Summary

All `RtxOption<T>` constructors pass `getOptionType()` to the base class
`RtxOptionImpl` initializer:

```cpp
: RtxOptionImpl(0, name, category, getOptionType(), description)
```

`getOptionType()` is declared as a non-static `const` member function, so the
call is a member call on `this` before the `RtxOption<T>` derived object (and
its vptr) is constructed. This is undefined behavior in C++. GCC/Clang UBSan
(`-fsanitize=undefined`, including the default `vptr` check) aborts with:

```text
rtx_option.h:629:55: runtime error: member call on address ... which does not
point to an object of type 'RtxOption'
... invalid vptr
#0 dxvk::RtxOption<bool>::RtxOption<bool, true>(...)
#1 dxvk::RtxOption<bool>::privateMacroFactory(...)
#2 __static_initialization_and_destruction_0 ... rtx_raytracing.h:201 / rtx_ray_reconstruction.h:63
```

MSVC may happen to accept the call in practice, masking the defect on Windows.

## Reproduction

Build the runtime with `-fsanitize=address,undefined` (or at least
`-fsanitize=undefined` with `UBSAN_OPTIONS=halt_on_error=1`) and run any binary
that links RTX render modules (`runtime_lifecycle_tests` or
`remix_offscreen_render`). The program aborts during static initialization
before `main`.

## Proposed fix

`patches/0012-rtx-option-static-getOptionType.patch` makes `getOptionType()`
static (`static OptionType getOptionType()`); the function depends only on `T`
(`if constexpr`) and does not use `this`. Static call in the base initializer
is well-defined and has no ABI/layout impact on `RtxOptionImpl` or
`RtxOption<T>`. Windows-compatible.

## Milestone-1 verification

Applied locally in `sources/dxvk-remix` commit `8b97f43`; UBSan lifecycle
tests are re-run after rebuilding the sanitizer archive. Status: awaiting
independent review.
