/*
 * Tests of the in-place operations between a 64-bit bitmap and a serialized
 * bitmap: roaring64_bitmap_portable_*_inplace.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <roaring/roaring.h>
#include <roaring/roaring64.h>

#include "test.h"

typedef struct {
    const char *name;
    size_t (*portable)(roaring64_bitmap_t *, const char *, size_t);
    void (*inplace)(roaring64_bitmap_t *, const roaring64_bitmap_t *);
} operation_t;

static const operation_t operations[] = {
    {"or", roaring64_bitmap_portable_or_inplace, roaring64_bitmap_or_inplace},
    {"and", roaring64_bitmap_portable_and_inplace,
     roaring64_bitmap_and_inplace},
    {"andnot", roaring64_bitmap_portable_andnot_inplace,
     roaring64_bitmap_andnot_inplace},
    {"xor", roaring64_bitmap_portable_xor_inplace,
     roaring64_bitmap_xor_inplace},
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
static bool check(const roaring64_bitmap_t *x, const char *bytes, size_t size) {
    roaring64_bitmap_t *y =
        roaring64_bitmap_portable_deserialize_safe(bytes, size);
    if (y != NULL && !roaring64_bitmap_internal_validate(y, NULL)) {
        roaring64_bitmap_free(y);
        y = NULL;
    }
    const size_t expected_read =
        y == NULL ? 0 : roaring64_bitmap_portable_deserialize_size(bytes, size);

    for (size_t i = 0; i < NUM_OPERATIONS; i++) {
        // With all alignments, and without any slack after the content, so
        // that sanitizers can detect reads that are out of bounds.
        const size_t misalignment = rng(32);
        char *buf = (char *)malloc(misalignment + size);
        if (size > 0) memcpy(buf + misalignment, bytes, size);

        roaring64_bitmap_t *actual = roaring64_bitmap_copy(x);
        roaring64_bitmap_t *expected = roaring64_bitmap_copy(x);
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
        if (!roaring64_bitmap_internal_validate(actual, &reason)) {
            fail_msg("%s: invalid result: %s", operations[i].name, reason);
        }
        if (!roaring64_bitmap_equals(actual, expected)) {
            fail_msg("%s: wrong result", operations[i].name);
        }

        // The result must be usable.
        roaring64_bitmap_add_range(actual, 100, 200000);
        roaring64_bitmap_remove_range(actual, 0, 150000);
        roaring64_bitmap_add_range(expected, 100, 200000);
        roaring64_bitmap_remove_range(expected, 0, 150000);
        assert_true(roaring64_bitmap_internal_validate(actual, NULL));
        assert_true(roaring64_bitmap_equals(actual, expected));
        roaring64_bitmap_free(actual);
        roaring64_bitmap_free(expected);
    }
    roaring64_bitmap_free(y);
    return expected_read != 0;
}

static char *serialize(const roaring64_bitmap_t *r, size_t *size) {
    *size = roaring64_bitmap_portable_size_in_bytes(r);
    char *bytes = (char *)malloc(*size);
    assert_non_null(bytes);
    assert_int_equal(roaring64_bitmap_portable_serialize(r, bytes), *size);
    return bytes;
}

static void check_bitmaps(const roaring64_bitmap_t *x,
                          const roaring64_bitmap_t *y) {
    size_t size;
    char *bytes = serialize(y, &size);
    assert_true(check(x, bytes, size));
    free(bytes);
}

// Add a container of the given kind, with values of all kinds of densities.
#define NUM_KINDS 15
static void add_container(roaring64_bitmap_t *r, uint64_t key, int kind) {
    const uint64_t base = key << 16;
    switch (kind) {
        case 0:  // arrays
            roaring64_bitmap_add(r, base + rng(65536));
            break;
        case 1:
            for (int i = 0; i < 50; i++) {
                roaring64_bitmap_add(r, base + rng(65536));
            }
            break;
        case 2:
            for (int i = 0; i < 3000; i++) {
                roaring64_bitmap_add(r, base + rng(65536));
            }
            break;
        case 3:  // as large as possible
            for (uint32_t i = 0; i < 4096; i++) {
                roaring64_bitmap_add(r, base + 16 * i + 15);
            }
            break;
        case 4:  // bitsets
            for (uint32_t i = 0; i < 4097; i++) {
                roaring64_bitmap_add(r, base + 15 * i);
            }
            break;
        case 5:
            for (int i = 0; i < 30000; i++) {
                roaring64_bitmap_add(r, base + rng(65536));
            }
            break;
        case 6:
            for (uint32_t i = 0; i < 32768; i++) {
                roaring64_bitmap_add(r, base + 2 * i);
            }
            break;
        case 7:
            for (uint32_t i = 0; i < 32768; i++) {
                roaring64_bitmap_add(r, base + 2 * i + 1);
            }
            break;
        case 8:  // runs
            roaring64_bitmap_add_range(r, base, base + 65536);
            break;
        case 9:
            roaring64_bitmap_add_range(r, base + 1, base + 65535);
            break;
        case 10:
            roaring64_bitmap_add_range(r, base + 65000, base + 65536);
            break;
        case 11:
            for (int i = 0; i < 20; i++) {
                const uint32_t start = rng(65000);
                roaring64_bitmap_add_range(r, base + start,
                                           base + start + 1 + rng(500));
            }
            break;
        case 12:
            for (uint32_t i = 0; i < 1600; i++) {
                roaring64_bitmap_add_range(r, base + 40 * i,
                                           base + 40 * i + 1 + rng(38));
            }
            break;
        case 13:  // few values
            roaring64_bitmap_add_range(r, base + 20, base + 40);
            roaring64_bitmap_add_range(r, base + 50, base + 55);
            break;
        default:  // short runs
            for (uint32_t i = 0; i < 100; i++) {
                roaring64_bitmap_add_range(r, base + 600 * i,
                                           base + 600 * i + 10);
            }
            break;
    }
}

DEFINE_TEST(test_container_pairs) {
    for (int k1 = 0; k1 < NUM_KINDS; k1++) {
        for (int k2 = 0; k2 < NUM_KINDS; k2++) {
            for (int optimize = 0; optimize < 4; optimize++) {
                roaring64_bitmap_t *x = roaring64_bitmap_create();
                roaring64_bitmap_t *y = roaring64_bitmap_create();
                add_container(x, UINT64_C(0x500000001), k1);
                add_container(y, UINT64_C(0x500000001), k2);
                if (optimize & 1) roaring64_bitmap_run_optimize(x);
                if (optimize & 2) roaring64_bitmap_run_optimize(y);
                check_bitmaps(x, y);
                roaring64_bitmap_free(x);
                roaring64_bitmap_free(y);
            }
        }
        // the same content
        roaring64_bitmap_t *x = roaring64_bitmap_create();
        add_container(x, UINT64_C(0xFFFFFFFFFFFF), k1);
        check_bitmaps(x, x);
        roaring64_bitmap_run_optimize(x);
        check_bitmaps(x, x);
        roaring64_bitmap_free(x);
    }
}

// A high 48-bit key: the universes make common keys likely, and spread the
// containers over few or many buckets (high 32 bits).
static uint64_t random_key(int universe, uint32_t n) {
    switch (universe) {
        case 0:
            return rng(n + 1);
        case 1:
            return ((uint64_t)rng(n + 1) << 16) | rng(3);
        case 2:
            return ((uint64_t)(0xFFFFFFFF - rng(4)) << 16) | (65535 - rng(4));
        default:
            return ((uint64_t)rng(UINT32_MAX) << 16) | rng(65536);
    }
}

static roaring64_bitmap_t *random_bitmap(uint32_t max_containers) {
    roaring64_bitmap_t *r = roaring64_bitmap_create();
    const uint32_t n = rng(max_containers + 1);
    const int universe = (int)rng(4);
    for (uint32_t i = 0; i < n; i++) {
        // mostly small containers when there are many of them
        const int kind = max_containers > 20 ? 0 : (int)rng(NUM_KINDS);
        add_container(r, random_key(universe, n), kind);
    }
    if (rng(2)) roaring64_bitmap_run_optimize(r);
    return r;
}

DEFINE_TEST(test_random_bitmaps) {
    for (int i = 0; i < 300; i++) {
        roaring64_bitmap_t *x = random_bitmap(i % 3 == 0 ? 500 : 10);
        roaring64_bitmap_t *y = random_bitmap(i % 5 == 0 ? 500 : 10);
        check_bitmaps(x, y);
        roaring64_bitmap_free(x);
        roaring64_bitmap_free(y);
    }
}

DEFINE_TEST(test_trailing_bytes) {
    roaring64_bitmap_t *x = roaring64_bitmap_from_range(0, 100000, 3);
    roaring64_bitmap_t *y = roaring64_bitmap_from_range(50000, 200000, 7);
    size_t size;
    char *bytes = serialize(y, &size);
    char *longer = (char *)malloc(size + 10);
    memcpy(longer, bytes, size);
    memset(longer + size, 0xFF, 10);
    assert_true(check(x, longer, size + 10));
    free(longer);
    free(bytes);
    roaring64_bitmap_free(x);
    roaring64_bitmap_free(y);
}

DEFINE_TEST(test_truncated) {
    roaring64_bitmap_t *x = roaring64_bitmap_from_range(0, 300000, 3);
    for (int optimize = 0; optimize < 2; optimize++) {
        roaring64_bitmap_t *y = roaring64_bitmap_create();
        add_container(y, 0, 1);
        add_container(y, 1, 5);
        add_container(y, 1 << 16, 11);
        add_container(y, 1 << 17, 14);
        add_container(y, (1 << 17) + 1, 0);
        if (optimize) roaring64_bitmap_run_optimize(y);
        size_t size;
        char *bytes = serialize(y, &size);
        for (size_t n = 0; n < size; n += (n < 300 ? 1 : 97)) {
            assert_false(check(x, bytes, n));
        }
        assert_false(check(x, bytes, size - 1));
        free(bytes);
        roaring64_bitmap_free(y);
    }
    roaring64_bitmap_free(x);
}

DEFINE_TEST(test_corrupted) {
    int accepted = 0, rejected = 0;
    for (int i = 0; i < 1500; i++) {
        roaring64_bitmap_t *x = random_bitmap(4);
        roaring64_bitmap_t *y = random_bitmap(4);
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
        roaring64_bitmap_free(x);
        roaring64_bitmap_free(y);
    }
    // e.g., the offsets are ignored
    assert_true(accepted > 0);
    assert_true(rejected > 0);
}

// Append a 32-bit value, little endian.
static void append32(char *bytes, size_t *size, uint32_t value) {
    for (int i = 0; i < 4; i++) bytes[(*size)++] = (char)(value >> (8 * i));
}

// Append a bucket with two array containers, of two values and one value. The
// offsets are wrong, but they are ignored.
static void append_bucket(char *bytes, size_t *size, uint32_t high32,
                          uint16_t key1, uint16_t key2, uint16_t value1,
                          uint16_t value2) {
    append32(bytes, size, high32);
    append32(bytes, size, 12346);  // cookie
    append32(bytes, size, 2);      // number of containers
    append32(bytes, size, key1 | (UINT32_C(1) << 16));
    append32(bytes, size, key2);
    append32(bytes, size, 0xFFFFFFFF);  // offsets
    append32(bytes, size, 1);
    append32(bytes, size, value1 | ((uint32_t)value2 << 16));
    bytes[(*size)++] = 7;  // the value of the second container
    bytes[(*size)++] = 0;
}

static void append_empty_bucket(char *bytes, size_t *size, uint32_t high32) {
    append32(bytes, size, high32);
    append32(bytes, size, 12346);
    append32(bytes, size, 0);
}

DEFINE_TEST(test_buckets) {
    roaring64_bitmap_t *some = roaring64_bitmap_from_range(0, 300000, 3);
    roaring64_bitmap_add(some, (UINT64_C(5) << 32) + 65536 + 7);
    roaring64_bitmap_t *none = roaring64_bitmap_create();
    for (int i = 0; i < 2; i++) {
        const roaring64_bitmap_t *x = i ? some : none;
        char bytes[256];
        size_t size = 0;
#define START(n) \
    (size = 0, append32(bytes, &size, n), append32(bytes, &size, 0))
        START(0);
        assert_true(check(x, bytes, size));

        // empty buckets
        START(1);
        append_empty_bucket(bytes, &size, 5);
        assert_true(check(x, bytes, size));
        START(3);
        append_empty_bucket(bytes, &size, 0);
        append_bucket(bytes, &size, 5, 1, 2, 5, 6);
        append_empty_bucket(bytes, &size, 0xFFFFFFFF);
        assert_true(check(x, bytes, size));

        START(2);
        append_bucket(bytes, &size, 0, 1, 2, 5, 6);
        append_bucket(bytes, &size, 5, 1, 2, 5, 6);
        assert_true(check(x, bytes, size));
        // fewer buckets than announced
        bytes[0] = 3;
        assert_false(check(x, bytes, size));
        // more buckets than supported
        bytes[0] = 2;
        bytes[4] = 1;
        assert_false(check(x, bytes, size));

        // buckets out of order
        START(2);
        append_bucket(bytes, &size, 5, 1, 2, 5, 6);
        append_bucket(bytes, &size, 0, 1, 2, 5, 6);
        assert_false(check(x, bytes, size));
        START(2);
        append_bucket(bytes, &size, 5, 1, 2, 5, 6);
        append_bucket(bytes, &size, 5, 3, 4, 5, 6);
        assert_false(check(x, bytes, size));

        // in the last bucket: containers or values out of order
        const uint16_t wrong[4][4] = {
            {1, 1, 5, 6}, {2, 1, 5, 6}, {1, 2, 5, 5}, {1, 2, 6, 5}};
        for (int j = 0; j < 4; j++) {
            START(2);
            append_bucket(bytes, &size, 0, 1, 2, 5, 6);
            append_bucket(bytes, &size, 5, wrong[j][0], wrong[j][1],
                          wrong[j][2], wrong[j][3]);
            assert_false(check(x, bytes, size));
        }
#undef START
        assert_false(check(x, NULL, 0));
    }
    roaring64_bitmap_free(some);
    roaring64_bitmap_free(none);
}

DEFINE_TEST(test_invalid_containers) {
    roaring64_bitmap_t *x = roaring64_bitmap_from_range(0, 300000, 3);
    // one bucket, one container, with runs: number of buckets, high 32 bits,
    // cookie, flags, key, cardinality - 1, number of runs, runs
#define RUNS(n, ...)                                                         \
    {                                                                        \
        1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x3B, 0x30, 0, 0, 1, 0, 0, 0xFF, \
            0xFF, n, 0, __VA_ARGS__                                          \
    }
    const unsigned char valid[] = RUNS(2, 1, 0, 1, 0, 9, 0, 1, 0);
    const unsigned char adjacent[] = RUNS(2, 1, 0, 1, 0, 3, 0, 1, 0);
    const unsigned char overlap[] = RUNS(2, 1, 0, 9, 0, 3, 0, 1, 0);
    const unsigned char unsorted[] = RUNS(2, 9, 0, 1, 0, 1, 0, 1, 0);
    const unsigned char overflow[] = RUNS(1, 1, 0, 0xFF, 0xFF);
    const unsigned char full[] = RUNS(1, 0, 0, 0xFF, 0xFF);
    const unsigned char no_run[] = RUNS(0, 0);
#undef RUNS
#define CHECK(a) check(x, (const char *)(a), sizeof(a))
    assert_true(CHECK(valid));
    assert_true(CHECK(full));
    assert_false(CHECK(no_run));
    assert_false(CHECK(adjacent));
    assert_false(CHECK(overlap));
    assert_false(CHECK(unsorted));
    assert_false(CHECK(overflow));
#undef CHECK
    roaring64_bitmap_free(x);

    // a bitset with a wrong cardinality
    roaring64_bitmap_t *y = roaring64_bitmap_from_range(0, 65536, 2);
    size_t size;
    char *bytes = serialize(y, &size);
    assert_true(check(y, bytes, size));
    bytes[size - 1] ^= 1;
    assert_false(check(y, bytes, size));
    free(bytes);
    roaring64_bitmap_free(y);
}

int main(void) {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_container_pairs),
        cmocka_unit_test(test_random_bitmaps),
        cmocka_unit_test(test_trailing_bytes),
        cmocka_unit_test(test_truncated),
        cmocka_unit_test(test_corrupted),
        cmocka_unit_test(test_buckets),
        cmocka_unit_test(test_invalid_containers),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
