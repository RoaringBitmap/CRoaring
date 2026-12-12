// roaring_bitmap_run_optimize, and the conversion of bitset containers that
// it relies on (convert_run_optimize).
//
// "RunOptimizeFresh" runs roaring_bitmap_run_optimize on bitmaps built from
// the real datasets without run optimization (the copy is not timed).
// "RunOptimizeAgain" runs it on bitmaps that are already run optimized.
// "BitsetRunOptimize" and "ArrayRunOptimize" time convert_run_optimize on a
// single bitset or array container of a given shape. Shapes that stay bitsets
// are converted in place, so the same containers are reused; for shapes that
// become run containers, each iteration clones the input (an 8 KiB copy) and
// frees the result, and that cost is included. Each benchmark cycles through
// several distinct inputs so that the branch predictor cannot learn them.
#include <algorithm>
#include <benchmark/benchmark.h>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "roaring/containers/containers.h"
#include "roaring/containers/convert.h"
#include "roaring/roaring.h"

#ifdef __cplusplus
using namespace ::roaring::internal;
#endif

namespace {

std::vector<std::vector<uint32_t>> load_dataset(const std::string &dir) {
    std::vector<std::vector<uint32_t>> out;
    DIR *d = opendir(dir.c_str());
    if (d == nullptr) return out;
    std::vector<std::string> names;
    while (struct dirent *e = readdir(d)) {
        std::string name = e->d_name;
        if (name.size() > 4 && name.substr(name.size() - 4) == ".txt") {
            names.push_back(name);
        }
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    for (const std::string &name : names) {
        std::ifstream in(dir + "/" + name);
        std::stringstream ss;
        ss << in.rdbuf();
        std::string content = ss.str();
        std::vector<uint32_t> values;
        const char *p = content.c_str();
        while (*p) {
            char *end;
            unsigned long v = strtoul(p, &end, 10);
            if (end == p) {
                ++p;
                continue;
            }
            values.push_back((uint32_t)v);
            p = end;
        }
        out.push_back(std::move(values));
    }
    return out;
}

std::vector<roaring_bitmap_t *> build(
    const std::vector<std::vector<uint32_t>> &data, bool runoptimize) {
    std::vector<roaring_bitmap_t *> out;
    for (const auto &values : data) {
        roaring_bitmap_t *r =
            roaring_bitmap_of_ptr(values.size(), values.data());
        if (runoptimize) roaring_bitmap_run_optimize(r);
        out.push_back(r);
    }
    return out;
}

void RunOptimizeFresh(benchmark::State &state, std::string dir) {
    auto data = load_dataset(dir);
    if (data.empty()) {
        state.SkipWithError("could not load dataset");
        return;
    }
    std::vector<roaring_bitmap_t *> src = build(data, false);
    std::vector<roaring_bitmap_t *> work(src.size());
    for (auto _ : state) {
        state.PauseTiming();
        for (size_t i = 0; i < src.size(); i++) {
            work[i] = roaring_bitmap_copy(src[i]);
        }
        state.ResumeTiming();
        for (roaring_bitmap_t *r : work) {
            benchmark::DoNotOptimize(roaring_bitmap_run_optimize(r));
        }
        state.PauseTiming();
        for (roaring_bitmap_t *r : work) roaring_bitmap_free(r);
        state.ResumeTiming();
    }
    for (roaring_bitmap_t *r : src) roaring_bitmap_free(r);
}

void RunOptimizeAgain(benchmark::State &state, std::string dir) {
    auto data = load_dataset(dir);
    if (data.empty()) {
        state.SkipWithError("could not load dataset");
        return;
    }
    std::vector<roaring_bitmap_t *> bitmaps = build(data, true);
    for (auto _ : state) {
        for (roaring_bitmap_t *r : bitmaps) {
            benchmark::DoNotOptimize(roaring_bitmap_run_optimize(r));
        }
    }
    for (roaring_bitmap_t *r : bitmaps) roaring_bitmap_free(r);
}

constexpr size_t kInputs = 64;

enum Shape : int {
    kRandom50,          // each bit set with probability 1/2 (~16K runs)
    kHalfZeroHalfRand,  // first half empty, second half random
    k3000RunsOf3,       // 3000 runs of 3 bits, no empty 8-word block
    k8Clusters1k,       // 8 runs of 1000 bits, mostly empty blocks
    k100RunsOf300,      // 100 runs of 300 bits
    kFull,              // all 65536 bits
};

bitset_container_t *make_shape(Shape shape, std::mt19937_64 &gen) {
    bitset_container_t *b = bitset_container_create();
    std::uniform_int_distribution<uint32_t> jitter(0, 7);
    switch (shape) {
        case kRandom50:
            for (int i = 0; i < 1024; i++) b->words[i] = gen();
            break;
        case kHalfZeroHalfRand:
            for (int i = 512; i < 1024; i++) b->words[i] = gen();
            break;
        case k3000RunsOf3:
            for (uint32_t k = 0; k < 3000; k++) {
                uint32_t s = k * 21 + jitter(gen);
                bitset_container_set_range(b, s, s + 3);
            }
            break;
        case k8Clusters1k:
            for (uint32_t k = 0; k < 8; k++) {
                uint32_t s = k * 8192 + jitter(gen) * 100;
                bitset_container_set_range(b, s, s + 1000);
            }
            break;
        case k100RunsOf300:
            for (uint32_t k = 0; k < 100; k++) {
                uint32_t s = k * 650 + jitter(gen) * 40;
                bitset_container_set_range(b, s, s + 300);
            }
            break;
        case kFull:
            bitset_container_set_range(b, 0, 65536);
            break;
    }
    b->cardinality = bitset_container_compute_cardinality(b);
    return b;
}

void BitsetRunOptimize(benchmark::State &state, Shape shape) {
    std::mt19937_64 gen(1234 + shape);
    std::vector<bitset_container_t *> inputs;
    for (size_t i = 0; i < kInputs; i++)
        inputs.push_back(make_shape(shape, gen));
    uint8_t type_after;
    container_t *probe = convert_run_optimize(
        bitset_container_clone(inputs[0]), BITSET_CONTAINER_TYPE, &type_after);
    bool stays_bitset = type_after == BITSET_CONTAINER_TYPE;
    container_free(probe, type_after);
    size_t i = 0;
    for (auto _ : state) {
        bitset_container_t *in = inputs[i];
        i = (i + 1) % kInputs;
        if (stays_bitset) {
            benchmark::DoNotOptimize(
                convert_run_optimize(in, BITSET_CONTAINER_TYPE, &type_after));
        } else {
            container_t *c = convert_run_optimize(
                bitset_container_clone(in), BITSET_CONTAINER_TYPE, &type_after);
            benchmark::DoNotOptimize(c);
            container_free(c, type_after);
        }
    }
    state.SetLabel(stays_bitset ? "stays bitset" : "becomes run (incl. clone)");
    for (bitset_container_t *b : inputs) bitset_container_free(b);
}

enum ArrayShape : int {
    kArrRandom4096,  // 4096 random values (~3800 runs, stays an array)
    kArrRandom1024,  // 1024 random values (stays an array)
    kArrPairs4096,   // 2048 runs of 2 values: card / 2 runs, stays an array
    kArrRuns4096,    // 4096 values in runs of ~8 (becomes a run container)
};

array_container_t *make_array_shape(ArrayShape shape, std::mt19937_64 &gen) {
    array_container_t *a = array_container_create();
    switch (shape) {
        case kArrRandom4096:
        case kArrRandom1024: {
            int32_t card = shape == kArrRandom4096 ? 4096 : 1024;
            std::vector<uint16_t> v;
            while ((int32_t)v.size() < 2 * card) v.push_back((uint16_t)gen());
            std::sort(v.begin(), v.end());
            v.erase(std::unique(v.begin(), v.end()), v.end());
            std::shuffle(v.begin(), v.end(), gen);
            v.resize(card);
            std::sort(v.begin(), v.end());
            for (uint16_t x : v) array_container_add(a, x);
            break;
        }
        case kArrPairs4096:
            for (uint32_t k = 0; k < 2048; k++) {
                uint32_t s = k * 32 + (uint32_t)(gen() % 30);
                array_container_add(a, (uint16_t)s);
                array_container_add(a, (uint16_t)(s + 1));
            }
            break;
        case kArrRuns4096: {
            uint32_t v = 0;
            while (a->cardinality < 4096) {
                uint32_t len = 1 + (uint32_t)(gen() % 15);
                for (uint32_t k = 0; k < len && a->cardinality < 4096; k++)
                    array_container_add(a, (uint16_t)v++);
                v += 1 + (uint32_t)(gen() % 8);
            }
            break;
        }
    }
    return a;
}

void ArrayRunOptimize(benchmark::State &state, ArrayShape shape) {
    std::mt19937_64 gen(4321 + shape);
    std::vector<array_container_t *> inputs;
    for (size_t i = 0; i < kInputs; i++)
        inputs.push_back(make_array_shape(shape, gen));
    uint8_t type_after;
    container_t *probe = convert_run_optimize(
        array_container_clone(inputs[0]), ARRAY_CONTAINER_TYPE, &type_after);
    bool stays_array = type_after == ARRAY_CONTAINER_TYPE;
    container_free(probe, type_after);
    size_t i = 0;
    for (auto _ : state) {
        array_container_t *in = inputs[i];
        i = (i + 1) % kInputs;
        if (stays_array) {
            benchmark::DoNotOptimize(
                convert_run_optimize(in, ARRAY_CONTAINER_TYPE, &type_after));
        } else {
            container_t *c = convert_run_optimize(
                array_container_clone(in), ARRAY_CONTAINER_TYPE, &type_after);
            benchmark::DoNotOptimize(c);
            container_free(c, type_after);
        }
    }
    state.SetLabel(stays_array ? "stays array" : "becomes run (incl. clone)");
    for (array_container_t *a : inputs) array_container_free(a);
}

}  // namespace

int main(int argc, char **argv) {
    const char *datasets[] = {
        "census-income",       "census-income_srt",  "census1881",
        "census1881_srt",      "uscensus2000",       "weather_sept_85",
        "weather_sept_85_srt", "wikileaks-noquotes", "wikileaks-noquotes_srt"};
    for (const char *name : datasets) {
        std::string dir = std::string(BENCHMARK_DATA_DIR) + name;
        benchmark::RegisterBenchmark(
            (std::string("RunOptimizeFresh/") + name).c_str(), RunOptimizeFresh,
            dir);
        benchmark::RegisterBenchmark(
            (std::string("RunOptimizeAgain/") + name).c_str(), RunOptimizeAgain,
            dir);
    }
    const std::pair<Shape, const char *> shapes[] = {
        {kRandom50, "random50pct"},
        {kHalfZeroHalfRand, "halfZeroHalfRandom"},
        {k3000RunsOf3, "3000runsOf3"},
        {k8Clusters1k, "8clusters1k"},
        {k100RunsOf300, "100runsOf300"},
        {kFull, "full"}};
    for (const auto &s : shapes) {
        benchmark::RegisterBenchmark(
            (std::string("BitsetRunOptimize/") + s.second).c_str(),
            BitsetRunOptimize, s.first);
    }
    const std::pair<ArrayShape, const char *> array_shapes[] = {
        {kArrRandom4096, "random4096"},
        {kArrRandom1024, "random1024"},
        {kArrPairs4096, "2048runsOf2"},
        {kArrRuns4096, "4096inRunsOf8"}};
    for (const auto &s : array_shapes) {
        benchmark::RegisterBenchmark(
            (std::string("ArrayRunOptimize/") + s.second).c_str(),
            ArrayRunOptimize, s.first);
    }
    benchmark::Initialize(&argc, argv);
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
}
