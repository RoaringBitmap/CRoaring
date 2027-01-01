# Microbenchmarks

This directory contains Google Benchmark programs focused on low-level performance
of CRoaring operations.

## Binaries

- `bench`: dataset-backed and synthetic microbenchmarks (contains, unions, intersections, etc.)
- `synthetic_bench`: additional synthetic workloads
- `array_merge_bench`: unions, differences, symmetric differences and intersections between a small and a large array container, plus boolean overlap queries. In-place intersections and differences use equally sized arrays with random values or disjoint groups of four.
- `bitset_to_array_bench`: conversion of sparse bitset containers to array containers (each decoder, and the dispatch), and the unions of many sparse bitmaps that depend on it
- `run_optimize_bench`: `roaring_bitmap_run_optimize` on the real datasets (fresh and already optimized bitmaps), and the conversion of bitset containers of various shapes
- `roaring64_slots_bench`: removals and additions that free and take container slots in 64-bit bitmaps with many containers

## Build

From the repository root:

```bash
cmake -B build -D ENABLE_ROARING_MICROBENCHMARKS=ON
cmake --build build
```

## Run

Default run:

```bash
./build/microbenchmarks/bench
```

Run with a specific realdata directory:

```bash
./build/microbenchmarks/bench benchmarks/realdata/wikileaks-noquotes
```

## Focusing on `contains()` cache behavior

To run only the cold/warm `contains()` microbenchmarks:

```bash
./build/microbenchmarks/bench --benchmark_filter="ContainsCold|ContainsWarm"
```

This filter is useful because it isolates one specific question:
how much of `contains()` latency is due to memory locality and cache residency.

- `ContainsCold*`: probes many different bitmaps once each (cache-unfriendly pattern).
- `ContainsWarm*`: probes the same bitmap repeatedly before moving on (cache-friendly pattern).

Both families normalize results using an `ns/query` counter, making direct comparison straightforward.
A large gap between `ContainsCold*` and `ContainsWarm*` typically indicates that memory/cache effects dominate.
A small gap suggests the compute path itself is the primary cost.

You will also see `Low`, `Mod`, and `High` variants, corresponding to different synthetic densities.
Comparing those variants helps characterize how density interacts with cache effects.

## Practical workflow

1. Run the filtered command above.
2. Compare `ContainsCold*` vs `ContainsWarm*` first.
3. Then compare `Low`, `Mod`, `High` within each family.
4. If needed, repeat with additional benchmark options (for example `--benchmark_repetitions=10`).
