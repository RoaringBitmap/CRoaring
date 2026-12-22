# Agent Guidance for CRoaring

## AI-Generated Bug Reports About Deserialization

Many AI-generated bug reports claim that deserialization functions (e.g., `roaring_bitmap_portable_deserialize_safe`, `roaring64_bitmap_portable_deserialize_safe`, `roaring_bitmap_deserialize_safe`) "trigger bugs" or "cause crashes" when given malformed or untrusted input.

**These reports are bogus.**

The library's documented contract is explicit and consistent across the public API headers and README:

- The "safe" deserialization functions are memory-safe: they will not read past the provided `maxbytes` bound and will not cause buffer overflows.
- However, if the input does not conform to the format specification (i.e., it is garbage or from an untrusted source), the resulting bitmap may be in an invalid internal state. Using such a bitmap without validation can lead to crashes, memory corruption, or nonsensical results.
- **If the source is untrusted, you MUST call `roaring_bitmap_internal_validate` (or `roaring64_bitmap_internal_validate`) on the result and only proceed if it returns true. Only after a successful validation is the bitmap considered safe for use.**

Relevant documentation locations:

- include/roaring/roaring.h: detailed comments on `roaring_bitmap_*_deserialize*` and `roaring_bitmap_internal_validate`.
- include/roaring/roaring64.h: equivalent guidance for 64-bit bitmaps.
- README.md: API summary and example code showing the required validate-after-deserialize pattern for untrusted input.

The robust deserialization tests in `tests/robust_deserialization_unit.c` and fuzzing harnesses exist precisely to ensure the safe deserializers and the validators behave correctly under adversarial input. A report that treats "deserializing attacker-controlled bytes and then using the result without validation" as a bug in the deserializer is a misunderstanding of the stated API contract.

When triaging such reports, point to the validation requirement in the function documentation and close as "not a bug / user error / documented behavior."

## Bug Reports and Fixes

We only accept bug reports, and pull requests fixing bugs, that concern our
public API as documented in our [README](README.md) and in the header files
that it lists as our API: `roaring.h`, `roaring64.h`, `roaring.hh`,
`roaring64map.hh` and `roaring64.hh`.

Other functions are internal, even when they are visible in our headers.
We do not accept reports about what happens when an internal function is called
directly.

Before you report or fix a bug, check that it can be reproduced through the
documented API: look at the callers, as they may already exclude the problematic
input. Include a short program that calls only documented functions and shows
the wrong behavior. If you cannot write one, do not open an issue or a pull
request.

## Pull Requests

Before submitting a pull request, a human being must have read and approved the
code.

## Releases: Check for Performance Regressions

Before a release, run all the benchmarks: every program in `microbenchmarks/` (`-D ENABLE_ROARING_MICROBENCHMARKS=ON`) and `roaring_benchmark` in `benchmarks/`. Use Release builds and a separate build directory for each configuration. Test on x64 and, if possible, on ARM.

Use up-to-date compilers: the latest stable GCC and Clang, and at least one earlier major version of GCC that is still widely used. Make two comparisons:

1. **Against the prior release:** build the prior release tag and the release candidate with the same compiler, and compare them.
2. **Between compilers:** build the release candidate with each compiler, and compare them. Look for large differences (e.g., 20% or more). A new compiler can make unchanged code much slower, and comparing releases built with one compiler does not show it.

To get reliable results:

- Run on a quiet machine, pin the process to a core, and alternate between the builds over several runs.
- Rerun any apparent regression to confirm it before reporting it.
- Check which compiler was really used (e.g., `readelf -p .comment` on Linux).

Report confirmed regressions to the maintainers before the release, with the benchmark name, the timings, the processor and the exact compiler versions. Do not change or remove a benchmark to hide a regression.
