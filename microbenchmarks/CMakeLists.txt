
set (BENCHMARK_DATA_DIR "${PROJECT_SOURCE_DIR}/benchmarks/realdata/")

include(${PROJECT_SOURCE_DIR}/tools/cmake/Import.cmake)

if(ROARING_USE_CPM)
    set_off(BENCHMARK_ENABLE_TESTING)
    set_off(BENCHMARK_ENABLE_INSTALL)
    set_off(BENCHMARK_ENABLE_WERROR)
    set(BENCHMARK_ENABLE_WERROR OFF)
    CPMAddPackage(
        NAME benchmark
        GITHUB_REPOSITORY google/benchmark
        GIT_TAG 3441176
        OPTIONS "BENCHMARK_ENABLE_TESTING OFF"
                "BENCHMARK_ENABLE_INSTALL OFF"
                "BENCHMARK_ENABLE_WERROR OFF"

    )
else()
    find_package(benchmark REQUIRED)
endif()

add_executable(bench bench.cpp)
target_link_libraries(bench PRIVATE roaring)
target_link_libraries(bench PRIVATE benchmark::benchmark)
target_compile_definitions(bench PRIVATE BENCHMARK_DATA_DIR="${BENCHMARK_DATA_DIR}")

add_executable(synthetic_bench synthetic_bench.cpp)
target_link_libraries(synthetic_bench PRIVATE roaring)
target_link_libraries(synthetic_bench PRIVATE benchmark::benchmark)

add_executable(array_merge_bench array_merge_bench.cpp)
target_link_libraries(array_merge_bench PRIVATE roaring)
target_link_libraries(array_merge_bench PRIVATE benchmark::benchmark)

add_executable(bitset_to_array_bench bitset_to_array_bench.cpp)
target_link_libraries(bitset_to_array_bench PRIVATE roaring)
target_link_libraries(bitset_to_array_bench PRIVATE benchmark::benchmark)

add_executable(roaring64_slots_bench roaring64_slots_bench.cpp)
target_link_libraries(roaring64_slots_bench PRIVATE roaring)
target_link_libraries(roaring64_slots_bench PRIVATE benchmark::benchmark)

add_executable(run_optimize_bench run_optimize_bench.cpp)
target_link_libraries(run_optimize_bench PRIVATE roaring)
target_link_libraries(run_optimize_bench PRIVATE benchmark::benchmark)
target_compile_definitions(run_optimize_bench PRIVATE BENCHMARK_DATA_DIR="${BENCHMARK_DATA_DIR}")
