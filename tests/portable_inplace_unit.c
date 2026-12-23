/*
 * Tests of the in-place operations between a bitmap and a serialized bitmap:
 * roaring_bitmap_portable_*_inplace.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <roaring/roaring.h>

#include "test.h"

typedef struct {
    const char *name;
    size_t (*portable)(roaring_bitmap_t *, const char *, size_t);
    void (*inplace)(roaring_bitmap_t *, const roaring_bitmap_t *);
} operation_t;

static const operation_t operations[] = {
    {"or", roaring_bitmap_portable_or_inplace, roaring_bitmap_or_inplace},
    {"and", roaring_bitmap_portable_and_inplace, roaring_bitmap_and_inplace},
    {"andnot", roaring_bitmap_portable_andnot_inplace,
     roaring_bitmap_andnot_inplace},
    {"xor", roaring_bitmap_portable_xor_inplace, roaring_bitmap_xor_inplace},
};
#define NUM_OPERATIONS (sizeof(operations) / sizeof(operations[0]))

static uint64_t rng_state = 1234567;

static uint32_t rng(uint32_t bound) {
    rng_state += UINT64_C(0x9E3779B97F4A7C15);
    uint64_t z = rng_state;
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return (uint32_t)((z ^ (z >> 31)) % bound);
}

// Apply all the operations to x and to the bytes, which may be invalid, and
// compare with the operations on the deserialized bitmap. Returns whether the
// bytes are valid.
static bool check(const roaring_bitmap_t *x, const char *bytes, size_t size) {
    roaring_bitmap_t *y = roaring_bitmap_portable_deserialize_safe(bytes, size);
    if (y != NULL && !roaring_bitmap_internal_validate(y, NULL)) {
        roaring_bitmap_free(y);
        y = NULL;
    }
    const size_t expected_read =
        y == NULL ? 0 : roaring_bitmap_portable_deserialize_size(bytes, size);

    for (size_t i = 0; i < NUM_OPERATIONS; i++) {
        for (int cow = 0; cow < 2; cow++) {
            // With all alignments, and without any slack after the content, so
            // that sanitizers can detect reads that are out of bounds.
            const size_t misalignment = rng(32);
            char *allocated = (char *)malloc(misalignment + size + 1);
            char *buf = (char *)realloc(allocated, misalignment + size);
            if (buf == NULL) buf = allocated;
            if (size > 0) memcpy(buf + misalignment, bytes, size);

            roaring_bitmap_t *original = roaring_bitmap_copy(x);
            roaring_bitmap_set_copy_on_write(original, cow != 0);
            roaring_bitmap_t *actual = roaring_bitmap_copy(original);
            roaring_bitmap_t *expected = roaring_bitmap_copy(x);
            if (y != NULL) operations[i].inplace(expected, y);

            const size_t read =
                operations[i].portable(actual, buf + misalignment, size);
            assert_int_equal(read, expected_read);
            if (size > 0) {
                assert_memory_equal(buf + misalignment, bytes, size);
                memset(buf, 0xAB, misalignment + size);
            }
            free(buf);  // the result must not refer to it

            const char *reason = NULL;
            if (!roaring_bitmap_internal_validate(actual, &reason)) {
                fail_msg("%s: invalid result: %s", operations[i].name, reason);
            }
            if (!roaring_bitmap_equals(actual, expected)) {
                fail_msg("%s: wrong result", operations[i].name);
            }
            assert_true(roaring_bitmap_get_copy_on_write(actual) == (cow != 0));

            // The result must be usable, and independent from the original.
            roaring_bitmap_add_range(actual, 100, 200000);
            roaring_bitmap_remove_range(actual, 0, 150000);
            assert_true(roaring_bitmap_internal_validate(actual, NULL));
            assert_true(roaring_bitmap_equals(original, x));
            roaring_bitmap_free(original);
            roaring_bitmap_free(actual);
            roaring_bitmap_free(expected);
        }
    }
    roaring_bitmap_free(y);
    return expected_read != 0;
}

static char *serialize(const roaring_bitmap_t *r, size_t *size) {
    *size = roaring_bitmap_portable_size_in_bytes(r);
    char *bytes = (char *)malloc(*size);
    assert_non_null(bytes);
    assert_int_equal(roaring_bitmap_portable_serialize(r, bytes), *size);
    return bytes;
}

static void check_bitmaps(const roaring_bitmap_t *x,
                          const roaring_bitmap_t *y) {
    size_t size;
    char *bytes = serialize(y, &size);
    assert_true(check(x, bytes, size));
    free(bytes);
}

// Add a container of the given kind, with values of all kinds of densities.
#define NUM_KINDS 15
static void add_container(roaring_bitmap_t *r, uint32_t key, int kind) {
    const uint32_t base = key << 16;
    switch (kind) {
        case 0:  // arrays
            roaring_bitmap_add(r, base + rng(65536));
            break;
        case 1:
            for (int i = 0; i < 50; i++) {
                roaring_bitmap_add(r, base + rng(65536));
            }
            break;
        case 2:
            for (int i = 0; i < 3000; i++) {
                roaring_bitmap_add(r, base + rng(65536));
            }
            break;
        case 3:  // as large as possible
            for (uint32_t i = 0; i < 4096; i++) {
                roaring_bitmap_add(r, base + 16 * i + 15);
            }
            break;
        case 4:  // bitsets
            for (uint32_t i = 0; i < 4097; i++) {
                roaring_bitmap_add(r, base + 15 * i);
            }
            break;
        case 5:
            for (int i = 0; i < 30000; i++) {
                roaring_bitmap_add(r, base + rng(65536));
            }
            break;
        case 6:
            for (uint32_t i = 0; i < 32768; i++) {
                roaring_bitmap_add(r, base + 2 * i);
            }
            break;
        case 7:
            for (uint32_t i = 0; i < 32768; i++) {
                roaring_bitmap_add(r, base + 2 * i + 1);
            }
            break;
        case 8:  // runs
            roaring_bitmap_add_range(r, base, base + 65536);
            break;
        case 9:
            roaring_bitmap_add_range(r, base + 1, base + 65535);
            break;
        case 10:
            roaring_bitmap_add_range(r, base + 65000, (uint64_t)base + 65536);
            break;
        case 11:
            for (int i = 0; i < 20; i++) {
                const uint32_t start = rng(65000);
                roaring_bitmap_add_range(r, base + start,
                                         base + start + 1 + rng(500));
            }
            break;
        case 12:
            for (uint32_t i = 0; i < 1600; i++) {
                roaring_bitmap_add_range(r, base + 40 * i,
                                         base + 40 * i + 1 + rng(38));
            }
            break;
        case 13:  // few values
            roaring_bitmap_add_range(r, base + 20, base + 40);
            roaring_bitmap_add_range(r, base + 50, base + 55);
            break;
        default:  // short runs
            for (uint32_t i = 0; i < 100; i++) {
                roaring_bitmap_add_range(r, base + 600 * i,
                                         base + 600 * i + 10);
            }
            break;
    }
}

DEFINE_TEST(test_container_pairs) {
    for (int k1 = 0; k1 < NUM_KINDS; k1++) {
        for (int k2 = 0; k2 < NUM_KINDS; k2++) {
            for (int optimize = 0; optimize < 4; optimize++) {
                roaring_bitmap_t *x = roaring_bitmap_create();
                roaring_bitmap_t *y = roaring_bitmap_create();
                add_container(x, 1, k1);
                add_container(y, 1, k2);
                if (optimize & 1) roaring_bitmap_run_optimize(x);
                if (optimize & 2) roaring_bitmap_run_optimize(y);
                check_bitmaps(x, y);
                roaring_bitmap_free(x);
                roaring_bitmap_free(y);
            }
        }
        // the same content
        roaring_bitmap_t *x = roaring_bitmap_create();
        add_container(x, 65535, k1);
        check_bitmaps(x, x);
        roaring_bitmap_run_optimize(x);
        check_bitmaps(x, x);
        roaring_bitmap_free(x);
    }
}

static roaring_bitmap_t *random_bitmap(uint32_t max_containers) {
    roaring_bitmap_t *r = roaring_bitmap_create();
    const uint32_t n = rng(max_containers + 1);
    const uint32_t universe = rng(2) ? n + 1 : 65536;
    for (uint32_t i = 0; i < n; i++) {
        // mostly small containers when there are many of them
        const int kind = max_containers > 20 ? 0 : (int)rng(NUM_KINDS);
        add_container(r, rng(universe), kind);
    }
    if (rng(2)) roaring_bitmap_run_optimize(r);
    return r;
}

DEFINE_TEST(test_random_bitmaps) {
    for (int i = 0; i < 300; i++) {
        roaring_bitmap_t *x = random_bitmap(i % 3 == 0 ? 500 : 10);
        roaring_bitmap_t *y = random_bitmap(i % 5 == 0 ? 500 : 10);
        check_bitmaps(x, y);
        roaring_bitmap_free(x);
        roaring_bitmap_free(y);
    }
}

DEFINE_TEST(test_trailing_bytes) {
    roaring_bitmap_t *x = roaring_bitmap_from_range(0, 100000, 3);
    roaring_bitmap_t *y = roaring_bitmap_from_range(50000, 200000, 7);
    size_t size;
    char *bytes = serialize(y, &size);
    char *longer = (char *)malloc(size + 10);
    memcpy(longer, bytes, size);
    memset(longer + size, 0xFF, 10);
    assert_true(check(x, longer, size + 10));
    free(longer);
    free(bytes);
    roaring_bitmap_free(x);
    roaring_bitmap_free(y);
}

DEFINE_TEST(test_truncated) {
    roaring_bitmap_t *x = roaring_bitmap_from_range(0, 300000, 3);
    for (int optimize = 0; optimize < 2; optimize++) {
        roaring_bitmap_t *y = roaring_bitmap_create();
        add_container(y, 0, 1);
        add_container(y, 1, 5);
        add_container(y, 2, 11);
        add_container(y, 3, 14);
        add_container(y, 4, 0);
        if (optimize) roaring_bitmap_run_optimize(y);
        size_t size;
        char *bytes = serialize(y, &size);
        for (size_t n = 0; n < size; n += (n < 300 ? 1 : 97)) {
            assert_false(check(x, bytes, n));
        }
        assert_false(check(x, bytes, size - 1));
        free(bytes);
        roaring_bitmap_free(y);
    }
    roaring_bitmap_free(x);
}

DEFINE_TEST(test_corrupted) {
    int accepted = 0, rejected = 0;
    for (int i = 0; i < 1500; i++) {
        roaring_bitmap_t *x = random_bitmap(4);
        roaring_bitmap_t *y = random_bitmap(4);
        size_t size;
        char *bytes = serialize(y, &size);
        const int changes = 1 + (int)rng(3);
        for (int j = 0; j < changes; j++) {
            // most often in the headers
            const size_t range = rng(3) && size > 64 ? 64 : size;
            bytes[rng((uint32_t)range)] ^= (char)(1 << rng(8));
        }
        if (check(x, bytes, size)) {
            accepted++;
        } else {
            rejected++;
        }
        free(bytes);
        roaring_bitmap_free(x);
        roaring_bitmap_free(y);
    }
    // e.g., the offsets are ignored
    assert_true(accepted > 0);
    assert_true(rejected > 0);
}

DEFINE_TEST(test_invalid_content) {
    roaring_bitmap_t *x = roaring_bitmap_from_range(0, 300000, 3);
    // one container, with runs: cookie, flags, key, cardinality - 1, number of
    // runs, runs
#define RUNS(n, ...) \
    { 0x3B, 0x30, 0, 0, 1, 0, 0, 0xFF, 0xFF, n, 0, __VA_ARGS__ }
    const unsigned char no_run[] = {0x3B, 0x30, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    const unsigned char valid[] = RUNS(2, 1, 0, 1, 0, 9, 0, 1, 0);
    const unsigned char adjacent[] = RUNS(2, 1, 0, 1, 0, 3, 0, 1, 0);
    const unsigned char overlap[] = RUNS(2, 1, 0, 9, 0, 3, 0, 1, 0);
    const unsigned char unsorted[] = RUNS(2, 9, 0, 1, 0, 1, 0, 1, 0);
    const unsigned char overflow[] = RUNS(1, 1, 0, 0xFF, 0xFF);
    const unsigned char full[] = RUNS(1, 0, 0, 0xFF, 0xFF);
#undef RUNS
#define CHECK(a) check(x, (const char *)(a), sizeof(a))
    assert_true(CHECK(valid));
    assert_true(CHECK(full));
    assert_false(CHECK(no_run));
    assert_false(CHECK(adjacent));
    assert_false(CHECK(overlap));
    assert_false(CHECK(unsorted));
    assert_false(CHECK(overflow));

    // two containers, with arrays of one or two values: cookie, size, keys and
    // cardinalities, offsets, values
#define ARRAYS(key1, key2, a, b)                                              \
    {                                                                         \
        0x3A, 0x30, 0, 0, 2, 0, 0, 0, key1, 0, 1, 0, key2, 0, 0, 0, 24, 0, 0, \
            0, 28, 0, 0, 0, a, 0, b, 0, 7, 0                                  \
    }
    const unsigned char arrays[] = ARRAYS(1, 2, 5, 6);
    const unsigned char same_key[] = ARRAYS(1, 1, 5, 6);
    const unsigned char unsorted_keys[] = ARRAYS(2, 1, 5, 6);
    const unsigned char duplicate[] = ARRAYS(1, 2, 5, 5);
    const unsigned char unsorted_values[] = ARRAYS(1, 2, 6, 5);
#undef ARRAYS
    assert_true(CHECK(arrays));
    assert_false(CHECK(same_key));
    assert_false(CHECK(unsorted_keys));
    assert_false(CHECK(duplicate));
    assert_false(CHECK(unsorted_values));

    const unsigned char empty[] = {0x3A, 0x30, 0, 0, 0, 0, 0, 0};
    const unsigned char huge[] = {0x3A, 0x30, 0, 0, 1, 0, 1, 0};
    const unsigned char negative[] = {0x3A, 0x30, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};
    const unsigned char bad_cookie[] = {0x3A, 0x30, 1, 0, 0, 0, 0, 0};
    assert_true(CHECK(empty));
    assert_false(CHECK(huge));
    assert_false(CHECK(negative));
    assert_false(CHECK(bad_cookie));
#undef CHECK
    roaring_bitmap_free(x);

    // a bitset with a wrong cardinality
    roaring_bitmap_t *y = roaring_bitmap_from_range(0, 65536, 2);
    size_t size;
    char *bytes = serialize(y, &size);
    assert_true(check(y, bytes, size));
    bytes[size - 1] ^= 1;
    assert_false(check(y, bytes, size));
    free(bytes);
    roaring_bitmap_free(y);
}

int main(void) {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_container_pairs),
        cmocka_unit_test(test_random_bitmaps),
        cmocka_unit_test(test_trailing_bytes),
        cmocka_unit_test(test_truncated),
        cmocka_unit_test(test_corrupted),
        cmocka_unit_test(test_invalid_content),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
