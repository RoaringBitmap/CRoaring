/**
 * The purpose of this test is to check that we can call CRoaring from C++
 */

#include <algorithm>
#include <assert.h>
#include <fstream>
#include <iostream>
#include <random>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <type_traits>
#include <vector>

#include <roaring/misc/configreport.h>
#include <roaring/roaring.h>  // access to pure C exported API for testing
#include <roaring/roaring.hh>
#include <roaring/roaring64map.hh>

// CI jobs that must exercise the std::expected API define this macro, so that
// a failed feature detection breaks the build instead of skipping the tests.
#if defined(ROARING_TEST_REQUIRE_STD_EXPECTED) && \
    !defined(ROARING_HAS_STD_EXPECTED)
#error "std::expected is required but ROARING_HAS_STD_EXPECTED is not defined"
#endif

#include "config.h"

using roaring::Roaring;       // the C++ wrapper class
using roaring::Roaring64Map;  // C++ class extended for 64-bit numbers

#include "roaring64map_checked.hh"
#include "test.h"
#include "test_memory_hook.h"

static_assert(std::is_nothrow_move_constructible<Roaring>::value,
              "Expected Roaring to be no except move constructable");
static_assert(
    std::is_same<decltype(static_cast<const Roaring *>(nullptr)->end()),
                 Roaring::const_iterator>::value,
    "Roaring::end() must return an iterator by value");

namespace {
// We put std::numeric_limits<>::max in parentheses to avoid a
// clash with the Windows.h header under Windows.
const auto uint32_max = (std::numeric_limits<uint32_t>::max)();
const auto uint64_max = (std::numeric_limits<uint64_t>::max)();
}  // namespace

bool roaring_iterator_sumall(uint32_t value, void *param) {
    *(uint32_t *)param += value;
    return true;  // we always process all values
}

bool roaring_iterator_sumall64(uint64_t value, void *param) {
    *(uint64_t *)param += value;
    return true;  // we always process all values
}

DEFINE_TEST(fuzz_001) {
    roaring::Roaring b;
    b.addRange(173, 0);
    assert_true(b.cardinality() == 0);
}

DEFINE_TEST(serial_test) {
    uint32_t values[] = {5, 2, 3, 4, 1};
    Roaring r1(sizeof(values) / sizeof(uint32_t), values);
    uint32_t serializesize = r1.getSizeInBytes();
    char *serializedbytes = new char[serializesize];
    r1.write(serializedbytes);
    Roaring t = Roaring::read(serializedbytes);
    assert_true(r1 == t);
    char *copy = new char[serializesize];
    memcpy(copy, serializedbytes, serializesize);
    Roaring t2 = Roaring::read(copy);
    assert_true(t2 == t);
    delete[] serializedbytes;
    delete[] copy;
}

void test_example(bool copy_on_write) {
    // create a new empty bitmap
    roaring_bitmap_t *r1 = roaring_bitmap_create();
    roaring_bitmap_set_copy_on_write(r1, copy_on_write);
    assert_ptr_not_equal(r1, NULL);

    // then we can add values
    for (uint32_t i = 100; i < 1000; i++) {
        roaring_bitmap_add(r1, i);
    }
    // check whether a value is contained
    assert_true(roaring_bitmap_contains(r1, 500));

    // compute how many bits there are:
    uint64_t cardinality = roaring_bitmap_get_cardinality(r1);
    printf("Cardinality = %d \n", (int)cardinality);
    assert_int_equal(900, cardinality);

    // if your bitmaps have long runs, you can compress them by calling
    // run_optimize
    size_t size = roaring_bitmap_portable_size_in_bytes(r1);
    roaring_bitmap_run_optimize(r1);
    size_t compact_size = roaring_bitmap_portable_size_in_bytes(r1);
    printf("size before run optimize %zu bytes, and after %zu bytes\n", size,
           compact_size);
    // create a new bitmap with varargs
    roaring_bitmap_t *r2 = roaring_bitmap_from(1, 2, 3, 5, 6);
    assert_ptr_not_equal(r2, NULL);
    roaring_bitmap_printf(r2);
    printf("\n");
    // we can also create a bitmap from a pointer to 32-bit integers
    const uint32_t values[] = {2, 3, 4};
    roaring_bitmap_t *r3 = roaring_bitmap_of_ptr(3, values);
    roaring_bitmap_set_copy_on_write(r3, copy_on_write);
    // we can also go in reverse and go from arrays to bitmaps
    uint64_t card1 = roaring_bitmap_get_cardinality(r1);
    uint32_t *arr1 = new uint32_t[card1];
    assert_ptr_not_equal(arr1, NULL);
    roaring_bitmap_to_uint32_array(r1, arr1);

    roaring_bitmap_t *r1f = roaring_bitmap_of_ptr(card1, arr1);
    delete[] arr1;
    assert_ptr_not_equal(r1f, NULL);

    // bitmaps shall be equal
    assert_true(roaring_bitmap_equals(r1, r1f));
    roaring_bitmap_free(r1f);

    // we can copy and compare bitmaps
    roaring_bitmap_t *z = roaring_bitmap_copy(r3);
    roaring_bitmap_set_copy_on_write(z, copy_on_write);
    assert_true(roaring_bitmap_equals(r3, z));

    roaring_bitmap_free(z);

    // we can compute union two-by-two
    roaring_bitmap_t *r1_2_3 = roaring_bitmap_or(r1, r2);
    roaring_bitmap_set_copy_on_write(r1_2_3, copy_on_write);
    roaring_bitmap_or_inplace(r1_2_3, r3);

    // we can compute a big union
    const roaring_bitmap_t *allmybitmaps[] = {r1, r2, r3};
    roaring_bitmap_t *bigunion = roaring_bitmap_or_many(3, allmybitmaps);
    assert_true(roaring_bitmap_equals(r1_2_3, bigunion));
    roaring_bitmap_t *bigunionheap =
        roaring_bitmap_or_many_heap(3, allmybitmaps);
    assert_true(roaring_bitmap_equals(r1_2_3, bigunionheap));
    roaring_bitmap_free(r1_2_3);
    roaring_bitmap_free(bigunion);
    roaring_bitmap_free(bigunionheap);

    // we can compute intersection two-by-two
    roaring_bitmap_t *i1_2 = roaring_bitmap_and(r1, r2);
    roaring_bitmap_free(i1_2);

    // we can write a bitmap to a pointer and recover it later
    size_t expectedsize = roaring_bitmap_portable_size_in_bytes(r1);
    char *serializedbytes = (char *)malloc(expectedsize);
    roaring_bitmap_portable_serialize(r1, serializedbytes);
    roaring_bitmap_t *t = roaring_bitmap_portable_deserialize(serializedbytes);
    assert_true(expectedsize == roaring_bitmap_portable_size_in_bytes(t));
    assert_true(roaring_bitmap_equals(r1, t));
    roaring_bitmap_free(t);
    free(serializedbytes);

    // we can iterate over all values using custom functions
    uint32_t counter = 0;
    roaring_iterate(r1, roaring_iterator_sumall, &counter);
    /**
     * void roaring_iterator_sumall(uint32_t value, void *param) {
     *        *(uint32_t *) param += value;
     *  }
     *
     */

    roaring_bitmap_free(r1);
    roaring_bitmap_free(r2);
    roaring_bitmap_free(r3);
}

void test_issue304(void) {
    Roaring64Map roaring;
    assert_false(roaring.isFull());
}

DEFINE_TEST(test_issue304) { test_issue304(); }

DEFINE_TEST(issue316) {
    Roaring r1;
    r1.setCopyOnWrite(true);
    r1.addRange(1, 100);
    Roaring r2;
    r2 |= r1;
    assert_true(r2.isSubset(r1));
    assert_true(r1.isSubset(r2));
    assert_true(r1 == r2);

    Roaring r3 = r2;
    assert_true(r3.isSubset(r1));
    assert_true(r1.isSubset(r3));
    assert_true(r1 == r3);
    assert_true(r1 == r2);
}

DEFINE_TEST(issue_336) {
    Roaring64Map r1, r2;

    r1.add((uint64_t)0x000000000UL);
    r1.add((uint64_t)0x100000000UL);
    r1.add((uint64_t)0x200000000UL);
    r1.add((uint64_t)0x300000000UL);

    r1.remove((uint64_t)0x100000000UL);
    r1.remove((uint64_t)0x200000000UL);

    r2.add((uint64_t)0x000000000UL);
    r2.add((uint64_t)0x300000000UL);

    assert_true(r1 == r2);
    assert_true(r2 == r1);
}

DEFINE_TEST(issue_372) {
    Roaring64Map roaring;
    // Flip multiple buckets
    uint64_t upper_bound = ((uint64_t)1 << 32) * 3;
    roaring.flip(0, upper_bound);
    assert_int_equal(roaring.cardinality(), upper_bound);
    roaring.flip(1, upper_bound - 1);
    assert_int_equal(roaring.cardinality(), 2);
}

void test_roaring64_iterate_multi_roaring(void) {
    Roaring64Map roaring;

    assert_true(roaring.addChecked(uint64_t(1)));
    assert_true(roaring.addChecked(uint64_t(2)));
    assert_true(roaring.addChecked(uint64_t(1) << 32));
    assert_true(roaring.addChecked(uint64_t(2) << 32));

    uint64_t iterate_count = 0;
    auto iterate_func = [](uint64_t, void *param) -> bool {
        auto *count = static_cast<uint64_t *>(param);
        *count += 1;
        return *count < 2;
    };
    roaring.iterate(iterate_func, &iterate_count);
    assert_true(iterate_count == 2);
}

namespace {
bool roaringEqual(const Roaring64Map &actual,
                  std::initializer_list<uint64_t> expected) {
    return expected.size() == actual.cardinality() &&
           std::equal(expected.begin(), expected.end(), actual.begin());
}
}  // namespace

DEFINE_TEST(test_roaring64_remove_32) {
    Roaring64Map roaring;

    // A specific test to make sure we don't get slots confused.
    // Specifically, we make Roaring64Map with only one slot (namely slot 5)
    // with values {100, 200, 300} in its inner bitmap. Then we do a 32-bit
    // remove of 100 from slot 0. A correct implementation of 'remove' would
    // be a no-op.
    const uint64_t b5 = uint64_t(5) << 32;
    Roaring64Map r;
    r.add(b5 + 100);
    r.add(b5 + 200);
    r.add(b5 + 300);
    r.remove(uint32_t(100));

    // No change
    assert_true(roaringEqual(r, {b5 + 100, b5 + 200, b5 + 300}));
}

DEFINE_TEST(test_roaring64_add_and_remove) {
    Roaring64Map r;

    const uint64_t b5 = uint64_t(5) << 32;

    // 32-bit adds
    r.add(300u);
    r.add(200u);
    r.add(100u);
    assert_true(roaringEqual(r, {100, 200, 300}));

    // 64-bit adds
    r.add(uint64_t(200));  // Duplicate
    r.add(uint64_t(400));  // New
    r.add(b5 + 400);       // All new
    r.add(b5 + 300);
    r.add(b5 + 200);
    r.add(b5 + 100);
    assert_true(roaringEqual(
        r, {100, 200, 300, 400, b5 + 100, b5 + 200, b5 + 300, b5 + 400}));

    // 32-bit removes
    r.remove(200u);  // Exists.
    r.remove(500u);  // Doesn't exist
    assert_true(roaringEqual(
        r, {100, 300, 400, b5 + 100, b5 + 200, b5 + 300, b5 + 400}));

    // 64-bit removes
    r.remove(b5 + 100);  // Exists.
    r.remove(b5 + 500);  // Doesn't exist
    assert_true(roaringEqual(r, {100, 300, 400, b5 + 200, b5 + 300, b5 + 400}));
}

DEFINE_TEST(test_roaring64_iterate_multi_roaring) {
    test_roaring64_iterate_multi_roaring();
}

void test_example_cpp(bool copy_on_write) {
    // create a new empty bitmap
    Roaring r1;
    r1.setCopyOnWrite(copy_on_write);
    // then we can add values
    for (uint32_t i = 100; i < 1000; i++) {
        r1.add(i);
    }

    // check whether a value is contained
    assert_true(r1.contains(500));

    // compute how many bits there are:
    uint64_t cardinality = r1.cardinality();
    std::cout << "Cardinality = " << cardinality << std::endl;

    // if your bitmaps have long runs, you can compress them by calling
    // run_optimize
    size_t size = r1.getSizeInBytes();
    r1.runOptimize();
    size_t compact_size = r1.getSizeInBytes();

    std::cout << "size before run optimize " << size << " bytes, and after "
              << compact_size << " bytes." << std::endl;

    // create a new bitmap with varargs
    Roaring r2 = Roaring::bitmapOf(5, 1, 2, 3, 5, 6);

    r2.printf();
    printf("\n");
    // create a new bitmap with initializer list
    Roaring r2i = Roaring::bitmapOfList({1, 2, 3, 5, 6});

    assert_true(r2i == r2);

    // create a new bitmap directly from initializer list
    Roaring r2id = {1, 2, 3, 5, 6};

    assert_true(r2id == r2);

    // test select
    uint32_t element;
    r2.select(3, &element);
    assert_true(element == 5);

    assert_true(r2.minimum() == 1);

    assert_true(r2.maximum() == 6);

    assert_true(r2.rank(4) == 3);

    // we can also create a bitmap from a pointer to 32-bit integers
    const uint32_t values[] = {2, 3, 4};
    Roaring r3(3, values);
    r3.setCopyOnWrite(copy_on_write);

    // we can also go in reverse and go from arrays to bitmaps
    uint64_t card1 = r1.cardinality();
    uint32_t *arr1 = new uint32_t[card1];
    assert_true(arr1 != NULL);
    r1.toUint32Array(arr1);
    Roaring r1f(card1, arr1);
    delete[] arr1;

    // bitmaps shall be equal
    assert_true(r1 == r1f);

    // we can copy and compare bitmaps
    Roaring z(r3);
    z.setCopyOnWrite(copy_on_write);
    assert_true(r3 == z);

    // we can compute union two-by-two
    Roaring r1_2_3 = r1 | r2;
    r1_2_3.setCopyOnWrite(copy_on_write);
    r1_2_3 |= r3;

    // we can compute a big union
    const Roaring *allmybitmaps[] = {&r1, &r2, &r3};
    Roaring bigunion = Roaring::fastunion(3, allmybitmaps);
    assert_true(r1_2_3 == bigunion);

    // we can compute intersection two-by-two
    Roaring i1_2 = r1 & r2;

    // we can write a bitmap to a pointer and recover it later
    size_t expectedsize = r1.getSizeInBytes();
    char *serializedbytes = new char[expectedsize];
    r1.write(serializedbytes);
    Roaring t = Roaring::read(serializedbytes);
    assert_true(expectedsize == t.getSizeInBytes());
    assert_true(r1 == t);

    Roaring t2 = Roaring::readSafe(serializedbytes, expectedsize);
    assert_true(expectedsize == t2.getSizeInBytes());
    assert_true(r1 == t2);

    delete[] serializedbytes;

    // we can iterate over all values using custom functions
    uint32_t counter = 0;
    r1.iterate(roaring_iterator_sumall, &counter);
    /**
     * void roaring_iterator_sumall(uint32_t value, void *param) {
     *        *(uint32_t *) param += value;
     *  }
     *
     */
    // we can also iterate the C++ way
    counter = 0;
    for (Roaring::const_iterator i = t.begin(); i != t.end(); i++) {
        ++counter;
    }
    assert_true(counter == t.cardinality());

    // we can move iterators
    const uint32_t manyvalues[] = {2, 3, 4, 7, 8};
    Roaring rogue(5, manyvalues);
    Roaring::const_iterator j = rogue.begin();
    j.move_equalorlarger(4);
    assert_true(*j == 4);

    // test move constructor
    {
        Roaring b;
        b.add(10);
        b.add(20);

        Roaring a(std::move(b));
        assert_true(a.cardinality() == 2);
        assert_true(a.contains(10));
        assert_true(a.contains(20));

        // Our move semantics allow moved-from objects to continue to be used
        // normally (they are reset to empty Roarings).
        assert_true(b.cardinality() == 0);
    }

    // test move operator
    {
        Roaring b;
        b.add(10);
        b.add(20);

        Roaring a;

        a = std::move(b);
        assert_int_equal(2, a.cardinality());
        assert_true(a.contains(10));
        assert_true(a.contains(20));

        // Our move semantics allow moved-from objects to continue to be used
        // normally (they are reset to empty Roarings).
        assert_int_equal(0, b.cardinality());
    }

    // test initializer lists
    {
        Roaring a;
        a.add(10);
        a.add(20);

        // construction
        Roaring b({10, 20});
        assert_true(a == b);

        a.add(30);
        // assignment
        b = {10, 20, 30};
        assert_true(a == b);
    }

    // test toString
    {
        Roaring a;
        a.add(1);
        a.add(2);
        a.add(3);
        a.add(4);

        assert_string_equal("{1,2,3,4}", a.toString().c_str());
    }
}

void test_run_compression_cpp(bool copy_on_write) {
    Roaring r1;
    r1.setCopyOnWrite(copy_on_write);
    for (uint32_t i = 100; i <= 10000; i++) {
        r1.add(i);
    }
    uint64_t size_origin = r1.getSizeInBytes();
    bool has_run = r1.runOptimize();
    uint64_t size_optimized = r1.getSizeInBytes();
    assert_true(has_run);
    assert_true(size_origin > size_optimized);
    bool removed = r1.removeRunCompression();
    assert_true(removed);
    uint64_t size_removed = r1.getSizeInBytes();
    assert_true(size_removed > size_optimized);
    return;
}

DEFINE_TEST(test_cpp_run_optimize_64_return_value) {
    Roaring64Map empty;
    assert_false(empty.runOptimize());
    assert_false(empty.removeRunCompression());

    // one 32-bit bitmap with a run container, one without
    Roaring64Map r;
    r.addRange(0, 100);
    r.add(uint64_t(1) << 40);
    assert_true(r.runOptimize());
    assert_true(r.removeRunCompression());
    assert_false(r.removeRunCompression());
}

DEFINE_TEST(test_cpp_run_optimize_recovers_space_64) {
    Roaring64Map r;
    r.addRange(0, 100);
    r.runOptimize();
    for (uint64_t i = 200; i < 65536; i += 2) {
        r.add(i);  // isolated values: the container converts to a bitset
    }
    Roaring64Map expected = r;
    size_t before = r.getSizeInBytes();
    assert_false(r.runOptimize());
    assert_true(before < 9000);  // a bitset container, not 32K+ runs
    assert_true(r.getSizeInBytes() <= before);
    assert_true(expected == r);
}

DEFINE_TEST(test_cpp_shrink_to_fit_erases_and_counts_emptied_bitmap_64) {
    test_track_memory();
    Roaring emptied;
    for (uint32_t i = 0; i < 1000; ++i) {
        emptied.add(i << 16);
    }
    for (uint32_t i = 0; i < 1000; ++i) {
        emptied.remove(i << 16);
    }
    Roaring64Map r(std::move(emptied));
    size_t held = test_memory()->bytes;

    size_t saved = r.shrinkToFit();

    // The map's node is std::allocator's, which no hook sees: erasing it
    // frees the entry and at most a tree node's links and colour.
    size_t entry = held - test_memory()->bytes +
                   sizeof(std::pair<const uint32_t, Roaring>);
    assert_true(saved >= entry);
    assert_true(saved <= entry + 4 * sizeof(void *));
    assert_int_equal(r.getSizeInBytes(), Roaring64Map().getSizeInBytes());
}

void test_run_compression_cpp_64(bool copy_on_write) {
    Roaring64Map r1;
    r1.setCopyOnWrite(copy_on_write);
    for (uint64_t i = 100; i <= 10000; i++) {
        r1.add(i);
    }
    uint64_t size_origin = r1.getSizeInBytes();
    bool has_run = r1.runOptimize();
    uint64_t size_optimized = r1.getSizeInBytes();
    assert_true(has_run);
    assert_true(size_origin > size_optimized);
    bool removed = r1.removeRunCompression();
    assert_true(removed);
    uint64_t size_removed = r1.getSizeInBytes();
    assert_true(size_removed > size_optimized);
    return;
}

void test_example_cpp_64(bool copy_on_write) {
    // create a new empty bitmap
    Roaring64Map r1;
    r1.setCopyOnWrite(copy_on_write);
    // then we can add values
    for (uint64_t i = 100; i < 1000; i++) {
        r1.add(i);
    }
    for (uint64_t i = 14000000000000000100ull; i < 14000000000000001000ull;
         i++) {
        r1.add(i);
    }

    // check whether a value is contained
    assert_true(r1.contains((uint64_t)14000000000000000500ull));

    // compute how many bits there are:
    uint64_t cardinality = r1.cardinality();
    std::cout << "Cardinality = " << cardinality << std::endl;

    // if your bitmaps have long runs, you can compress them by calling
    // run_optimize
    uint64_t size = r1.getSizeInBytes();
    r1.runOptimize();
    uint64_t compact_size = r1.getSizeInBytes();

    std::cout << "size before run optimize " << size << " bytes, and after "
              << compact_size << " bytes." << std::endl;

    // create a new bitmap with varargs
    Roaring64Map r2 =
        Roaring64Map::bitmapOf(5, 1ull, 2ull, 234294967296ull, 195839473298ull,
                               14000000000000000100ull);

    r2.printf();
    printf("\n");
    // create a new bitmap with initializer list
    Roaring64Map r2i = Roaring64Map::bitmapOfList(
        {1, 2, 234294967296, 195839473298, 14000000000000000100ull});
    assert_true(r2i == r2);

    // create a new bitmap directly from initializer list
    Roaring64Map r2id = {1, 2, 234294967296, 195839473298,
                         14000000000000000100ull};
    assert_true(r2id == r2);

    // test select
    uint64_t element;
    r2.select(4, &element);
    assert_true(element == 14000000000000000100ull);

    assert_true(r2.minimum() == 1ull);

    assert_true(r2.maximum() == 14000000000000000100ull);

    assert_true(r2.rank(234294967296ull) == 4ull);

    // we can also create a bitmap from a pointer to 32-bit integers
    const uint32_t values[] = {2, 3, 4};
    Roaring64Map r3(3, values);
    r3.setCopyOnWrite(copy_on_write);

    // we can also go in reverse and go from arrays to bitmaps
    uint64_t card1 = r1.cardinality();
    uint64_t *arr1 = new uint64_t[card1];
    assert_true(arr1 != NULL);
    r1.toUint64Array(arr1);
    Roaring64Map r1f(card1, arr1);
    delete[] arr1;

    // bitmaps shall be equal
    assert_true(r1 == r1f);

    // we can copy and compare bitmaps
    Roaring64Map z(r3);
    z.setCopyOnWrite(copy_on_write);
    assert_true(r3 == z);

    // we can compute union two-by-two
    Roaring64Map r1_2_3 = r1 | r2;
    r1_2_3.setCopyOnWrite(copy_on_write);
    r1_2_3 |= r3;

    // we can compute a big union
    const Roaring64Map *allmybitmaps[] = {&r1, &r2, &r3};
    Roaring64Map bigunion = Roaring64Map::fastunion(3, allmybitmaps);
    assert_true(r1_2_3 == bigunion);

    // we can compute intersection two-by-two
    Roaring64Map i1_2 = r1 & r2;

    // we can write a bitmap to a pointer and recover it later
    size_t expectedsize = r1.getSizeInBytes();
    char *serializedbytes = new char[expectedsize];
    r1.write(serializedbytes);
    Roaring64Map t = Roaring64Map::read(serializedbytes);
    assert_true(expectedsize == t.getSizeInBytes());
    assert_true(r1 == t);
    delete[] serializedbytes;

    // we can iterate over all values using custom functions
    uint64_t counter = 0;
    r1.iterate(roaring_iterator_sumall64, &counter);
    /**
     * void roaring_iterator_sumall64(uint64_t value, void *param) {
     *        *(uint64_t *) param += value;
     *  }
     *
     */
    // we can also iterate the C++ way
    counter = 0;
    for (Roaring64Map::const_iterator i = t.begin(); i != t.end(); i++) {
        ++counter;
    }
    assert_true(counter == t.cardinality());

    {
        Roaring64Map b;
        b.add(1u);
        b.add(2u);
        b.add(3u);
        assert_int_equal(3, b.cardinality());

        Roaring64Map a(std::move(b));
        assert_int_equal(3, a.cardinality());
        // assert_int_equal(0, b.cardinality()); // no: b is now unspecified.
    }

    {
        Roaring64Map a, b;
        b.add(1u);
        b.add(2u);
        b.add(3u);
        assert_int_equal(3, b.cardinality());

        a = std::move(b);
        assert_int_equal(3, a.cardinality());
        // assert_int_equal(0, b.cardinality()); // no: b is unspecified
    }
}

DEFINE_TEST(test_example_true) { test_example(true); }

DEFINE_TEST(test_example_false) { test_example(false); }

DEFINE_TEST(test_example_cpp_true) { test_example_cpp(true); }

DEFINE_TEST(test_example_cpp_false) { test_example_cpp(false); }

DEFINE_TEST(test_example_cpp_64_true) { test_example_cpp_64(true); }

DEFINE_TEST(test_example_cpp_64_false) { test_example_cpp_64(false); }

DEFINE_TEST(test_run_compression_cpp_64_true) {
    test_run_compression_cpp_64(true);
}

DEFINE_TEST(test_run_compression_cpp_64_false) {
    test_run_compression_cpp_64(false);
}

DEFINE_TEST(test_run_compression_cpp_true) { test_run_compression_cpp(true); }

DEFINE_TEST(test_run_compression_cpp_false) { test_run_compression_cpp(false); }

DEFINE_TEST(test_cpp_add_remove_checked) {
    Roaring roaring;
    uint32_t values[4] = {123, 9999, 0xFFFFFFF7, 0xFFFFFFFF};
    for (int i = 0; i < 4; ++i) {
        assert_true(roaring.addChecked(values[i]));
        assert_false(roaring.addChecked(values[i]));
    }
    for (int i = 0; i < 4; ++i) {
        assert_true(roaring.removeChecked(values[i]));
        assert_false(roaring.removeChecked(values[i]));
    }
    assert_true(roaring.isEmpty());
}

DEFINE_TEST(test_cpp_add_remove_checked_64) {
    Roaring64Map roaring;

    uint32_t values32[4] = {123, 9999, 0xFFFFFFF7, 0xFFFFFFFF};
    for (int i = 0; i < 4; ++i) {
        assert_true(roaring.addChecked(values32[i]));
        assert_false(roaring.addChecked(values32[i]));
    }
    for (int i = 0; i < 4; ++i) {
        assert_true(roaring.removeChecked(values32[i]));
        assert_false(roaring.removeChecked(values32[i]));
    }

    uint64_t values64[4] = {123ULL, 0xA00000000AULL, 0xAFFFFFFF7ULL,
                            0xFFFFFFFFFULL};
    for (int i = 0; i < 4; ++i) {
        assert_true(roaring.addChecked(values64[i]));
        assert_false(roaring.addChecked(values64[i]));
    }
    for (int i = 0; i < 4; ++i) {
        assert_true(roaring.removeChecked(values64[i]));
        assert_false(roaring.removeChecked(values64[i]));
    }
    assert_true(roaring.isEmpty());
}

DEFINE_TEST(test_cpp_add_range) {
    std::vector<std::pair<uint64_t, uint64_t>> ranges = {
        {1, 5},
        {1, 1},
        {2, 1},
    };
    for (const auto &range : ranges) {
        uint64_t min = range.first;
        uint64_t max = range.second;
        Roaring r1;
        r1.addRangeClosed(min, max);
        Roaring r2;
        for (uint64_t v = min; v <= max; ++v) {
            r2.add(v);
        }
        assert_true(r1 == r2);
    }
}

DEFINE_TEST(test_cpp_add_bulk) {
    std::vector<uint32_t> values = {9999, 123, 0xFFFFFFFF, 0xFFFFFFF7, 9999};
    Roaring r1;
    Roaring r2;
    roaring::BulkContext bulk_context;
    for (const auto value : values) {
        r1.addBulk(bulk_context, value);
        r2.add(value);
        assert_true(r1 == r2);
    }
}

DEFINE_TEST(test_cpp_contains_bulk) {
    std::vector<uint32_t> values_exists = {9999, 123, 0xFFFFFFFF, 0xFFFFFFF7};
    std::vector<uint32_t> values_not_exists = {10,        12,         2000,
                                               0xFFFFFFF, 0xFFFFFFF9, 2048};
    Roaring r;
    r.addMany(values_exists.size(), values_exists.data());
    roaring::BulkContext bulk_context;
    for (const auto value : values_exists) {
        assert_true(r.containsBulk(bulk_context, value));
    }
    for (const auto value : values_not_exists) {
        assert_false(r.containsBulk(bulk_context, value));
    }
}

DEFINE_TEST(test_cpp_remove_range) {
    {
        // min < r1.minimum, max > r1.maximum
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 4);
        r1.removeRangeClosed(0, 5);
        assert_true(r1.isEmpty());
    }
    {
        // min < r1.minimum, max < r1.maximum, max does not exactly match an
        // element
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 4);
        r1.removeRangeClosed(0, 3);
        Roaring r2 = Roaring::bitmapOf(1, 4);
        assert_true(r1 == r2);
    }
    {
        // min < r1.minimum, max < r1.maximum, max exactly matches an element
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 4);
        r1.removeRangeClosed(0, 2);
        Roaring r2 = Roaring::bitmapOf(1, 4);
        assert_true(r1 == r2);
    }
    {
        // min > r1.minimum, max > r1.maximum, min does not exactly match an
        // element
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 4);
        r1.removeRangeClosed(3, 5);
        Roaring r2 = Roaring::bitmapOf(2, 1, 2);
        assert_true(r1 == r2);
    }
    {
        // min > r1.minimum, max > r1.maximum, min exactly matches an element
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 4);
        r1.removeRangeClosed(2, 5);
        Roaring r2 = Roaring::bitmapOf(1, 1);
        assert_true(r1 == r2);
    }
    {
        // min > r1.minimum, max < r1.maximum, no elements between min and max
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 4);
        r1.removeRangeClosed(3, 3);
        Roaring r2 = Roaring::bitmapOf(3, 1, 2, 4);
        assert_true(r1 == r2);
    }
    {
        // max < r1.minimum
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 4);
        r1.removeRangeClosed(0, 0);
        Roaring r2 = Roaring::bitmapOf(3, 1, 2, 4);
        assert_true(r1 == r2);
    }
    {
        // min > r1.maximum
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 4);
        r1.removeRangeClosed(5, 6);
        Roaring r2 = Roaring::bitmapOf(3, 1, 2, 4);
        assert_true(r1 == r2);
    }
    {
        // min > max
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 4);
        r1.removeRangeClosed(2, 1);
        Roaring r2 = Roaring::bitmapOf(3, 1, 2, 4);
        assert_true(r1 == r2);
    }
}

DEFINE_TEST(test_cpp_mask) {
    {
        // mask: keep only values in [min, max), values outside are removed
        Roaring r1 = Roaring::bitmapOf(5, 1, 3, 5, 7, 9);
        r1.mask(3, 8);
        Roaring r2 = Roaring::bitmapOf(3, 3, 5, 7);
        assert_true(r1 == r2);
    }
    {
        // mask: min == max, result should be empty
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 3);
        r1.mask(2, 2);
        assert_true(r1.isEmpty());
    }
    {
        // mask: range covers all elements, nothing removed
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 3);
        r1.mask(0, 10);
        Roaring r2 = Roaring::bitmapOf(3, 1, 2, 3);
        assert_true(r1 == r2);
    }
    {
        // mask: empty bitmap, no effect
        Roaring r1;
        r1.mask(2, 5);
        assert_true(r1.isEmpty());
    }
    {
        // maskClosed: keep only values in [min, max], max is included
        Roaring r1 = Roaring::bitmapOf(5, 1, 3, 5, 7, 9);
        r1.maskClosed(3, 7);
        Roaring r2 = Roaring::bitmapOf(3, 3, 5, 7);
        assert_true(r1 == r2);
    }
    {
        // maskClosed: min == max, only that element remains if present
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 3);
        r1.maskClosed(2, 2);
        Roaring r2 = Roaring::bitmapOf(1, 2);
        assert_true(r1 == r2);
    }
    {
        // maskClosed: range covers all elements, nothing removed
        Roaring r1 = Roaring::bitmapOf(3, 1, 2, 3);
        r1.maskClosed(0, 10);
        Roaring r2 = Roaring::bitmapOf(3, 1, 2, 3);
        assert_true(r1 == r2);
    }
    {
        // maskClosed: empty bitmap, no effect
        Roaring r1;
        r1.maskClosed(2, 5);
        assert_true(r1.isEmpty());
    }
}

DEFINE_TEST(test_cpp_add_range_closed_64) {
    {
        // 32-bit integers
        Roaring64Map r1;
        r1.addRangeClosed(uint32_t(1), uint32_t(5));
        Roaring64Map r2;
        for (uint32_t v = 1; v <= 5; ++v) {
            r2.add(v);
        }
        assert_true(r1 == r2);
    }
    auto b1 = uint64_t(1) << 32;
    std::vector<std::pair<uint64_t, uint64_t>> ranges = {
        {b1, b1 + 10},
        {b1 + 100, b1 + 100},  // one element
        {b1 - 10, b1 + 10},
        {b1 + 2, b1 - 2}};
    for (const auto &range : ranges) {
        uint64_t min = range.first;
        uint64_t max = range.second;
        Roaring64Map r1;
        r1.addRangeClosed(min, max);
        Roaring64Map r2;
        for (uint64_t v = min; v <= max; ++v) {
            r2.add(v);
        }
        assert_true(r1 == r2);
    }
}
DEFINE_TEST(test_bitmap_of_32) {
    Roaring r1 = Roaring::bitmapOfList({1, 2, 4});
    r1.printf();
    printf("\n");
    Roaring r2 = Roaring::bitmapOf(3, 1, 2, 4);
    r2.printf();
    printf("\n");
    assert_true(r1 == r2);

    Roaring r1d = {1, 2, 4};
    assert_true(r1 == r1d);

    Roaring r3a = Roaring::bitmapOfList({7, 8, 9});
    r3a = {1, 2, 4};  // overwrite with assignment operator
    assert_true(r1 == r3a);
}

DEFINE_TEST(test_bitmap_of_64) {
    Roaring64Map r1 = Roaring64Map::bitmapOfList({1, 2, 4});
    r1.printf();
    Roaring64Map r2 =
        Roaring64Map::bitmapOf(3, uint64_t(1), uint64_t(2), uint64_t(4));
    r2.printf();
    assert_true(r1 == r2);

    Roaring64Map r1d = {1, 2, 4};
    assert_true(r1 == r1d);

    Roaring64Map r3a = Roaring64Map::bitmapOfList({7, 8, 9});
    r3a = {1, 2, 4};  // overwrite with assignment operator
    assert_true(r1 == r3a);
}

DEFINE_TEST(test_cpp_add_range_open_64) {
    {
        // 32-bit integers
        Roaring64Map r1;
        r1.addRange(uint32_t(1), uint32_t(5));
        Roaring64Map r2;
        for (uint32_t v = 1; v < 5; ++v) {
            r2.add(v);
        }
        assert_true(r1 == r2);
    }
    auto b1 = uint64_t(1) << 32;
    std::vector<std::pair<uint64_t, uint64_t>> ranges = {
        {b1, b1 + 10},
        {b1 - 10, b1 + 10},
        {b1 + 100, b1 + 100},  // empty
        {b1 + 2, b1 - 2}};
    for (const auto &range : ranges) {
        uint64_t min = range.first;
        uint64_t max = range.second;
        Roaring64Map r1;
        r1.addRange(min, max);
        Roaring64Map r2;
        for (uint64_t v = min; v < max; ++v) {
            r2.add(v);
        }
        assert_true(r1 == r2);
    }
}

DEFINE_TEST(test_cpp_add_range_closed_large_64) {
    uint32_t start_high = 300;
    for (uint32_t end_high = start_high; end_high != 305; ++end_high) {
        auto begin = (uint64_t(start_high) << 32) + 0x01234567;
        auto end = (uint64_t(end_high) << 32) + 0x89abcdef;
        Roaring64Map r1;
        r1.addRangeClosed(begin, end);
        auto size = end - begin + 1;
        assert_true(r1.cardinality() == size);
    }
}

DEFINE_TEST(test_cpp_add_range_open_large_64) {
    uint32_t start_high = 300;
    for (uint32_t end_high = start_high; end_high != 305; ++end_high) {
        auto begin = (uint64_t(start_high) << 32) + 0x01234567;
        auto end = (uint64_t(end_high) << 32) + 0x89abcdef;
        Roaring64Map r1;
        r1.addRange(begin, end);
        auto size = end - begin;
        assert_true(r1.cardinality() == size);
    }
}

DEFINE_TEST(test_cpp_contains_range_closed_64) {
    {
        // Empty bitmap.
        Roaring64Map r;
        assert_false(r.containsRangeClosed(uint64_t(1), uint64_t(10)));
        assert_true(r.containsRangeClosed(uint64_t(10), uint64_t(1)));
    }
    {
        // 32-bit overload (fast path for high=0 bucket)
        Roaring64Map r;
        r.addRangeClosed(uint32_t(1), uint32_t(10));
        assert_true(r.containsRangeClosed(uint32_t(1), uint32_t(10)));
        assert_false(r.containsRangeClosed(uint32_t(1), uint32_t(11)));
        assert_true(r.containsRangeClosed(uint32_t(5), uint32_t(4)));
        // No high=0 bucket
        Roaring64Map empty;
        assert_false(empty.containsRangeClosed(uint32_t(0), uint32_t(0)));
        assert_true(empty.containsRangeClosed(uint32_t(5), uint32_t(4)));
    }
    {
        // Single-bucket range with non-zero high.
        auto b1 = uint64_t(1) << 32;
        Roaring64Map r;
        r.addRangeClosed(b1 + 1, b1 + 10);
        assert_true(r.containsRangeClosed(b1 + 1, b1 + 10));
        assert_false(r.containsRangeClosed(b1, b1 + 10));
        assert_false(r.containsRangeClosed(b1 + 1, b1 + 11));
    }
    {
        // Range spanning two inner bitmaps.
        auto b1 = uint64_t(1) << 32;
        Roaring64Map r;
        r.addRangeClosed(b1 - 10, b1 + 10);
        assert_true(r.containsRangeClosed(b1 - 10, b1 + 10));
        assert_false(r.containsRangeClosed(b1 - 11, b1 + 10));
        assert_false(r.containsRangeClosed(b1 - 10, b1 + 11));
    }
    {
        // Range spanning three inner bitmaps.
        auto b1 = uint64_t(1) << 32;
        auto b2 = uint64_t(2) << 32;
        Roaring64Map r;
        r.addRangeClosed(b1 - 1, b2 + 1);
        assert_true(r.containsRangeClosed(b1 - 1, b2 + 1));
        // Remove a value from the middle bucket.
        r.remove(b1 + 42);
        assert_false(r.containsRangeClosed(b1 - 1, b2 + 1));
    }
    {
        // Start bucket full, one full bucket missing in the middle, end
        // bucket partial.
        auto b0 = uint64_t(0);
        auto b2 = uint64_t(2) << 32;
        auto uint32_max = (std::numeric_limits<uint32_t>::max)();
        Roaring64Map r;
        r.addRangeClosed(b0, b0 + uint32_max);
        r.addRangeClosed(b2, b2 + 5);
        assert_false(r.containsRangeClosed(b0, b2 + 5));
    }
    {
        // Start bucket full; query extends one value past it into an absent
        // bucket.
        auto b0 = uint64_t(0);
        auto b1 = uint64_t(1) << 32;
        auto uint32_max = (std::numeric_limits<uint32_t>::max)();
        Roaring64Map r;
        r.addRangeClosed(b0, b0 + uint32_max);
        assert_false(r.containsRangeClosed(b0, b1));
    }
    {
        // Range with max == UINT64_MAX.
        Roaring64Map r;
        r.add(UINT64_MAX - 2);
        r.add(UINT64_MAX - 1);
        r.add(UINT64_MAX);
        assert_true(r.containsRangeClosed(UINT64_MAX - 2, UINT64_MAX));
        r.remove(UINT64_MAX);
        assert_false(r.containsRangeClosed(UINT64_MAX - 2, UINT64_MAX));
    }
}

DEFINE_TEST(test_cpp_contains_range_64) {
    {
        // Empty range.
        Roaring64Map r;
        assert_true(r.containsRange(uint64_t(5), uint64_t(5)));
        assert_true(r.containsRange(uint64_t(10), uint64_t(1)));
        assert_false(r.containsRange(uint64_t(1), uint64_t(10)));
    }
    {
        // Half-open range spanning two inner bitmaps.
        auto b1 = uint64_t(1) << 32;
        Roaring64Map r;
        r.addRange(b1 - 10, b1 + 10);
        assert_true(r.containsRange(b1 - 10, b1 + 10));
        assert_false(r.containsRange(b1 - 10, b1 + 11));
        assert_false(r.containsRange(b1 - 11, b1 + 10));
    }
}

DEFINE_TEST(test_cpp_add_many) {
    std::vector<uint32_t> values = {9999, 123, 0xFFFFFFFF, 0xFFFFFFF7, 9999};
    Roaring r1;
    r1.addMany(values.size(), values.data());
    Roaring r2;
    for (const auto value : values) {
        r2.add(value);
    }
    assert_true(r1 == r2);
}

DEFINE_TEST(test_cpp_rank_many) {
    std::vector<uint32_t> values = {123, 9999, 9999, 0xFFFFFFF7, 0xFFFFFFFF};
    Roaring r1;
    r1.addMany(values.size(), values.data());

    std::vector<uint64_t> ranks(values.size());
    r1.rank_many(values.data(), values.data() + values.size(), ranks.data());
    std::vector<uint64_t> expect_ranks{1, 2, 2, 3, 4};
    assert_true(ranks == expect_ranks);
}

DEFINE_TEST(test_cpp_add_many_64) {
    {
        // 32-bit integers
        std::vector<uint32_t> values = {9999,       123, 0xFFFFFFFF,
                                        0xFFFFFFF7, 0,   9999};
        Roaring64Map r1;
        r1.addMany(values.size(), values.data());
        Roaring64Map r2;
        for (const auto value : values) {
            r2.add(value);
        }
        assert_true(r1 == r2);
    }

    auto b1 = uint64_t(1) << 32;
    auto b555 = uint64_t(555) << 32;

    std::vector<uint64_t> values = {
        b555 + 9999,       b1 + 123, b1 + 0xFFFFFFFF,
        b555 + 0xFFFFFFF7, 0,        b555 + 9999};
    Roaring64Map r1;
    r1.addMany(values.size(), values.data());
    Roaring64Map r2;
    for (const auto value : values) {
        r2.add(value);
    }
    assert_true(r1 == r2);
}

DEFINE_TEST(test_cpp_add_range_closed_combinatoric_64) {
    // Given 'num_slots_to_test' outer slots, we repeatedly seed a Roaring64Map
    // with all combinations of present and absent outer slots (basically the
    // powerset of {0...num_slots_to_test - 1}), then we add_range_closed
    // and see if the cardinality is what we expect.
    //
    // For example (assuming num_slots_to_test = 5), the iterations of the outer
    // loop represent these sets:
    // 1. {}
    // 2. {0}
    // 3. {1}
    // 4. {0, 1}
    // 5. {2}
    // 6. {0, 2}
    // 7. {1, 2}
    // 8. {0, 1, 2}
    // 9. {3}
    // and so forth...
    //
    // For example, in step 6 (representing set {0, 2}) we set a bit somewhere
    // in slot 0 and we set another bit somehwere in slot 2. The purpose of this
    // is to make sure 'addRangeClosed' does the right thing when it encounters
    // an arbitrary mix of present and absent slots. Then we call
    // 'addRangeClosed' over the whole range and confirm that the cardinality
    // is what we expect.
    const uint32_t num_slots_to_test = 5;
    const uint32_t base_slot = 50;

    const uint32_t bitmask_limit = 1 << num_slots_to_test;

    for (uint32_t bitmask = 0; bitmask < bitmask_limit; ++bitmask) {
        Roaring64Map roaring;

        // The 1-bits in 'bitmask' indicate which slots we want to seed
        // with a value.
        for (uint32_t bit_index = 0; bit_index < num_slots_to_test;
             ++bit_index) {
            if ((bitmask & (1 << bit_index)) == 0) {
                continue;
            }
            auto slot = base_slot + bit_index;
            auto value = (uint64_t(slot) << 32) + bit_index;
            roaring.add(value);
        }

        auto first_bucket = uint64_t(base_slot) << 32;
        auto last_bucket = uint64_t(base_slot + num_slots_to_test - 1) << 32;

        roaring.addRangeClosed(first_bucket, last_bucket + uint32_max);

        auto expected_cardinality = num_slots_to_test * (uint64_t(1) << 32);
        assert_int_equal(expected_cardinality, roaring.cardinality());
    }
}

DEFINE_TEST(test_cpp_remove_range_closed_64) {
    {
        // 32-bit integers
        Roaring64Map r1 =
            Roaring64Map::bitmapOf(3, uint64_t(1), uint64_t(2), uint64_t(4));
        r1.removeRangeClosed(uint32_t(2), uint32_t(3));
        Roaring64Map r2 = Roaring64Map::bitmapOf(2, uint64_t(1), uint64_t(4));
        assert_true(r1 == r2);
    }
    {
        // min < r1.minimum, max > r1.maximum
        Roaring64Map r1 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        r1.removeRangeClosed(uint64_t(0), uint64_t(5) << 32);
        assert_true(r1.isEmpty());
    }
    {
        // min < r1.minimum, max < r1.maximum, max does not exactly match an
        // element
        Roaring64Map r1 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        r1.removeRangeClosed(uint64_t(0), uint64_t(3) << 32);
        Roaring64Map r2 = Roaring64Map::bitmapOf(1, uint64_t(4) << 32);
        assert_true(r1 == r2);
    }
    {
        // min < r1.minimum, max < r1.maximum, max exactly matches the high bits
        // of an element
        Roaring64Map r1 =
            Roaring64Map::bitmapOf(4, uint64_t(1) << 32, uint64_t(2) << 32,
                                   (uint64_t(2) << 32) + 1, uint64_t(4) << 32);
        r1.removeRangeClosed(uint64_t(0), uint64_t(2) << 32);
        Roaring64Map r2 = Roaring64Map::bitmapOf(2, (uint64_t(2) << 32) + 1,
                                                 uint64_t(4) << 32);
        assert_true(r1 == r2);
    }
    {
        // min > r1.minimum, max > r1.maximum, min does not exactly match an
        // element
        Roaring64Map r1 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        r1.removeRangeClosed(uint64_t(3) << 32, uint64_t(5) << 32);
        Roaring64Map r2 =
            Roaring64Map::bitmapOf(2, uint64_t(1) << 32, uint64_t(2) << 32);
        assert_true(r1 == r2);
    }
    {
        // min > r1.minimum, max > r1.maximum, min exactly matches the high bits
        // of an element
        Roaring64Map r1 =
            Roaring64Map::bitmapOf(4, uint64_t(1) << 32, uint64_t(2) << 32,
                                   (uint64_t(2) << 32) + 1, uint64_t(4) << 32);
        r1.removeRangeClosed((uint64_t(2) << 32) + 1, uint64_t(5) << 32);
        Roaring64Map r2 =
            Roaring64Map::bitmapOf(2, uint64_t(1) << 32, uint64_t(2) << 32);
        assert_true(r1 == r2);
    }
    {
        // min > r1.minimum, max < r1.maximum, no elements between min and max
        Roaring64Map r1 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        r1.removeRangeClosed(uint64_t(3) << 32, (uint64_t(3) << 32) + 1);
        Roaring64Map r2 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        assert_true(r1 == r2);
    }
    {
        // max < r1.minimum
        Roaring64Map r1 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        r1.removeRangeClosed(uint64_t(1), uint64_t(2));
        Roaring64Map r2 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        assert_true(r1 == r2);
    }
    {
        // min > r1.maximum
        Roaring64Map r1 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        r1.removeRangeClosed(uint64_t(5) << 32, uint64_t(6) << 32);
        Roaring64Map r2 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        assert_true(r1 == r2);
    }
    {
        // min > max
        Roaring64Map r1 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        r1.removeRangeClosed(uint64_t(2) << 32, uint64_t(1) << 32);
        Roaring64Map r2 = Roaring64Map::bitmapOf(
            3, uint64_t(1) << 32, uint64_t(2) << 32, uint64_t(4) << 32);
        assert_true(r1 == r2);
    }
}

DEFINE_TEST(test_cpp_remove_range_64) {
    // Because removeRange delegates to removeRangeClosed, we do most of the
    // unit testing in test_cpp_remove_range_closed_64(). We just do a couple of
    // sanity checks here.
    Roaring64Map r1;
    auto b5 = uint64_t(5) << 32;

    r1.add(0u);         // 32-bit add
    r1.add(b5 + 1000);  // arbitrary 64 bit add
    r1.add(b5 + 1001);  // arbitrary 64 bit add
    r1.add(uint64_max - 1000);
    r1.add(uint64_max);  // highest possible bit

    // Half-open interval: result should be the set {0, maxUint64}
    r1.removeRange(1, uint64_max);

    Roaring64Map r2 = Roaring64Map::bitmapOf(2, uint64_t(0), uint64_max);
    assert_true(r1 == r2);
}

std::pair<doublechecked::Roaring64Map, doublechecked::Roaring64Map>
make_two_big_roaring64_maps() {
    // Insert a large number of pseudorandom numbers into two sets.
    const uint32_t randomSeed = 0xdeadbeef;
    const size_t numValues = 1000000;  // 1 million

    doublechecked::Roaring64Map roaring1;
    doublechecked::Roaring64Map roaring2;

    std::default_random_engine engine(randomSeed);
    std::uniform_int_distribution<uint64_t> rng;

    for (size_t i = 0; i < numValues; ++i) {
        auto value = rng(engine);
        auto choice = rng(engine) % 4;
        switch (choice) {
            case 0: {
                // Value is added only to set 1.
                roaring1.add(value);
                break;
            }

            case 1: {
                // Value is added only to set 2.
                roaring2.add(value);
                break;
            }

            case 2: {
                // Value is added to both sets.
                roaring1.add(value);
                roaring2.add(value);
                break;
            }

            case 3: {
                // Value is added to set 1, and a slightly different value
                // is added to set 2. This makes it likely that they are in
                // the same "outer" bin, but at a different "inner" position.
                roaring1.add(value);
                roaring2.add(value + 1);
                break;
            }

            default:
                assert_true(false);
        }
    }
    return std::make_pair(std::move(roaring1), std::move(roaring2));
}

DEFINE_TEST(test_cpp_union_64) {
    auto two_maps = make_two_big_roaring64_maps();

    auto &lhs = two_maps.first;
    const auto &rhs = two_maps.second;

    lhs |= rhs;
    assert_true(lhs.does_std_set_match_roaring());
}

DEFINE_TEST(test_cpp_intersect_64) {
    auto two_maps = make_two_big_roaring64_maps();

    auto &lhs = two_maps.first;
    const auto &rhs = two_maps.second;

    lhs &= rhs;
    assert_true(lhs.does_std_set_match_roaring());
}

DEFINE_TEST(test_cpp_difference_64) {
    auto two_maps = make_two_big_roaring64_maps();

    auto &lhs = two_maps.first;
    const auto &rhs = two_maps.second;

    lhs -= rhs;
    assert_true(lhs.does_std_set_match_roaring());
}

DEFINE_TEST(test_cpp_xor_64) {
    auto two_maps = make_two_big_roaring64_maps();

    auto &lhs = two_maps.first;
    const auto &rhs = two_maps.second;

    lhs ^= rhs;
    assert_true(lhs.does_std_set_match_roaring());
}

DEFINE_TEST(test_cpp_clear_64) {
    Roaring64Map roaring;

    uint64_t values64[4] = {123ULL, 0xA00000000AULL, 0xAFFFFFFF7ULL,
                            0xFFFFFFFFFULL};
    for (int i = 0; i < 4; ++i) {
        assert_true(roaring.addChecked(values64[i]));
    }

    roaring.clear();

    assert_true(roaring.isEmpty());
}

DEFINE_TEST(test_cpp_move_64) {
    Roaring64Map roaring;

    uint64_t values64[4] = {123ULL, 0xA00000000AULL, 0xAFFFFFFF7ULL,
                            0xFFFFFFFFFULL};
    for (int i = 0; i < 4; ++i) {
        assert_true(roaring.addChecked(values64[i]));
    }

    Roaring64Map::const_iterator i(roaring);
    i.move_equalorlarger(123ULL);
    assert_true(*i == 123ULL);
    i.move_equalorlarger(0xAFFFFFFF8ULL);
    assert_true(*i == 0xFFFFFFFFFULL);
    assert_false(i.move_equalorlarger(0xFFFFFFFFFFULL));
}

DEFINE_TEST(test_cpp_bidirectional_iterator_64) {
    Roaring64Map roaring;

    uint64_t values64[4] = {123ULL, 0xA00000000AULL, 0xAFFFFFFF7ULL,
                            0xFFFFFFFFFULL};
    for (int i = 0; i < 4; ++i) {
        assert_true(roaring.addChecked(values64[i]));
    }

    Roaring64Map::const_bidirectional_iterator i(roaring);
    i = roaring.begin();
    assert_true(*i++ == 123ULL);
    assert_true(*i++ == 0xAFFFFFFF7ULL);
    assert_true(*i++ == 0xFFFFFFFFFULL);
    assert_true(*i++ == 0xA00000000AULL);
    assert_true(i == roaring.end());
    assert_true(*--i == 0xA00000000AULL);
    assert_true(*--i == 0xFFFFFFFFFULL);
    assert_true(*--i == 0xAFFFFFFF7ULL);
    assert_true(*--i == 123ULL);
    assert_true(i == roaring.begin());
    i = roaring.end();
    i--;
    assert_true(*i-- == 0xA00000000AULL);
    assert_true(*i-- == 0xFFFFFFFFFULL);
    assert_true(*i-- == 0xAFFFFFFF7ULL);
    assert_true(*i == 123ULL);
    assert_true(i == roaring.begin());
}

// Roaring64Map iterator equality must also hold when the past-the-end iterator
// is the left-hand operand, without dereferencing it.  One bitmap holds only
// (1 << 32), which is what a dereferenced end() yields for a single-bucket map
// on libstdc++, hiding the bug behind an apparently valid value.
DEFINE_TEST(test_cpp_end_iterator_comparison_64) {
    std::vector<Roaring64Map> bitmaps;
    bitmaps.emplace_back();  // empty
    bitmaps.push_back(Roaring64Map::bitmapOf(1, uint64_t(1) << 32));
    bitmaps.push_back(Roaring64Map::bitmapOfList(
        {1, uint64_t(1) << 32, uint64_t(7) << 32, uint64_max}));

    for (const Roaring64Map &bitmap : bitmaps) {
        // Every value of the bitmap, then the past-the-end iterator.
        std::vector<Roaring64Map::const_iterator> iters;
        for (Roaring64Map::const_iterator it = bitmap.begin();
             it != bitmap.end(); ++it) {
            iters.push_back(it);
        }
        iters.push_back(bitmap.end());

        for (size_t a = 0; a < iters.size(); ++a) {
            for (size_t b = 0; b < iters.size(); ++b) {
                // The values are distinct, so only an iterator equals itself.
                if (a == b) {
                    assert_true(iters[a] == iters[b]);
                    assert_false(iters[a] != iters[b]);
                } else {
                    assert_false(iters[a] == iters[b]);
                    assert_true(iters[a] != iters[b]);
                }
            }
        }
    }
}

// Decrementing the end iterator of an empty Roaring64Map must leave it at the
// end instead of stepping before the beginning of the underlying std::map.
// Postfix decrement must walk the same values as prefix decrement.
DEFINE_TEST(test_cpp_decrement_end_iterator_64) {
    Roaring64Map empty;
    Roaring64Map::const_iterator it = empty.end();
    --it;
    assert_true(it == empty.end());
    Roaring64Map::const_iterator old = it--;
    assert_true(old == empty.end());
    assert_true(it == empty.end());

    std::vector<uint64_t> values = {1, 2, uint64_t(1) << 32,
                                    (uint64_t(7) << 32) + 5, uint64_max};
    Roaring64Map bitmap;
    for (uint64_t v : values) bitmap.add(v);
    Roaring64Map::const_iterator prefix = bitmap.end();
    Roaring64Map::const_iterator postfix = bitmap.end();
    for (size_t k = values.size(); k > 0; --k) {
        --prefix;
        Roaring64Map::const_iterator before = postfix--;
        if (k == values.size()) {
            assert_true(before == bitmap.end());
        } else {
            assert_true(*before == values[k]);
        }
        assert_true(*prefix == values[k - 1]);
        assert_true(*postfix == values[k - 1]);
        assert_true(prefix == postfix);
    }
    assert_true(prefix == bitmap.begin());
}

// Compares an operation with a serialized bitmap to the same operation in
// memory.
static void check_portable_inplace(
    size_t (Roaring::*op)(const char *, size_t),
    Roaring &(Roaring::*reference)(const Roaring &)) {
    const uint32_t key = 65536;
    Roaring a, b;
    for (uint32_t i = 0; i < 20000; i++) {
        a.add(2 * i);  // bitmap containers
        b.add(3 * i);
        a.add(key + 7 * i);  // several keys
    }
    a.addRange(5 * key + 100, 5 * key + 5000);  // run containers
    b.addRange(5 * key + 3000, 5 * key + 9000);
    b.addRange(6 * key, 6 * key + 10);  // only in b
    a.runOptimize();
    b.runOptimize();
    std::vector<char> buf(b.getSizeInBytes());
    assert_true(b.write(buf.data()) == buf.size());
    const std::vector<char> before = buf;

    Roaring expected = a;
    (expected.*reference)(b);
    Roaring r = a;
    assert_true((r.*op)(buf.data(), buf.size()) == buf.size());
    assert_true(r == expected);
    assert_true(buf == before);

    // invalid inputs leave the bitmap unchanged
    r = a;
    assert_true((r.*op)(buf.data(), buf.size() - 1) == 0);
    assert_true((r.*op)(buf.data(), 0) == 0);
    assert_true(r == a);
    std::fill(buf.begin(), buf.end(), '\xff');
    assert_true((r.*op)(buf.data(), buf.size()) == 0);
    assert_true(r == a);
}

DEFINE_TEST(test_cpp_portable_inplace) {
    check_portable_inplace(&Roaring::portableOrInplace, &Roaring::operator|=);
    check_portable_inplace(&Roaring::portableAndInplace, &Roaring::operator&=);
    check_portable_inplace(&Roaring::portableAndnotInplace,
                           &Roaring::operator-=);
    check_portable_inplace(&Roaring::portableXorInplace, &Roaring::operator^=);
}

DEFINE_TEST(test_cpp_frozen) {
    const uint64_t s = 65536;

    Roaring r1;
    r1.add(0);
    r1.add(uint32_max);
    r1.add(1000);
    r1.add(2000);
    r1.add(100000);
    r1.add(200000);
    r1.addRange(s * 10 + 100, s * 13 - 100);
    for (uint64_t i = 0; i < s * 3; i += 2) {
        r1.add(s * 20 + i);
    }
    r1.runOptimize();

    // allocate a buffer and serialize to it
    size_t num_bytes = r1.getFrozenSizeInBytes();
    char *buf = (char *)roaring_aligned_malloc(32, num_bytes);
    r1.writeFrozen(buf);

    // ensure the frozen bitmap is the same as the original
    const Roaring r2 = Roaring::frozenView(buf, num_bytes);
    assert_true(r1 == r2);

    {
        Roaring r;
        r.addRange(0, 100000);
        r.flip(90000, 91000);
        r.runOptimize();

        // allocate a buffer and serialize to it
        size_t num_bytes1 = r.getFrozenSizeInBytes();
        char *buf1 = (char *)roaring_aligned_malloc(32, num_bytes1);
        r.writeFrozen(buf1);

        // ensure the frozen bitmap is the same as the original
        const Roaring rr = Roaring::frozenView(buf1, num_bytes1);
        assert_true(r == rr);
        roaring_aligned_free(buf1);
    }
#if ROARING_EXCEPTIONS
    // try viewing a misaligned/invalid buffer
    try {
        Roaring::frozenView(buf + 1, num_bytes - 1);
        assert(false);
    } catch (...) {
    }
#endif

    // copy constructor
    {
        Roaring tmp(r2);
        assert_true(tmp == r1);
    }

    // copy operator
    {
        Roaring tmp;
        tmp = r2;
        assert_true(tmp == r1);
    }

    // move constructor
    {
        Roaring a = Roaring::frozenView(buf, num_bytes);
        Roaring b(std::move(a));
        assert_true(b == r1);
    }

    // move assignment operator
    {
        Roaring a = Roaring::frozenView(buf, num_bytes);
        Roaring b;
        b = std::move(a);
        assert_true(b == r1);
    }

    // copy assignment into a frozen view
    {
        Roaring frozen = Roaring::frozenView(buf, num_bytes);
        Roaring other;
        other.add(1);
        other.add(42);
        frozen = other;
        assert_true(frozen == other);
        frozen.add(99);
        assert_true(frozen.contains(99));
        const Roaring again = Roaring::frozenView(buf, num_bytes);
        assert_true(again == r1);
    }
    // move assignment into a frozen view
    {
        Roaring frozen = Roaring::frozenView(buf, num_bytes);
        Roaring other;
        other.add(7);
        frozen = std::move(other);
        assert_true(frozen.contains(7));
        assert_true(other.isEmpty());
        const Roaring again = Roaring::frozenView(buf, num_bytes);
        assert_true(again == r1);
    }
    // self-assignment of a frozen view
    {
        Roaring frozen = Roaring::frozenView(buf, num_bytes);
        Roaring &alias = frozen;
        frozen = alias;
        assert_true(frozen == r1);
        frozen = std::move(alias);
        assert_true(frozen == r1);
        const Roaring again = Roaring::frozenView(buf, num_bytes);
        assert_true(again == r1);
    }
    // clear a frozen view
    {
        Roaring frozen = Roaring::frozenView(buf, num_bytes);
        frozen.clear();
        assert_true(frozen.isEmpty());
        frozen.add(5);
        assert_true(frozen.contains(5));
        const Roaring again = Roaring::frozenView(buf, num_bytes);
        assert_true(again == r1);
    }

    roaring_aligned_free(buf);
}

DEFINE_TEST(test_cpp_frozen_64) {
    const uint64_t s = 65536;

    Roaring64Map r1;
    r1.add((uint64_t)0);
    r1.add((uint64_t)uint32_max);
    r1.add((uint64_t)1000);
    r1.add((uint64_t)2000);
    r1.add((uint64_t)100000);
    r1.add((uint64_t)200000);
    r1.add((uint64_t)5);
    r1.add((uint64_t)1ull);
    r1.add((uint64_t)2ull);
    r1.add((uint64_t)234294967296ull);
    r1.add((uint64_t)195839473298ull);
    r1.add((uint64_t)14000000000000000100ull);
    for (uint64_t i = s * 10 + 100; i < s * 13 - 100; i++) {
        r1.add(i);
    }
    // r1.addRange(s * 10 + 100, s * 13 - 100);
    for (uint64_t i = 0; i < s * 3; i += 2) {
        r1.add(s * 20 + i);
    }
    r1.runOptimize();

    size_t num_bytes = r1.getFrozenSizeInBytes();
    char *buf = (char *)roaring_aligned_malloc(32, num_bytes);
    r1.writeFrozen(buf);

    const Roaring64Map r2 = Roaring64Map::frozenView(buf);
    assert_true(r1 == r2);

    // copy constructor
    {
        Roaring64Map tmp(r2);
        assert_true(tmp == r1);
    }

    // copy operator
    {
        Roaring64Map tmp;
        tmp = r2;
        assert_true(tmp == r1);
    }

    // move constructor
    {
        Roaring64Map a = Roaring64Map::frozenView(buf);
        Roaring64Map b(std::move(a));
        assert_true(b == r1);
    }

    // move assignment operator
    {
        Roaring64Map a = Roaring64Map::frozenView(buf);
        Roaring64Map b;
        b = std::move(a);
        assert_true(b == r1);
    }

    roaring_aligned_free(buf);
}

#if ROARING_UNSAFE_FROZEN_TESTS
// This test is unsafe, as it may trigger unaligned memory access
// It is only enabled if ROARING_UNSAFE_FROZEN_TESTS is defined.
DEFINE_TEST(test_cpp_frozen_portable) {
    const uint64_t s = 65536;

    Roaring r1;
    r1.add(0);
    r1.add(uint32_max);
    r1.add(1000);
    r1.add(2000);
    r1.add(100000);
    r1.add(200000);
    r1.addRange(s * 10 + 100, s * 13 - 100);
    for (uint64_t i = 0; i < s * 3; i += 2) {
        r1.add(s * 20 + i);
    }
    r1.runOptimize();

    // allocate a buffer and serialize to it
    size_t num_bytes = r1.getSizeInBytes(true);
    char *buf = (char *)malloc(num_bytes);
    r1.write(buf, true);

    // ensure the frozen bitmap is the same as the original
    const Roaring r2 = Roaring::portableDeserializeFrozen(buf);
    assert_true(r1 == r2);

    {
        Roaring r;
        r.addRange(0, 100000);
        r.flip(90000, 91000);
        r.runOptimize();

        // allocate a buffer and serialize to it
        size_t num_bytes1 = r.getSizeInBytes(true);
        char *buf1 = (char *)malloc(num_bytes1);
        r.write(buf1, true);

        // ensure the frozen bitmap is the same as the original
        const Roaring rr = Roaring::portableDeserializeFrozen(buf1);
        assert_true(r == rr);
        free(buf1);
    }

    // copy constructor
    {
        Roaring tmp(r2);
        assert_true(tmp == r1);
    }

    // copy operator
    {
        Roaring tmp;
        tmp = r2;
        assert_true(tmp == r1);
    }

    // move constructor
    {
        Roaring a = Roaring::portableDeserializeFrozen(buf);
        Roaring b(std::move(a));
        assert_true(b == r1);
    }

    // move assignment operator
    {
        Roaring a = Roaring::portableDeserializeFrozen(buf);
        Roaring b;
        b = std::move(a);
        assert_true(b == r1);
    }

    free(buf);
}
#endif  // ROARING_UNSAFE_FROZEN_TESTS

#if ROARING_UNSAFE_FROZEN_TESTS
// This test is unsafe, as it may trigger unaligned memory access
// It is only enabled if ROARING_UNSAFE_FROZEN_TESTS is defined.
DEFINE_TEST(test_cpp_frozen_64_portable) {
    const uint64_t s = 65536;

    Roaring64Map r1;
    r1.add((uint64_t)0);
    r1.add((uint64_t)uint32_max);
    r1.add((uint64_t)1000);
    r1.add((uint64_t)2000);
    r1.add((uint64_t)100000);
    r1.add((uint64_t)200000);
    r1.add((uint64_t)5);
    r1.add((uint64_t)1ull);
    r1.add((uint64_t)2ull);
    r1.add((uint64_t)234294967296ull);
    r1.add((uint64_t)195839473298ull);
    r1.add((uint64_t)14000000000000000100ull);
    for (uint64_t i = s * 10 + 100; i < s * 13 - 100; i++) {
        r1.add(i);
    }
    // r1.addRange(s * 10 + 100, s * 13 - 100);
    for (uint64_t i = 0; i < s * 3; i += 2) {
        r1.add(s * 20 + i);
    }
    r1.runOptimize();

    size_t num_bytes = r1.getSizeInBytes(true);
    char *buf = (char *)malloc(num_bytes);
    r1.write(buf, true);

    const Roaring64Map r2 = Roaring64Map::portableDeserializeFrozen(buf);
    assert_true(r1 == r2);

    // copy constructor
    {
        Roaring64Map tmp(r2);
        assert_true(tmp == r1);
    }

    // copy operator
    {
        Roaring64Map tmp;
        tmp = r2;
        assert_true(tmp == r1);
    }

    // move constructor
    {
        Roaring64Map a = Roaring64Map::portableDeserializeFrozen(buf);
        Roaring64Map b(std::move(a));
        assert_true(b == r1);
    }

    // move assignment operator
    {
        Roaring64Map a = Roaring64Map::portableDeserializeFrozen(buf);
        Roaring64Map b;
        b = std::move(a);
        assert_true(b == r1);
    }

    free(buf);
}
#endif  // ROARING_UNSAFE_FROZEN_TESTS

DEFINE_TEST(test_cpp_flip) {
    {
        // flipping an empty map works as expected
        Roaring r1;
        r1.flip(2, 5);
        Roaring r2 = Roaring::bitmapOf(3, 2, 3, 4);
        assert_true(r1 == r2);
    }
    {
        // nothing is affected outside of the given range
        Roaring r1 = Roaring::bitmapOf(3, 1, 3, 6);
        r1.flip(2, 5);
        Roaring r2 = Roaring::bitmapOf(4, 1, 2, 4, 6);
        assert_true(r1 == r2);
    }
    {
        // given range can go outside of existing range
        Roaring r1 = Roaring::bitmapOf(2, 1, 3);
        r1.flip(0, 5);
        Roaring r2 = Roaring::bitmapOf(3, 0, 2, 4);
        assert_true(r1 == r2);
    }
    {
        // range end is exclusive
        Roaring r1 = Roaring::bitmapOf(2, 1, 3);
        r1.flip(1, 3);
        Roaring r2 = Roaring::bitmapOf(2, 2, 3);
        assert_true(r1 == r2);
    }
    {
        // uint32 max can be flipped
        Roaring r1 = Roaring::bitmapOf(1, uint32_max);
        r1.flip(uint32_max, static_cast<uint64_t>(uint32_max) + 1);
        assert_true(r1.isEmpty());
    }
    {
        // empty range does nothing
        Roaring r1 = Roaring::bitmapOf(2, 2, 3);
        Roaring r2 = r1;
        r1.flip(2, 2);
        assert_true(r1 == r2);
    }
}

// Range ends beyond 2^32 must be treated as 2^32, not wrap around.
DEFINE_TEST(test_cpp_range_end_beyond_universe) {
    const uint64_t universe = static_cast<uint64_t>(uint32_max) + 1;
    {
        // addRange with an end past 2^32 adds up to uint32 max
        Roaring r1;
        r1.addRange(uint32_max - 1, universe + 1);
        Roaring r2 = Roaring::bitmapOf(2, uint32_max - 1, uint32_max);
        assert_true(r1 == r2);
        // a range starting at 2^32 is empty: 0 must not be added
        r1.addRange(universe, universe + 1);
        assert_true(r1 == r2);
    }
    {
        // removeRange with an end past 2^32 removes uint32 max
        Roaring r1 = Roaring::bitmapOf(3, 0, 7, uint32_max);
        r1.removeRange(5, std::numeric_limits<uint64_t>::max());
        Roaring r2 = Roaring::bitmapOf(1, 0);
        assert_true(r1 == r2);
        // a range starting at 2^32 is empty: 0 must not be removed
        r1.removeRange(universe, universe + 1);
        assert_true(r1 == r2);
    }
    {
        // containsRange: {0} does not contain [0, 2^32 + 1)
        Roaring r1 = Roaring::bitmapOf(1, 0);
        assert_false(r1.containsRange(0, universe + 1));
        r1.add(uint32_max);
        assert_true(
            r1.containsRange(uint32_max, std::numeric_limits<uint64_t>::max()));
    }
    {
        // flip with an end past 2^32 flips up to uint32 max
        Roaring r1;
        r1.flip(uint32_max - 1, universe + 1);
        Roaring r2 = Roaring::bitmapOf(2, uint32_max - 1, uint32_max);
        assert_true(r1 == r2);
        // a range starting at 2^32 is empty: 0 must not be flipped
        r1.flip(universe, universe + 1);
        assert_true(r1 == r2);
    }
    {
        // mask with an end past 2^32 keeps uint32 max
        Roaring r1 = Roaring::bitmapOf(3, 1, 5, uint32_max);
        r1.mask(2, universe + 1);
        Roaring r2 = Roaring::bitmapOf(2, 5, uint32_max);
        assert_true(r1 == r2);
    }
}

DEFINE_TEST(test_cpp_flip_closed) {
    {
        // flipping an empty map works as expected
        Roaring r1;
        r1.flipClosed(2, 5);
        Roaring r2 = Roaring::bitmapOf(4, 2, 3, 4, 5);
        assert_true(r1 == r2);
    }
    {
        // nothing is affected outside of the given range
        Roaring r1 = Roaring::bitmapOf(3, 1, 3, 6);
        r1.flipClosed(2, 4);
        Roaring r2 = Roaring::bitmapOf(4, 1, 2, 4, 6);
        assert_true(r1 == r2);
    }
    {
        // given range can go outside of existing range
        Roaring r1 = Roaring::bitmapOf(2, 1, 3);
        r1.flipClosed(0, 4);
        Roaring r2 = Roaring::bitmapOf(3, 0, 2, 4);
        assert_true(r1 == r2);
    }
    {
        // range end is inclusive
        Roaring r1 = Roaring::bitmapOf(2, 1, 3);
        r1.flipClosed(1, 2);
        Roaring r2 = Roaring::bitmapOf(2, 2, 3);
        assert_true(r1 == r2);
    }
    {
        // uint32 max can be flipped
        Roaring r1 = Roaring::bitmapOf(1, uint32_max);
        r1.flipClosed(uint32_max, uint32_max);
        assert_true(r1.isEmpty());
    }
    {
        // empty range does nothing
        Roaring r1 = Roaring::bitmapOf(2, 2, 3);
        Roaring r2 = r1;
        r1.flipClosed(2, 1);
        assert_true(r1 == r2);
    }
}

DEFINE_TEST(test_cpp_flip_64) {
    {
        // 32-bit test
        {
            // flipping an empty map works as expected
            Roaring64Map r1;
            r1.flip(2, 5);
            auto r2 = Roaring64Map::bitmapOf(3, uint64_t(2), uint64_t(3),
                                             uint64_t(4));
            assert_true(r1 == r2);
        }
        {
            // nothing is affected outside of the given range
            auto r1 = Roaring64Map::bitmapOf(3, uint64_t(1), uint64_t(3),
                                             uint64_t(6));
            r1.flip(uint32_t(2), uint32_t(5));
            Roaring64Map r2 = Roaring64Map::bitmapOf(
                4, uint64_t(1), uint64_t(2), uint64_t(4), uint64_t(6));
            assert_true(r1 == r2);
        }
        {
            // given range can go outside of existing range
            auto r1 = Roaring64Map::bitmapOf(2, uint64_t(1), uint64_t(3));
            r1.flip(uint32_t(0), uint32_t(5));
            auto r2 = Roaring64Map::bitmapOf(3, uint64_t(0), uint64_t(2),
                                             uint64_t(4));
            assert_true(r1 == r2);
        }
        {
            // range end is exclusive
            auto r1 = Roaring64Map::bitmapOf(2, uint64_t(1), uint64_t(3));
            r1.flip(uint32_t(1), uint32_t(3));
            auto r2 = Roaring64Map::bitmapOf(2, uint64_t(2), uint64_t(3));
            assert_true(r1 == r2);
        }
        {
            // uint32 max can be flipped
            auto r1 = Roaring64Map::bitmapOf(1, uint64_t(uint32_max));
            r1.flip(uint32_max, uint64_t(uint32_max) + 1);
            assert_true(r1.isEmpty());
        }
        {
            // empty range does nothing
            auto r1 = Roaring64Map::bitmapOf(2, uint64_t(2), uint64_t(3));
            auto r2 = r1;
            r1.flip(uint32_t(2), uint32_t(2));
            assert_true(r1 == r2);
        }
    }

    const auto b1 = uint64_t(1) << 32;
    const auto b2 = uint64_t(2) << 32;

    {
        // nothing is affected outside of the given range
        Roaring64Map r1 = Roaring64Map::bitmapOf(3, b1 - 3, b1, b1 + 3);
        r1.flip(b1 - 2, b1 + 2);
        Roaring64Map r2 =
            Roaring64Map::bitmapOf(5, b1 - 3, b1 - 2, b1 - 1, b1 + 1, b1 + 3);
        assert_true(r1 == r2);
    }
    {
        // given range can go outside of existing range
        Roaring64Map r1 = Roaring64Map::bitmapOf(2, b1 - 2, b1);
        r1.flip(b1 - 3, b1 + 2);
        Roaring64Map r2 = Roaring64Map::bitmapOf(3, b1 - 3, b1 - 1, b1 + 1);
        assert_true(r1 == r2);
    }
    {
        // range end is exclusive
        Roaring64Map r1 = Roaring64Map::bitmapOf(2, b2 - 1, b2 + 2);
        r1.flip(b2 - 1, b2 + 2);
        Roaring64Map r2;
        for (uint64_t i = b2; i <= b2 + 2; ++i) {
            r2.add(i);
        }
        assert_true(r1 == r2);
    }
    {
        // uint32 max can be flipped
        Roaring64Map r1 =
            Roaring64Map::bitmapOf(1, static_cast<uint64_t>(uint32_max));
        r1.flip(uint32_max, static_cast<uint64_t>(uint32_max) + 1);
        assert_true(r1.isEmpty());
    }
    {
        // empty range does nothing
        Roaring64Map r1 = Roaring64Map::bitmapOf(2, b1 - 1, b1);
        Roaring64Map r2 = r1;
        r1.flip(b1 - 1, b1 - 1);
        assert_true(r1 == r2);
    }
}

DEFINE_TEST(test_cpp_flip_closed_64) {
    {
        // 32-bit test
        {
            // flipping an empty map works as expected
            Roaring64Map r1;
            r1.flipClosed(uint32_t(2), uint32_t(5));
            auto r2 = Roaring64Map::bitmapOf(4, uint64_t(2), uint64_t(3),
                                             uint64_t(4), uint64_t(5));
            assert_true(r1 == r2);
        }
        {
            // nothing is affected outside of the given range
            auto r1 = Roaring64Map::bitmapOf(3, uint64_t(1), uint64_t(3),
                                             uint64_t(6));
            r1.flipClosed(uint32_t(2), uint32_t(4));
            Roaring64Map r2 = Roaring64Map::bitmapOf(
                4, uint64_t(1), uint64_t(2), uint64_t(4), uint64_t(6));
            assert_true(r1 == r2);
        }
        {
            // given range can go outside of existing range
            auto r1 = Roaring64Map::bitmapOf(2, uint64_t(1), uint64_t(3));
            r1.flipClosed(uint32_t(0), uint32_t(4));
            auto r2 = Roaring64Map::bitmapOf(3, uint64_t(0), uint64_t(2),
                                             uint64_t(4));
            assert_true(r1 == r2);
        }
        {
            // range end is inclusive
            auto r1 = Roaring64Map::bitmapOf(2, uint64_t(1), uint64_t(3));
            r1.flipClosed(uint32_t(1), uint32_t(2));
            auto r2 = Roaring64Map::bitmapOf(2, uint64_t(2), uint64_t(3));
            assert_true(r1 == r2);
        }
        {
            // uint32 max can be flipped
            auto r1 = Roaring64Map::bitmapOf(1, uint64_t(uint32_max));
            r1.flipClosed(uint32_max, uint32_max);
            assert_true(r1.isEmpty());
        }
        {
            // empty range does nothing
            auto r1 = Roaring64Map::bitmapOf(2, uint64_t(2), uint64_t(3));
            auto r2 = r1;
            r1.flipClosed(uint32_t(2), uint32_t(1));
            assert_true(r1 == r2);
        }
    }

    const auto b1 = uint64_t(1) << 32;
    const auto b2 = uint64_t(2) << 32;

    {
        // nothing is affected outside of the given range
        Roaring64Map r1 = Roaring64Map::bitmapOf(3, b1 - 3, b1, b1 + 3);
        r1.flipClosed(b1 - 2, b1 + 1);
        Roaring64Map r2 =
            Roaring64Map::bitmapOf(5, b1 - 3, b1 - 2, b1 - 1, b1 + 1, b1 + 3);
        assert_true(r1 == r2);
    }
    {
        // given range can go outside of existing range
        Roaring64Map r1 = Roaring64Map::bitmapOf(2, b1 - 2, b1);
        r1.flipClosed(b1 - 3, b1 + 1);
        Roaring64Map r2 = Roaring64Map::bitmapOf(3, b1 - 3, b1 - 1, b1 + 1);
        assert_true(r1 == r2);
    }
    {
        // range end is inclusive
        Roaring64Map r1 = Roaring64Map::bitmapOf(2, b2 - 1, b2 + 2);
        r1.flipClosed(b2 - 1, b2 + 1);
        Roaring64Map r2;
        for (uint64_t i = b2; i <= b2 + 2; ++i) {
            r2.add(i);
        }
        assert_true(r1 == r2);
    }
    {
        // uint32 max can be flipped
        Roaring64Map r1 =
            Roaring64Map::bitmapOf(1, static_cast<uint64_t>(uint32_max));
        r1.flipClosed(uint32_max, uint32_max);
        assert_true(r1.isEmpty());
    }
    {
        // empty range does nothing
        Roaring64Map r1 = Roaring64Map::bitmapOf(2, b1 - 1, b1);
        Roaring64Map r2 = r1;
        r1.flipClosed(b1 - 1, b1 - 2);
        assert_true(r1 == r2);
    }
}

DEFINE_TEST(test_combinatoric_flip_many_64) {
    // Given 'num_slots_to_test' outer slots, we repeatedly seed a Roaring64Map
    // with all combinations of present and absent outer slots (basically the
    // powerset of {0...num_slots_to_test - 1}), then we add_range_closed
    // and see if the cardinality is what we expect.
    //
    // For example (assuming num_slots_to_test = 5), the iterations of the outer
    // loop represent these sets:
    // 1. {}
    // 2. {0}
    // 3. {1}
    // 4. {0, 1}
    // 5. {2}
    // 6. {0, 2}
    // 7. {1, 2}
    // 8. {0, 1, 2}
    // 9. {3}
    // and so forth...
    //
    // For example, in step 6 (representing set {0, 2}) we set a bit somewhere
    // in slot 0 and we set another bit somehwere in slot 2. The purpose of this
    // is to make sure 'flipClosed' does the right thing when it encounters
    // an arbitrary mix of present and absent slots. Then we call
    // 'flipClosed' over the whole range and confirm that the cardinality
    // is what we expect.
    const uint32_t num_slots_to_test = 5;
    const uint32_t base_slot = 50;

    const uint32_t bitmask_limit = 1 << num_slots_to_test;

    for (uint32_t bitmask = 0; bitmask < bitmask_limit; ++bitmask) {
        Roaring64Map roaring;
        uint32_t num_one_bits = 0;

        // The 1-bits in 'bitmask' indicate which slots we want to seed
        // with a value.
        for (uint32_t bit_index = 0; bit_index < num_slots_to_test;
             ++bit_index) {
            if ((bitmask & (1 << bit_index)) == 0) {
                continue;
            }
            auto slot = base_slot + bit_index;
            auto value = (uint64_t(slot) << 32) + 0x1234567 + bit_index;
            roaring.add(value);
            ++num_one_bits;
        }

        auto first_bucket = uint64_t(base_slot) << 32;
        auto last_bucket = uint64_t(base_slot + num_slots_to_test - 1) << 32;

        roaring.flipClosed(first_bucket, last_bucket + uint32_max);

        // Slots not initalized with a bit will now have cardinality 2^32
        // Slots initialized with a bit will have cardinality 2^32 - 1
        auto expected_cardinality =
            num_slots_to_test * (uint64_t(1) << 32) - num_one_bits;
        assert_int_equal(expected_cardinality, roaring.cardinality());
    }
}

DEFINE_TEST(test_cpp_and_cardinality_64_basic) {
    Roaring64Map r1, r2;
    for (uint64_t i = 0; i < 100; ++i) {
        r1.add(i);
        r1.add((uint64_t(1) << 32) + i);
    }
    for (uint64_t i = 50; i < 150; ++i) {
        r2.add(i);
        r2.add((uint64_t(1) << 32) + i);
    }
    assert_true(r1.and_cardinality(r2) == 100);
}

DEFINE_TEST(test_cpp_and_cardinality_64_disjoint_keys) {
    Roaring64Map r1, r2;
    r1.add(uint64_t(1));
    r1.add((uint64_t(2) << 32) + 5);
    r2.add((uint64_t(7) << 32) + 1);
    r2.add((uint64_t(9) << 32) + 5);
    assert_true(r1.and_cardinality(r2) == 0);
    assert_false(r1.intersect(r2));
}

DEFINE_TEST(test_cpp_intersect_predicate_64) {
    Roaring64Map r1, r2, empty;
    r1.add(uint64_t(1));
    r1.add((uint64_t(3) << 32) + 8);
    r2.add((uint64_t(3) << 32) + 8);
    assert_true(r1.intersect(r2));
    assert_true(r2.intersect(r1));
    assert_false(r1.intersect(empty));
    assert_false(empty.intersect(r1));
    assert_false(empty.intersect(empty));
    assert_true(r1.intersect(r1));
}

DEFINE_TEST(test_cpp_and_cardinality_64_matches_materialized) {
    Roaring64Map r1, r2;
    for (uint64_t k = 0; k < 4; ++k) {
        for (uint64_t i = 0; i < 200; i += 3) {
            r1.add((k << 32) + i);
        }
        for (uint64_t i = 0; i < 200; i += 2) {
            r2.add(((k + 1) << 32) + i);
        }
    }
    assert_true(r1.and_cardinality(r2) == (r1 & r2).cardinality());
    assert_true(r1.intersect(r2) == ((r1 & r2).cardinality() > 0));
}

DEFINE_TEST(test_cpp_or_cardinality_64) {
    Roaring64Map r1, r2, empty;
    for (uint64_t i = 0; i < 100; ++i) {
        r1.add(i);
        r1.add((uint64_t(2) << 32) + i);
    }
    for (uint64_t i = 50; i < 150; ++i) {
        r2.add(i);
        r2.add((uint64_t(8) << 32) + i);
    }
    assert_true(r1.or_cardinality(r2) == (r1 | r2).cardinality());
    assert_true(r2.or_cardinality(r1) == (r1 | r2).cardinality());
    assert_true(r1.or_cardinality(empty) == r1.cardinality());
    assert_true(empty.or_cardinality(r1) == r1.cardinality());
    assert_true(r1.or_cardinality(r1) == r1.cardinality());
}

DEFINE_TEST(test_cpp_xor_cardinality_64) {
    Roaring64Map r1, r2, empty;
    for (uint64_t i = 0; i < 100; ++i) {
        r1.add(i);
        r1.add((uint64_t(4) << 32) + i);
    }
    for (uint64_t i = 50; i < 150; ++i) {
        r2.add(i);
        r2.add((uint64_t(6) << 32) + i);
    }
    assert_true(r1.xor_cardinality(r2) == (r1 ^ r2).cardinality());
    assert_true(r2.xor_cardinality(r1) == (r1 ^ r2).cardinality());
    assert_true(r1.xor_cardinality(empty) == r1.cardinality());
    assert_true(r1.xor_cardinality(r1) == 0);
}

DEFINE_TEST(test_cpp_andnot_cardinality_64) {
    Roaring64Map r1, r2, empty;
    for (uint64_t i = 0; i < 100; ++i) {
        r1.add(i);
        r1.add((uint64_t(3) << 32) + i);
    }
    for (uint64_t i = 50; i < 150; ++i) {
        r2.add(i);
        r2.add((uint64_t(5) << 32) + i);
    }
    // A key held only by r1, so the two differences have distinct sizes and
    // the asymmetry check below is meaningful.
    r1.add((uint64_t(9) << 32) + 1);
    assert_true(r1.andnot_cardinality(r2) == (r1 - r2).cardinality());
    assert_true(r2.andnot_cardinality(r1) == (r2 - r1).cardinality());
    assert_true(r1.andnot_cardinality(r2) != r2.andnot_cardinality(r1));
    assert_true(r1.andnot_cardinality(empty) == r1.cardinality());
    assert_true(empty.andnot_cardinality(r1) == 0);
    assert_true(r1.andnot_cardinality(r1) == 0);
}

DEFINE_TEST(test_cpp_set_cardinality_64_checked) {
    // The checked wrappers assert against std::set, so simply calling each
    // method on operands with shared, disjoint and one-sided keys is the test.
    doublechecked::Roaring64Map r1, r2, empty;
    for (uint64_t k = 0; k < 3; ++k) {
        for (uint64_t i = 0; i < 300; i += 7) {
            r1.add((k << 32) + i);
        }
        for (uint64_t i = 0; i < 300; i += 5) {
            r2.add(((k + 1) << 32) + i);
        }
    }
    r1.add((uint64_t(90) << 32) + 3);
    r2.add((uint64_t(91) << 32) + 4);

    const doublechecked::Roaring64Map *operands[3] = {&r1, &r2, &empty};
    for (auto *a : operands) {
        for (auto *b : operands) {
            a->and_cardinality(*b);
            a->intersect(*b);
            a->or_cardinality(*b);
            a->xor_cardinality(*b);
            a->andnot_cardinality(*b);
        }
    }
}

DEFINE_TEST(test_cpp_is_subset_64) {
    Roaring64Map r1 = Roaring64Map::bitmapOf(1, uint64_t(1));
    Roaring64Map r2 = Roaring64Map::bitmapOf(1, uint64_t(1) << 32);
    Roaring64Map r3 = r1 & r2;
    assert_true(r3.isSubset(r1));
    assert_true(r3.isSubset(r2));
}

DEFINE_TEST(test_cpp_fast_union_64) {
    auto update = [](Roaring64Map *dest, uint32_t bitmask, uint32_t offset) {
        for (uint32_t i = 0; i != 32; ++i) {
            if ((bitmask & (1 << i)) != 0) {
                dest->add(offset + i);
            }
        }
    };

    // Generate three Roaring64Maps that have a variety of combinations of
    // present and absent slots and calculate their union with fastunion.
    const uint32_t num_slots_to_test = 4;
    const uint32_t bitmask_limit = 1 << num_slots_to_test;

    for (size_t r0_bitmask = 0; r0_bitmask != bitmask_limit; ++r0_bitmask) {
        for (size_t r1_bitmask = 0; r1_bitmask != bitmask_limit; ++r1_bitmask) {
            for (size_t r2_bitmask = 0; r2_bitmask != bitmask_limit;
                 ++r2_bitmask) {
                Roaring64Map r0_map, r1_map, r2_map;
                update(&r0_map, r0_bitmask, 0);
                update(&r1_map, r1_bitmask, 0x1000);
                update(&r2_map, r2_bitmask, 0x2000);

                const Roaring64Map *maps[] = {&r0_map, &r1_map, &r2_map};
                auto actual = Roaring64Map::fastunion(3, maps);

                Roaring64Map expected;
                update(&expected, r0_bitmask, 0);
                update(&expected, r1_bitmask, 0x1000);
                update(&expected, r2_bitmask, 0x2000);

                assert_true(expected == actual);
            }
        }
    }
}

DEFINE_TEST(test_cpp_to_string) {
    // test toString
    const auto b5 = uint64_t(5) << 32;

    {
        // 32-bit test.
        Roaring a;
        assert_string_equal("{}", a.toString().c_str());

        a.add(1);
        assert_string_equal("{1}", a.toString().c_str());

        a.add(2);
        a.add(3);
        a.add(uint32_max);
        assert_string_equal("{1,2,3,4294967295}", a.toString().c_str());
    }

    {
        // 64-bit test.
        Roaring64Map r;
        assert_string_equal("{}", r.toString().c_str());

        r.add(b5 + 100);
        assert_string_equal("{21474836580}", r.toString().c_str());

        r.add(1u);
        r.add(2u);
        r.add(uint32_max);
        r.add(uint64_max);
        assert_string_equal("{1,2,4294967295,21474836580,18446744073709551615}",
                            r.toString().c_str());
    }
}

DEFINE_TEST(test_cpp_remove_run_compression) {
    Roaring r;
    uint32_t max = (std::numeric_limits<uint32_t>::max)();
    for (uint32_t i = max - 10; i != 0; ++i) {
        r.add(i);
    }
    r.runOptimize();
    r.removeRunCompression();
}

// Returns true on success, false on exception.
bool test64Deserialize(const std::string &filename) {
    std::ifstream in(TEST_DATA_DIR + filename, std::ios::binary);
    std::vector<char> buf1(std::istreambuf_iterator<char>(in), {});
    printf("Reading %lu bytes\n", (unsigned long)buf1.size());
    Roaring64Map roaring;
#if ROARING_EXCEPTIONS
    try {
        roaring = Roaring64Map::readSafe(buf1.data(), buf1.size());
    } catch (...) {
        return false;
    }
#else   // ROARING_EXCEPTIONS
    roaring = Roaring64Map::readSafe(buf1.data(), buf1.size());
#endif  // ROARING_EXCEPTIONS
    std::vector<char> buf2(roaring.getSizeInBytes());
    assert_true(buf1.size() == buf2.size());
    assert_true(roaring.write(buf2.data()) == buf2.size());
    for (size_t i = 0; i < buf1.size(); ++i) {
        assert_true(buf1[i] == buf2[i]);
    }
    return true;
}

// The valid files were created with cpp_unit_util.cpp.
DEFINE_TEST(test_cpp_deserialize_64_empty) {
    assert_true(test64Deserialize("64mapempty.bin"));
}

DEFINE_TEST(test_cpp_deserialize_64_32bit_vals) {
    assert_true(test64Deserialize("64map32bitvals.bin"));
}

DEFINE_TEST(test_cpp_deserialize_64_spread_vals) {
    assert_true(test64Deserialize("64mapspreadvals.bin"));
}

DEFINE_TEST(test_cpp_deserialize_64_high_vals) {
    assert_true(test64Deserialize("64maphighvals.bin"));
}

DEFINE_TEST(test_cpp_deserialize_add_offset) {
    std::string filename = "addoffsetinput.bin";
    std::ifstream in(TEST_DATA_DIR + filename, std::ios::binary);
    std::vector<char> buf1(std::istreambuf_iterator<char>(in), {});
    printf("Reading %lu bytes\n", (unsigned long)buf1.size());
    Roaring r0 = Roaring::readSafe(buf1.data(), buf1.size());

    const uint32_t offset = 4107040;
    const uint64_t cardinality = r0.cardinality();

    Roaring r1(roaring_bitmap_add_offset(&r0.roaring, offset));

    std::vector<char> buf2(r1.getSizeInBytes());
    r1.write(buf2.data());
    Roaring r2 = Roaring::readSafe(buf2.data(), buf2.size());

    assert_int_equal(r0.cardinality(), r1.cardinality());
    assert_int_equal(r0.cardinality(), r2.cardinality());

    std::vector<uint32_t> numbers0(cardinality);
    std::vector<uint32_t> numbers1(cardinality);
    std::vector<uint32_t> numbers2(cardinality);

    r0.toUint32Array(numbers0.data());
    r1.toUint32Array(numbers1.data());
    r2.toUint32Array(numbers2.data());

    for (uint32_t i = 0; i < cardinality; ++i) {
        assert_int_equal(numbers0[i] + offset, numbers1[i]);
    }
    assert_true(numbers1 == numbers2);
    assert_true(r1 == r2);
}

#if ROARING_EXCEPTIONS
DEFINE_TEST(test_cpp_deserialize_64_empty_input) {
    assert_false(test64Deserialize("64mapemptyinput.bin"));
}

DEFINE_TEST(test_cpp_deserialize_64_size_too_small) {
    assert_false(test64Deserialize("64mapsizetoosmall.bin"));
}

DEFINE_TEST(test_cpp_deserialize_64_invalid_size) {
    assert_false(test64Deserialize("64mapinvalidsize.bin"));
}

DEFINE_TEST(test_cpp_deserialize_64_key_too_small) {
    assert_false(test64Deserialize("64mapkeytoosmall.bin"));
}
#endif

DEFINE_TEST(test_cpp_internal_validate) {
    {
        Roaring r;
        r.add(1);
        r.add(100);
        r.add(70000);
        r.runOptimize();
        const char *reason = nullptr;
        assert_true(r.internal_validate(&reason));
    }
    {
        // A run container declaring zero runs: readSafe accepts it, validate
        // must not.
        const char data[] = {0x3B, 0x30, 0, 0, 0x01, 0, 0, 0, 0, 0, 0};
        Roaring r = Roaring::readSafe(data, sizeof(data));
        const char *reason = nullptr;
        assert_false(r.internal_validate(&reason));
        assert_true(reason != nullptr);
    }
}

DEFINE_TEST(test_cpp_r64map_internal_validate) {
    {
        Roaring64Map r;
        r.add(uint64_t(1));
        r.add(uint64_t(1) << 40);
        const char *reason = nullptr;
        assert_true(r.internal_validate(&reason));
    }
    {
        // Roaring64Map (one entry, key 0) wrapping the same zero-run container.
        const char data[] = {1,    0,    0, 0, 0,    0, 0, 0, 0, 0, 0, 0,
                             0x3B, 0x30, 0, 0, 0x01, 0, 0, 0, 0, 0, 0};
        Roaring64Map r = Roaring64Map::readSafe(data, sizeof(data));
        const char *reason = nullptr;
        assert_false(r.internal_validate(&reason));
        assert_true(reason != nullptr);
    }
}

DEFINE_TEST(test_cpp_contains_range_interleaved_containers) {
    {
        Roaring roaring;
        // Range from last position in first container up to second position in
        // 3rd container.
        roaring.addRange(0xFFFF, 0x1FFFF + 2);
        // Query from last position in 2nd container up to second position in
        // 4th container. There is no 4th container in the bitmap.
        assert_false(roaring.containsRange(0x1FFFF, 0x2FFFF + 2));
    }
    {
        // 64-bit version through Roaring64Map.
        auto b1 = uint64_t(1) << 32;
        Roaring64Map r;
        r.addRange(b1 + 0xFFFF, b1 + 0x1FFFF + 2);
        assert_false(r.containsRange(b1 + 0x1FFFF, b1 + 0x2FFFF + 2));
    }
}

// Test that it is pointed to the new map, see
// https://github.com/RoaringBitmap/CRoaring/issues/589
DEFINE_TEST(test_cpp_copy_map_iterator_to_different_map) {
    Roaring64Map m1{1};
    Roaring64Map m2{10, 20, 30, 40};
    auto it = m1.begin();
    it = m2.begin();
    it.move_equalorlarger(21);
    int n = 0;
    for (; it != m2.end(); ++it, ++n) {
    }
    assert_int_equal(2, n);
}

// C++ const_iterator operator-- on 32-bit bitmaps
DEFINE_TEST(test_cpp_bidirectional_iterator_32) {
    Roaring r = Roaring::bitmapOf(3, 1, 70000, UINT32_MAX);
    Roaring::const_iterator it = r.begin();
    assert_true(*it == 1);
    ++it;
    ++it;
    assert_true(*it == UINT32_MAX);
    ++it;
    assert_true(it == r.end());
    --it;
    assert_true(*it == UINT32_MAX);
    --it;
    assert_true(*it == 70000);
    Roaring::const_iterator orig = it--;
    assert_true(*orig == 70000);
    assert_true(*it == 1);
    --it;
    assert_false(it.i.has_value);
    ++it;
    assert_true(*it == 1);
}

// Roaring::end() must be bound to the bitmap it was called on.
// https://github.com/RoaringBitmap/CRoaring/issues/945
DEFINE_TEST(test_cpp_end_iterator_is_per_bitmap) {
    Roaring a = Roaring::bitmapOf(2, 1, 2);
    Roaring b = Roaring::bitmapOf(2, 100, 200);
    (void)a.end();

    Roaring::const_iterator it = b.end();
    assert_true(it.i.parent == &b.roaring);
    assert_false(it.i.has_value);
    --it;
    assert_int_equal(*it, 200);

    // Copies from distinct bitmaps stay independent.
    Roaring::const_iterator ea = a.end();
    Roaring::const_iterator eb = b.end();
    --ea;
    assert_int_equal(*ea, 2);
    assert_false(eb.i.has_value);
    assert_true(eb.i.parent == &b.roaring);
    --eb;
    assert_int_equal(*eb, 200);
    assert_int_equal(*ea, 2);

    // Two end iterators of one bitmap are distinct objects.
    Roaring::const_iterator e1 = b.end();
    Roaring::const_iterator e2 = b.end();
    --e1;
    assert_int_equal(*e1, 200);
    assert_false(e2.i.has_value);

    // Decrementing a temporary must not disturb a later forward scan.
    --b.end();
    uint32_t n = 0;
    for (Roaring::const_iterator i = b.begin(); i != b.end(); ++i) {
        ++n;
    }
    assert_int_equal(n, 2);
    assert_false(b.end().i.has_value);

    // A freshly constructed end iterator walks back across containers.
    Roaring wide = Roaring::bitmapOf(3, 1, 70000, uint32_max);
    (void)a.end();
    Roaring::const_iterator wit = wide.end();
    assert_true(wit.i.parent == &wide.roaring);
    --wit;
    assert_int_equal(*wit, uint32_max);
    --wit;
    assert_int_equal(*wit, 70000);
    --wit;
    assert_int_equal(*wit, 1);

    // Destroying a bitmap after end() leaves no dangling parent in a later
    // bitmap's end iterator.
    {
        Roaring gone = Roaring::bitmapOf(1, 7);
        (void)gone.end();
    }
    it = b.end();
    assert_true(it.i.parent == &b.roaring);
    --it;
    assert_int_equal(*it, 200);

    Roaring empty;
    (void)b.end();
    Roaring::const_iterator eit = empty.end();
    assert_true(eit.i.parent == &empty.roaring);
    --eit;
    assert_false(eit.i.has_value);
    assert_true(empty.begin() == empty.end());
}

namespace {
struct halt_after {
    uint64_t calls;
    uint64_t stop;
};
bool halt_after_callback(uint32_t, void *p) {
    halt_after *h = static_cast<halt_after *>(p);
    h->calls++;
    return h->calls < h->stop;
}
}  // namespace

// Go TestIterateHalt
DEFINE_TEST(test_cpp_iterate_halts_early) {
    Roaring r;
    r.addRange(150000, 450000);
    uint64_t card = r.cardinality();
    halt_after h = {0, card - 1};
    r.iterate(halt_after_callback, &h);  // returns void in C++
    assert_true(h.calls == card - 1);
    halt_after all = {0, UINT64_MAX};
    r.iterate(halt_after_callback, &all);
    assert_true(all.calls == card);
}

// Java testWithYourself
DEFINE_TEST(test_cpp_self_aliasing) {
    Roaring r;
    r.addRange(10, 5000);
    r.add(1u << 20);
    r.runOptimize();
    Roaring orig = r;
    r &= r;
    assert_true(r == orig);
    assert_true((r & r) == orig);
    assert_true((r | r) == orig);
    assert_true((r ^ r).isEmpty());
    assert_true((r - r).isEmpty());
    assert_true(r.and_cardinality(r) == orig.cardinality());
    assert_true(r.or_cardinality(r) == orig.cardinality());
    assert_true(r.xor_cardinality(r) == 0);
    assert_true(r.andnot_cardinality(r) == 0);
    assert_true(r.intersect(r));
    assert_true(r.isSubset(r));
    assert_false(r.isStrictSubset(r));
    Roaring &alias = r;  // through a reference, so compilers do not warn
    r = alias;
    assert_true(r == orig);
    r -= alias;
    assert_true(r.isEmpty());
    r = orig;
    r ^= alias;
    assert_true(r.isEmpty());
}

DEFINE_TEST(test_cpp_roaring64map_get_index) {
    const uint64_t K = uint64_t(1) << 32;
    Roaring64Map r;
    r.addRange(10, 20);  // indices 0 to 9
    r.add(K + 5);        // index 10
    r.add(3 * K);        // index 11
    assert_true(r.getIndex(10) == 0);
    assert_true(r.getIndex(19) == 9);
    assert_true(r.getIndex(K + 5) == 10);
    assert_true(r.getIndex(3 * K) == 11);
    assert_true(r.getIndex(20) == -1);
    assert_true(r.getIndex(2 * K) == -1);
#ifdef ROARING_HAS_STD_EXPECTED
    assert_true(r.getIndexExpected(10) == 0u);
    assert_true(r.getIndexExpected(19) == 9u);
    assert_true(r.getIndexExpected(K + 5) == 10u);
    assert_true(r.getIndexExpected(3 * K) == 11u);
    // Missing low bits in an existing bucket, and a missing bucket.
    assert_false(r.getIndexExpected(20).has_value());
    assert_true(r.getIndexExpected(20).error() ==
                roaring::IndexError::NotFound);
    assert_false(r.getIndexExpected(2 * K).has_value());
    assert_false(Roaring64Map().getIndexExpected(0).has_value());
#endif
}

DEFINE_TEST(test_cpp_roaring64map_self_aliasing) {
    Roaring64Map r;
    r.addRange(10, 5000);
    r.add(uint64_t(3) << 32);
    const Roaring64Map orig = r;
    Roaring64Map &alias = r;  // through a reference, so compilers do not warn
    r &= alias;
    assert_true(r == orig);
    r |= alias;
    assert_true(r == orig);
    r -= alias;
    assert_true(r.isEmpty());
    r = orig;
    r ^= alias;
    assert_true(r.isEmpty());
}

// fastunion with zero or one input (Go aggregation "aggregate nothing")
DEFINE_TEST(test_cpp_fastunion_zero_or_one_input) {
    Roaring u = Roaring::fastunion(0, nullptr);
    assert_true(u.isEmpty());
    Roaring in;
    in.addRange(0, 100000);
    in.add(1u << 30);
    in.runOptimize();
    in.setCopyOnWrite(true);
    Roaring orig = in;
    const Roaring *inputs[] = {&in};
    Roaring one = Roaring::fastunion(1, inputs);
    assert_true(one == in);
    one.remove(5);
    one.add(200000);
    assert_true(in == orig);
}

int main() {
    roaring::misc::tellmeall();
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(fuzz_001),
        cmocka_unit_test(test_bitmap_of_32),
        cmocka_unit_test(test_bitmap_of_64),
        cmocka_unit_test(serial_test),
        cmocka_unit_test(test_example_true),
        cmocka_unit_test(test_example_false),
        cmocka_unit_test(test_example_cpp_true),
        cmocka_unit_test(test_example_cpp_false),
        cmocka_unit_test(test_example_cpp_64_true),
        cmocka_unit_test(test_example_cpp_64_false),
        cmocka_unit_test(test_cpp_add_remove_checked),
        cmocka_unit_test(test_cpp_add_remove_checked_64),
        cmocka_unit_test(test_cpp_add_range),
        cmocka_unit_test(test_cpp_remove_range),
        cmocka_unit_test(test_cpp_mask),
        cmocka_unit_test(test_cpp_add_range_closed_64),
        cmocka_unit_test(test_cpp_add_range_open_64),
        cmocka_unit_test(test_cpp_add_range_closed_large_64),
        cmocka_unit_test(test_cpp_add_range_open_large_64),
        cmocka_unit_test(test_cpp_contains_range_closed_64),
        cmocka_unit_test(test_cpp_contains_range_64),
        cmocka_unit_test(test_cpp_add_many),
        cmocka_unit_test(test_cpp_add_many_64),
        cmocka_unit_test(test_cpp_add_range_closed_combinatoric_64),
        cmocka_unit_test(test_cpp_add_bulk),
        cmocka_unit_test(test_cpp_contains_bulk),
        cmocka_unit_test(test_cpp_rank_many),
        cmocka_unit_test(test_cpp_remove_range_closed_64),
        cmocka_unit_test(test_cpp_remove_range_64),
        cmocka_unit_test(test_run_compression_cpp_64_true),
        cmocka_unit_test(test_run_compression_cpp_64_false),
        cmocka_unit_test(test_run_compression_cpp_true),
        cmocka_unit_test(test_run_compression_cpp_false),
        cmocka_unit_test(test_cpp_union_64),
        cmocka_unit_test(test_cpp_intersect_64),
        cmocka_unit_test(test_cpp_difference_64),
        cmocka_unit_test(test_cpp_xor_64),
        cmocka_unit_test(test_cpp_clear_64),
        cmocka_unit_test(test_cpp_move_64),
        cmocka_unit_test(test_roaring64_iterate_multi_roaring),
        cmocka_unit_test(test_roaring64_remove_32),
        cmocka_unit_test(test_roaring64_add_and_remove),
        cmocka_unit_test(test_cpp_bidirectional_iterator_64),
        cmocka_unit_test(test_cpp_end_iterator_comparison_64),
        cmocka_unit_test(test_cpp_decrement_end_iterator_64),
        cmocka_unit_test(test_cpp_portable_inplace),
        cmocka_unit_test(test_cpp_frozen),
        cmocka_unit_test(test_cpp_frozen_64),
#if ROARING_UNSAFE_FROZEN_TESTS
        cmocka_unit_test(test_cpp_frozen_portable),
        cmocka_unit_test(test_cpp_frozen_64_portable),
#endif  // ROARING_UNSAFE_FROZEN_TESTS
        cmocka_unit_test(test_cpp_flip),
        cmocka_unit_test(test_cpp_range_end_beyond_universe),
        cmocka_unit_test(test_cpp_flip_closed),
        cmocka_unit_test(test_cpp_flip_64),
        cmocka_unit_test(test_cpp_flip_closed_64),
        cmocka_unit_test(test_combinatoric_flip_many_64),
        cmocka_unit_test(test_cpp_deserialize_64_empty),
        cmocka_unit_test(test_cpp_deserialize_64_32bit_vals),
        cmocka_unit_test(test_cpp_deserialize_64_spread_vals),
        cmocka_unit_test(test_cpp_deserialize_64_high_vals),
        cmocka_unit_test(test_cpp_deserialize_add_offset),
#if ROARING_EXCEPTIONS
        cmocka_unit_test(test_cpp_deserialize_64_empty_input),
        cmocka_unit_test(test_cpp_deserialize_64_size_too_small),
        cmocka_unit_test(test_cpp_deserialize_64_invalid_size),
        cmocka_unit_test(test_cpp_deserialize_64_key_too_small),
#endif
        cmocka_unit_test(issue316),
        cmocka_unit_test(test_issue304),
        cmocka_unit_test(issue_336),
        cmocka_unit_test(issue_372),
        cmocka_unit_test(test_cpp_and_cardinality_64_basic),
        cmocka_unit_test(test_cpp_and_cardinality_64_disjoint_keys),
        cmocka_unit_test(test_cpp_intersect_predicate_64),
        cmocka_unit_test(test_cpp_and_cardinality_64_matches_materialized),
        cmocka_unit_test(test_cpp_or_cardinality_64),
        cmocka_unit_test(test_cpp_xor_cardinality_64),
        cmocka_unit_test(test_cpp_andnot_cardinality_64),
        cmocka_unit_test(test_cpp_set_cardinality_64_checked),
        cmocka_unit_test(test_cpp_is_subset_64),
        cmocka_unit_test(test_cpp_fast_union_64),
        cmocka_unit_test(test_cpp_to_string),
        cmocka_unit_test(test_cpp_remove_run_compression),
        cmocka_unit_test(test_cpp_internal_validate),
        cmocka_unit_test(test_cpp_r64map_internal_validate),
        cmocka_unit_test(test_cpp_contains_range_interleaved_containers),
        cmocka_unit_test(test_cpp_copy_map_iterator_to_different_map),
        cmocka_unit_test(test_cpp_run_optimize_64_return_value),
        cmocka_unit_test(test_cpp_run_optimize_recovers_space_64),
        cmocka_unit_test_teardown(
            test_cpp_shrink_to_fit_erases_and_counts_emptied_bitmap_64,
            test_reset_memory_hook_teardown),
        cmocka_unit_test(test_cpp_bidirectional_iterator_32),
        cmocka_unit_test(test_cpp_end_iterator_is_per_bitmap),
        cmocka_unit_test(test_cpp_iterate_halts_early),
        cmocka_unit_test(test_cpp_self_aliasing),
        cmocka_unit_test(test_cpp_roaring64map_get_index),
        cmocka_unit_test(test_cpp_roaring64map_self_aliasing),
        cmocka_unit_test(test_cpp_fastunion_zero_or_one_input),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
