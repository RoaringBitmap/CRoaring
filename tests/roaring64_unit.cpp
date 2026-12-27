#include <algorithm>
#include <array>
#include <map>
#include <numeric>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <roaring/roaring64.h>

#include "test.h"
#include "test_memory_hook.h"

using namespace roaring::api;

static unsigned int seed = 123456789;
static const int OUR_RAND_MAX = (1 << 30) - 1;
inline static unsigned int
our_rand() {  // we do not want to depend on a system-specific
              // random number generator
    seed = (1103515245 * seed + 12345);
    return seed & OUR_RAND_MAX;
}

namespace {

void assert_vector_equal(const std::vector<uint64_t>& lhs,
                         const std::vector<uint64_t>& rhs) {
    assert_int_equal(lhs.size(), rhs.size());
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (lhs[i] != rhs[i]) {
            printf("Mismatch at %zu\n", i);
            assert_int_equal(lhs[i], rhs[i]);
        }
    }
}

// Checks that lhs equals rhs in reverse order.
void assert_vector_reversed(const std::vector<uint64_t>& lhs,
                            const std::vector<uint64_t>& rhs) {
    assert_int_equal(lhs.size(), rhs.size());
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (lhs[i] != rhs[rhs.size() - 1 - i]) {
            printf("Mismatch at %zu\n", i);
            assert_int_equal(lhs[i], rhs[rhs.size() - 1 - i]);
        }
    }
}

void assert_r32_valid(const roaring_bitmap_t* b) {
    const char* reason = nullptr;
    if (!roaring_bitmap_internal_validate(b, &reason)) {
        fail_msg("Roaring bitmap is invalid: '%s'\n", reason);
    }
}

void assert_r64_valid(const roaring64_bitmap_t* b) {
    const char* reason = nullptr;
    if (!roaring64_bitmap_internal_validate(b, &reason)) {
        fail_msg("Roaring64 bitmap is invalid: '%s'\n", reason);
    }
}

bool deserialization_test(const char* data, size_t size) {
    // We test that deserialization never fails.
    roaring64_bitmap_t* bitmap =
        roaring64_bitmap_portable_deserialize_safe(data, size);
    if (bitmap) {
        // The bitmap may not be usable if it does not follow the specification.
        // We can validate the bitmap we recovered to make sure it is proper.
        const char* reason_failure = NULL;
        if (roaring64_bitmap_internal_validate(bitmap, &reason_failure)) {
            // the bitmap is ok!
            uint32_t cardinality = roaring64_bitmap_get_cardinality(bitmap);

            for (uint32_t i = 100; i < 1000; i++) {
                if (!roaring64_bitmap_contains(bitmap, i)) {
                    cardinality++;
                    roaring64_bitmap_add(bitmap, i);
                }
            }

            uint32_t new_cardinality = roaring64_bitmap_get_cardinality(bitmap);
            if (cardinality != new_cardinality) {
                return false;
            }
        }
        roaring64_bitmap_free(bitmap);
    }
    return true;
}

DEFINE_TEST(fuzz_deserializer) {
    for (size_t i = 0; i < 10000; i++) {
        size_t vec_size = our_rand() % 10000;
        char* buffer = (char*)malloc(vec_size);
        for (size_t j = 0; j < vec_size; j++) {
            buffer[j] = our_rand() % 256;
        }
        deserialization_test(buffer, vec_size);
        free(buffer);
    }
}

DEFINE_TEST(test_copy) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    assert_r64_valid(r1);

    roaring64_bitmap_add(r1, 0);
    roaring64_bitmap_add(r1, 10000);
    roaring64_bitmap_add(r1, 200000);

    roaring64_bitmap_t* r2 = roaring64_bitmap_copy(r1);
    assert_r64_valid(r1);
    assert_true(roaring64_bitmap_contains(r2, 0));
    assert_true(roaring64_bitmap_contains(r2, 10000));
    assert_true(roaring64_bitmap_contains(r2, 200000));

    roaring64_bitmap_remove(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    assert_r64_valid(r1);
    assert_true(roaring64_bitmap_contains(r2, 200000));
    assert_false(roaring64_bitmap_contains(r2, 300000));

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_overwrite) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_add(r1, 0);
    roaring64_bitmap_add(r1, 10000);
    roaring64_bitmap_add(r1, 200000);

    roaring64_bitmap_t* r2 = roaring64_bitmap_create();
    roaring64_bitmap_add(r2, 123);

    roaring64_bitmap_overwrite(r2, r1);
    assert_r64_valid(r2);
    assert_true(roaring64_bitmap_contains(r2, 0));
    assert_true(roaring64_bitmap_contains(r2, 10000));
    assert_true(roaring64_bitmap_contains(r2, 200000));
    assert_false(roaring64_bitmap_contains(r2, 123));

    // Modifying src after overwrite does not affect dest.
    roaring64_bitmap_remove(r1, 200000);
    roaring64_bitmap_add(r1, 300000);
    assert_r64_valid(r1);
    assert_true(roaring64_bitmap_contains(r2, 200000));
    assert_false(roaring64_bitmap_contains(r2, 300000));

    // Overwriting with an empty bitmap clears dest.
    roaring64_bitmap_t* empty = roaring64_bitmap_create();
    roaring64_bitmap_overwrite(r2, empty);
    assert_r64_valid(r2);
    assert_true(roaring64_bitmap_is_empty(r2));

    // Self-overwrite is a no-op.
    roaring64_bitmap_overwrite(r1, r1);
    assert_r64_valid(r1);
    assert_true(roaring64_bitmap_contains(r1, 300000));

    roaring64_bitmap_free(empty);
    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_free_slots_with_holes) {
    // Freeing, overwriting and the cardinality scan the container slots, not
    // the ART. Leave holes below live containers, and free slots at the top.
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    for (uint64_t i = 0; i < 100; ++i) {
        roaring64_bitmap_add_range(r1, i << 20, (i << 20) + 5000);
    }
    roaring64_bitmap_run_optimize(r1);  // some run containers
    roaring64_bitmap_add_range(r1, 1ULL << 40, (1ULL << 40) + 65536);
    for (uint64_t i = 0; i < 100; i += 2) {
        roaring64_bitmap_remove_range(r1, i << 20, (i << 20) + 5000);
    }
    roaring64_bitmap_remove_range(r1, 1ULL << 40, (1ULL << 40) + 65536);
    assert_r64_valid(r1);
    assert_int_equal(roaring64_bitmap_get_cardinality(r1), 50 * 5000);

    roaring64_bitmap_t* r2 = roaring64_bitmap_copy(r1);
    roaring64_bitmap_remove_range(r2, 1ULL << 20, 3ULL << 20);
    roaring64_bitmap_overwrite(r2, r1);
    assert_r64_valid(r2);
    assert_true(roaring64_bitmap_equals(r2, r1));

    roaring64_bitmap_t* empty = roaring64_bitmap_create();
    roaring64_bitmap_overwrite(r1, empty);
    assert_r64_valid(r1);
    assert_int_equal(roaring64_bitmap_get_cardinality(r1), 0);
    roaring64_bitmap_add(r1, 7);
    assert_int_equal(roaring64_bitmap_get_cardinality(r1), 1);

    // Every container removed; the slots stay allocated.
    roaring64_bitmap_remove_range_closed(r2, 0, UINT64_MAX);
    assert_r64_valid(r2);
    assert_int_equal(roaring64_bitmap_get_cardinality(r2), 0);

    roaring64_bitmap_free(empty);
    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_copy_after_removals) {
    // Removals leave free container slots and free ART nodes behind. The
    // earliest go last, so the free lists start below nodes still in use.
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    for (uint64_t i = 0; i < 1000; ++i) {
        roaring64_bitmap_add(r1, i << 16);
        roaring64_bitmap_add(r1, i << 32);
    }
    for (uint64_t k = 0; k < 1000; k += 3) {
        roaring64_bitmap_remove(r1, (999 - k) << 16);
        roaring64_bitmap_remove(r1, (999 - k) << 32);
    }
    uint64_t card = roaring64_bitmap_get_cardinality(r1);

    roaring64_bitmap_t* r2 = roaring64_bitmap_copy(r1);
    // A target with a hole, so overwrite grows its heap of holes.
    roaring64_bitmap_t* r3 = roaring64_bitmap_create();
    for (uint64_t i = 0; i < 3; ++i) {
        roaring64_bitmap_add(r3, i << 48);
    }
    roaring64_bitmap_remove(r3, 1ULL << 48);
    roaring64_bitmap_overwrite(r3, r1);
    roaring64_bitmap_t* r4 = roaring64_bitmap_create();
    roaring64_bitmap_or_inplace(r4, r1);
    for (roaring64_bitmap_t* r : {r2, r3, r4}) {
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_equals(r, r1));
        // Pushes a hole onto the copied heap, which is full.
        roaring64_bitmap_remove(r, 1ULL << 16);
        for (uint64_t i = 3; i < 1000; i += 3) {
            roaring64_bitmap_add(r, (i << 16) + 1);
            roaring64_bitmap_add(r, (i << 32) + 1);
        }
        assert_r64_valid(r);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), card + 665);
    }
    assert_int_equal(roaring64_bitmap_get_cardinality(r1), card);

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
    roaring64_bitmap_free(r3);
    roaring64_bitmap_free(r4);

    // A removal from a full leaf array ends the free list at the capacity.
    roaring64_bitmap_t* r5 = roaring64_bitmap_create();
    for (uint64_t i = 0; i < 1024; ++i) {
        roaring64_bitmap_add(r5, i << 16);
    }
    roaring64_bitmap_remove(r5, 0);
    roaring64_bitmap_t* r6 = roaring64_bitmap_copy(r5);
    assert_r64_valid(r6);
    assert_true(roaring64_bitmap_equals(r6, r5));
    roaring64_bitmap_free(r5);
    roaring64_bitmap_free(r6);
}

DEFINE_TEST(test_copy_fragmented) {
    // Removing most containers leaves mostly free space, so copies rebuild a
    // compact bitmap instead of keeping it.
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    for (uint64_t i = 0; i < 1000; ++i) {
        roaring64_bitmap_add(r1, i << 16);
        roaring64_bitmap_add(r1, i << 32);
    }
    for (uint64_t i = 0; i < 1000; ++i) {
        if (i % 10 != 9) {
            roaring64_bitmap_remove(r1, i << 16);
            roaring64_bitmap_remove(r1, i << 32);
        }
    }
    roaring64_bitmap_t* r2 = roaring64_bitmap_copy(r1);
    roaring64_bitmap_t* r3 = roaring64_bitmap_create();
    roaring64_bitmap_add(r3, 1ULL << 50);
    roaring64_bitmap_overwrite(r3, r1);
    roaring64_bitmap_t* r4 = roaring64_bitmap_create();
    roaring64_bitmap_or_inplace(r4, r1);
    for (roaring64_bitmap_t* r : {r2, r3, r4}) {
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_equals(r, r1));
        roaring64_bitmap_add(r, 5ULL << 40);
        roaring64_bitmap_remove(r, 9ULL << 16);
        assert_r64_valid(r);
    }
    assert_true(roaring64_bitmap_shrink_to_fit(r2) <
                roaring64_bitmap_shrink_to_fit(r1));
    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
    roaring64_bitmap_free(r3);
    roaring64_bitmap_free(r4);
}

DEFINE_TEST(test_validate_frozen_shared_slot) {
    // A frozen view whose two leaves point at the same container slot must
    // not validate: a copy would give both leaves one container.
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    roaring64_bitmap_add(r, 1);
    roaring64_bitmap_add(r, 1ULL << 40);
    roaring64_bitmap_shrink_to_fit(r);
    size_t size = roaring64_bitmap_frozen_size_in_bytes(r);
    char* buf = (char*)roaring_aligned_malloc(64, size);
    assert_int_equal(roaring64_bitmap_frozen_serialize(r, buf), size);
    // The leaf of the second container: index 1, array typecode.
    const uint64_t second = (1 << 8) | ARRAY_CONTAINER_TYPE;
    size_t found = 0;
    size_t where = 0;
    for (size_t i = 0; i + sizeof(uint64_t) <= size; i += 8) {
        uint64_t word;
        memcpy(&word, buf + i, sizeof(word));
        if (word == second) {
            found++;
            where = i;
        }
    }
    assert_int_equal(found, 1);
    roaring64_bitmap_t* view = roaring64_bitmap_frozen_view(buf, size);
    assert_non_null(view);
    assert_r64_valid(view);
    roaring64_bitmap_free(view);

    const uint64_t first = (0 << 8) | ARRAY_CONTAINER_TYPE;
    memcpy(buf + where, &first, sizeof(first));
    view = roaring64_bitmap_frozen_view(buf, size);
    assert_non_null(view);
    const char* reason = nullptr;
    assert_false(roaring64_bitmap_internal_validate(view, &reason));
    // Slot 1 is left empty, which a frozen view may not have.
    assert_string_equal(reason, "wrong count of free container slots");
    roaring64_bitmap_free(view);
    roaring_aligned_free(buf);
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_move_from_roaring32) {
    {
        // Empty bitmap
        roaring_bitmap_t* r32 = roaring_bitmap_create();
        roaring64_bitmap_t* r = roaring64_bitmap_move_from_roaring32(r32);

        assert_r32_valid(r32);
        assert_true(roaring_bitmap_is_empty(r32));
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_is_empty(r));

        roaring64_bitmap_free(r);
        roaring_bitmap_free(r32);
    }
    {
        roaring_bitmap_t* r32 = roaring_bitmap_from(0, 100, UINT32_MAX);
        roaring64_bitmap_t* r = roaring64_bitmap_move_from_roaring32(r32);

        assert_r32_valid(r32);
        assert_true(roaring_bitmap_is_empty(r32));
        assert_r64_valid(r);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 3);

        assert_true(roaring64_bitmap_contains(r, 0));
        assert_true(roaring64_bitmap_contains(r, 100));
        assert_true(roaring64_bitmap_contains(r, UINT32_MAX));

        roaring_bitmap_free(r32);
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_move_from_roaring32_copy_on_write) {
    // Array, bitset and run containers.
    roaring_bitmap_t* values = roaring_bitmap_create();
    for (uint32_t i = 0; i < 100; i++) {
        roaring_bitmap_add(values, 2 * i);
    }
    for (uint32_t i = 0; i < 5000; i++) {
        roaring_bitmap_add(values, (1 << 16) + 2 * i);
    }
    roaring_bitmap_add_range(values, 2 << 16, (2 << 16) + 1000);
    const uint64_t absent[] = {1, (1 << 16) + 1, (2 << 16) + 1001};

    for (bool source_alive : {true, false}) {
        roaring_bitmap_t* source = roaring_bitmap_copy(values);
        roaring_bitmap_set_copy_on_write(source, true);
        roaring_bitmap_t* copy = roaring_bitmap_copy(source);
        if (!source_alive) {
            roaring_bitmap_free(source);
        }
        roaring64_bitmap_t* moved = roaring64_bitmap_move_from_roaring32(copy);
        assert_r64_valid(moved);
        for (uint64_t value : absent) {
            roaring64_bitmap_add(moved, value);
        }
        assert_r64_valid(moved);
        assert_int_equal(roaring64_bitmap_get_cardinality(moved),
                         roaring_bitmap_get_cardinality(values) + 3);
        assert_true(roaring_iterate(
            values,
            [](uint32_t value, void* r) {
                return roaring64_bitmap_contains((roaring64_bitmap_t*)r, value);
            },
            moved));
        for (uint64_t value : absent) {
            assert_true(roaring64_bitmap_contains(moved, value));
        }
        if (source_alive) {
            assert_r32_valid(source);
            assert_true(roaring_bitmap_equals(source, values));
            roaring_bitmap_free(source);
        }
        roaring64_bitmap_free(moved);
        roaring_bitmap_free(copy);
    }
    roaring_bitmap_free(values);
}

DEFINE_TEST(test_from_range) {
    {
        // Step greater than 2 ^ 16.
        roaring64_bitmap_t* r = roaring64_bitmap_from_range(0, 1000000, 200000);
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_contains(r, 0));
        assert_true(roaring64_bitmap_contains(r, 200000));
        assert_true(roaring64_bitmap_contains(r, 400000));
        assert_true(roaring64_bitmap_contains(r, 600000));
        assert_true(roaring64_bitmap_contains(r, 800000));
        assert_false(roaring64_bitmap_contains(r, 1000000));
        roaring64_bitmap_free(r);
    }
    {
        // Step less than 2 ^ 16 and within one container.
        roaring64_bitmap_t* r = roaring64_bitmap_from_range(0, 100, 20);
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_contains(r, 0));
        assert_true(roaring64_bitmap_contains(r, 20));
        assert_true(roaring64_bitmap_contains(r, 40));
        assert_true(roaring64_bitmap_contains(r, 60));
        assert_true(roaring64_bitmap_contains(r, 80));
        assert_false(roaring64_bitmap_contains(r, 100));
        roaring64_bitmap_free(r);
    }
    {
        // Step less than 2 ^ 16 and across two containers.
        roaring64_bitmap_t* r =
            roaring64_bitmap_from_range((1 << 16) - 1, (1 << 16) + 5, 2);
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_contains(r, (1 << 16) - 1));
        assert_true(roaring64_bitmap_contains(r, (1 << 16) + 1));
        assert_true(roaring64_bitmap_contains(r, (1 << 16) + 3));
        assert_false(roaring64_bitmap_contains(r, (1 << 16) + 5));
        roaring64_bitmap_free(r);
    }
    {
        // Step less than 2 ^ 16 and across multiple containers.
        roaring64_bitmap_t* r =
            roaring64_bitmap_from_range((1 << 16) - 1, (1 << 17) + 2, 1);
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_contains(r, (1 << 16) - 1));
        assert_true(roaring64_bitmap_contains(r, (1 << 16) + 0));
        assert_true(roaring64_bitmap_contains(r, (1 << 16) + 1));
        assert_true(roaring64_bitmap_contains(r, (1 << 17) - 1));
        assert_true(roaring64_bitmap_contains(r, (1 << 17) + 0));
        assert_true(roaring64_bitmap_contains(r, (1 << 17) + 1));
        assert_false(roaring64_bitmap_contains(r, (1 << 17) + 2));
        roaring64_bitmap_free(r);
    }
    {
        // Range extending into the max container
        roaring64_bitmap_t* r = roaring64_bitmap_from_range(
            UINT64_MAX - 0x10000 - 10, UINT64_MAX - 0x10000 + 10, 2);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 10);
        assert_int_equal(roaring64_bitmap_minimum(r),
                         UINT64_MAX - 0x10000 - 10);
        assert_int_equal(roaring64_bitmap_maximum(r), UINT64_MAX - 0x10000 + 8);
        roaring64_bitmap_free(r);
    }
    {
        // Range fully in the max container
        roaring64_bitmap_t* r =
            roaring64_bitmap_from_range(UINT64_MAX - 5, UINT64_MAX, 1);
        // From range is exclusive, so UINT64_MAX is not included
        assert_false(roaring64_bitmap_contains(r, UINT64_MAX));
        assert_int_equal(roaring64_bitmap_minimum(r), UINT64_MAX - 5);
        assert_int_equal(roaring64_bitmap_maximum(r), UINT64_MAX - 1);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 5);
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_of_ptr) {
    std::array<uint64_t, 1000> vals;
    std::iota(vals.begin(), vals.end(), 0);
    roaring64_bitmap_t* r = roaring64_bitmap_of_ptr(vals.size(), vals.data());
    assert_r64_valid(r);
    for (uint64_t i = 0; i < 1000; ++i) {
        assert_true(roaring64_bitmap_contains(r, vals[i]));
    }
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_of) {
    roaring64_bitmap_t* r = roaring64_bitmap_from(1, 20000, 500000);
    assert_r64_valid(r);
    assert_true(roaring64_bitmap_contains(r, 1));
    assert_true(roaring64_bitmap_contains(r, 20000));
    assert_true(roaring64_bitmap_contains(r, 500000));
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_add) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, 10000);
    roaring64_bitmap_add(r, 200000);

    assert_r64_valid(r);
    assert_true(roaring64_bitmap_contains(r, 0));
    assert_true(roaring64_bitmap_contains(r, 10000));
    assert_true(roaring64_bitmap_contains(r, 200000));

    assert_false(roaring64_bitmap_contains(r, 1));

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_add_checked) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    assert_true(roaring64_bitmap_add_checked(r, 0));
    assert_false(roaring64_bitmap_add_checked(r, 0));
    assert_true(roaring64_bitmap_add_checked(r, 10000));
    assert_false(roaring64_bitmap_add_checked(r, 10000));
    assert_true(roaring64_bitmap_add_checked(r, 200000));
    assert_false(roaring64_bitmap_add_checked(r, 200000));

    assert_r64_valid(r);
    assert_true(roaring64_bitmap_contains(r, 0));
    assert_true(roaring64_bitmap_contains(r, 10000));
    assert_true(roaring64_bitmap_contains(r, 200000));

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_add_bulk) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    roaring64_bulk_context_t context{};
    for (uint64_t i = 0; i < 10000; ++i) {
        roaring64_bitmap_add_bulk(r, &context, i * 10000);
        assert_r64_valid(r);
    }
    for (uint64_t i = 0; i < 10000; ++i) {
        assert_true(roaring64_bitmap_contains(r, i * 10000));
    }

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_add_many) {
    {
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        std::array<uint64_t, 1000> vals;
        std::iota(vals.begin(), vals.end(), 0);

        roaring64_bitmap_add_many(r, vals.size(), vals.data());
        assert_r64_valid(r);
        for (uint64_t i = 0; i < 1000; ++i) {
            assert_true(roaring64_bitmap_contains(r, vals[i]));
        }

        roaring64_bitmap_free(r);
    }

    {
        // Add many_where value already exists
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        uint64_t value = 0;
        roaring64_bitmap_add(r, value);
        assert_true(roaring64_bitmap_contains(r, value));
        roaring64_bitmap_add_many(r, 1, &value);
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_contains(r, value));
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 1);
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_add_range_closed) {
    {
        // Entire range within one container.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, 10, 20);
        assert_r64_valid(r);
        roaring64_bulk_context_t context{};
        assert_false(roaring64_bitmap_contains_bulk(r, &context, 9));
        for (uint64_t i = 10; i <= 20; ++i) {
            assert_true(roaring64_bitmap_contains_bulk(r, &context, i));
        }
        assert_false(roaring64_bitmap_contains_bulk(r, &context, 21));
        roaring64_bitmap_free(r);
    }
    {
        // Range spans two containers.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, (1 << 16) - 10, (1 << 16) + 10);
        assert_r64_valid(r);
        roaring64_bulk_context_t context{};
        assert_false(
            roaring64_bitmap_contains_bulk(r, &context, (1 << 16) - 11));
        for (uint64_t i = (1 << 16) - 10; i <= (1 << 16) + 10; ++i) {
            assert_true(roaring64_bitmap_contains_bulk(r, &context, i));
        }
        assert_false(
            roaring64_bitmap_contains_bulk(r, &context, (1 << 16) + 11));
        roaring64_bitmap_free(r);
    }
    {
        // Range spans more than two containers.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, 100, 300000);
        assert_r64_valid(r);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 300000 - 100 + 1);
        roaring64_bulk_context_t context{};
        assert_false(roaring64_bitmap_contains_bulk(r, &context, 99));
        for (uint64_t i = 100; i <= 300000; ++i) {
            assert_true(roaring64_bitmap_contains_bulk(r, &context, i));
        }
        assert_false(roaring64_bitmap_contains_bulk(r, &context, 300001));
        roaring64_bitmap_free(r);
    }
    {
        // Add range to existing container
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add(r, 100);
        assert_r64_valid(r);
        roaring64_bitmap_add_range_closed(r, 0, 0);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 2);
        assert_true(roaring64_bitmap_contains(r, 0));
        assert_true(roaring64_bitmap_contains(r, 100));
        roaring64_bitmap_free(r);
    }
    {
        // Add a range that spans multiple ART levels (end >> 16 == 0x0101)
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        uint64_t end = 0x101ffff;
        uint64_t start = 0;
        roaring64_bitmap_add_range_closed(r, start, end);
        assert_r64_valid(r);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), end - start + 1);
        roaring64_bitmap_free(r);
    }
    {
        // Range extending into the max container
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, UINT64_MAX - 0x10000 - 10,
                                          UINT64_MAX - 0x10000 + 10);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 21);
        assert_int_equal(roaring64_bitmap_minimum(r),
                         UINT64_MAX - 0x10000 - 10);
        assert_int_equal(roaring64_bitmap_maximum(r),
                         UINT64_MAX - 0x10000 + 10);
        roaring64_bitmap_free(r);
    }
    {
        // Range fully inside max container
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, UINT64_MAX - 5, UINT64_MAX);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 6);
        assert_true(roaring64_bitmap_contains(r, UINT64_MAX - 5));
        assert_true(roaring64_bitmap_contains(r, UINT64_MAX - 4));
        assert_true(roaring64_bitmap_contains(r, UINT64_MAX - 3));
        assert_true(roaring64_bitmap_contains(r, UINT64_MAX - 2));
        assert_true(roaring64_bitmap_contains(r, UINT64_MAX - 1));
        assert_true(roaring64_bitmap_contains(r, UINT64_MAX));
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_contains_bulk) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    roaring64_bulk_context_t context{};
    for (uint64_t i = 0; i < 10000; ++i) {
        roaring64_bitmap_add_bulk(r, &context, i * 1000);
    }
    context = {};
    for (uint64_t i = 0; i < 10000; ++i) {
        assert_true(roaring64_bitmap_contains_bulk(r, &context, i * 1000));
    }
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_contains_range) {
    {
        // Empty bitmap.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        assert_false(roaring64_bitmap_contains_range(r, 1, 10));
        roaring64_bitmap_free(r);
    }
    {
        // Empty range.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range(r, 1, 10);
        assert_true(roaring64_bitmap_contains_range(r, 1, 1));
        roaring64_bitmap_free(r);
    }
    {
        // Range within one container.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range(r, 1, 10);
        assert_true(roaring64_bitmap_contains_range(r, 1, 10));
        assert_false(roaring64_bitmap_contains_range(r, 1, 11));
        roaring64_bitmap_free(r);
    }
    {
        // Range across two containers.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range(r, 1, (1 << 16) + 10);
        assert_true(roaring64_bitmap_contains_range(r, 1, (1 << 16) + 10));
        assert_true(roaring64_bitmap_contains_range(r, 1, (1 << 16) - 1));
        assert_false(roaring64_bitmap_contains_range(r, 1, (1 << 16) + 11));
        assert_false(roaring64_bitmap_contains_range(r, 0, (1 << 16) + 10));
        roaring64_bitmap_free(r);
    }
    {
        // Range across three containers.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range(r, 1, (2 << 16) + 10);
        assert_true(roaring64_bitmap_contains_range(r, 1, (2 << 16) + 10));
        assert_false(roaring64_bitmap_contains_range(r, 1, (2 << 16) + 11));
        roaring64_bitmap_free(r);
    }
    {
        // Container missing from range.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range(r, 1, (1 << 16) - 1);
        roaring64_bitmap_add_range(r, (2 << 16), (3 << 16) - 1);
        assert_false(roaring64_bitmap_contains_range(r, 1, (3 << 16) - 1));
        roaring64_bitmap_free(r);
    }
    {
        // Containers missing from the end of the range, followed by a
        // container past the range.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range(r, 0, 1 << 16);
        roaring64_bitmap_add(r, 4 << 16);
        assert_true(roaring64_bitmap_contains_range(r, 0, 1 << 16));
        assert_false(roaring64_bitmap_contains_range(r, 0, (1 << 16) + 1));
        assert_false(roaring64_bitmap_contains_range(r, 0, (3 << 16) + 1));
        roaring64_bitmap_free(r);
    }
    {
        // Range larger than bitmap.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range(r, 1, 1 << 16);
        assert_false(roaring64_bitmap_contains_range(r, 1, (1 << 16) + 1));
        roaring64_bitmap_free(r);
    }
    {
        // Range entirely before the bitmap.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add(r, 1 << 16);
        assert_false(roaring64_bitmap_contains_range(r, 1, 10));
        roaring64_bitmap_free(r);
    }
    {
        // Range entirely after the bitmap.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add(r, 1 << 16);
        assert_false(
            roaring64_bitmap_contains_range(r, 2 << 16, (2 << 16) + 1));
        roaring64_bitmap_free(r);
    }
    {
        // Range exactly containing the last value in a container range.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add(r, (1 << 16) - 1);
        assert_true(
            roaring64_bitmap_contains_range(r, (1 << 16) - 1, (1 << 16)));
        assert_false(
            roaring64_bitmap_contains_range(r, (1 << 16) - 1, (1 << 16) + 1));
        roaring64_bitmap_free(r);
    }
    {
        // Range exactly containing the first value in a container range.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add(r, (1 << 16));
        assert_true(
            roaring64_bitmap_contains_range(r, (1 << 16), (1 << 16) + 1));
        roaring64_bitmap_free(r);
    }
    {
        // Range extending into the max container
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        assert_false(roaring64_bitmap_contains_range(
            r, UINT64_MAX - 0x10000 - 10, UINT64_MAX - 0x10000 + 10));
        roaring64_bitmap_add_range(r, UINT64_MAX - 0x10000 - 10,
                                   UINT64_MAX - 0x10000 + 10);
        assert_true(roaring64_bitmap_contains_range(
            r, UINT64_MAX - 0x10000 - 10, UINT64_MAX - 0x10000 + 10));
        assert_false(roaring64_bitmap_contains_range(
            r, UINT64_MAX - 0x10000 - 10, UINT64_MAX));
        roaring64_bitmap_free(r);
    }
    {
        // Range fully inside max container
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        assert_false(
            roaring64_bitmap_contains_range(r, UINT64_MAX - 2, UINT64_MAX));
        roaring64_bitmap_add(r, UINT64_MAX - 1);
        assert_false(
            roaring64_bitmap_contains_range(r, UINT64_MAX - 2, UINT64_MAX));
        roaring64_bitmap_add(r, UINT64_MAX - 2);
        // contains_range is exclusive, so UINT64_MAX is not required
        assert_true(
            roaring64_bitmap_contains_range(r, UINT64_MAX - 2, UINT64_MAX));
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_contains_range_closed) {
    {
        // Empty bitmap.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        assert_false(roaring64_bitmap_contains_range_closed(r, 1, 10));
        roaring64_bitmap_free(r);
    }
    {
        // Empty range (min > max).
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, 1, 10);
        assert_true(roaring64_bitmap_contains_range_closed(r, 5, 4));
        roaring64_bitmap_free(r);
    }
    {
        // Single-value range (min == max).
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add(r, 5);
        assert_true(roaring64_bitmap_contains_range_closed(r, 5, 5));
        assert_false(roaring64_bitmap_contains_range_closed(r, 4, 4));
        roaring64_bitmap_free(r);
    }
    {
        // Range within one container.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, 1, 10);
        assert_true(roaring64_bitmap_contains_range_closed(r, 1, 10));
        assert_false(roaring64_bitmap_contains_range_closed(r, 1, 11));
        roaring64_bitmap_free(r);
    }
    {
        // Range across two containers.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, 1, (1 << 16) + 10);
        assert_true(
            roaring64_bitmap_contains_range_closed(r, 1, (1 << 16) + 10));
        assert_true(
            roaring64_bitmap_contains_range_closed(r, 1, (1 << 16) - 1));
        assert_false(
            roaring64_bitmap_contains_range_closed(r, 1, (1 << 16) + 11));
        assert_false(
            roaring64_bitmap_contains_range_closed(r, 0, (1 << 16) + 10));
        roaring64_bitmap_free(r);
    }
    {
        // Range across three containers.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, 1, (2 << 16) + 10);
        assert_true(
            roaring64_bitmap_contains_range_closed(r, 1, (2 << 16) + 10));
        assert_false(
            roaring64_bitmap_contains_range_closed(r, 1, (2 << 16) + 11));
        roaring64_bitmap_free(r);
    }
    {
        // Container missing from range.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, 1, (1 << 16) - 2);
        roaring64_bitmap_add_range_closed(r, (2 << 16), (3 << 16) - 2);
        assert_false(
            roaring64_bitmap_contains_range_closed(r, 1, (3 << 16) - 2));
        roaring64_bitmap_free(r);
    }
    {
        // Containers missing from the end of the range, followed by a
        // container past the range.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, 0, (1 << 16) - 1);
        roaring64_bitmap_add(r, 4 << 16);
        assert_true(
            roaring64_bitmap_contains_range_closed(r, 0, (1 << 16) - 1));
        assert_false(roaring64_bitmap_contains_range_closed(r, 0, 1 << 16));
        assert_false(roaring64_bitmap_contains_range_closed(r, 0, 3 << 16));
        roaring64_bitmap_free(r);
    }
    {
        // Range fully inside max container, including UINT64_MAX.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        assert_false(roaring64_bitmap_contains_range_closed(r, UINT64_MAX - 2,
                                                            UINT64_MAX));
        roaring64_bitmap_add(r, UINT64_MAX);
        roaring64_bitmap_add(r, UINT64_MAX - 1);
        assert_false(roaring64_bitmap_contains_range_closed(r, UINT64_MAX - 2,
                                                            UINT64_MAX));
        roaring64_bitmap_add(r, UINT64_MAX - 2);
        // closed variant: UINT64_MAX endpoint required.
        assert_true(roaring64_bitmap_contains_range_closed(r, UINT64_MAX - 2,
                                                           UINT64_MAX));
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_select) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    for (uint64_t i = 0; i < 100; ++i) {
        roaring64_bitmap_add(r, i * 1000);
    }
    uint64_t element = 0;
    for (uint64_t i = 0; i < 100; ++i) {
        assert_true(roaring64_bitmap_select(r, i, &element));
        assert_int_equal(element, i * 1000);
    }
    assert_false(roaring64_bitmap_select(r, 100, &element));
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_rank) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    for (uint64_t i = 0; i < 100; ++i) {
        roaring64_bitmap_add(r, i * 1000);
    }
    for (uint64_t i = 0; i < 100; ++i) {
        assert_int_equal(roaring64_bitmap_rank(r, i * 1000), i + 1);
        assert_int_equal(roaring64_bitmap_rank(r, i * 1000 + 1), i + 1);
    }
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_get_index) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    for (uint64_t i = 0; i < 100; ++i) {
        roaring64_bitmap_add(r, i * 1000);
    }
    for (uint64_t i = 0; i < 100; ++i) {
        uint64_t index = 0;
        assert_true(roaring64_bitmap_get_index(r, i * 1000, &index));
        assert_int_equal(index, i);
        assert_false(roaring64_bitmap_get_index(r, i * 1000 + 1, &index));
    }
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_remove) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    for (uint64_t i = 0; i < 100; ++i) {
        roaring64_bitmap_add(r, i * 10000);
    }
    for (uint64_t i = 0; i < 100; ++i) {
        assert_true(roaring64_bitmap_contains(r, i * 10000));
    }
    for (uint64_t i = 0; i < 100; ++i) {
        roaring64_bitmap_remove(r, i * 10000);
        assert_r64_valid(r);
    }
    for (uint64_t i = 0; i < 100; ++i) {
        assert_false(roaring64_bitmap_contains(r, i * 10000));
    }
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_remove_checked) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    for (uint64_t i = 0; i < 100; ++i) {
        roaring64_bitmap_add(r, i * 10000);
    }
    for (uint64_t i = 0; i < 100; ++i) {
        assert_true(roaring64_bitmap_remove_checked(r, i * 10000));
        assert_false(roaring64_bitmap_remove_checked(r, i * 10000));
        assert_r64_valid(r);
    }
    for (uint64_t i = 0; i < 100; ++i) {
        assert_false(roaring64_bitmap_contains(r, i * 10000));
    }
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_remove_bulk) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    roaring64_bulk_context_t context{};
    for (uint64_t i = 0; i < 10000; ++i) {
        roaring64_bitmap_add_bulk(r, &context, i * 1000);
    }
    context = {};
    for (uint64_t i = 1; i < 9999; ++i) {
        roaring64_bitmap_remove_bulk(r, &context, i * 1000);
        assert_r64_valid(r);
    }
    context = {};
    assert_true(roaring64_bitmap_contains_bulk(r, &context, 0));
    for (uint64_t i = 1; i < 9999; ++i) {
        assert_false(roaring64_bitmap_contains_bulk(r, &context, i * 1000));
    }
    assert_true(roaring64_bitmap_contains_bulk(r, &context, 9999000));
    roaring64_bitmap_free(r);
}

// The last value in a container erases its ART leaf. That leaf's value is
// copied to the stack before the node is freed.
DEFINE_TEST(test_remove_last_value_in_container) {
    const uint64_t keys[] = {0, 1ull << 16, 1ull << 32, 1ull << 48};
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    for (uint64_t key : keys) {
        roaring64_bitmap_add(r, key);
    }

    roaring64_bitmap_remove(r, keys[0]);
    assert_false(roaring64_bitmap_contains(r, keys[0]));
    assert_r64_valid(r);

    assert_true(roaring64_bitmap_remove_checked(r, keys[1]));
    assert_false(roaring64_bitmap_remove_checked(r, keys[1]));
    assert_r64_valid(r);

    roaring64_bulk_context_t context{};
    roaring64_bitmap_remove_bulk(r, &context, keys[2]);
    assert_r64_valid(r);

    roaring64_bitmap_remove_range_closed(r, keys[3], keys[3]);
    assert_true(roaring64_bitmap_is_empty(r));
    assert_r64_valid(r);

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_flip_inplace(r, 0, 1);
    assert_true(roaring64_bitmap_is_empty(r));
    assert_r64_valid(r);

    roaring64_bitmap_add(r, 5);
    roaring64_bitmap_add(r, (1ull << 20) + 9);
    assert_int_equal(roaring64_bitmap_get_cardinality(r), 2);
    assert_true(roaring64_bitmap_contains(r, 5));
    assert_true(roaring64_bitmap_contains(r, (1ull << 20) + 9));
    assert_r64_valid(r);
    roaring64_bitmap_free(r);

    roaring64_bitmap_t* a = roaring64_bitmap_from(1);
    roaring64_bitmap_t* b = roaring64_bitmap_from(2);
    roaring64_bitmap_and_inplace(a, b);
    assert_true(roaring64_bitmap_is_empty(a));
    assert_r64_valid(a);
    roaring64_bitmap_free(a);
    roaring64_bitmap_free(b);

    a = roaring64_bitmap_from(1, 2);
    b = roaring64_bitmap_from(1, 2);
    roaring64_bitmap_xor_inplace(a, b);
    assert_true(roaring64_bitmap_is_empty(a));
    assert_r64_valid(a);
    roaring64_bitmap_free(a);
    roaring64_bitmap_free(b);

    a = roaring64_bitmap_from(1);
    b = roaring64_bitmap_from(1, 1ull << 16);
    roaring64_bitmap_andnot_inplace(a, b);
    assert_true(roaring64_bitmap_is_empty(a));
    assert_r64_valid(a);
    roaring64_bitmap_free(a);
    roaring64_bitmap_free(b);
}

DEFINE_TEST(test_remove_many) {
    {
        // Remove all values until empty, across multiple containers.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        std::array<uint64_t, 1000> vals;
        std::iota(vals.begin(), vals.end(), 0);

        roaring64_bitmap_add_many(r, vals.size(), vals.data());
        roaring64_bitmap_remove_many(r, vals.size(), vals.data());
        assert_r64_valid(r);
        for (uint64_t i = 0; i < 1000; ++i) {
            assert_false(roaring64_bitmap_contains(r, vals[i]));
        }
        assert_true(roaring64_bitmap_is_empty(r));
        roaring64_bitmap_free(r);
    }
    {
        // Remove values not present.
        roaring64_bitmap_t* r = roaring64_bitmap_from(123, 124);
        std::array<uint64_t, 1> vals = {125};
        roaring64_bitmap_remove_many(r, 1, vals.data());
        assert_r64_valid(r);
        roaring64_bitmap_free(r);
    }
    {
        // Remove all values in a container.
        roaring64_bitmap_t* r = roaring64_bitmap_from(123, 124);
        std::array<uint64_t, 3> vals = {123, 124, 125};
        roaring64_bitmap_remove_many(r, 3, vals.data());
        assert_true(roaring64_bitmap_is_empty(r));
        assert_r64_valid(r);
        roaring64_bitmap_free(r);
    }
    {
        // Empty a key's container with its first value, then remove again.
        roaring64_bitmap_t* r = roaring64_bitmap_from(0, 1 << 20);
        std::array<uint64_t, 2> vals = {0, 0};
        roaring64_bitmap_remove_many(r, 2, vals.data());
        assert_r64_valid(r);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 1);
        assert_true(roaring64_bitmap_contains(r, 1 << 20));
        roaring64_bitmap_free(r);
    }
    {
        // Remove a value multiple times.
        roaring64_bitmap_t* r = roaring64_bitmap_from(123, 124);
        std::array<uint64_t, 3> vals = {123, 124, 124};
        roaring64_bitmap_remove_many(r, 3, vals.data());
        assert_true(roaring64_bitmap_is_empty(r));
        assert_r64_valid(r);
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_remove_many_issue_742) {
    roaring64_bitmap_t* r = roaring64_bitmap_from(123ULL, 124ULL);
    uint64_t vals[3] = {123ULL, 124ULL, 125ULL};
    roaring64_bitmap_remove_many(r, 3, vals);
    assert_true(roaring64_bitmap_is_empty(r));
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_remove_many_issue_742B) {
    roaring64_bitmap_t* r = roaring64_bitmap_from(123ULL, 124ULL);
    uint64_t vals[3] = {123ULL, 124ULL, 124ULL};
    roaring64_bitmap_remove_many(r, 3, vals);
    assert_true(roaring64_bitmap_is_empty(r));
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_remove_range_closed) {
    {
        // Entire range within one container.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, 10, 20);
        roaring64_bitmap_remove_range_closed(r, 11, 21);
        assert_r64_valid(r);
        roaring64_bulk_context_t context{};
        assert_true(roaring64_bitmap_contains_bulk(r, &context, 10));
        for (uint64_t i = 11; i <= 21; ++i) {
            assert_false(roaring64_bitmap_contains_bulk(r, &context, i));
        }
        roaring64_bitmap_free(r);
    }
    {
        // Range spans two containers.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, (1 << 16) - 10, (1 << 16) + 10);
        roaring64_bitmap_remove_range_closed(r, (1 << 16) - 9, (1 << 16) + 9);
        assert_r64_valid(r);
        roaring64_bulk_context_t context{};
        assert_true(
            roaring64_bitmap_contains_bulk(r, &context, (1 << 16) - 10));
        for (uint64_t i = (1 << 16) - 9; i <= (1 << 16) + 9; ++i) {
            assert_false(roaring64_bitmap_contains_bulk(r, &context, i));
        }
        assert_true(
            roaring64_bitmap_contains_bulk(r, &context, (1 << 16) + 10));
        roaring64_bitmap_free(r);
    }
    {
        // Range spans more than two containers.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, 100, 300000);
        roaring64_bitmap_remove_range_closed(r, 101, 299999);
        assert_r64_valid(r);
        roaring64_bulk_context_t context{};
        assert_true(roaring64_bitmap_contains_bulk(r, &context, 100));
        for (uint64_t i = 101; i <= 299999; ++i) {
            assert_false(roaring64_bitmap_contains_bulk(r, &context, i));
        }
        assert_true(roaring64_bitmap_contains_bulk(r, &context, 300000));
        roaring64_bitmap_free(r);
    }
    {
        // Range completely clears the bitmap.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        // array container
        roaring64_bitmap_add(r, 1);
        // range container
        roaring64_bitmap_add_range_closed(r, 0x10000, 0x20000);
        // bitmap container
        for (int i = 0x20000; i < 0x25000; i += 2) {
            roaring64_bitmap_add(r, i);
        }
        roaring64_bitmap_remove_range_closed(r, 0, 0x30000);
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_is_empty(r));
        roaring64_bitmap_free(r);
    }
    {
        // Range extending into the max container
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, UINT64_MAX - 0x10000 - 10,
                                          UINT64_MAX - 0x10000 + 10);
        roaring64_bitmap_remove_range_closed(r, UINT64_MAX - 0x10000 - 5,
                                             UINT64_MAX - 0x10000 + 5);
        assert_false(roaring64_bitmap_intersect_with_range(
            r, UINT64_MAX - 0x10000 - 5, UINT64_MAX - 0x10000 + 6));
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 10);
        assert_int_equal(roaring64_bitmap_minimum(r),
                         UINT64_MAX - 0x10000 - 10);
        assert_int_equal(roaring64_bitmap_maximum(r),
                         UINT64_MAX - 0x10000 + 10);
        roaring64_bitmap_free(r);
    }
    {
        // Range fully inside max container
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        // It's fine to remove a range that isn't in the bitmap
        roaring64_bitmap_remove_range_closed(r, UINT64_MAX - 5, UINT64_MAX);

        roaring64_bitmap_add_range_closed(r, UINT64_MAX - 10, UINT64_MAX);
        roaring64_bitmap_remove_range_closed(r, UINT64_MAX - 5, UINT64_MAX);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 5);
        assert_int_equal(roaring64_bitmap_minimum(r), UINT64_MAX - 10);
        assert_int_equal(roaring64_bitmap_maximum(r), UINT64_MAX - 6);
        roaring64_bitmap_free(r);
    }
    {
        // Remove a huge range
        roaring64_bitmap_t* r = roaring64_bitmap_from(1, UINT64_MAX - 1);
        roaring64_bitmap_remove_range_closed(r, 0, UINT64_MAX);
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_get_cardinality) {
    {
        roaring64_bitmap_t* r = roaring64_bitmap_create();

        roaring64_bitmap_add(r, 0);
        roaring64_bitmap_add(r, 100000);
        roaring64_bitmap_add(r, 100001);
        roaring64_bitmap_add(r, 100002);
        roaring64_bitmap_add(r, 200000);

        assert_int_equal(roaring64_bitmap_get_cardinality(r), 5);

        roaring64_bitmap_free(r);
    }
    {
        // Max depth ART.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        for (int i = 0; i < 7; ++i) {
            roaring64_bitmap_add(r, 1ULL << (i * 8 + 8));
        }
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 7);
        roaring64_bitmap_free(r);
    }
    {
        // Deletes leave NULL holes in containers[]; cardinality must skip
        // them rather than treating first_free as a dense end.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        const int n = 64;
        for (int i = 0; i < n; ++i) {
            roaring64_bitmap_add(r, ((uint64_t)i << 16) | 1);
        }
        assert_int_equal(roaring64_bitmap_get_cardinality(r), n);
        assert_r64_valid(r);

        for (int i = 0; i < n; i += 2) {
            roaring64_bitmap_remove(r, ((uint64_t)i << 16) | 1);
        }
        assert_int_equal(roaring64_bitmap_get_cardinality(r), n / 2);
        assert_r64_valid(r);

        for (int i = n; i < n + 16; ++i) {
            roaring64_bitmap_add(r, ((uint64_t)i << 16) | 1);
        }
        assert_int_equal(roaring64_bitmap_get_cardinality(r), n / 2 + 16);
        assert_r64_valid(r);

        roaring64_bitmap_t* r2 = roaring64_bitmap_create();
        roaring64_bitmap_add(r2, (1ULL << 16) | 1);
        assert_int_equal(roaring64_bitmap_or_cardinality(r, r2), n / 2 + 16);
        assert_int_equal(roaring64_bitmap_andnot_cardinality(r, r2),
                         n / 2 + 15);

        roaring64_bitmap_shrink_to_fit(r);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), n / 2 + 16);
        assert_r64_valid(r);

        roaring64_bitmap_free(r2);
        roaring64_bitmap_free(r);
    }
    {
        // Array -> bitset conversion must keep typecodes[] in sync.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        for (uint32_t i = 0; i < 4097; ++i) {
            roaring64_bitmap_add(r, i);
        }
        assert_int_equal(roaring64_bitmap_get_cardinality(r), 4097);
        assert_r64_valid(r);
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_range_cardinality) {
    {
        roaring64_bitmap_t* r = roaring64_bitmap_create();

        roaring64_bitmap_add(r, 0);
        roaring64_bitmap_add(r, 100000);
        roaring64_bitmap_add(r, 100001);
        roaring64_bitmap_add(r, 100002);
        roaring64_bitmap_add(r, 200000);

        assert_int_equal(roaring64_bitmap_range_cardinality(r, 0, 0), 0);
        assert_int_equal(roaring64_bitmap_range_cardinality(r, 0, 100000), 1);
        assert_int_equal(roaring64_bitmap_range_cardinality(r, 1, 100001), 1);
        assert_int_equal(roaring64_bitmap_range_cardinality(r, 0, 200001), 5);

        roaring64_bitmap_free(r);
    }
    {
        // Range extending into the max container
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        roaring64_bitmap_add_range_closed(r, UINT64_MAX - 0x10000 - 10,
                                          UINT64_MAX - 0x10000 + 10);
        assert_int_equal(roaring64_bitmap_range_cardinality(
                             r, UINT64_MAX - 0x20000, UINT64_MAX),
                         21);
        assert_int_equal(
            roaring64_bitmap_range_cardinality(r, UINT64_MAX - 0x10000 - 10,
                                               UINT64_MAX - 0x1000 + 11),
            21);
        roaring64_bitmap_free(r);
    }
    {
        // Range fully inside max container
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        uint64_t start = UINT64_MAX - 1000;

        roaring64_bitmap_add(r, start + 0);
        roaring64_bitmap_add(r, start + 100);
        roaring64_bitmap_add(r, start + 101);
        roaring64_bitmap_add(r, start + 201);

        assert_int_equal(
            roaring64_bitmap_range_cardinality(r, start, start + 100), 1);
        assert_int_equal(
            roaring64_bitmap_range_cardinality(r, start, UINT64_MAX), 4);
        roaring64_bitmap_add(r, UINT64_MAX);
        // range is exclusive, so UINT64_MAX is not included
        assert_int_equal(
            roaring64_bitmap_range_cardinality(r, start, UINT64_MAX), 4);
        // With an inclusive range, UINT64_MAX _is_ included
        assert_int_equal(
            roaring64_bitmap_range_closed_cardinality(r, start, UINT64_MAX), 5);

        roaring64_bitmap_free(r);
    }
    {
        // Empty ranges always have zero cardinality
        roaring64_bitmap_t* r =
            roaring64_bitmap_from(0, 1, 2, 3, 4, 5, UINT64_MAX);

        assert_int_equal(roaring64_bitmap_range_cardinality(r, 1, 1), 0);
        assert_int_equal(roaring64_bitmap_range_cardinality(r, 1, 0), 0);
        assert_int_equal(roaring64_bitmap_range_cardinality(r, UINT64_MAX, 0),
                         0);
        assert_int_equal(
            roaring64_bitmap_range_cardinality(r, UINT64_MAX, UINT64_MAX), 0);
        assert_int_equal(roaring64_bitmap_range_closed_cardinality(r, 1, 0), 0);
        assert_int_equal(
            roaring64_bitmap_range_closed_cardinality(r, UINT64_MAX, 0), 0);
        assert_int_equal(roaring64_bitmap_range_closed_cardinality(
                             r, UINT64_MAX, UINT64_MAX - 1),
                         0);

        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_is_empty) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    assert_r64_valid(r);
    assert_true(roaring64_bitmap_is_empty(r));
    roaring64_bitmap_add(r, 1);
    assert_r64_valid(r);
    assert_false(roaring64_bitmap_is_empty(r));
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_minimum) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    assert_int_equal(roaring64_bitmap_minimum(r), UINT64_MAX);

    roaring64_bitmap_add(r, (1ULL << 34) + 1);
    roaring64_bitmap_add(r, (1ULL << 35) + 1);
    roaring64_bitmap_add(r, (1ULL << 35) + 2);

    assert_int_equal(roaring64_bitmap_minimum(r), ((1ULL << 34) + 1));

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_maximum) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    assert_int_equal(roaring64_bitmap_maximum(r), 0);

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, (1ULL << 34) + 1);
    roaring64_bitmap_add(r, (1ULL << 35) + 1);
    roaring64_bitmap_add(r, (1ULL << 35) + 2);

    assert_int_equal(roaring64_bitmap_maximum(r), ((1ULL << 35) + 2));

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_remove_run_compression) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    for (uint64_t i = 0; i < 30000; ++i) {
        roaring64_bitmap_add(r, i);
    }
    assert_true(roaring64_bitmap_run_optimize(r));
    assert_r64_valid(r);

    assert_true(roaring64_bitmap_remove_run_compression(r));
    assert_r64_valid(r);

    assert_false(roaring64_bitmap_remove_run_compression(r));
    assert_r64_valid(r);

    assert_true(roaring64_bitmap_run_optimize(r));
    assert_r64_valid(r);

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_run_optimize) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    roaring64_bitmap_add(r, 20000);
    assert_false(roaring64_bitmap_run_optimize(r));
    assert_r64_valid(r);

    for (uint64_t i = 0; i < 30000; ++i) {
        roaring64_bitmap_add(r, i);
    }
    assert_true(roaring64_bitmap_run_optimize(r));
    assert_r64_valid(r);

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_equals) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    assert_true(roaring64_bitmap_equals(r1, r2));

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100000);
    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    assert_false(roaring64_bitmap_equals(r1, r2));

    roaring64_bitmap_add(r1, 400000);
    roaring64_bitmap_remove(r1, 300000);

    assert_true(roaring64_bitmap_equals(r1, r2));

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_is_subset) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    assert_true(roaring64_bitmap_is_subset(r1, r2));

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100000);
    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    assert_false(roaring64_bitmap_is_subset(r1, r2));
    assert_false(roaring64_bitmap_is_subset(r2, r1));

    roaring64_bitmap_remove(r1, 300000);

    assert_true(roaring64_bitmap_is_subset(r1, r2));
    assert_false(roaring64_bitmap_is_subset(r2, r1));

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_is_strict_subset) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    assert_false(roaring64_bitmap_is_strict_subset(r1, r2));

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100000);
    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    assert_false(roaring64_bitmap_is_strict_subset(r1, r2));
    assert_false(roaring64_bitmap_is_strict_subset(r2, r1));

    roaring64_bitmap_remove(r1, 300000);

    assert_true(roaring64_bitmap_is_strict_subset(r1, r2));
    assert_false(roaring64_bitmap_is_strict_subset(r2, r1));

    roaring64_bitmap_add(r1, 400000);

    assert_false(roaring64_bitmap_is_strict_subset(r1, r2));
    assert_false(roaring64_bitmap_is_strict_subset(r2, r1));

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_and) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    roaring64_bitmap_t* r3 = roaring64_bitmap_and(r1, r2);

    assert_r64_valid(r3);
    assert_false(roaring64_bitmap_contains(r3, 100000));
    assert_true(roaring64_bitmap_contains(r3, 100001));
    assert_true(roaring64_bitmap_contains(r3, 200000));
    assert_false(roaring64_bitmap_contains(r3, 300000));
    assert_false(roaring64_bitmap_contains(r3, 400000));

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
    roaring64_bitmap_free(r3);
}

DEFINE_TEST(test_and_cardinality) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    assert_int_equal(roaring64_bitmap_and_cardinality(r1, r2), 2);

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_and_inplace) {
    {
        roaring64_bitmap_t* r1 = roaring64_bitmap_create();
        roaring64_bitmap_t* r2 = roaring64_bitmap_create();

        roaring64_bitmap_add(r1, 50000);
        roaring64_bitmap_add(r1, 100000);
        roaring64_bitmap_add(r1, 100001);
        roaring64_bitmap_add(r1, 200000);
        roaring64_bitmap_add(r1, 300000);

        roaring64_bitmap_add(r2, 100001);
        roaring64_bitmap_add(r2, 200000);
        roaring64_bitmap_add(r2, 400000);

        roaring64_bitmap_and_inplace(r1, r2);

        assert_r64_valid(r1);
        assert_false(roaring64_bitmap_contains(r1, 50000));
        assert_false(roaring64_bitmap_contains(r1, 100000));
        assert_true(roaring64_bitmap_contains(r1, 100001));
        assert_true(roaring64_bitmap_contains(r1, 200000));
        assert_false(roaring64_bitmap_contains(r1, 300000));
        assert_false(roaring64_bitmap_contains(r1, 400000));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // No intersection.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from_range(0, 100, 1);
        roaring64_bitmap_t* r2 = roaring64_bitmap_from_range(100, 200, 1);

        roaring64_bitmap_and_inplace(r1, r2);
        assert_r64_valid(r1);
        assert_true(roaring64_bitmap_is_empty(r1));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // In-place should be the same as not-in-place.
        uint64_t start = 0x0FFFF;
        uint64_t end = 0x20001;

        roaring64_bitmap_t* r1 = roaring64_bitmap_from_range(start, end, 1);
        roaring64_bitmap_add(r1, 0xFFFF0000);

        roaring64_bitmap_t* r2 = roaring64_bitmap_from_range(start, end, 1);

        uint64_t and_cardinality = roaring64_bitmap_and_cardinality(r1, r2);
        assert_int_equal(and_cardinality, end - start);

        roaring64_bitmap_t* r3 = roaring64_bitmap_and(r1, r2);
        assert_int_equal(roaring64_bitmap_get_cardinality(r3), and_cardinality);

        roaring64_bitmap_and_inplace(r1, r2);
        assert_int_equal(roaring64_bitmap_get_cardinality(r1), and_cardinality);
        assert_true(roaring64_bitmap_equals(r1, r3));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
        roaring64_bitmap_free(r3);
    }
}

DEFINE_TEST(test_intersect) {
    {
        roaring64_bitmap_t* r1 = roaring64_bitmap_create();
        roaring64_bitmap_t* r2 = roaring64_bitmap_create();

        roaring64_bitmap_add(r1, 50000);
        roaring64_bitmap_add(r1, 100000);
        roaring64_bitmap_add(r1, 100001);
        roaring64_bitmap_add(r1, 200000);
        roaring64_bitmap_add(r1, 300000);

        roaring64_bitmap_add(r1, 40000);
        roaring64_bitmap_add(r2, 100001);
        roaring64_bitmap_add(r1, 400000);

        assert_true(roaring64_bitmap_intersect(r1, r2));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        roaring64_bitmap_t* r1 = roaring64_bitmap_create();
        roaring64_bitmap_t* r2 = roaring64_bitmap_create();

        roaring64_bitmap_add(r1, 50000);
        roaring64_bitmap_add(r1, 100000);
        roaring64_bitmap_add(r1, 100001);
        roaring64_bitmap_add(r1, 200000);
        roaring64_bitmap_add(r1, 300000);

        roaring64_bitmap_add(r1, 40000);
        roaring64_bitmap_add(r1, 400000);

        assert_false(roaring64_bitmap_intersect(r1, r2));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
}

DEFINE_TEST(test_intersect_with_range) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    // Empty bitmap never intersects
    assert_false(roaring64_bitmap_intersect_with_range(r, 0, 0));
    assert_false(roaring64_bitmap_intersect_with_range(r, 0, 50000));
    assert_false(roaring64_bitmap_intersect_with_range(r, 0, UINT64_MAX));

    roaring64_bitmap_add(r, 50000);
    roaring64_bitmap_add(r, 100000);
    roaring64_bitmap_add(r, 100001);
    roaring64_bitmap_add(r, 300000);

    assert_false(roaring64_bitmap_intersect_with_range(r, 0, 50000));
    assert_true(roaring64_bitmap_intersect_with_range(r, 0, 50001));
    assert_true(roaring64_bitmap_intersect_with_range(r, 50000, 50001));
    assert_false(roaring64_bitmap_intersect_with_range(r, 50001, 100000));
    assert_true(roaring64_bitmap_intersect_with_range(r, 50001, 100001));
    assert_false(roaring64_bitmap_intersect_with_range(r, 300001, UINT64_MAX));

    // Empty ranges never intersect
    assert_false(roaring64_bitmap_intersect_with_range(r, 0, 0));
    assert_false(
        roaring64_bitmap_intersect_with_range(r, UINT64_MAX, UINT64_MAX));
    assert_false(roaring64_bitmap_intersect_with_range(r, UINT64_MAX, 0));
    assert_false(roaring64_bitmap_intersect_with_range(r, 50000, 50000));

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_or) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    roaring64_bitmap_t* r3 = roaring64_bitmap_or(r1, r2);

    assert_r64_valid(r3);
    assert_true(roaring64_bitmap_contains(r3, 100000));
    assert_true(roaring64_bitmap_contains(r3, 100001));
    assert_true(roaring64_bitmap_contains(r3, 200000));
    assert_true(roaring64_bitmap_contains(r3, 300000));
    assert_true(roaring64_bitmap_contains(r3, 400000));

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
    roaring64_bitmap_free(r3);
}

DEFINE_TEST(test_or_cardinality) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    assert_int_equal(roaring64_bitmap_or_cardinality(r1, r2), 5);

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_or_inplace) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    roaring64_bitmap_or_inplace(r1, r2);

    assert_r64_valid(r1);
    assert_true(roaring64_bitmap_contains(r1, 100000));
    assert_true(roaring64_bitmap_contains(r1, 100001));
    assert_true(roaring64_bitmap_contains(r1, 200000));
    assert_true(roaring64_bitmap_contains(r1, 300000));
    assert_true(roaring64_bitmap_contains(r1, 400000));

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_xor) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    roaring64_bitmap_t* r3 = roaring64_bitmap_xor(r1, r2);

    assert_r64_valid(r3);
    assert_true(roaring64_bitmap_contains(r3, 100000));
    assert_false(roaring64_bitmap_contains(r3, 100001));
    assert_false(roaring64_bitmap_contains(r3, 200000));
    assert_true(roaring64_bitmap_contains(r3, 300000));
    assert_true(roaring64_bitmap_contains(r3, 400000));

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
    roaring64_bitmap_free(r3);
}

DEFINE_TEST(test_xor_cardinality) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    assert_int_equal(roaring64_bitmap_xor_cardinality(r1, r2), 3);

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_xor_inplace) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    roaring64_bitmap_xor_inplace(r1, r2);

    assert_r64_valid(r1);
    assert_true(roaring64_bitmap_contains(r1, 100000));
    assert_false(roaring64_bitmap_contains(r1, 100001));
    assert_false(roaring64_bitmap_contains(r1, 200000));
    assert_true(roaring64_bitmap_contains(r1, 300000));
    assert_true(roaring64_bitmap_contains(r1, 400000));

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_andnot) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    roaring64_bitmap_t* r3 = roaring64_bitmap_andnot(r1, r2);

    assert_r64_valid(r3);
    assert_true(roaring64_bitmap_contains(r3, 100000));
    assert_false(roaring64_bitmap_contains(r3, 100001));
    assert_false(roaring64_bitmap_contains(r3, 200000));
    assert_true(roaring64_bitmap_contains(r3, 300000));
    assert_false(roaring64_bitmap_contains(r3, 400000));

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
    roaring64_bitmap_free(r3);
}

DEFINE_TEST(test_andnot_cardinality) {
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    roaring64_bitmap_t* r2 = roaring64_bitmap_create();

    roaring64_bitmap_add(r1, 100000);
    roaring64_bitmap_add(r1, 100001);
    roaring64_bitmap_add(r1, 200000);
    roaring64_bitmap_add(r1, 300000);

    roaring64_bitmap_add(r2, 100001);
    roaring64_bitmap_add(r2, 200000);
    roaring64_bitmap_add(r2, 400000);

    assert_int_equal(roaring64_bitmap_andnot_cardinality(r1, r2), 2);

    roaring64_bitmap_free(r1);
    roaring64_bitmap_free(r2);
}

DEFINE_TEST(test_andnot_inplace) {
    {
        roaring64_bitmap_t* r1 = roaring64_bitmap_create();
        roaring64_bitmap_t* r2 = roaring64_bitmap_create();

        roaring64_bitmap_add(r1, 100000);
        roaring64_bitmap_add(r1, 100001);
        roaring64_bitmap_add(r1, 200000);
        roaring64_bitmap_add(r1, 300000);

        roaring64_bitmap_add(r2, 100001);
        roaring64_bitmap_add(r2, 200000);
        roaring64_bitmap_add(r2, 400000);

        roaring64_bitmap_andnot_inplace(r1, r2);

        assert_r64_valid(r1);
        assert_true(roaring64_bitmap_contains(r1, 100000));
        assert_false(roaring64_bitmap_contains(r1, 100001));
        assert_false(roaring64_bitmap_contains(r1, 200000));
        assert_true(roaring64_bitmap_contains(r1, 300000));
        assert_false(roaring64_bitmap_contains(r1, 400000));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Two identical bitmaps.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from_range(0, 100, 1);
        roaring64_bitmap_t* r2 = roaring64_bitmap_from_range(0, 100, 1);

        roaring64_bitmap_andnot_inplace(r1, r2);
        assert_r64_valid(r1);
        assert_true(roaring64_bitmap_is_empty(r1));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
}

DEFINE_TEST(test_flip) {
    {
        // Flipping an empty bitmap should result in a non-empty range.
        roaring64_bitmap_t* r1 = roaring64_bitmap_create();
        roaring64_bitmap_t* r2 = roaring64_bitmap_flip(r1, 10, 100000);
        assert_r64_valid(r2);
        assert_true(roaring64_bitmap_contains_range(r2, 10, 100000));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Only the specified range should be flipped.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(1, 3, 6);
        roaring64_bitmap_t* r2 = roaring64_bitmap_flip(r1, 2, 5);
        assert_r64_valid(r2);
        roaring64_bitmap_t* r3 = roaring64_bitmap_from(1, 2, 4, 6);
        assert_true(roaring64_bitmap_equals(r2, r3));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
        roaring64_bitmap_free(r3);
    }
    {
        // An empty range does nothing.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(1, 3, 6);
        roaring64_bitmap_t* r2 = roaring64_bitmap_flip(r1, 3, 3);
        assert_r64_valid(r2);
        assert_true(roaring64_bitmap_equals(r2, r1));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // A bitmap with values in all affected containers.
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from((2 << 16), (3 << 16) + 1, (4 << 16) + 3);
        roaring64_bitmap_t* r2 =
            roaring64_bitmap_flip(r1, (2 << 16), (4 << 16) + 4);
        roaring64_bitmap_t* r3 =
            roaring64_bitmap_from_range((2 << 16) + 1, (4 << 16) + 3, 1);
        roaring64_bitmap_remove(r3, (3 << 16) + 1);
        assert_r64_valid(r2);
        assert_r64_valid(r3);
        assert_true(roaring64_bitmap_equals(r2, r3));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
        roaring64_bitmap_free(r3);
    }
}

DEFINE_TEST(test_flip_inplace) {
    {
        // Flipping an empty bitmap should result in a non-empty range.
        roaring64_bitmap_t* r1 = roaring64_bitmap_create();
        roaring64_bitmap_flip_inplace(r1, 10, 100000);
        assert_r64_valid(r1);
        assert_true(roaring64_bitmap_contains_range(r1, 10, 100000));

        roaring64_bitmap_free(r1);
    }
    {
        // Only the specified range should be flipped.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(1, 3, 6);
        roaring64_bitmap_flip_inplace(r1, 2, 5);
        roaring64_bitmap_t* r2 = roaring64_bitmap_from(1, 2, 4, 6);
        assert_r64_valid(r1);
        assert_true(roaring64_bitmap_equals(r1, r2));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // An empty range does nothing.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(1, 3, 6);
        roaring64_bitmap_flip_inplace(r1, 3, 3);
        roaring64_bitmap_t* r2 = roaring64_bitmap_from(1, 3, 6);
        assert_r64_valid(r1);
        assert_true(roaring64_bitmap_equals(r1, r2));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // A bitmap with values in all affected containers.
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from((2 << 16), (3 << 16) + 1, (4 << 16) + 3);
        roaring64_bitmap_flip_inplace(r1, (2 << 16), (4 << 16) + 4);
        roaring64_bitmap_t* r2 =
            roaring64_bitmap_from_range((2 << 16) + 1, (4 << 16) + 3, 1);
        roaring64_bitmap_remove(r2, (3 << 16) + 1);
        assert_r64_valid(r1);
        assert_true(roaring64_bitmap_equals(r1, r2));

        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
}

void assert_add_offset(const roaring64_bitmap_t* in,
                       const roaring64_bitmap_t* out, uint64_t offset,
                       bool positive) {
    assert_non_null(out);
    assert_r64_valid(out);

    roaring64_iterator_t* it = roaring64_iterator_create(in);
    uint64_t expected_card = 0;
    while (roaring64_iterator_has_value(it)) {
        uint64_t val = roaring64_iterator_value(it);
        if (positive) {
            if (val <= UINT64_MAX - offset) {
                expected_card++;
                assert_true(roaring64_bitmap_contains(out, val + offset));
            }
        } else {
            if (val >= offset) {
                expected_card++;
                assert_true(roaring64_bitmap_contains(out, val - offset));
            }
        }
        roaring64_iterator_advance(it);
    }
    roaring64_iterator_free(it);
    assert_int_equal(expected_card, roaring64_bitmap_get_cardinality(out));
}

DEFINE_TEST(test_add_offset) {
    {
        // Zero offset returns an equal copy.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(1, 100, 200000);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, 0);
        assert_r64_valid(r2);
        assert_true(roaring64_bitmap_equals(r1, r2));
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Simple positive offset within a container.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(0, 5, 100);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, 10);
        assert_add_offset(r1, r2, 10, true);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Positive offset crossing a container boundary (lo16 split).
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from(0xFFF0, 0x10000, 0x10010);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, 0x20);
        assert_add_offset(r1, r2, 0x20, true);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Negative offset.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(100, 200, 300);
        roaring64_bitmap_t* r2 = roaring64_bitmap_sub_offset(r1, 50);
        assert_add_offset(r1, r2, 50, false);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Negative offset that drops some values (below 0).
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(0, 5, 100, 200);
        roaring64_bitmap_t* r2 = roaring64_bitmap_sub_offset(r1, 10);
        assert_add_offset(r1, r2, 10, false);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Offset that shifts values across high bits (crossing 32-bit
        // boundary).
        uint64_t base = (uint64_t)1 << 32;
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from(base - 1, base, base + 1);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, 0x10000);
        assert_add_offset(r1, r2, 0x10000, true);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Large positive offset, some values drop off the end (above
        // UINT64_MAX).
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from(0, UINT64_MAX - 10, UINT64_MAX);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, 5);
        assert_add_offset(r1, r2, 5, true);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Dense bitmap with consecutive containers; tests the lo/hi merge.
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from_range(0xFFF0, 0x10020, 1);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, 0x10);
        assert_add_offset(r1, r2, 0x10, true);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Round-trip: apply offset then inverse.
        uint64_t offset = 0x1234567;
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from(0, 100, 0x10000, 0x1FFFF, 0x20000);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, offset);
        roaring64_bitmap_t* r3 = roaring64_bitmap_sub_offset(r2, offset);
        assert_r64_valid(r2);
        assert_r64_valid(r3);
        assert_add_offset(r1, r2, offset, true);
        assert_true(roaring64_bitmap_equals(r1, r3));
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
        roaring64_bitmap_free(r3);
    }
    {
        // Very large positive offset: shifts values up near UINT64_MAX.
        // Only the value at 0 survives; the others overflow.
        uint64_t offset = (uint64_t)INT64_MAX;
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(0, 1, 100, 0x10000);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, offset);
        assert_add_offset(r1, r2, offset, true);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Very large negative offset: shifts values down near 0.
        // Only the value at UINT64_MAX survives; the others underflow.
        uint64_t offset = (uint64_t)1 << 63;  // 2^63
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from(0, 100, UINT64_MAX - 1, UINT64_MAX);
        roaring64_bitmap_t* r2 = roaring64_bitmap_sub_offset(r1, offset);
        assert_add_offset(r1, r2, offset, false);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Offset that drops all values (everything shifts past UINT64_MAX).
        // Values must be > UINT64_MAX - INT64_MAX = 2^63 to overflow.
        uint64_t offset = (uint64_t)INT64_MAX;
        uint64_t big = (uint64_t)INT64_MAX + 2;  // 2^63 + 1
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from(big, big + 100, UINT64_MAX);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, offset);
        assert_add_offset(r1, r2, offset, true);
        assert_true(roaring64_bitmap_is_empty(r2));
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Offset that drops all values (everything shifts below 0).
        // Values < 2^63 all underflow with offset 2^63.
        uint64_t offset = (uint64_t)1 << 63;
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(0, 1, 0xFFFF, 0x10000);
        roaring64_bitmap_t* r2 = roaring64_bitmap_sub_offset(r1, offset);
        assert_add_offset(r1, r2, offset, false);
        assert_true(roaring64_bitmap_is_empty(r2));
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Large shift crossing the 48-bit container key boundary.
        // Values near (1<<48) shifted by -(1<<32), landing at (1<<48)-(1<<32).
        uint64_t base = (uint64_t)1 << 48;
        uint64_t offset = (uint64_t)1 << 32;
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from(base - 1, base, base + 0xFFFF);
        roaring64_bitmap_t* r2 = roaring64_bitmap_sub_offset(r1, offset);
        assert_add_offset(r1, r2, offset, false);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Round-trip with large offset near 48-bit boundary.
        uint64_t offset = (uint64_t)1 << 47;
        uint64_t base = (uint64_t)1 << 32;
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from(base, base + 1, base + 0x10000);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, offset);
        roaring64_bitmap_t* r3 = roaring64_bitmap_sub_offset(r2, offset);
        assert_r64_valid(r2);
        assert_r64_valid(r3);
        assert_add_offset(r1, r2, offset, true);
        assert_true(roaring64_bitmap_equals(r1, r3));
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
        roaring64_bitmap_free(r3);
    }
    {
        // Empty bitmap.
        roaring64_bitmap_t* r1 = roaring64_bitmap_create();
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, 42);
        assert_r64_valid(r2);
        assert_true(roaring64_bitmap_is_empty(r2));
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Bitset container (>4096 values): exercises the bitset path in
        // container_add_offset and the post-loop repair pass.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from_range(0, 5000, 1);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, 7);
        assert_r64_valid(r2);
        assert_add_offset(r1, r2, 7, true);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Bitset container crossing a container boundary, testing the lo/hi
        // merge with dense data and the repair pass on the merged result.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from_range(0, 0x20000, 1);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, 7);
        assert_r64_valid(r2);
        assert_add_offset(r1, r2, 7, true);
        assert_int_equal(roaring64_bitmap_get_cardinality(r1),
                         roaring64_bitmap_get_cardinality(r2));
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Run container: exercises the run path in container_add_offset.
        roaring64_bitmap_t* r1 =
            roaring64_bitmap_from_range(0xFF00, 0x10100, 1);
        roaring64_bitmap_run_optimize(r1);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, 0x80);
        assert_r64_valid(r2);
        assert_add_offset(r1, r2, 0x80, true);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Container-aligned offset (in_offset == 0 fast path) with multiple
        // containers; verifies no values are dropped during the shift.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from_range(0, 0x30000, 1);
        uint64_t offset = 0x50000;
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, offset);
        assert_r64_valid(r2);
        assert_add_offset(r1, r2, offset, true);
        assert_int_equal(roaring64_bitmap_get_cardinality(r1),
                         roaring64_bitmap_get_cardinality(r2));
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Maximum possible offset: only value 0 survives the shift up.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(0, 1, 100, UINT64_MAX);
        roaring64_bitmap_t* r2 = roaring64_bitmap_add_offset(r1, UINT64_MAX);
        assert_add_offset(r1, r2, UINT64_MAX, true);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        // Maximum possible negative offset: only value UINT64_MAX survives.
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(0, 1, 100, UINT64_MAX);
        roaring64_bitmap_t* r2 = roaring64_bitmap_sub_offset(r1, UINT64_MAX);
        assert_add_offset(r1, r2, UINT64_MAX, false);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
}

void check_portable_serialization(const roaring64_bitmap_t* r1) {
    size_t serialized_size = roaring64_bitmap_portable_size_in_bytes(r1);
    std::vector<char> buf(serialized_size, 0);
    size_t serialized = roaring64_bitmap_portable_serialize(r1, buf.data());
    assert_int_equal(serialized, serialized_size);
    size_t deserialized_size =
        roaring64_bitmap_portable_deserialize_size(buf.data(), SIZE_MAX);
    assert_int_equal(deserialized_size, serialized_size);
    roaring64_bitmap_t* r2 =
        roaring64_bitmap_portable_deserialize_safe(buf.data(), serialized_size);
    assert_r64_valid(r2);
    assert_true(roaring64_bitmap_equals(r2, r1));
    assert_int_equal(roaring64_bitmap_portable_size_in_bytes(r2),
                     serialized_size);
    roaring64_bitmap_free(r2);

    roaring64_bitmap_t* r3 = roaring64_bitmap_portable_deserialize_frozen(
        buf.data(), serialized_size);
#if CROARING_IS_BIG_ENDIAN
    // No in-place view of a little-endian format on a big-endian host.
    assert_null(r3);
#else
    assert_r64_valid(r3);
    assert_true(roaring64_bitmap_equals(r3, r1));
    assert_int_equal(roaring64_bitmap_portable_size_in_bytes(r3),
                     serialized_size);
    roaring64_bitmap_free(r3);
    assert_null(roaring64_bitmap_portable_deserialize_frozen(
        buf.data(), serialized_size > 0 ? serialized_size - 1 : 0));
#endif
}

DEFINE_TEST(test_portable_serialize) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    check_portable_serialization(r);

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, 1);
    roaring64_bitmap_add(r, 1ULL << 16);
    roaring64_bitmap_add(r, 1ULL << 32);
    roaring64_bitmap_add(r, 1ULL << 48);
    roaring64_bitmap_add(r, 1ULL << 60);
    roaring64_bitmap_add(r, UINT64_MAX);
    check_portable_serialization(r);

    roaring64_bitmap_add_range(r, 1ULL << 16, 1ULL << 32);
    check_portable_serialization(r);

    // Dense bitset container (cardinality > DEFAULT_MAX_SIZE).
    roaring64_bitmap_add_range(r, 0, 5000);
    check_portable_serialization(r);

    roaring64_bitmap_run_optimize(r);
    check_portable_serialization(r);

    roaring64_bitmap_free(r);

    // Bucket with a run container (and fewer than NO_OFFSET_THRESHOLD
    // containers) between buckets without one, so each needs its own header.
    r = roaring64_bitmap_create();
    roaring64_bitmap_add(r, 5);
    roaring64_bitmap_add_range(r, 1ULL << 32, (1ULL << 32) + 1000);
    roaring64_bitmap_add(r, (1ULL << 32) + (1ULL << 16));
    roaring64_bitmap_add(r, 2ULL << 32);
    roaring64_bitmap_run_optimize(r);
    check_portable_serialization(r);
    roaring64_bitmap_free(r);
}

#if !CROARING_IS_BIG_ENDIAN
// Run the read-only API over a portable frozen view of "r" whose buffer starts
// "offset" bytes past an aligned address. The container payloads then sit at
// any alignment, which the view must tolerate.
void check_frozen_view_queries(const roaring64_bitmap_t* r, size_t offset) {
    size_t size = roaring64_bitmap_portable_size_in_bytes(r);
    std::vector<char> storage(size + offset);
    char* buf = storage.data() + offset;
    assert_int_equal(roaring64_bitmap_portable_serialize(r, buf), size);
    roaring64_bitmap_t* v =
        roaring64_bitmap_portable_deserialize_frozen(buf, size);
    assert_non_null(v);

    assert_r64_valid(v);
    assert_true(roaring64_bitmap_equals(v, r));
    assert_true(roaring64_bitmap_is_subset(v, r));
    assert_true(roaring64_bitmap_is_subset(r, v));
    assert_true(roaring64_bitmap_intersect(v, r));

    uint64_t card = roaring64_bitmap_get_cardinality(r);
    assert_int_equal(roaring64_bitmap_get_cardinality(v), card);
    assert_int_equal(roaring64_bitmap_minimum(v), roaring64_bitmap_minimum(r));
    assert_int_equal(roaring64_bitmap_maximum(v), roaring64_bitmap_maximum(r));
    assert_int_equal(roaring64_bitmap_range_cardinality(v, 100, 200000),
                     roaring64_bitmap_range_cardinality(r, 100, 200000));

    std::vector<uint64_t> values(card);
    roaring64_bitmap_to_uint64_array(v, values.data());
    for (uint64_t i = 0; i < card; i += 97) {
        uint64_t element;
        assert_true(roaring64_bitmap_contains(v, values[i]));
        assert_int_equal(roaring64_bitmap_contains(v, values[i] + 1),
                         roaring64_bitmap_contains(r, values[i] + 1));
        assert_int_equal(roaring64_bitmap_rank(v, values[i]), i + 1);
        assert_true(roaring64_bitmap_get_index(v, values[i], &element));
        assert_int_equal(element, i);
        assert_true(roaring64_bitmap_select(v, i, &element));
        assert_int_equal(element, values[i]);
    }

    uint64_t visited = 0;
    assert_true(roaring64_bitmap_iterate(
        v,
        [](uint64_t, void* param) {
            (*(uint64_t*)param)++;
            return true;
        },
        &visited));
    assert_int_equal(visited, card);
    roaring64_iterator_t* it = roaring64_iterator_create(v);
    std::vector<uint64_t> read(64);
    assert_int_equal(roaring64_iterator_read(it, read.data(), 64), 64);
    assert_int_equal(read[63], values[63]);
    assert_true(roaring64_iterator_move_equalorlarger(it, values[card / 3]));
    assert_int_equal(roaring64_iterator_value(it), values[card / 3]);
    roaring64_iterator_free(it);

    roaring64_bitmap_t* results[] = {
        roaring64_bitmap_and(v, r),    roaring64_bitmap_and(r, v),
        roaring64_bitmap_or(v, r),     roaring64_bitmap_or(r, v),
        roaring64_bitmap_copy(v),      roaring64_bitmap_xor(v, r),
        roaring64_bitmap_andnot(v, r), roaring64_bitmap_andnot(r, v),
    };
    for (size_t i = 0; i < 5; i++) {
        assert_true(roaring64_bitmap_equals(results[i], r));
    }
    for (size_t i = 5; i < 8; i++) {
        assert_true(roaring64_bitmap_is_empty(results[i]));
    }
    roaring64_bitmap_and_inplace(results[0], v);
    roaring64_bitmap_or_inplace(results[1], v);
    roaring64_bitmap_xor_inplace(results[2], v);
    roaring64_bitmap_andnot_inplace(results[3], v);
    assert_true(roaring64_bitmap_equals(results[0], r));
    assert_true(roaring64_bitmap_equals(results[1], r));
    assert_true(roaring64_bitmap_is_empty(results[2]));
    assert_true(roaring64_bitmap_is_empty(results[3]));
    for (roaring64_bitmap_t* result : results) {
        roaring64_bitmap_free(result);
    }
    assert_int_equal(roaring64_bitmap_and_cardinality(v, r), card);
    assert_int_equal(roaring64_bitmap_or_cardinality(v, r), card);
    assert_int_equal(roaring64_bitmap_xor_cardinality(v, r), 0);
    assert_int_equal(roaring64_bitmap_andnot_cardinality(v, r), 0);

    std::vector<char> again(size);
    assert_int_equal(roaring64_bitmap_portable_serialize(v, again.data()),
                     size);
    assert_memory_equal(again.data(), buf, size);

    roaring64_bitmap_free(v);
}
#endif  // !CROARING_IS_BIG_ENDIAN

// A portable frozen view uses the container payloads where they sit in the
// buffer, so they may be unaligned: every read path must tolerate that.
DEFINE_TEST(test_portable_deserialize_frozen_unaligned) {
#if !CROARING_IS_BIG_ENDIAN
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    for (uint64_t i = 1; i < 3000; i += 3) roaring64_bitmap_add(r, i);
    for (uint64_t i = 65536; i < 65536 + 20000; i += 2) {
        roaring64_bitmap_add(r, i);
    }
    roaring64_bitmap_add_range(r, 140000, 150000);
    roaring64_bitmap_run_optimize(r);
    for (size_t offset = 0; offset < 8; offset++) {
        check_frozen_view_queries(r, offset);
    }
    // Several 32-bit buckets, some with enough containers for offset headers.
    for (uint64_t k = 3; k < 12; k++) {
        roaring64_bitmap_add(r, (k << 16) + 7 * k);
        roaring64_bitmap_add(r, (k << 32) + 7 * k);
    }
    for (size_t offset = 0; offset < 8; offset++) {
        check_frozen_view_queries(r, offset);
    }
    // The bitset container first, for the minimum.
    roaring64_bitmap_remove_range(r, 0, 65536);
    for (size_t offset = 0; offset < 8; offset++) {
        check_frozen_view_queries(r, offset);
    }
    roaring64_bitmap_free(r);
#endif
}

// The iterators read the payloads directly, in both directions.
DEFINE_TEST(test_portable_deserialize_frozen_unaligned_iterator) {
#if !CROARING_IS_BIG_ENDIAN
    std::vector<uint64_t> values;
    for (uint64_t i = 0; i < 65536; i += 1 + i % 7) {  // bitset
        values.push_back(i);
    }
    for (uint64_t i = 0; i < 1000; i++) {  // array
        values.push_back(65536 + 3 * i + (i % 5 == 0));
    }
    for (uint64_t i = 0; i < 9000; i++) {  // run
        values.push_back((1ULL << 32) + i + 1000 * (i / 3000));
    }
    for (uint64_t i = 0; i < 20000; i++) {  // bitset with empty words
        values.push_back((2ULL << 32) + 2 * i + 500 * (i / 1000));
    }
    const size_t card = values.size();
    roaring64_bitmap_t* r = roaring64_bitmap_of_ptr(card, values.data());
    roaring64_bitmap_run_optimize(r);
    std::vector<uint64_t> reversed(values.rbegin(), values.rend());
    const size_t size = roaring64_bitmap_portable_size_in_bytes(r);

    for (size_t offset = 0; offset < 8; offset++) {
        std::vector<char> storage(size + offset);
        char* buf = storage.data() + offset;
        assert_int_equal(roaring64_bitmap_portable_serialize(r, buf), size);
        roaring64_bitmap_t* v =
            roaring64_bitmap_portable_deserialize_frozen(buf, size);
        assert_non_null(v);

        // One value at a time.
        std::vector<uint64_t> read;
        roaring64_iterator_t* it = roaring64_iterator_create(v);
        while (roaring64_iterator_has_value(it)) {
            read.push_back(roaring64_iterator_value(it));
            roaring64_iterator_advance(it);
        }
        assert_vector_equal(read, values);
        read.clear();
        roaring64_iterator_reinit_last(v, it);
        while (roaring64_iterator_has_value(it)) {
            read.push_back(roaring64_iterator_value(it));
            roaring64_iterator_previous(it);
        }
        assert_vector_equal(read, reversed);

        // By blocks which end inside the containers.
        std::vector<uint64_t> block(777);
        read.clear();
        roaring64_iterator_reinit(v, it);
        while (roaring64_iterator_has_value(it)) {
            uint64_t n =
                roaring64_iterator_read(it, block.data(), block.size());
            read.insert(read.end(), block.begin(), block.begin() + n);
        }
        assert_vector_equal(read, values);
        read.clear();
        roaring64_iterator_reinit_last(v, it);
        while (roaring64_iterator_has_value(it)) {
            uint64_t n = roaring64_iterator_read_backward(it, block.data(),
                                                          block.size());
            read.insert(read.end(), block.begin(), block.begin() + n);
        }
        assert_vector_equal(read, reversed);

        // By ranges.
        roaring64_range_closed_t range;
        read.clear();
        roaring64_iterator_reinit(v, it);
        while (roaring64_iterator_read_ranges(it, &range, 1) == 1) {
            for (uint64_t x = range.min; x <= range.max; x++) {
                read.push_back(x);
            }
        }
        assert_vector_equal(read, values);
        read.clear();
        roaring64_iterator_reinit_last(v, it);
        while (roaring64_iterator_read_prev_ranges(it, &range, 1) == 1) {
            for (uint64_t x = range.max + 1; x-- > range.min;) {
                read.push_back(x);
            }
        }
        assert_vector_equal(read, reversed);

        roaring64_iterator_free(it);
        roaring64_bitmap_free(v);
    }
    roaring64_bitmap_free(r);
#endif
}

void check_frozen_serialization(roaring64_bitmap_t* r1) {
    roaring64_bitmap_shrink_to_fit(r1);
    assert_r64_valid(r1);

    // Serialize to an unaligned buffer, deserialize from an 32-byte aligned
    // buffer.
    size_t serialized_size = roaring64_bitmap_frozen_size_in_bytes(r1);
    char* buf = (char*)roaring_aligned_malloc(64, serialized_size + 1);
    size_t serialized = roaring64_bitmap_frozen_serialize(r1, buf + 1);
    assert_int_equal(serialized, serialized_size);
    // Cannot deserialize from an unaligned buffer.
    assert_null(roaring64_bitmap_frozen_view(buf + 1, serialized_size));
    memmove(buf, buf + 1, serialized_size);

    roaring64_bitmap_t* r2 = roaring64_bitmap_frozen_view(buf, serialized_size);
    assert_non_null(r2);
    assert_r64_valid(r2);
    assert_true(roaring64_bitmap_equals(r2, r1));

    // A copy owns its nodes and containers, so it outlives the buffer.
    roaring64_bitmap_t* r3 = roaring64_bitmap_copy(r2);
    roaring64_bitmap_free(r2);
    roaring_aligned_free(buf);
    assert_r64_valid(r3);
    assert_true(roaring64_bitmap_equals(r3, r1));
    roaring64_bitmap_add(r3, 1ULL << 40);
    assert_r64_valid(r3);
    roaring64_bitmap_free(r3);
}

DEFINE_TEST(test_frozen_serialize) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    check_frozen_serialization(r);

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_remove(r, 0);
    check_frozen_serialization(r);

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, 1);
    roaring64_bitmap_add(r, 1ULL << 16);
    roaring64_bitmap_add(r, 1ULL << 32);
    roaring64_bitmap_add(r, 1ULL << 48);
    roaring64_bitmap_add(r, 1ULL << 60);
    roaring64_bitmap_add(r, UINT64_MAX);
    check_frozen_serialization(r);

    roaring64_bitmap_add_range(r, 1ULL << 16, 1ULL << 32);
    check_frozen_serialization(r);

    roaring64_bitmap_free(r);
}

bool roaring_iterator64_sumall(uint64_t value, void* param) {
    *(uint64_t*)param += value;
    return true;
}

DEFINE_TEST(test_iterate) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, 1ULL << 35);
    roaring64_bitmap_add(r, (1Ull << 35) + 1);
    roaring64_bitmap_add(r, (1Ull << 35) + 2);
    roaring64_bitmap_add(r, (1Ull << 36));

    uint64_t sum = 0;
    assert_true(roaring64_bitmap_iterate(r, roaring_iterator64_sumall, &sum));
    assert_int_equal(sum, ((1ULL << 35) + (1ULL << 35) + 1 + (1ULL << 35) + 2 +
                           (1ULL << 36)));

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_to_uint64_array) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    std::vector<uint64_t> a1 = {0, 1ULL << 35, (1Ull << 35) + 1,
                                (1Ull << 35) + 2, 1Ull << 36};
    for (uint64_t val : a1) {
        roaring64_bitmap_add(r, val);
    }

    std::vector<uint64_t> a2(a1.size(), 0);
    roaring64_bitmap_to_uint64_array(r, a2.data());
    assert_vector_equal(a2, a1);

    roaring64_bitmap_free(r);

    // Empty bitmap: nothing is written.
    r = roaring64_bitmap_create();
    uint64_t sentinel = 42;
    roaring64_bitmap_to_uint64_array(r, &sentinel);
    assert_int_equal(sentinel, 42);
    roaring64_bitmap_free(r);

    // Bitset, array and run containers under several high keys, including the
    // top of the 64-bit range, checked against the iterator.
    r = roaring64_bitmap_create();
    const uint64_t highs[] = {0, 1ULL << 20, 1ULL << 40, UINT64_MAX - 0xFFFF};
    for (uint64_t high : highs) {
        for (uint64_t i = 0; i < 65536; i += 3) {  // bitset
            roaring64_bitmap_add(r, high + i);
        }
        uint64_t array_base = high + (1ULL << 16);
        for (uint64_t i = 0; i < 65536; i += 1000) {  // array
            roaring64_bitmap_add(r, array_base + i);
        }
        uint64_t run_base = high + (2ULL << 16);
        roaring64_bitmap_add_range_closed(r, run_base + 10, run_base + 500);
        roaring64_bitmap_add_range_closed(r, run_base + 60000,
                                          run_base + 65535);
        uint64_t full_base = high + (3ULL << 16);
        roaring64_bitmap_add_range_closed(r, full_base, full_base + 65535);
        if (high == UINT64_MAX - 0xFFFF) {
            break;  // the other containers would wrap around
        }
    }
    roaring64_bitmap_run_optimize(r);
    uint64_t card = roaring64_bitmap_get_cardinality(r);
    std::vector<uint64_t> got(card + 1, 7);
    roaring64_bitmap_to_uint64_array(r, got.data());
    assert_int_equal(got[card], 7);  // nothing written past the end
    got.pop_back();
    std::vector<uint64_t> expected(card);
    roaring64_iterator_t* it = roaring64_iterator_create(r);
    assert_int_equal(roaring64_iterator_read(it, expected.data(), card), card);
    roaring64_iterator_free(it);
    assert_vector_equal(got, expected);
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_create) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }
    roaring64_bitmap_add(r, 0);
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        assert_true(roaring64_iterator_has_value(it));
        assert_int_equal(roaring64_iterator_value(it), 0);
        roaring64_iterator_free(it);
    }
    roaring64_bitmap_add(r, (1ULL << 40) + 1234);
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        assert_true(roaring64_iterator_has_value(it));
        assert_int_equal(roaring64_iterator_value(it), 0);
        roaring64_iterator_free(it);
    }
    roaring64_bitmap_remove(r, 0);
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        assert_true(roaring64_iterator_has_value(it));
        assert_int_equal(roaring64_iterator_value(it), ((1ULL << 40) + 1234));
        roaring64_iterator_free(it);
    }
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_create_last) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }
    roaring64_bitmap_add(r, 0);
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        assert_true(roaring64_iterator_has_value(it));
        assert_int_equal(roaring64_iterator_value(it), 0);
        roaring64_iterator_free(it);
    }
    roaring64_bitmap_add(r, (1ULL << 40) + 1234);
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        assert_true(roaring64_iterator_has_value(it));
        assert_int_equal(roaring64_iterator_value(it), ((1ULL << 40) + 1234));
        roaring64_iterator_free(it);
    }
    roaring64_bitmap_remove(r, 0);
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        assert_true(roaring64_iterator_has_value(it));
        assert_int_equal(roaring64_iterator_value(it), ((1ULL << 40) + 1234));
        roaring64_iterator_free(it);
    }
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_reinit) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, 1ULL << 35);
    roaring64_bitmap_add(r, (1ULL << 35) + 1);
    roaring64_bitmap_add(r, (1ULL << 35) + 2);
    roaring64_bitmap_add(r, (1ULL << 36));

    roaring64_iterator_t* it = roaring64_iterator_create(r);
    assert_true(roaring64_iterator_advance(it));
    assert_true(roaring64_iterator_advance(it));
    assert_true(roaring64_iterator_advance(it));
    assert_true(roaring64_iterator_previous(it));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), ((1ULL << 35) + 1));

    roaring64_iterator_reinit(r, it);
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), 0);

    roaring64_iterator_free(it);
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_reinit_last) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, 1ULL << 35);
    roaring64_bitmap_add(r, (1ULL << 35) + 1);
    roaring64_bitmap_add(r, (1ULL << 35) + 2);
    roaring64_bitmap_add(r, (1ULL << 36));

    roaring64_iterator_t* it = roaring64_iterator_create(r);
    assert_true(roaring64_iterator_advance(it));
    assert_true(roaring64_iterator_advance(it));
    assert_true(roaring64_iterator_advance(it));
    assert_true(roaring64_iterator_previous(it));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), ((1ULL << 35) + 1));

    roaring64_iterator_reinit_last(r, it);
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), (1ULL << 36));

    roaring64_iterator_free(it);
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_copy) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, 1ULL << 35);
    roaring64_bitmap_add(r, (1ULL << 35) + 1);
    roaring64_bitmap_add(r, (1ULL << 35) + 2);
    roaring64_bitmap_add(r, (1ULL << 36));

    roaring64_iterator_t* it1 = roaring64_iterator_create(r);
    assert_true(roaring64_iterator_advance(it1));
    assert_true(roaring64_iterator_advance(it1));
    assert_true(roaring64_iterator_advance(it1));
    assert_true(roaring64_iterator_previous(it1));
    assert_true(roaring64_iterator_has_value(it1));
    assert_int_equal(roaring64_iterator_value(it1), ((1ULL << 35) + 1));

    roaring64_iterator_t* it2 = roaring64_iterator_copy(it1);
    assert_true(roaring64_iterator_has_value(it2));
    assert_int_equal(roaring64_iterator_value(it2), ((1ULL << 35) + 1));
    assert_true(roaring64_iterator_advance(it2));
    assert_true(roaring64_iterator_has_value(it2));
    assert_int_equal(roaring64_iterator_value(it2), ((1ULL << 35) + 2));

    roaring64_iterator_free(it1);
    roaring64_iterator_free(it2);
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_advance) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    std::vector<uint64_t> values;
    values.reserve(1000);
    roaring64_bulk_context_t context{};
    for (uint64_t i = 0; i < 1000; ++i) {
        uint64_t v = i * 10000;
        values.push_back(v);
        roaring64_bitmap_add_bulk(r, &context, v);
    }
    size_t i = 0;
    roaring64_iterator_t* it = roaring64_iterator_create(r);
    do {
        assert_int_equal(roaring64_iterator_value(it), values[i]);
        i++;
    } while (roaring64_iterator_advance(it));
    assert_int_equal(i, values.size());

    // Check that we can move backward from after the last entry.
    assert_true(roaring64_iterator_previous(it));
    i--;
    assert_int_equal(roaring64_iterator_value(it), values[i]);

    // Check that we can't move forward again.
    assert_false(roaring64_iterator_advance(it));

    roaring64_iterator_free(it);
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_fast_path) {
    // Exercises the bitset fast path in roaring64_iterator_advance, and the
    // paths that must invalidate it. Mixed container kinds so the cache is
    // built, skipped and rebuilt as the iterator crosses leaves.
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    // Dense enough to become a bitset in one high48.
    for (uint32_t i = 0; i < 4097; ++i) {
        roaring64_bitmap_add(r, i);
    }
    // Sparse array container in another high48.
    for (uint32_t i = 0; i < 10; ++i) {
        roaring64_bitmap_add(r, (1ULL << 32) + i * 100);
    }
    // A long run in a third high48.
    roaring64_bitmap_add_range_closed(r, 1ULL << 48, (1ULL << 48) + 10000);
    roaring64_bitmap_run_optimize(r);

    uint64_t card = roaring64_bitmap_get_cardinality(r);
    std::vector<uint64_t> expected(card);
    roaring64_bitmap_to_uint64_array(r, expected.data());

    roaring64_iterator_t* it = roaring64_iterator_create(r);
    size_t i = 0;
    while (roaring64_iterator_has_value(it)) {
        assert_int_equal(roaring64_iterator_value(it), expected[i]);
        i++;
        roaring64_iterator_advance(it);
    }
    assert_int_equal(i, expected.size());

    // previous() after a long forward walk must still be correct.
    roaring64_iterator_reinit(r, it);
    for (size_t k = 0; k < 5000; ++k) {
        assert_true(roaring64_iterator_advance(it));
    }
    assert_int_equal(roaring64_iterator_value(it), expected[5000]);
    assert_true(roaring64_iterator_previous(it));
    assert_int_equal(roaring64_iterator_value(it), expected[4999]);
    assert_true(roaring64_iterator_advance(it));
    assert_int_equal(roaring64_iterator_value(it), expected[5000]);

    // read() moves container_it without going through advance(); a later
    // advance() must not reuse the cache built before it.
    roaring64_iterator_reinit(r, it);
    std::vector<uint64_t> buf(100);
    uint64_t n = roaring64_iterator_read(it, buf.data(), 100);
    assert_int_equal(n, 100);
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), expected[100]);
    assert_true(roaring64_iterator_advance(it));
    assert_int_equal(roaring64_iterator_value(it), expected[101]);

    // move_equalorlarger() likewise.
    roaring64_iterator_reinit(r, it);
    assert_true(roaring64_iterator_advance(it));
    assert_true(roaring64_iterator_move_equalorlarger(it, expected[2000]));
    assert_int_equal(roaring64_iterator_value(it), expected[2000]);
    assert_true(roaring64_iterator_advance(it));
    assert_int_equal(roaring64_iterator_value(it), expected[2001]);

    roaring64_iterator_free(it);
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_previous) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    std::vector<uint64_t> values;
    values.reserve(1000);
    roaring64_bulk_context_t context{};
    for (uint64_t i = 0; i < 1000; ++i) {
        uint64_t v = i * 10000;
        values.push_back(v);
        roaring64_bitmap_add_bulk(r, &context, v);
    }
    int i = ((int)values.size()) - 1;
    roaring64_iterator_t* it = roaring64_iterator_create_last(r);
    do {
        assert_int_equal(roaring64_iterator_value(it), values[i]);
        i--;
    } while (roaring64_iterator_previous(it));
    assert_int_equal(i, -1);

    // Check that we can move forward from before the first entry.
    assert_true(roaring64_iterator_advance(it));
    i++;
    assert_int_equal(roaring64_iterator_value(it), values[i]);

    // Check that we can't move backward again.
    assert_false(roaring64_iterator_previous(it));

    roaring64_iterator_free(it);
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_move_equalorlarger) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    roaring64_iterator_t* it = roaring64_iterator_create(r);
    assert_false(roaring64_iterator_move_equalorlarger(it, 0));
    assert_false(roaring64_iterator_move_equalorlarger(it, UINT64_MAX));

    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, 1ULL << 35);
    roaring64_bitmap_add(r, (1ULL << 35) + 1);
    roaring64_bitmap_add(r, (1ULL << 35) + 2);
    roaring64_bitmap_add(r, (1ULL << 36));

    roaring64_iterator_reinit(r, it);
    assert_true(roaring64_iterator_move_equalorlarger(it, 0));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), 0);

    assert_true(roaring64_iterator_move_equalorlarger(it, 0));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), 0);

    assert_true(roaring64_iterator_move_equalorlarger(it, 1));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), (1ULL << 35));

    roaring64_iterator_reinit(r, it);

    assert_true(roaring64_iterator_move_equalorlarger(it, (1ULL << 35) + 2));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), ((1ULL << 35) + 2));

    assert_true(roaring64_iterator_move_equalorlarger(it, (1ULL << 35) + 3));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), (1ULL << 36));

    assert_false(roaring64_iterator_move_equalorlarger(it, (1ULL << 36) + 1));
    assert_false(roaring64_iterator_has_value(it));

    // Check that we can move backward from after the last entry.
    assert_true(roaring64_iterator_previous(it));
    assert_int_equal(roaring64_iterator_value(it), (1ULL << 36));

    // Check that we can move even after the last entry.
    assert_false(roaring64_iterator_advance(it));
    assert_true(roaring64_iterator_move_equalorlarger(it, (1ULL << 36)));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), (1ULL << 36));

    // Check that we can move backward using move_equalorlarger.
    assert_true(roaring64_iterator_move_equalorlarger(it, (1ULL << 35) - 1));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), (1ULL << 35));

    // Check that we can move even before the first entry.
    assert_true(roaring64_iterator_previous(it));
    assert_false(roaring64_iterator_previous(it));
    assert_true(roaring64_iterator_move_equalorlarger(it, 0));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), 0);

    roaring64_iterator_free(it);
    roaring64_bitmap_free(r);
}

// Reads all elements from the iterator, `step` values at a time, and compares
// the elements with `values`.
void readCompare(const std::vector<uint64_t>& values,
                 const roaring64_bitmap_t* r, uint64_t step) {
    roaring64_iterator_t* it = roaring64_iterator_create(r);
    std::vector<uint64_t> buffer(values.size(), 0);
    uint64_t read = 0;
    while (read < values.size()) {
        assert_true(roaring64_iterator_has_value(it));
        uint64_t step_read = roaring64_iterator_read(it, buffer.data(), step);
        assert_int_equal(step_read, std::min(step, values.size() - read));
        for (size_t i = 0; i < step_read; ++i) {
            assert_int_equal(values[read + i], buffer[i]);
        }
        read += step_read;
    }
    assert_false(roaring64_iterator_has_value(it));
    roaring64_iterator_free(it);
}

DEFINE_TEST(test_iterator_read) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    std::vector<uint64_t> values;
    values.reserve(1000);
    roaring64_bulk_context_t context{};
    for (uint64_t i = 0; i < 1000; ++i) {
        uint64_t v = i * 10000;
        values.push_back(v);
        roaring64_bitmap_add_bulk(r, &context, v);
    }

    {
        // Check that a zero count results in zero elements read.
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        uint64_t buf[1];
        assert_int_equal(roaring64_iterator_read(it, buf, 0), 0);
        roaring64_iterator_free(it);
    }

    readCompare(values, r, 1);
    readCompare(values, r, 2);
    readCompare(values, r, values.size() - 1);
    readCompare(values, r, values.size());
    readCompare(values, r, values.size() + 1);

    {
        // A count of UINT64_MAX.
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        std::vector<uint64_t> buf(values.size(), 0);
        assert_int_equal(roaring64_iterator_read(it, buf.data(), UINT64_MAX),
                         1000);
        assert_vector_equal(buf, values);
        roaring64_iterator_free(it);
    }
    {
        // A count that becomes zero if cast to uint32.
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        std::vector<uint64_t> buf(values.size(), 0);
        assert_int_equal(
            roaring64_iterator_read(it, buf.data(), 0xFFFFFFFF00000000), 1000);
        assert_vector_equal(buf, values);
        roaring64_iterator_free(it);
    }

    roaring64_bitmap_free(r);
}

// Reads all elements from the iterator backward, `step` values at a time, and
// compares the elements with `values` in reverse order.
void readBackwardCompare(const std::vector<uint64_t>& values,
                         const roaring64_bitmap_t* r, uint64_t step) {
    roaring64_iterator_t* it = roaring64_iterator_create_last(r);
    std::vector<uint64_t> buffer(step == UINT64_MAX ? values.size() : step, 0);
    uint64_t read = 0;
    while (read < values.size()) {
        assert_true(roaring64_iterator_has_value(it));
        uint64_t step_read =
            roaring64_iterator_read_backward(it, buffer.data(), step);
        assert_int_equal(step_read, std::min(step, values.size() - read));
        for (size_t i = 0; i < step_read; ++i) {
            assert_int_equal(values[values.size() - 1 - read - i], buffer[i]);
        }
        read += step_read;
    }
    assert_false(roaring64_iterator_has_value(it));
    roaring64_iterator_free(it);
}

DEFINE_TEST(test_iterator_read_backward) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    std::vector<uint64_t> values;
    values.reserve(1000);
    roaring64_bulk_context_t context{};
    for (uint64_t i = 0; i < 1000; ++i) {
        uint64_t v = i * 10000;
        values.push_back(v);
        roaring64_bitmap_add_bulk(r, &context, v);
    }

    {
        // Check that a zero count results in zero elements read.
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        uint64_t buf[1];
        assert_int_equal(roaring64_iterator_read_backward(it, buf, 0), 0);
        roaring64_iterator_free(it);
    }

    readBackwardCompare(values, r, 1);
    readBackwardCompare(values, r, 2);
    readBackwardCompare(values, r, values.size() - 1);
    readBackwardCompare(values, r, values.size());
    readBackwardCompare(values, r, values.size() + 1);

    {
        // A count of UINT64_MAX.
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        std::vector<uint64_t> buf(values.size(), 0);
        assert_int_equal(
            roaring64_iterator_read_backward(it, buf.data(), UINT64_MAX), 1000);
        assert_vector_reversed(buf, values);
        roaring64_iterator_free(it);
    }
    {
        // A count that becomes zero if cast to uint32.
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        std::vector<uint64_t> buf(values.size(), 0);
        assert_int_equal(roaring64_iterator_read_backward(it, buf.data(),
                                                          0xFFFFFFFF00000000),
                         1000);
        assert_vector_reversed(buf, values);
        roaring64_iterator_free(it);
    }

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_read_ranges) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    // Empty bitmap
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        roaring64_range_closed_t buf[1];
        assert_int_equal(roaring64_iterator_read_ranges(it, buf, 1), 0);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    // Build test data: a few ranges with gaps, spanning high48 boundaries
    // Range 1: [0..2]
    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, 1);
    roaring64_bitmap_add(r, 2);
    // Range 2: [10..10] (single value)
    roaring64_bitmap_add(r, 10);
    // Range 3 spanning container boundary: [0xFFFE..0x10001]
    roaring64_bitmap_add(r, 0xFFFE);
    roaring64_bitmap_add(r, 0xFFFF);
    roaring64_bitmap_add(r, 0x10000);
    roaring64_bitmap_add(r, 0x10001);
    // Range 4 in high48 space: a run at a large offset
    uint64_t high_base = UINT64_C(1) << 40;
    roaring64_bitmap_add(r, high_base);
    roaring64_bitmap_add(r, high_base + 1);
    roaring64_bitmap_add(r, high_base + 2);

    // Forward: read all at once
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        roaring64_range_closed_t buf[10];
        size_t got = roaring64_iterator_read_ranges(it, buf, 10);
        assert_int_equal(got, 4);
        assert_int_equal(buf[0].min, 0);
        assert_int_equal(buf[0].max, 2);
        assert_int_equal(buf[1].min, 10);
        assert_int_equal(buf[1].max, 10);
        assert_int_equal(buf[2].min, 0xFFFE);
        assert_int_equal(buf[2].max, 0x10001);
        assert_int_equal(buf[3].min, high_base);
        assert_int_equal(buf[3].max, high_base + 2);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    // Forward: read one at a time
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        roaring64_range_closed_t buf[1];
        size_t got;

        got = roaring64_iterator_read_ranges(it, buf, 1);
        assert_int_equal(got, 1);
        assert_int_equal(buf[0].min, 0);
        assert_int_equal(buf[0].max, 2);

        got = roaring64_iterator_read_ranges(it, buf, 1);
        assert_int_equal(got, 1);
        assert_int_equal(buf[0].min, 10);
        assert_int_equal(buf[0].max, 10);

        got = roaring64_iterator_read_ranges(it, buf, 1);
        assert_int_equal(got, 1);
        assert_int_equal(buf[0].min, 0xFFFE);
        assert_int_equal(buf[0].max, 0x10001);

        got = roaring64_iterator_read_ranges(it, buf, 1);
        assert_int_equal(got, 1);
        assert_int_equal(buf[0].min, high_base);
        assert_int_equal(buf[0].max, high_base + 2);

        got = roaring64_iterator_read_ranges(it, buf, 1);
        assert_int_equal(got, 0);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_read_prev_ranges) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    // Empty bitmap
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        roaring64_range_closed_t buf[1];
        assert_int_equal(roaring64_iterator_read_prev_ranges(it, buf, 1), 0);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    // Same data as forward test
    roaring64_bitmap_add(r, 0);
    roaring64_bitmap_add(r, 1);
    roaring64_bitmap_add(r, 2);
    roaring64_bitmap_add(r, 10);
    roaring64_bitmap_add(r, 0xFFFE);
    roaring64_bitmap_add(r, 0xFFFF);
    roaring64_bitmap_add(r, 0x10000);
    roaring64_bitmap_add(r, 0x10001);
    uint64_t high_base = UINT64_C(1) << 40;
    roaring64_bitmap_add(r, high_base);
    roaring64_bitmap_add(r, high_base + 1);
    roaring64_bitmap_add(r, high_base + 2);

    // Backward: read all at once
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        roaring64_range_closed_t buf[10];
        size_t got = roaring64_iterator_read_prev_ranges(it, buf, 10);
        assert_int_equal(got, 4);
        // Ranges in reverse order
        assert_int_equal(buf[0].min, high_base);
        assert_int_equal(buf[0].max, high_base + 2);
        assert_int_equal(buf[1].min, 0xFFFE);
        assert_int_equal(buf[1].max, 0x10001);
        assert_int_equal(buf[2].min, 10);
        assert_int_equal(buf[2].max, 10);
        assert_int_equal(buf[3].min, 0);
        assert_int_equal(buf[3].max, 2);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    // Backward: read one at a time
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        roaring64_range_closed_t buf[1];
        size_t got;

        got = roaring64_iterator_read_prev_ranges(it, buf, 1);
        assert_int_equal(got, 1);
        assert_int_equal(buf[0].min, high_base);
        assert_int_equal(buf[0].max, high_base + 2);

        got = roaring64_iterator_read_prev_ranges(it, buf, 1);
        assert_int_equal(got, 1);
        assert_int_equal(buf[0].min, 0xFFFE);
        assert_int_equal(buf[0].max, 0x10001);

        got = roaring64_iterator_read_prev_ranges(it, buf, 1);
        assert_int_equal(got, 1);
        assert_int_equal(buf[0].min, 10);
        assert_int_equal(buf[0].max, 10);

        got = roaring64_iterator_read_prev_ranges(it, buf, 1);
        assert_int_equal(got, 1);
        assert_int_equal(buf[0].min, 0);
        assert_int_equal(buf[0].max, 2);

        got = roaring64_iterator_read_prev_ranges(it, buf, 1);
        assert_int_equal(got, 0);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_read_ranges_mid_range) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    roaring64_bitmap_add_range_closed(r, 0, 10);
    roaring64_bitmap_add_range_closed(r, 20, 25);

    roaring64_range_closed_t buf[4];

    // Forward: start mid-range at 5, first range should be [5..10]
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        roaring64_iterator_move_equalorlarger(it, 5);
        assert_int_equal(roaring64_iterator_value(it), 5);

        size_t got = roaring64_iterator_read_ranges(it, buf, 4);
        assert_int_equal(got, 2);
        assert_int_equal(buf[0].min, 5);
        assert_int_equal(buf[0].max, 10);
        assert_int_equal(buf[1].min, 20);
        assert_int_equal(buf[1].max, 25);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    // Backward: start mid-range at 22, first range should be [20..22]
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        roaring64_iterator_move_equalorlarger(it, 22);
        assert_int_equal(roaring64_iterator_value(it), 22);

        size_t got = roaring64_iterator_read_prev_ranges(it, buf, 4);
        assert_int_equal(got, 2);
        assert_int_equal(buf[0].min, 20);
        assert_int_equal(buf[0].max, 22);
        assert_int_equal(buf[1].min, 0);
        assert_int_equal(buf[1].max, 10);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_read_ranges_uint64_max) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    // Values near UINT64_MAX
    roaring64_bitmap_add_range_closed(r, UINT64_MAX - 2, UINT64_MAX);
    // Also a low value to verify separation
    roaring64_bitmap_add(r, 42);

    // Forward: read all
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        roaring64_range_closed_t buf[4];
        size_t got = roaring64_iterator_read_ranges(it, buf, 4);
        assert_int_equal(got, 2);
        assert_int_equal(buf[0].min, 42);
        assert_int_equal(buf[0].max, 42);
        assert_int_equal(buf[1].min, UINT64_MAX - 2);
        assert_int_equal(buf[1].max, UINT64_MAX);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    // Backward: read all
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        roaring64_range_closed_t buf[4];
        size_t got = roaring64_iterator_read_prev_ranges(it, buf, 4);
        assert_int_equal(got, 2);
        assert_int_equal(buf[0].min, UINT64_MAX - 2);
        assert_int_equal(buf[0].max, UINT64_MAX);
        assert_int_equal(buf[1].min, 42);
        assert_int_equal(buf[1].max, 42);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_read_ranges_multi_leaf) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    // In roaring64, each leaf covers 2^16 consecutive values (the low 16 bits).
    // Add a single range spanning the tail of leaf N, all of leaf N+1, and the
    // head of leaf N+2 -- this must come back as one merged range.
    uint64_t leaf_size = UINT64_C(0x10000);
    uint64_t base = UINT64_C(0x000100000000);
    uint64_t range_start = base + leaf_size / 2;  // mid leaf N
    uint64_t range_end =
        base + 2 * leaf_size + leaf_size / 2 - 1;  // mid leaf N+2
    roaring64_bitmap_add_range_closed(r, range_start, range_end);

    // Also add a disjoint range to verify separation
    roaring64_bitmap_add(r, 5);
    roaring64_bitmap_add(r, 6);

    // Forward: two ranges total, the multi-leaf span is one range
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        roaring64_range_closed_t buf[4];
        size_t got = roaring64_iterator_read_ranges(it, buf, 4);
        assert_int_equal(got, 2);
        assert_int_equal(buf[0].min, 5);
        assert_int_equal(buf[0].max, 6);
        assert_int_equal(buf[1].min, range_start);
        assert_int_equal(buf[1].max, range_end);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    // Backward
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        roaring64_range_closed_t buf[4];
        size_t got = roaring64_iterator_read_prev_ranges(it, buf, 4);
        assert_int_equal(got, 2);
        assert_int_equal(buf[0].min, range_start);
        assert_int_equal(buf[0].max, range_end);
        assert_int_equal(buf[1].min, 5);
        assert_int_equal(buf[1].max, 6);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_iterator_read_ranges_interleaved) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();

    // Ranges: [10..12], [20..20], [30..32], [40..40]
    roaring64_bitmap_add_range_closed(r, 10, 12);
    roaring64_bitmap_add(r, 20);
    roaring64_bitmap_add_range_closed(r, 30, 32);
    roaring64_bitmap_add(r, 40);

    // read_ranges then advance then read_ranges
    {
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        roaring64_range_closed_t buf[4];
        size_t got = roaring64_iterator_read_ranges(it, buf, 1);
        assert_int_equal(got, 1);
        assert_int_equal(buf[0].min, 10);
        assert_int_equal(buf[0].max, 12);
        assert_true(roaring64_iterator_has_value(it));
        assert_int_equal(roaring64_iterator_value(it), 20);

        roaring64_iterator_advance(it);
        assert_true(roaring64_iterator_has_value(it));
        assert_int_equal(roaring64_iterator_value(it), 30);

        got = roaring64_iterator_read_ranges(it, buf, 4);
        assert_int_equal(got, 2);
        assert_int_equal(buf[0].min, 30);
        assert_int_equal(buf[0].max, 32);
        assert_int_equal(buf[1].min, 40);
        assert_int_equal(buf[1].max, 40);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    // read_prev_ranges then previous then read_prev_ranges
    {
        roaring64_iterator_t* it = roaring64_iterator_create_last(r);
        roaring64_range_closed_t buf[4];
        size_t got = roaring64_iterator_read_prev_ranges(it, buf, 1);
        assert_int_equal(got, 1);
        assert_int_equal(buf[0].min, 40);
        assert_int_equal(buf[0].max, 40);
        assert_true(roaring64_iterator_has_value(it));
        assert_int_equal(roaring64_iterator_value(it), 32);

        roaring64_iterator_previous(it);
        assert_true(roaring64_iterator_has_value(it));
        assert_int_equal(roaring64_iterator_value(it), 31);

        got = roaring64_iterator_read_prev_ranges(it, buf, 4);
        assert_int_equal(got, 3);
        assert_int_equal(buf[0].min, 30);
        assert_int_equal(buf[0].max, 31);
        assert_int_equal(buf[1].min, 20);
        assert_int_equal(buf[1].max, 20);
        assert_int_equal(buf[2].min, 10);
        assert_int_equal(buf[2].max, 12);
        assert_false(roaring64_iterator_has_value(it));
        roaring64_iterator_free(it);
    }

    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_stats) {
    // create a new empty bitmap
    roaring64_bitmap_t* r1 = roaring64_bitmap_create();
    assert_non_null(r1);
    // then we can add values
    for (uint32_t i = 100; i < 1000; i++) {
        roaring64_bitmap_add(r1, i);
    }
    for (uint32_t i = 1000; i < 100000; i += 10) {
        roaring64_bitmap_add(r1, i);
    }
    roaring64_bitmap_add(r1, 100000);

    roaring64_statistics_t stats;
    roaring64_bitmap_statistics(r1, &stats);
    assert_int_equal(stats.cardinality, roaring64_bitmap_get_cardinality(r1));
    assert_int_equal(stats.min_value, 100);
    assert_int_equal(stats.max_value, 100000);
    roaring64_bitmap_free(r1);
}

DEFINE_TEST(test_iterator_read_past_end_can_go_previous) {
    roaring64_bitmap_t* bitmap = roaring64_bitmap_create();
    assert_non_null(bitmap);

    roaring64_bitmap_add(bitmap, 10);
    assert_r64_valid(bitmap);

    roaring64_iterator_t* iter = roaring64_iterator_create(bitmap);
    assert_non_null(iter);

    uint64_t buffer[100];
    uint64_t actual_read1 = roaring64_iterator_read(
        iter, buffer, sizeof(buffer) / sizeof(buffer[0]));
    assert_int_equal(actual_read1, 1);  // Only one value should be present

    // Should now be one past the end, but should be able to move backwards
    assert_false(roaring64_iterator_has_value(iter));
    bool prev_result = roaring64_iterator_previous(iter);
    assert_true(prev_result);
    assert_true(roaring64_iterator_has_value(iter));
    assert_int_equal(roaring64_iterator_value(iter), 10);

    roaring64_iterator_free(iter);
    roaring64_bitmap_free(bitmap);
}

// Shrinks bitmaps that lost most of their containers, with inner nodes of
// every type, and checks that the content and the structure survive.
DEFINE_TEST(test_container_slot_churn) {
    // Containers come and go: removing the only value of a container frees
    // its slot, adding a value to a new container takes one. Check the slot
    // bookkeeping (internal_validate) and the contents against std::set.
    std::mt19937_64 gen(1234);
    for (uint64_t universe : {8, 64, 1000}) {
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        std::set<uint64_t> ref;
        for (int step = 0; step < 6000; ++step) {
            uint64_t v = (gen() % universe) << 16 | (gen() % 3);
            switch (gen() % 5) {
                case 0:
                case 1:
                    roaring64_bitmap_add(r, v);
                    ref.insert(v);
                    break;
                case 2:
                case 3:
                    roaring64_bitmap_remove(r, v);
                    ref.erase(v);
                    break;
                default:
                    if (step % 97 == 0) {
                        roaring64_bitmap_shrink_to_fit(r);
                    } else {
                        // Remove whole containers at once.
                        uint64_t lo = (gen() % universe) << 16;
                        uint64_t hi = lo + ((gen() % 4) << 16);
                        roaring64_bitmap_remove_range_closed(r, lo, hi);
                        ref.erase(ref.lower_bound(lo), ref.upper_bound(hi));
                    }
            }
            if (step % 50 == 0) {
                assert_r64_valid(r);
                assert_int_equal(roaring64_bitmap_get_cardinality(r),
                                 ref.size());
            }
        }
        assert_r64_valid(r);
        std::vector<uint64_t> got(ref.size());
        roaring64_bitmap_to_uint64_array(r, got.data());
        assert_true(std::equal(got.begin(), got.end(), ref.begin()));
        // A copy and a shrunken bitmap keep consistent slots too.
        roaring64_bitmap_t* c = roaring64_bitmap_copy(r);
        assert_r64_valid(c);
        roaring64_bitmap_shrink_to_fit(r);
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_equals(r, c));
        roaring64_bitmap_add(r, universe << 16);
        roaring64_bitmap_remove(r, *ref.begin());
        assert_r64_valid(r);
        roaring64_bitmap_free(c);
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_shrink_to_fit_many_containers) {
    // High key bytes spread so that the tree has Node4, Node16, Node48 and
    // Node256 inner nodes.
    const uint64_t highs[] = {0, 1, 3, 7, 20, 100, 1000};
    for (uint64_t step : {1, 2, 3, 10, 100, 1000000}) {
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        std::vector<uint64_t> kept;
        for (uint64_t high : highs) {
            uint64_t n = 4 * (high + 1) + 300;
            for (uint64_t i = 0; i < n; ++i) {
                roaring64_bitmap_add(r, (high << 40) | (i << 16) | (i & 7));
            }
        }
        uint64_t k = 0;
        for (uint64_t high : highs) {
            uint64_t n = 4 * (high + 1) + 300;
            for (uint64_t i = 0; i < n; ++i, ++k) {
                uint64_t v = (high << 40) | (i << 16) | (i & 7);
                if (k % step == 0) {
                    kept.push_back(v);
                } else {
                    roaring64_bitmap_remove(r, v);
                }
            }
        }
        assert_true(roaring64_bitmap_shrink_to_fit(r) > 0);
        assert_r64_valid(r);
        assert_int_equal(roaring64_bitmap_shrink_to_fit(r), 0);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), kept.size());
        std::vector<uint64_t> got(kept.size());
        roaring64_bitmap_to_uint64_array(r, got.data());
        assert_true(got == kept);
        // The shrunken bitmap must still accept changes.
        for (uint64_t v : kept) {
            roaring64_bitmap_add(r, v + 1);
        }
        roaring64_bitmap_remove(r, kept[0]);
        assert_r64_valid(r);
        assert_int_equal(roaring64_bitmap_get_cardinality(r),
                         2 * kept.size() - 1);
        roaring64_bitmap_free(r);
    }
    {
        // Every container removed.
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        for (uint64_t i = 0; i < 1000; ++i) {
            roaring64_bitmap_add(r, i << 16);
        }
        for (uint64_t i = 0; i < 1000; ++i) {
            roaring64_bitmap_remove(r, i << 16);
        }
        roaring64_bitmap_shrink_to_fit(r);
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_is_empty(r));
        roaring64_bitmap_add(r, 42);
        assert_r64_valid(r);
        assert_true(roaring64_bitmap_contains(r, 42));
        roaring64_bitmap_free(r);
    }
}

DEFINE_TEST(test_shrink_to_fit_emptied_holds_no_more_than_new) {
    test_track_memory();
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    size_t new_blocks = test_memory()->blocks;
    size_t new_bytes = test_memory()->bytes;
    for (uint64_t i = 0; i < 100; ++i) {
        roaring64_bitmap_add(r, i << 16);
    }
    for (uint64_t i = 0; i < 100; ++i) {
        roaring64_bitmap_remove(r, i << 16);
    }
    size_t held = test_memory()->bytes;

    size_t saved = roaring64_bitmap_shrink_to_fit(r);

    assert_int_equal(saved, held - test_memory()->bytes);
    assert_true(test_memory()->blocks <= new_blocks);
    assert_true(test_memory()->bytes <= new_bytes);
    roaring64_bitmap_add(r, 42);
    assert_true(roaring64_bitmap_contains(r, 42));
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_shrink_to_fit_failed_allocation_keeps_values) {
    // Every allocation of the shrink fails, then each one alone.
    for (size_t failing = 0;; ++failing) {
        test_track_memory();
        roaring64_bitmap_t* r = roaring64_bitmap_create();
        std::vector<uint64_t> kept;
        for (uint64_t i = 0; i < 100; ++i) {
            roaring64_bitmap_add(r, i << 16);
        }
        for (uint64_t i = 0; i < 100; ++i) {
            if (i % 3 == 0) {
                kept.push_back(i << 16);
            } else {
                roaring64_bitmap_remove(r, i << 16);
            }
        }
        size_t held = test_memory()->bytes;

        test_fail_allocations(failing == 0 ? 1 : failing,
                              failing == 0 ? SIZE_MAX : failing);
        size_t saved = roaring64_bitmap_shrink_to_fit(r);
        size_t allocations = test_memory()->allocations;
        test_fail_allocations(0, 0);
        if (failing > allocations) {   // each has failed alone
            assert_true(failing > 1);  // the shrink allocated
            roaring64_bitmap_free(r);
            break;
        }

        assert_int_equal(saved, held - test_memory()->bytes);
        assert_r64_valid(r);
        assert_int_equal(roaring64_bitmap_get_cardinality(r), kept.size());
        std::vector<uint64_t> got(kept.size());
        roaring64_bitmap_to_uint64_array(r, got.data());
        assert_true(got == kept);
        // New keys need new containers and tree nodes.
        std::vector<uint64_t> added;
        for (uint64_t i = 1; i < 100; i += 3) {
            added.push_back(i << 16);
        }
        added.push_back(UINT64_C(1) << 40);
        for (uint64_t v : added) {
            roaring64_bitmap_add(r, v);
        }
        assert_r64_valid(r);
        for (uint64_t v : added) {
            assert_true(roaring64_bitmap_contains(r, v));
        }
        assert_int_equal(roaring64_bitmap_get_cardinality(r),
                         kept.size() + added.size());

        // The next shrink fits it for the frozen format.
        roaring64_bitmap_shrink_to_fit(r);
        size_t frozen_size = roaring64_bitmap_frozen_size_in_bytes(r);
        assert_true(frozen_size > 0);
        char* frozen = (char*)roaring_aligned_malloc(64, frozen_size);
        assert_int_equal(roaring64_bitmap_frozen_serialize(r, frozen),
                         frozen_size);
        roaring64_bitmap_t* view =
            roaring64_bitmap_frozen_view(frozen, frozen_size);
        assert_non_null(view);
        assert_true(roaring64_bitmap_equals(view, r));
        roaring64_bitmap_free(view);
        roaring_aligned_free(frozen);
        roaring64_bitmap_free(r);
    }
}

// Constants for the boundary tests below.
const uint64_t K32 = UINT64_C(1) << 32;
const uint64_t H63 = UINT64_C(1) << 63;
const uint64_t M64 = UINT64_MAX;

std::vector<uint64_t> r64_to_vector(const roaring64_bitmap_t* r) {
    std::vector<uint64_t> v(roaring64_bitmap_get_cardinality(r));
    roaring64_bitmap_to_uint64_array(r, v.data());
    return v;
}

uint64_t r64_num_containers(const roaring64_bitmap_t* r) {
    roaring64_statistics_t stats;
    roaring64_bitmap_statistics(r, &stats);
    return stats.n_containers;
}

// An exclusive range end that falls exactly on a 2^32 boundary must not
// create a container in the next high-32 bucket.
DEFINE_TEST(test_add_remove_range_across_2_32) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    roaring64_bitmap_add_range(r, K32 - 2, K32);
    assert_r64_valid(r);
    assert_int_equal(roaring64_bitmap_get_cardinality(r), 2);
    assert_vector_equal(r64_to_vector(r), {K32 - 2, K32 - 1});
    assert_int_equal(r64_num_containers(r), 1);
    assert_false(roaring64_bitmap_contains(r, K32));
    roaring64_bitmap_free(r);

    r = roaring64_bitmap_create();
    roaring64_bitmap_add_range(r, K32 - 10, K32 + 10);
    assert_r64_valid(r);
    assert_int_equal(roaring64_bitmap_get_cardinality(r), 20);
    assert_int_equal(roaring64_bitmap_minimum(r), K32 - 10);
    assert_int_equal(roaring64_bitmap_maximum(r), K32 + 9);
    roaring64_bitmap_remove_range(r, K32 - 5, K32 + 5);
    assert_r64_valid(r);
    assert_int_equal(roaring64_bitmap_get_cardinality(r), 10);
    assert_true(roaring64_bitmap_contains(r, K32 - 6));
    assert_false(roaring64_bitmap_contains(r, K32 - 5));
    assert_false(roaring64_bitmap_contains(r, K32 + 4));
    assert_true(roaring64_bitmap_contains(r, K32 + 5));
    roaring64_bitmap_remove_range(r, K32 - 10, K32);
    assert_r64_valid(r);
    assert_int_equal(roaring64_bitmap_minimum(r), K32 + 5);
    roaring64_bitmap_free(r);
}

// Ranges crossing 2^63 must be treated as unsigned.
DEFINE_TEST(test_add_range_across_2_63) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    roaring64_bitmap_add_range(r, H63 - 2, H63 + 2);
    assert_r64_valid(r);
    assert_int_equal(roaring64_bitmap_get_cardinality(r), 4);
    assert_vector_equal(r64_to_vector(r), {H63 - 2, H63 - 1, H63, H63 + 1});
    assert_int_equal(roaring64_bitmap_rank(r, H63 - 1), 2);
    uint64_t element = 0;
    assert_true(roaring64_bitmap_select(r, 2, &element));
    assert_int_equal(element, H63);
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_flip_across_2_63) {
    roaring64_bitmap_t* r = roaring64_bitmap_from(0);
    roaring64_bitmap_t* flipped = roaring64_bitmap_flip(r, H63 - 1, H63 + 1);
    roaring64_bitmap_flip_inplace(r, H63 - 1, H63 + 1);
    for (roaring64_bitmap_t* b : {r, flipped}) {
        assert_r64_valid(b);
        assert_vector_equal(r64_to_vector(b), {0, H63 - 1, H63});
        uint64_t element = 0;
        assert_true(roaring64_bitmap_select(b, 1, &element));
        assert_int_equal(element, H63 - 1);
        assert_true(roaring64_bitmap_select(b, 2, &element));
        assert_int_equal(element, H63);
    }
    roaring64_bitmap_free(r);
    roaring64_bitmap_free(flipped);
}

// xor / flip that empties the first or the last container must keep
// minimum/maximum and the container count right.
DEFINE_TEST(test_flip_xor_empties_first_or_last_container) {
    for (uint64_t second : {UINT64_C(65536), K32, M64}) {
        roaring64_bitmap_t* r = roaring64_bitmap_from(0, second);
        roaring64_bitmap_t* zero = roaring64_bitmap_from(0);
        roaring64_bitmap_t* last = roaring64_bitmap_from(second);

        roaring64_bitmap_t* x = roaring64_bitmap_xor(r, zero);
        roaring64_bitmap_t* xi = roaring64_bitmap_copy(r);
        roaring64_bitmap_xor_inplace(xi, zero);
        for (roaring64_bitmap_t* b : {x, xi}) {
            assert_r64_valid(b);
            assert_int_equal(roaring64_bitmap_get_cardinality(b), 1);
            assert_int_equal(roaring64_bitmap_minimum(b), second);
            assert_int_equal(roaring64_bitmap_maximum(b), second);
            assert_int_equal(r64_num_containers(b), 1);
        }
        roaring64_bitmap_free(x);
        roaring64_bitmap_free(xi);

        x = roaring64_bitmap_xor(r, last);
        xi = roaring64_bitmap_copy(r);
        roaring64_bitmap_xor_inplace(xi, last);
        for (roaring64_bitmap_t* b : {x, xi}) {
            assert_r64_valid(b);
            assert_int_equal(roaring64_bitmap_get_cardinality(b), 1);
            assert_int_equal(roaring64_bitmap_minimum(b), 0);
            assert_int_equal(roaring64_bitmap_maximum(b), 0);
            assert_int_equal(r64_num_containers(b), 1);
        }
        roaring64_bitmap_free(x);
        roaring64_bitmap_free(xi);

        roaring64_bitmap_t* f = roaring64_bitmap_flip(r, 0, 1);
        roaring64_bitmap_flip_inplace(r, 0, 1);
        for (roaring64_bitmap_t* b : {r, f}) {
            assert_r64_valid(b);
            assert_int_equal(roaring64_bitmap_get_cardinality(b), 1);
            assert_int_equal(roaring64_bitmap_minimum(b), second);
            assert_int_equal(roaring64_bitmap_maximum(b), second);
            assert_int_equal(r64_num_containers(b), 1);
        }
        roaring64_bitmap_free(f);
        roaring64_bitmap_free(r);
        roaring64_bitmap_free(zero);
        roaring64_bitmap_free(last);
    }
}

// add/contains/remove/toArray at the boundaries of the 16/32/48/64-bit
// key spaces, inserted in a shuffled order.
DEFINE_TEST(test_boundary_values) {
    const std::vector<uint64_t> sorted = {0,
                                          65535,
                                          65536,
                                          K32 - 1,
                                          K32,
                                          (UINT64_C(1) << 48) - 1,
                                          UINT64_C(1) << 48,
                                          H63 - 1,
                                          H63,
                                          M64 - 1,
                                          M64};
    std::vector<uint64_t> shuffled = sorted;
    std::mt19937_64 gen(1234);
    std::shuffle(shuffled.begin(), shuffled.end(), gen);
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    for (uint64_t v : shuffled) {
        assert_true(roaring64_bitmap_add_checked(r, v));
    }
    assert_r64_valid(r);
    assert_int_equal(roaring64_bitmap_get_cardinality(r), sorted.size());
    for (uint64_t v : sorted) {
        assert_true(roaring64_bitmap_contains(r, v));
        if (v != M64 &&
            !std::binary_search(sorted.begin(), sorted.end(), v + 1)) {
            assert_false(roaring64_bitmap_contains(r, v + 1));
        }
        if (v != 0 &&
            !std::binary_search(sorted.begin(), sorted.end(), v - 1)) {
            assert_false(roaring64_bitmap_contains(r, v - 1));
        }
    }
    assert_vector_equal(r64_to_vector(r), sorted);
    assert_int_equal(roaring64_bitmap_minimum(r), 0);
    assert_int_equal(roaring64_bitmap_maximum(r), M64);

    uint64_t expected_card = sorted.size();
    for (uint64_t v : shuffled) {
        assert_true(roaring64_bitmap_remove_checked(r, v));
        expected_card--;
        assert_false(roaring64_bitmap_contains(r, v));
        assert_int_equal(roaring64_bitmap_get_cardinality(r), expected_card);
        assert_r64_valid(r);
    }
    assert_true(roaring64_bitmap_is_empty(r));
    roaring64_bitmap_free(r);
}

// rank/select/min/max with values at the extremes, including 2^63 and
// UINT64_MAX (unsigned ordering).
DEFINE_TEST(test_rank_select_extremes) {
    roaring64_bitmap_t* r = roaring64_bitmap_from(0, 1, H63 - 1, H63);
    const uint64_t expected[] = {0, 1, H63 - 1, H63};
    uint64_t element = 0;
    for (uint64_t i = 0; i < 4; ++i) {
        assert_true(roaring64_bitmap_select(r, i, &element));
        assert_int_equal(element, expected[i]);
        uint64_t index = 0;
        assert_true(roaring64_bitmap_get_index(r, expected[i], &index));
        assert_int_equal(index, i);
    }
    assert_false(roaring64_bitmap_select(r, 4, &element));
    assert_int_equal(roaring64_bitmap_rank(r, 0), 1);
    assert_int_equal(roaring64_bitmap_rank(r, 1), 2);
    assert_int_equal(roaring64_bitmap_rank(r, 2), 2);
    assert_int_equal(roaring64_bitmap_rank(r, H63 - 2), 2);
    assert_int_equal(roaring64_bitmap_rank(r, H63 - 1), 3);
    assert_int_equal(roaring64_bitmap_rank(r, H63), 4);
    assert_int_equal(roaring64_bitmap_rank(r, M64), 4);
    assert_int_equal(roaring64_bitmap_minimum(r), 0);
    assert_int_equal(roaring64_bitmap_maximum(r), H63);
    roaring64_bitmap_free(r);

    r = roaring64_bitmap_from(M64);
    assert_int_equal(roaring64_bitmap_rank(r, M64 - 1), 0);
    assert_int_equal(roaring64_bitmap_rank(r, M64), 1);
    assert_true(roaring64_bitmap_select(r, 0, &element));
    assert_int_equal(element, M64);
    assert_int_equal(roaring64_bitmap_minimum(r), M64);
    assert_int_equal(roaring64_bitmap_maximum(r), M64);
    roaring64_bitmap_free(r);

    r = roaring64_bitmap_from(1, M64);
    assert_true(roaring64_bitmap_select(r, 1, &element));
    assert_int_equal(element, M64);
    assert_int_equal(roaring64_bitmap_rank(r, M64), 2);
    roaring64_bitmap_free(r);
}

DEFINE_TEST(test_rank_select_empty_and_out_of_range) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    for (uint64_t p : {UINT64_C(0), UINT64_C(1), H63 - 1, H63, M64}) {
        assert_int_equal(roaring64_bitmap_rank(r, p), 0);
    }
    uint64_t element = 0;
    assert_false(roaring64_bitmap_select(r, 0, &element));
    roaring64_bitmap_add(r, 123);
    assert_true(roaring64_bitmap_select(r, 0, &element));
    assert_int_equal(element, 123);
    assert_false(roaring64_bitmap_select(r, 1, &element));
    assert_false(roaring64_bitmap_select(r, 2, &element));
    roaring64_bitmap_free(r);
}

// rank of a value whose high bucket is absent, between two buckets.
DEFINE_TEST(test_rank_in_missing_bucket) {
    roaring64_bitmap_t* r = roaring64_bitmap_from(123, H63 - 1);
    assert_int_equal(roaring64_bitmap_rank(r, (H63 - 1) / 2), 1);
    assert_int_equal(roaring64_bitmap_rank(r, H63 - 2), 1);
    assert_int_equal(roaring64_bitmap_rank(r, H63 - 1), 2);
    roaring64_bitmap_free(r);

    r = roaring64_bitmap_from(5, 3 * K32 + 7);
    assert_int_equal(roaring64_bitmap_rank(r, 2 * K32), 1);
    assert_int_equal(roaring64_bitmap_rank(r, 3 * K32 + 6), 1);
    assert_int_equal(roaring64_bitmap_rank(r, 3 * K32 + 7), 2);
    roaring64_bitmap_free(r);
}

// Remove the only value of a high bucket, then select and add again.
DEFINE_TEST(test_remove_last_value_of_bucket) {
    uint64_t element = 0;
    roaring64_bitmap_t* r = roaring64_bitmap_from(123, H63 - 1);
    roaring64_bitmap_remove(r, H63 - 1);
    assert_r64_valid(r);
    assert_int_equal(roaring64_bitmap_get_cardinality(r), 1);
    assert_true(roaring64_bitmap_select(r, 0, &element));
    assert_int_equal(element, 123);
    assert_false(roaring64_bitmap_select(r, 1, &element));
    roaring64_bitmap_add(r, H63 - 1);
    assert_true(roaring64_bitmap_select(r, 1, &element));
    assert_int_equal(element, H63 - 1);
    roaring64_bitmap_free(r);

    r = roaring64_bitmap_from(123, H63 - 1);
    roaring64_bitmap_remove(r, H63 - 1);
    roaring64_bitmap_add(r, (H63 - 1) / 2);
    assert_r64_valid(r);
    assert_true(roaring64_bitmap_select(r, 1, &element));
    assert_int_equal(element, (H63 - 1) / 2);
    roaring64_bitmap_free(r);

    r = roaring64_bitmap_from(123, (H63 - 1) / 2);
    roaring64_bitmap_remove(r, (H63 - 1) / 2);
    roaring64_bitmap_add(r, H63 - 1);
    assert_r64_valid(r);
    assert_int_equal(roaring64_bitmap_get_cardinality(r), 2);
    assert_true(roaring64_bitmap_select(r, 1, &element));
    assert_int_equal(element, H63 - 1);
    roaring64_bitmap_free(r);
}

// Operations of a bitmap with itself.
DEFINE_TEST(test_self_aliasing_ops) {
    roaring64_bitmap_t* b = roaring64_bitmap_from_range(1, 11, 1);
    roaring64_bitmap_run_optimize(b);
    roaring64_bitmap_add(b, K32 + 3);
    roaring64_bitmap_add(b, M64);
    roaring64_bitmap_t* orig = roaring64_bitmap_copy(b);
    const uint64_t card = roaring64_bitmap_get_cardinality(b);

    roaring64_bitmap_or_inplace(b, b);
    assert_r64_valid(b);
    assert_true(roaring64_bitmap_equals(b, orig));
    roaring64_bitmap_and_inplace(b, b);
    assert_r64_valid(b);
    assert_true(roaring64_bitmap_equals(b, orig));

    roaring64_bitmap_t* tmp = roaring64_bitmap_or(b, b);
    assert_true(roaring64_bitmap_equals(tmp, orig));
    roaring64_bitmap_free(tmp);
    tmp = roaring64_bitmap_and(b, b);
    assert_true(roaring64_bitmap_equals(tmp, orig));
    roaring64_bitmap_free(tmp);
    tmp = roaring64_bitmap_xor(b, b);
    assert_r64_valid(tmp);
    assert_true(roaring64_bitmap_is_empty(tmp));
    roaring64_bitmap_free(tmp);
    tmp = roaring64_bitmap_andnot(b, b);
    assert_r64_valid(tmp);
    assert_true(roaring64_bitmap_is_empty(tmp));
    roaring64_bitmap_free(tmp);

    assert_int_equal(roaring64_bitmap_and_cardinality(b, b), card);
    assert_int_equal(roaring64_bitmap_or_cardinality(b, b), card);
    assert_int_equal(roaring64_bitmap_xor_cardinality(b, b), 0);
    assert_int_equal(roaring64_bitmap_andnot_cardinality(b, b), 0);
    assert_true(roaring64_bitmap_intersect(b, b));
    assert_true(roaring64_bitmap_is_subset(b, b));
    assert_false(roaring64_bitmap_is_strict_subset(b, b));
    assert_true(roaring64_bitmap_equals(b, orig));

    roaring64_bitmap_andnot_inplace(b, b);
    assert_r64_valid(b);
    assert_true(roaring64_bitmap_is_empty(b));
    roaring64_bitmap_overwrite(b, orig);
    roaring64_bitmap_xor_inplace(b, b);
    assert_r64_valid(b);
    assert_true(roaring64_bitmap_is_empty(b));

    roaring64_bitmap_free(orig);
    roaring64_bitmap_free(b);
}

// Regression vectors ported from Java's TestRoaring64Bitmap (ART issues).
DEFINE_TEST(test_java_art_regressions) {
    {  // testIssue428
        const uint64_t input = UINT64_C(1353768194141061120);
        const uint64_t compare[] = {
            UINT64_C(5192650370358181888), UINT64_C(5193776270265024512),
            UINT64_C(5194532734264934400), UINT64_C(5194544828892839936),
            UINT64_C(5194545653526560768), UINT64_C(5194545688960040960),
            UINT64_C(5194545692181266432), UINT64_C(5194545705066168320),
            UINT64_C(5194545722246037504), UINT64_C(5194545928404467712),
            UINT64_C(5194550326450978816), UINT64_C(5194620695195156480),
            UINT64_C(5206161169240293376)};
        const size_t n = sizeof(compare) / sizeof(compare[0]);
        roaring64_bitmap_t* in = roaring64_bitmap_from(input);
        roaring64_bitmap_t* c = roaring64_bitmap_of_ptr(n, compare);
        roaring64_bitmap_and_inplace(c, in);
        assert_r64_valid(c);
        assert_int_equal(roaring64_bitmap_get_cardinality(c), 0);
        roaring64_bitmap_free(c);
        c = roaring64_bitmap_of_ptr(n, compare);
        roaring64_bitmap_or_inplace(c, in);
        assert_r64_valid(c);
        assert_int_equal(roaring64_bitmap_get_cardinality(c), 14);
        roaring64_bitmap_free(c);
        c = roaring64_bitmap_of_ptr(n, compare);
        roaring64_bitmap_andnot_inplace(c, in);
        assert_r64_valid(c);
        assert_int_equal(roaring64_bitmap_get_cardinality(c), 13);
        roaring64_bitmap_free(c);
        roaring64_bitmap_free(in);
    }
    {  // shouldNotThrowNPE / shouldNotThrowAIOOB / shouldNotThrowIAE
        const uint64_t input = UINT64_C(5183829215128059904);
        const std::vector<std::vector<uint64_t>> crossers = {
            {UINT64_C(4413527634823086080), UINT64_C(4418031234450456576),
             UINT64_C(4421408934170984448), UINT64_C(4421690409147695104),
             UINT64_C(4421479302915162112), UINT64_C(4421426526357028864),
             UINT64_C(4421413332217495552), UINT64_C(4421416630752378880),
             UINT64_C(4421416905630285824), UINT64_C(4421417111788716032),
             UINT64_C(4421417128968585216), UINT64_C(4421417133263552512),
             UINT64_C(4421417134337294336)},
            {UINT64_C(4413527634823086080), UINT64_C(4418031234450456576),
             UINT64_C(4421408934170984448), UINT64_C(4421127459194273792),
             UINT64_C(4420916352961740800), UINT64_C(4420863576403607552),
             UINT64_C(4420850382264074240), UINT64_C(4420847083729190912),
             UINT64_C(4420847358607097856), UINT64_C(4420847564765528064),
             UINT64_C(4420847616305135616), UINT64_C(4420847620600102912),
             UINT64_C(4420847623821328384)},
            {UINT64_C(4421416447812311717), UINT64_C(4420658333523655893),
             UINT64_C(4420658332008999025)}};
        roaring64_bitmap_t* ref = roaring64_bitmap_from(input);
        for (const auto& cr : crossers) {
            roaring64_bitmap_t* c =
                roaring64_bitmap_of_ptr(cr.size(), cr.data());
            assert_r64_valid(c);
            assert_int_equal(roaring64_bitmap_get_cardinality(c), cr.size());
            roaring64_bitmap_and_inplace(c, ref);
            assert_r64_valid(c);
            assert_int_equal(roaring64_bitmap_get_cardinality(c), 0);
            roaring64_bitmap_free(c);
        }
        roaring64_bitmap_free(ref);
    }
    {  // testIssue537
        const uint64_t v = 275846320;
        roaring64_bitmap_t* a = roaring64_bitmap_from(v);
        roaring64_bitmap_t* b = roaring64_bitmap_from(v);
        const uint64_t cvals[] = {
            275845652, 275845746, 275846148, 275847372, 275847380, 275847388,
            275847459, 275847528, 275847586, 275847588, 275847600, 275847607,
            275847610, 275847613, 275847631, 275847664, 275847672, 275847677,
            275847680, 275847742, 275847808, 275847811, 275847824, 275847830,
            275847856, 275847861, 275847863, 275847872, 275847896, 275847923,
            275847924, 275847975, 275847990, 275847995, 275848003, 275848080,
            275848081, 275848084, 275848095, 275848100, 275848120, 275848129,
            275848134, 275848163, 275848174, 275848206, 275848218, 275848231,
            275848272, 275848281, 275848308, 275848344, 275848376, 275848382,
            275848395, 275848400, 275848411, 275848426, 275848445, 275848449,
            275848451, 275848454, 275848469};
        roaring64_bitmap_t* c =
            roaring64_bitmap_of_ptr(sizeof(cvals) / sizeof(cvals[0]), cvals);
        roaring64_bitmap_and_inplace(c, b);
        assert_false(roaring64_bitmap_contains(c, v));
        roaring64_bitmap_and_inplace(c, a);
        assert_false(roaring64_bitmap_contains(c, v));
        assert_r64_valid(c);
        assert_true(roaring64_bitmap_is_empty(c));
        roaring64_bitmap_free(a);
        roaring64_bitmap_free(b);
        roaring64_bitmap_free(c);
    }
    {  // testIssue580
        const uint64_t vals[] = {
            UINT64_C(3242766498713841665), UINT64_C(3492544636360507394),
            UINT64_C(3418218112527884289), UINT64_C(3220956490660966402),
            UINT64_C(3495344165583036418), UINT64_C(3495023214002368514),
            UINT64_C(3485108231289675778)};
        roaring64_bitmap_t* r = roaring64_bitmap_of_ptr(7, vals);
        roaring64_iterator_t* it = roaring64_iterator_create(r);
        size_t count = 0;
        uint64_t prev = 0;
        while (roaring64_iterator_has_value(it)) {
            uint64_t v = roaring64_iterator_value(it);
            if (count > 0) {
                assert_true(v > prev);
            }
            prev = v;
            count++;
            roaring64_iterator_advance(it);
        }
        assert_int_equal(count, 7);
        roaring64_iterator_free(it);
        roaring64_bitmap_free(r);
    }
    {  // testIssue619
        const uint64_t cleaner_value = UINT64_C(140664568792144);
        const uint64_t address_value = UINT64_C(140662937752432);
        roaring64_bitmap_t* address_space = roaring64_bitmap_create();
        roaring64_bitmap_t* cleaner = roaring64_bitmap_from(cleaner_value);
        for (int iteration = 0;; iteration++) {
            roaring64_bitmap_add(address_space, address_value);
            roaring64_bitmap_add(address_space, cleaner_value);
            if (iteration == 33) break;
            roaring64_bitmap_andnot_inplace(address_space, cleaner);
            assert_r64_valid(address_space);
        }
        assert_int_equal(roaring64_bitmap_get_cardinality(address_space), 2);
        roaring64_bitmap_free(address_space);
        roaring64_bitmap_free(cleaner);
    }
    {  // testToArrayAfterAndOptHasEmptyContainer
        roaring64_bitmap_t* r0 = roaring64_bitmap_from(0);
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(1);
        roaring64_bitmap_t* a = roaring64_bitmap_and(r0, r1);
        roaring64_bitmap_and_inplace(r0, r1);
        for (roaring64_bitmap_t* b : {r0, a}) {
            assert_r64_valid(b);
            assert_true(roaring64_bitmap_is_empty(b));
            assert_int_equal(r64_num_containers(b), 0);
            assert_true(r64_to_vector(b).empty());
        }
        roaring64_bitmap_free(r0);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(a);
    }
    {  // testAndDisjoint
        const uint64_t left_data[] = {
            UINT64_C(1076595327100), UINT64_C(1074755534972),
            UINT64_C(5060192403580), UINT64_C(5060308664444)};
        const uint64_t right_data[] = {UINT64_C(3470563844)};
        roaring64_bitmap_t* left = roaring64_bitmap_of_ptr(4, left_data);
        roaring64_bitmap_t* right = roaring64_bitmap_of_ptr(1, right_data);
        roaring64_bitmap_t* a = roaring64_bitmap_and(left, right);
        roaring64_bitmap_t* swapped = roaring64_bitmap_and(right, left);
        roaring64_bitmap_t* right_copy = roaring64_bitmap_copy(right);
        roaring64_bitmap_and_inplace(left, right);
        roaring64_bitmap_t* left_again = roaring64_bitmap_of_ptr(4, left_data);
        roaring64_bitmap_and_inplace(right_copy, left_again);
        uint64_t element = 0;
        for (roaring64_bitmap_t* b : {a, swapped, left, right_copy}) {
            assert_r64_valid(b);
            assert_int_equal(roaring64_bitmap_get_cardinality(b), 0);
            assert_false(roaring64_bitmap_select(b, 0, &element));
        }
        roaring64_bitmap_free(a);
        roaring64_bitmap_free(swapped);
        roaring64_bitmap_free(left);
        roaring64_bitmap_free(right);
        roaring64_bitmap_free(right_copy);
        roaring64_bitmap_free(left_again);
    }
}

// Cardinality variants and intersect with disjoint high keys, several
// buckets, and an empty operand.
DEFINE_TEST(test_op_cardinalities_disjoint_and_empty) {
    {
        roaring64_bitmap_t* r1 = roaring64_bitmap_from(1, 2 * K32 + 5);
        roaring64_bitmap_t* r2 =
            roaring64_bitmap_from(7 * K32 + 1, 9 * K32 + 5);
        assert_int_equal(roaring64_bitmap_and_cardinality(r1, r2), 0);
        assert_false(roaring64_bitmap_intersect(r1, r2));
        assert_int_equal(roaring64_bitmap_or_cardinality(r1, r2), 4);
        assert_int_equal(roaring64_bitmap_xor_cardinality(r1, r2), 4);
        assert_int_equal(roaring64_bitmap_andnot_cardinality(r1, r2), 2);
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        roaring64_bitmap_t* r1 = roaring64_bitmap_from_range(0, 100, 1);
        roaring64_bitmap_add_range(r1, 2 * K32, 2 * K32 + 100);
        roaring64_bitmap_t* r2 = roaring64_bitmap_from_range(50, 150, 1);
        roaring64_bitmap_add_range(r2, 8 * K32 + 50, 8 * K32 + 150);
        roaring64_bitmap_add(r1, 9 * K32 + 1);
        roaring64_bitmap_t* o = roaring64_bitmap_or(r1, r2);
        roaring64_bitmap_t* x = roaring64_bitmap_xor(r1, r2);
        roaring64_bitmap_t* d12 = roaring64_bitmap_andnot(r1, r2);
        roaring64_bitmap_t* d21 = roaring64_bitmap_andnot(r2, r1);
        roaring64_bitmap_t* a = roaring64_bitmap_and(r1, r2);
        assert_int_equal(roaring64_bitmap_get_cardinality(o), 351);
        assert_int_equal(roaring64_bitmap_or_cardinality(r1, r2),
                         roaring64_bitmap_get_cardinality(o));
        assert_int_equal(roaring64_bitmap_xor_cardinality(r1, r2),
                         roaring64_bitmap_get_cardinality(x));
        assert_int_equal(roaring64_bitmap_and_cardinality(r1, r2),
                         roaring64_bitmap_get_cardinality(a));
        assert_int_equal(roaring64_bitmap_get_cardinality(a), 50);
        assert_int_equal(roaring64_bitmap_andnot_cardinality(r1, r2),
                         roaring64_bitmap_get_cardinality(d12));
        assert_int_equal(roaring64_bitmap_andnot_cardinality(r2, r1),
                         roaring64_bitmap_get_cardinality(d21));
        assert_int_equal(roaring64_bitmap_get_cardinality(d12), 151);
        assert_int_equal(roaring64_bitmap_get_cardinality(d21), 150);
        assert_true(roaring64_bitmap_intersect(r1, r2));
        for (roaring64_bitmap_t* b : {o, x, d12, d21, a}) {
            assert_r64_valid(b);
            roaring64_bitmap_free(b);
        }
        roaring64_bitmap_free(r1);
        roaring64_bitmap_free(r2);
    }
    {
        roaring64_bitmap_t* r = roaring64_bitmap_from(1, K32 + 2, M64);
        roaring64_bitmap_t* e = roaring64_bitmap_create();
        const uint64_t card = 3;
        assert_int_equal(roaring64_bitmap_and_cardinality(r, e), 0);
        assert_int_equal(roaring64_bitmap_and_cardinality(e, r), 0);
        assert_int_equal(roaring64_bitmap_or_cardinality(r, e), card);
        assert_int_equal(roaring64_bitmap_or_cardinality(e, r), card);
        assert_int_equal(roaring64_bitmap_xor_cardinality(r, e), card);
        assert_int_equal(roaring64_bitmap_xor_cardinality(e, r), card);
        assert_int_equal(roaring64_bitmap_andnot_cardinality(r, e), card);
        assert_int_equal(roaring64_bitmap_andnot_cardinality(e, r), 0);
        assert_false(roaring64_bitmap_intersect(r, e));
        assert_false(roaring64_bitmap_intersect(e, r));
        assert_false(roaring64_bitmap_intersect(e, e));
        assert_true(roaring64_bitmap_is_subset(e, r));
        assert_false(roaring64_bitmap_is_subset(r, e));
        roaring64_bitmap_free(r);
        roaring64_bitmap_free(e);
    }
}

// move_equalorlarger across 2^63 (unsigned ordering).
DEFINE_TEST(test_iterator_move_across_2_63) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    roaring64_bitmap_add_range(r, H63 - 1, H63 + 3);
    roaring64_iterator_t* it = roaring64_iterator_create(r);
    assert_true(roaring64_iterator_move_equalorlarger(it, H63 - 1));
    assert_int_equal(roaring64_iterator_value(it), H63 - 1);
    assert_true(roaring64_iterator_move_equalorlarger(it, H63 + 1));
    assert_int_equal(roaring64_iterator_value(it), H63 + 1);
    assert_true(roaring64_iterator_move_equalorlarger(it, 0));
    assert_int_equal(roaring64_iterator_value(it), H63 - 1);
    assert_false(roaring64_iterator_move_equalorlarger(it, H63 + 3));
    roaring64_iterator_free(it);
    roaring64_bitmap_free(r);
}

// move_equalorlarger to UINT64_MAX, present or absent.
DEFINE_TEST(test_iterator_move_to_uint64_max) {
    roaring64_bitmap_t* r = roaring64_bitmap_from(5, M64 - 1, M64);
    roaring64_iterator_t* it = roaring64_iterator_create(r);
    assert_true(roaring64_iterator_move_equalorlarger(it, M64));
    assert_true(roaring64_iterator_has_value(it));
    assert_int_equal(roaring64_iterator_value(it), M64);
    assert_false(roaring64_iterator_advance(it));
    assert_false(roaring64_iterator_has_value(it));
    assert_true(roaring64_iterator_previous(it));
    assert_int_equal(roaring64_iterator_value(it), M64);
    assert_true(roaring64_iterator_move_equalorlarger(it, M64));
    assert_true(roaring64_iterator_previous(it));
    assert_int_equal(roaring64_iterator_value(it), M64 - 1);
    roaring64_iterator_free(it);
    roaring64_bitmap_free(r);

    r = roaring64_bitmap_from(5, M64 - 1);
    it = roaring64_iterator_create(r);
    assert_false(roaring64_iterator_move_equalorlarger(it, M64));
    assert_false(roaring64_iterator_has_value(it));
    assert_false(roaring64_iterator_move_equalorlarger(it, M64));
    assert_true(roaring64_iterator_previous(it));
    assert_int_equal(roaring64_iterator_value(it), M64 - 1);
    roaring64_iterator_free(it);
    roaring64_bitmap_free(r);
}

bool r64_collect(uint64_t value, void* param) {
    ((std::vector<uint64_t>*)param)->push_back(value);
    return true;
}

// Forward, reverse, to_array and iterate all use unsigned order across 2^63.
DEFINE_TEST(test_iteration_order_unsigned) {
    roaring64_bitmap_t* r = roaring64_bitmap_from(H63, 0, M64, 1, H63 - 1);
    const std::vector<uint64_t> expected = {0, 1, H63 - 1, H63, M64};
    assert_vector_equal(r64_to_vector(r), expected);

    std::vector<uint64_t> forward;
    roaring64_iterator_t* it = roaring64_iterator_create(r);
    while (roaring64_iterator_has_value(it)) {
        forward.push_back(roaring64_iterator_value(it));
        roaring64_iterator_advance(it);
    }
    roaring64_iterator_free(it);
    assert_vector_equal(forward, expected);

    std::vector<uint64_t> backward;
    it = roaring64_iterator_create_last(r);
    while (roaring64_iterator_has_value(it)) {
        backward.push_back(roaring64_iterator_value(it));
        roaring64_iterator_previous(it);
    }
    roaring64_iterator_free(it);
    assert_vector_reversed(backward, expected);

    std::vector<uint64_t> iterated;
    assert_true(roaring64_bitmap_iterate(r, r64_collect, &iterated));
    assert_vector_equal(iterated, expected);
    roaring64_bitmap_free(r);
}

// Adding isolated values to a run container must not fragment it into more
// runs than a bitset is worth: it converts on its own, so the bitmap stays
// compact. run_optimize then returns false and preserves equality.
DEFINE_TEST(test_run_optimize_recovers_space) {
    roaring64_bitmap_t* r = roaring64_bitmap_create();
    roaring64_bitmap_add_range(r, 0, 100);
    assert_true(roaring64_bitmap_run_optimize(r));
    for (uint64_t v = 200; v < 65536; v += 2) {
        roaring64_bitmap_add(r, v);
    }
    roaring64_bitmap_t* expected = roaring64_bitmap_copy(r);
    const size_t size_before = roaring64_bitmap_portable_size_in_bytes(r);
    assert_false(roaring64_bitmap_run_optimize(r));
    assert_r64_valid(r);
    const size_t size_after = roaring64_bitmap_portable_size_in_bytes(r);
    assert_true(size_before < 9000);  // a bitset container, not 32K+ runs
    assert_true(size_after <= size_before);
    assert_true(roaring64_bitmap_equals(r, expected));
    assert_true(roaring64_bitmap_equals(expected, r));
    roaring64_bitmap_free(expected);
    roaring64_bitmap_free(r);
}

}  // namespace

int main() {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_container_slot_churn),
        cmocka_unit_test(test_shrink_to_fit_many_containers),
        cmocka_unit_test_teardown(
            test_shrink_to_fit_emptied_holds_no_more_than_new,
            test_reset_memory_hook_teardown),
        cmocka_unit_test_teardown(
            test_shrink_to_fit_failed_allocation_keeps_values,
            test_reset_memory_hook_teardown),
        cmocka_unit_test(test_remove_many_issue_742),
        cmocka_unit_test(test_remove_many_issue_742B),
        cmocka_unit_test(fuzz_deserializer),
        cmocka_unit_test(test_copy),
        cmocka_unit_test(test_overwrite),
        cmocka_unit_test(test_free_slots_with_holes),
        cmocka_unit_test(test_copy_after_removals),
        cmocka_unit_test(test_copy_fragmented),
        cmocka_unit_test(test_validate_frozen_shared_slot),
        cmocka_unit_test(test_from_range),
        cmocka_unit_test(test_move_from_roaring32),
        cmocka_unit_test(test_move_from_roaring32_copy_on_write),
        cmocka_unit_test(test_of_ptr),
        cmocka_unit_test(test_of),
        cmocka_unit_test(test_add),
        cmocka_unit_test(test_add_checked),
        cmocka_unit_test(test_add_bulk),
        cmocka_unit_test(test_add_many),
        cmocka_unit_test(test_add_range_closed),
        cmocka_unit_test(test_contains_range),
        cmocka_unit_test(test_contains_range_closed),
        cmocka_unit_test(test_contains_bulk),
        cmocka_unit_test(test_select),
        cmocka_unit_test(test_rank),
        cmocka_unit_test(test_get_index),
        cmocka_unit_test(test_remove),
        cmocka_unit_test(test_remove_checked),
        cmocka_unit_test(test_remove_bulk),
        cmocka_unit_test(test_remove_last_value_in_container),
        cmocka_unit_test(test_remove_many),
        cmocka_unit_test(test_remove_range_closed),
        cmocka_unit_test(test_get_cardinality),
        cmocka_unit_test(test_range_cardinality),
        cmocka_unit_test(test_is_empty),
        cmocka_unit_test(test_minimum),
        cmocka_unit_test(test_maximum),
        cmocka_unit_test(test_remove_run_compression),
        cmocka_unit_test(test_run_optimize),
        cmocka_unit_test(test_equals),
        cmocka_unit_test(test_is_subset),
        cmocka_unit_test(test_is_strict_subset),
        cmocka_unit_test(test_and),
        cmocka_unit_test(test_and_cardinality),
        cmocka_unit_test(test_and_inplace),
        cmocka_unit_test(test_intersect),
        cmocka_unit_test(test_intersect_with_range),
        cmocka_unit_test(test_or),
        cmocka_unit_test(test_or_cardinality),
        cmocka_unit_test(test_or_inplace),
        cmocka_unit_test(test_xor),
        cmocka_unit_test(test_xor_cardinality),
        cmocka_unit_test(test_xor_inplace),
        cmocka_unit_test(test_andnot),
        cmocka_unit_test(test_andnot_cardinality),
        cmocka_unit_test(test_andnot_inplace),
        cmocka_unit_test(test_flip),
        cmocka_unit_test(test_flip_inplace),
        cmocka_unit_test(test_add_offset),
        cmocka_unit_test(test_portable_serialize),
        cmocka_unit_test(test_portable_deserialize_frozen_unaligned),
        cmocka_unit_test(test_portable_deserialize_frozen_unaligned_iterator),
        cmocka_unit_test(test_frozen_serialize),
        cmocka_unit_test(test_iterate),
        cmocka_unit_test(test_to_uint64_array),
        cmocka_unit_test(test_iterator_create),
        cmocka_unit_test(test_iterator_create_last),
        cmocka_unit_test(test_iterator_reinit),
        cmocka_unit_test(test_iterator_reinit_last),
        cmocka_unit_test(test_iterator_copy),
        cmocka_unit_test(test_iterator_advance),
        cmocka_unit_test(test_iterator_fast_path),
        cmocka_unit_test(test_iterator_previous),
        cmocka_unit_test(test_iterator_move_equalorlarger),
        cmocka_unit_test(test_iterator_read),
        cmocka_unit_test(test_iterator_read_backward),
        cmocka_unit_test(test_iterator_read_ranges),
        cmocka_unit_test(test_iterator_read_prev_ranges),
        cmocka_unit_test(test_iterator_read_ranges_mid_range),
        cmocka_unit_test(test_iterator_read_ranges_uint64_max),
        cmocka_unit_test(test_iterator_read_ranges_multi_leaf),
        cmocka_unit_test(test_iterator_read_ranges_interleaved),
        cmocka_unit_test(test_stats),
        cmocka_unit_test(test_iterator_read_past_end_can_go_previous),
        cmocka_unit_test(test_add_remove_range_across_2_32),
        cmocka_unit_test(test_add_range_across_2_63),
        cmocka_unit_test(test_flip_across_2_63),
        cmocka_unit_test(test_flip_xor_empties_first_or_last_container),
        cmocka_unit_test(test_boundary_values),
        cmocka_unit_test(test_rank_select_extremes),
        cmocka_unit_test(test_rank_select_empty_and_out_of_range),
        cmocka_unit_test(test_rank_in_missing_bucket),
        cmocka_unit_test(test_remove_last_value_of_bucket),
        cmocka_unit_test(test_self_aliasing_ops),
        cmocka_unit_test(test_java_art_regressions),
        cmocka_unit_test(test_op_cardinalities_disjoint_and_empty),
        cmocka_unit_test(test_iterator_move_across_2_63),
        cmocka_unit_test(test_iterator_move_to_uint64_max),
        cmocka_unit_test(test_iteration_order_unsigned),
        cmocka_unit_test(test_run_optimize_recovers_space),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
