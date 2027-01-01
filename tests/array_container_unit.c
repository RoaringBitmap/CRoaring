/*
 * array_container_unit.c
 *
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <roaring/containers/array.h>
#include <roaring/containers/bitset.h>
#include <roaring/containers/containers.h>
#include <roaring/containers/convert.h>
#include <roaring/containers/mixed_equal.h>
#include <roaring/misc/configreport.h>

#ifdef __cplusplus  // stronger type checking errors if C built in C++ mode
using namespace roaring::internal;
#endif

#include "test.h"
#include "test_memory_hook.h"

DEFINE_TEST(printf_test) {
    array_container_t* B = array_container_create();
    assert_non_null(B);

    array_container_add(B, 1U);
    array_container_add(B, 2U);
    array_container_add(B, 3U);
    array_container_add(B, 10U);
    array_container_add(B, 10000U);

    array_container_printf(B);
    printf("\n");

    array_container_free(B);
}

DEFINE_TEST(add_contains_test) {
    array_container_t* B = array_container_create();
    assert_non_null(B);

    int expected_card = 0;

    for (size_t x = 0; x < 1 << 16; x += 3) {
        assert_true(array_container_add(B, x));
        assert_true(array_container_contains(B, x));
        assert_int_equal(B->cardinality, ++expected_card);
        assert_false(B->cardinality > B->capacity);
    }

    for (size_t x = 0; x < 1 << 16; x++) {
        assert_int_equal(array_container_contains(B, x), (x / 3 * 3 == x));
    }

    assert_int_equal(array_container_cardinality(B), (1 << 16) / 3 + 1);

    for (size_t x = 0; x < 1 << 16; x += 3) {
        assert_true(array_container_contains(B, x));
        assert_true(array_container_remove(B, x));
        assert_int_equal(B->cardinality, --expected_card);
        assert_false(array_container_contains(B, x));
    }

    assert_int_equal(array_container_cardinality(B), 0);

    for (int x = 65535; x >= 0; x -= 3) {
        assert_true(array_container_add(B, x));
        assert_true(array_container_contains(B, x));
        assert_int_equal(B->cardinality, ++expected_card);
        assert_false(B->cardinality > B->capacity);
    }

    assert_int_equal(array_container_cardinality(B), expected_card);

    for (size_t x = 0; x < 1 << 16; x++) {
        assert_int_equal(array_container_contains(B, x), (x / 3 * 3 == x));
    }

    for (size_t x = 0; x < 1 << 16; x += 3) {
        assert_true(array_container_contains(B, x));
        assert_true(array_container_remove(B, x));
        assert_int_equal(B->cardinality, --expected_card);
        assert_false(array_container_contains(B, x));
    }

    array_container_free(B);
}

DEFINE_TEST(and_or_test) {
    DESCRIBE_TEST;

    array_container_t* B1 = array_container_create();
    array_container_t* B2 = array_container_create();
    array_container_t* BI = array_container_create();
    array_container_t* BO = array_container_create();
    array_container_t* TMP = array_container_create();

    assert_non_null(B1);
    assert_non_null(B2);
    assert_non_null(BI);
    assert_non_null(BO);
    assert_non_null(TMP);

    for (size_t x = 0; x < (1 << 16); x += 17) {
        array_container_add(B1, x);
        array_container_add(BI, x);
    }

    // important: 62 is not divisible by 3
    for (size_t x = 0; x < (1 << 16); x += 62) {
        array_container_add(B2, x);
        array_container_add(BI, x);
    }

    for (size_t x = 0; x < (1 << 16); x += 62 * 17) {
        array_container_add(BO, x);
    }

    const int card_inter = array_container_cardinality(BO);
    const int card_union = array_container_cardinality(BI);

    array_container_intersection(B1, B2, TMP);
    assert_int_equal(card_inter, array_container_cardinality(TMP));
    assert_true(array_container_equals(BO, TMP));

    array_container_union(B1, B2, TMP);
    assert_int_equal(card_union, array_container_cardinality(TMP));
    assert_true(array_container_equals(BI, TMP));

    array_container_free(B1);
    array_container_free(B2);
    array_container_free(BI);
    array_container_free(BO);
    array_container_free(TMP);
}

// One 8-value array matches across two blocks of the other. The second
// AVX2 store starts at index 7 and writes eight lanes. An output sized to
// the smaller cardinality must not write past that allocation.
DEFINE_TEST(intersection_exact_capacity_test) {
    const uint16_t small_vals[] = {0, 1, 2, 3, 4, 5, 6, 100};
    const uint16_t large_vals[] = {0, 1, 2,  3,  4,  5,  6,  7,
                                   8, 9, 10, 11, 12, 13, 14, 100};
    array_container_t* small = array_container_create_given_capacity(8);
    array_container_t* large = array_container_create_given_capacity(16);
    assert_non_null(small);
    assert_non_null(large);
    for (size_t i = 0; i < 8; i++) {
        array_container_add(small, small_vals[i]);
    }
    for (size_t i = 0; i < 16; i++) {
        array_container_add(large, large_vals[i]);
    }

    for (int order = 0; order < 2; order++) {
        array_container_t* left = order == 0 ? small : large;
        array_container_t* right = order == 0 ? large : small;
        for (int32_t cap = 8; cap <= 14; cap++) {
            array_container_t* out = array_container_create_given_capacity(cap);
            assert_non_null(out);
            array_container_intersection(left, right, out);
            assert_int_equal(out->cardinality, 8);
            for (int i = 0; i < 8; i++) {
                assert_int_equal(out->array[i], small_vals[i]);
            }
            array_container_free(out);
        }
    }

    array_container_free(small);
    array_container_free(large);
}

DEFINE_TEST(to_uint32_array_test) {
    for (size_t offset = 1; offset < 128; offset *= 2) {
        array_container_t* B = array_container_create();
        assert_non_null(B);

        for (size_t k = 0; k < (1 << 16); k += offset) {
            assert_true(array_container_add(B, k));
        }

        int card = array_container_cardinality(B);
        uint32_t* out = (uint32_t*)malloc(sizeof(uint32_t) * card);
        assert_non_null(out);
        int nc = array_container_to_uint32_array(out, B, 0);

        assert_int_equal(card, nc);

        for (int k = 1; k < nc; ++k) {
            assert_int_equal(out[k], offset + out[k - 1]);
        }

        free(out);
        array_container_free(B);
    }
}

// Without AVX2, cardinalities up to 80 at each misalignment reach every path:
// the plain loop, the 4-to-7 cover, blocks of 16 and both 8-value tails.
DEFINE_TEST(to_uint32_array_small_test) {
    static unsigned char buffer[64 + 4 * 80 + 3 + 64];
    for (int32_t card = 0; card <= 80; ++card) {
        array_container_t* B = array_container_create();
        assert_non_null(B);
        for (int32_t k = 0; k < card; ++k) {
            array_container_add(B, (uint16_t)(k * 7 + 3));
        }
        array_container_shrink_to_fit(B);  // so ASan sees a read past the end
        for (int variant = 0; variant < 8; ++variant) {
            const uint32_t base = variant < 4 ? 0x12340000 : 0xFFFF0000;
            unsigned char* out = buffer + 64 + variant % 4;
            memset(buffer, 0xAB, sizeof(buffer));
            assert_int_equal(array_container_to_uint32_array(out, B, base),
                             card);
            for (int32_t k = 0; k < card; ++k) {
                uint32_t value;
                memcpy(&value, out + 4 * k, sizeof(value));
                assert_int_equal(value, base + (uint32_t)(k * 7 + 3));
            }
            for (unsigned char* b = buffer; b < out; ++b) {
                assert_int_equal(*b, 0xAB);  // nothing before the start
            }
            for (int b = 0; b < 64; ++b) {
                assert_int_equal(out[4 * card + b], 0xAB);  // nor past the end
            }
        }
        array_container_free(B);
    }
}

DEFINE_TEST(select_test) {
    array_container_t* B = array_container_create();
    assert_non_null(B);
    uint16_t base = 27;
    for (uint16_t value = base; value < base + 200; value += 5) {
        array_container_add(B, value);
    }
    uint32_t i = 0;
    uint32_t element = 0;
    uint32_t start_rank;
    for (uint16_t value = base; value < base + 200; value += 5) {
        start_rank = 12;
        assert_true(array_container_select(B, &start_rank, i + 12, &element));
        assert_int_equal(element, value);
        i++;
    }
    start_rank = 12;
    assert_false(array_container_select(B, &start_rank, i + 12, &element));
    assert_int_equal(start_rank, i + 12);
    array_container_free(B);
}

// array_container_number_of_runs_up_to must be exact up to the limit, and a
// lower bound above it.
static void check_number_of_runs_up_to(const array_container_t* a,
                                       int32_t expected) {
    const int32_t limits[] = {0, 1, 7, 100, 1000, 2000, INT32_MAX};
    for (size_t l = 0; l < sizeof(limits) / sizeof(limits[0]); l++) {
        int32_t got = array_container_number_of_runs_up_to(a, limits[l]);
        if (expected <= limits[l]) {
            assert_int_equal(got, expected);
        } else {
            assert_true(got > limits[l]);
            assert_true(got <= expected);
        }
    }
    int32_t half = a->cardinality / 2;
    int32_t got = array_container_number_of_runs_up_to(a, half);
    assert_true(expected <= half ? got == expected
                                 : (got > half && got <= expected));
}

// Compares array_container_number_of_runs with a direct count, including
// runs that end at 65535.
DEFINE_TEST(number_of_runs_test) {
    array_container_t* a = array_container_create();
    assert_non_null(a);
    assert_int_equal(array_container_number_of_runs(a), 0);
    uint64_t rng = 42;
    for (int trial = 0; trial < 200; ++trial) {
        a->cardinality = 0;
        int32_t expected = 0;
        int prev = -2;
        // Mostly consecutive values for even trials, sparse for odd ones.
        uint32_t v = (uint32_t)(trial * 97) % 1000;
        while (v < (1 << 16) && a->cardinality < 4000) {
            if ((int)v != prev + 1) expected++;
            array_container_add(a, (uint16_t)v);
            prev = (int)v;
            rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
            uint32_t gap = (trial % 2 == 0) ? ((rng >> 60) < 12 ? 1 : 3)
                                            : 1 + (uint32_t)(rng >> 57);
            v += gap;
        }
        if (trial % 3 == 0 && prev != 65535) {
            if (prev != 65534) expected++;
            array_container_add(a, 65535);
        }
        assert_int_equal(array_container_number_of_runs(a), expected);
        check_number_of_runs_up_to(a, expected);
    }
    // Short arrays, and the tails left over by vectors of 8, 16 or 32 values:
    // single values, then runs of 2, then a mix.
    for (int32_t card = 1; card <= 100; ++card) {
        for (int pattern = 0; pattern < 3; ++pattern) {
            a->cardinality = 0;
            int32_t expected = 0;
            int prev = -2;
            uint32_t v = 65535 - 3 * (uint32_t)card;
            for (int32_t k = 0; k < card; ++k) {
                if ((int)v != prev + 1) expected++;
                array_container_add(a, (uint16_t)v);
                prev = (int)v;
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                uint32_t gap = pattern == 0   ? 2
                               : pattern == 1 ? 1 + (uint32_t)(k & 1)
                                              : 1 + (uint32_t)(rng >> 63);
                v += gap;
            }
            assert_int_equal(array_container_number_of_runs(a), expected);
            check_number_of_runs_up_to(a, expected);
        }
    }
    a->cardinality = 0;
    array_container_add(a, 65535);
    assert_int_equal(array_container_number_of_runs(a), 1);
    a->cardinality = 0;
    for (uint32_t i = 65000; i < (1 << 16); ++i) {
        array_container_add(a, (uint16_t)i);
    }
    assert_int_equal(array_container_number_of_runs(a), 1);
    array_container_free(a);
}

// convert_run_optimize must pick a run container exactly when it is smaller
// than the array, around the threshold of card / 2 runs.
DEFINE_TEST(run_optimize_array_choice_test) {
    uint64_t rng = 7;
    for (int iter = 0; iter < 3000; ++iter) {
        array_container_t* a = array_container_create();
        assert_non_null(a);
        rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
        int32_t target = 1 + (int32_t)((rng >> 33) % DEFAULT_MAX_SIZE);
        rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
        // probability (out of 64) that a value continues the previous run;
        // around 32 the counts straddle card / 2
        uint32_t p_continue = 24 + (uint32_t)((rng >> 33) % 17);
        int32_t runs = 0;
        int prev = -2;
        uint32_t v = (uint32_t)(rng >> 60);
        while (a->cardinality < target && v < (1 << 16)) {
            if ((int)v != prev + 1) runs++;
            array_container_add(a, (uint16_t)v);
            prev = (int)v;
            rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
            v += ((rng >> 58) < p_continue) ? 1 : 2 + (uint32_t)(rng >> 62);
        }
        int32_t card = a->cardinality;
        uint8_t expected_type =
            run_container_serialized_size_in_bytes(runs) <
                    array_container_serialized_size_in_bytes(card)
                ? RUN_CONTAINER_TYPE
                : ARRAY_CONTAINER_TYPE;
        uint8_t type_after;
        container_t* c =
            convert_run_optimize(a, ARRAY_CONTAINER_TYPE, &type_after);
        assert_int_equal(type_after, expected_type);
        assert_int_equal(container_get_cardinality(c, type_after), card);
        if (type_after == RUN_CONTAINER_TYPE) {
            assert_int_equal(CAST_run(c)->n_runs, runs);
        }
        container_free(c, type_after);
    }
}

// Every position must be checked, whatever the length.
DEFINE_TEST(validate_order_test) {
    for (int card = 1; card <= 70; card++) {
        array_container_t* c = array_container_create_given_capacity(card);
        // Values on both sides of 32768, up to 65535.
        for (int k = 0; k < card; k++) {
            array_container_append(c,
                                   (uint16_t)(65535 - 1000 * (card - 1 - k)));
        }
        if (card > 65) {
            for (int k = 0; k < card; k++) {
                c->array[k] = (uint16_t)(32768 - card / 2 + k);
            }
        }
        const char* reason = NULL;
        assert_true(array_container_validate(c, &reason));
        for (int k = 1; k < card; k++) {
            const uint16_t saved = c->array[k];
            c->array[k] = c->array[k - 1];  // a duplicate
            assert_false(array_container_validate(c, &reason));
            c->array[k] = (uint16_t)(c->array[k - 1] - 1);  // a decrease
            assert_false(array_container_validate(c, &reason));
            c->array[k] = saved;
        }
        assert_true(array_container_validate(c, &reason));
        array_container_free(c);
    }
}

DEFINE_TEST(capacity_test) {
    array_container_t* array = array_container_create();
    for (uint32_t i = 0; i < DEFAULT_MAX_SIZE; i++) {
        array_container_add(array, (uint16_t)i);
        assert_true(array->capacity <= DEFAULT_MAX_SIZE);
    }
    for (uint32_t i = DEFAULT_MAX_SIZE; i < 65536; i++) {
        array_container_add(array, (uint16_t)i);
        assert_true(array->capacity <= 65536);
    }
    array_container_free(array);
}

/* This is a fixed-increment version of Java 8's SplittableRandom generator
   See http://dx.doi.org/10.1145/2714064.2660195 and
   http://docs.oracle.com/javase/8/docs/api/java/util/SplittableRandom.html */

// state for splitmix64
uint64_t splitmix64_x; /* The state can be seeded with any value. */

// call this one before calling splitmix64
static inline void splitmix64_seed(uint64_t seed) { splitmix64_x = seed; }

// floor( ( (1+sqrt(5))/2 ) * 2**64 MOD 2**64)
#define GOLDEN_GAMMA UINT64_C(0x9E3779B97F4A7C15)

// returns random number, modifies seed[0]
// compared with D. Lemire against
// http://grepcode.com/file/repository.grepcode.com/java/root/jdk/openjdk/8-b132/java/util/SplittableRandom.java#SplittableRandom.0gamma
static inline uint64_t splitmix64_r(uint64_t* seed) {
    uint64_t z = (*seed += GOLDEN_GAMMA);
    // David Stafford's Mix13 for MurmurHash3's 64-bit finalizer
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

static inline uint64_t splitmix64() { return splitmix64_r(&splitmix64_x); }

size_t populate(uint16_t* buffer, size_t maxsize) {
    size_t length = splitmix64() % maxsize;
    for (size_t i = 0; i < length; i++) {
        buffer[i] = (uint16_t)splitmix64();
    }
    return length;
}

DEFINE_TEST(mini_fuzz_array_container_intersection_inplace) {
    splitmix64_seed(12345);
    uint16_t* buffer1 = (uint16_t*)malloc(DEFAULT_MAX_SIZE * sizeof(uint16_t));
    uint16_t* buffer2 = (uint16_t*)malloc(DEFAULT_MAX_SIZE * sizeof(uint16_t));
    uint16_t* buffer3 = (uint16_t*)malloc(DEFAULT_MAX_SIZE * sizeof(uint16_t));
    for (size_t z = 0; z < 3000; z++) {
        array_container_t* array1 = array_container_create();
        array_container_t* array2 = array_container_create();
        array_container_t* array3 = array_container_create();

        bitset_container_t* bitset1 = bitset_container_create();
        bitset_container_t* bitset2 = bitset_container_create();
        bitset_container_t* bitset3 = bitset_container_create();
        size_t l1 = populate(buffer1, DEFAULT_MAX_SIZE);
        size_t l2 = populate(buffer2, DEFAULT_MAX_SIZE);
        size_t l3 = populate(buffer3, DEFAULT_MAX_SIZE);

        for (uint32_t i = 0; i < l1; i++) {
            array_container_add(array1, buffer1[i]);
            bitset_container_set(bitset1, buffer1[i]);
        }
        for (uint32_t i = 0; i < l2; i++) {
            array_container_add(array2, buffer2[i]);
            bitset_container_set(bitset2, buffer2[i]);
        }
        for (uint32_t i = 0; i < l3; i++) {
            array_container_add(array3, buffer3[i]);
            bitset_container_set(bitset3, buffer3[i]);
        }
        bitset1->cardinality = BITSET_UNKNOWN_CARDINALITY;

        array_container_intersection_inplace(array1, array2);
        bitset_container_and_nocard(bitset1, bitset2, bitset1);
        assert_true(array_container_equal_bitset(array1, bitset1));

        array_container_intersection_inplace(array1, array3);
        bitset_container_and_nocard(bitset1, bitset3, bitset1);
        assert_true(array_container_equal_bitset(array1, bitset1));

        for (uint32_t i = 0; i < l1; i++) {
            array_container_add(array1, buffer1[i]);
            bitset_container_set(bitset1, buffer1[i]);
        }
        bitset1->cardinality = BITSET_UNKNOWN_CARDINALITY;
        assert_true(array_container_equal_bitset(array1, bitset1));

        array_container_intersection_inplace(array1, array2);
        bitset_container_and_nocard(bitset1, bitset2, bitset1);
        assert_true(array_container_equal_bitset(array1, bitset1));

        array_container_intersection_inplace(array1, array3);
        bitset_container_and_nocard(bitset1, bitset3, bitset1);
        assert_true(array_container_equal_bitset(array1, bitset1));
        array_container_free(array1);
        array_container_free(array2);
        array_container_free(array3);
        bitset_container_free(bitset1);
        bitset_container_free(bitset2);
        bitset_container_free(bitset3);
    }
    free(buffer1);
    free(buffer2);
    free(buffer3);
}

DEFINE_TEST(mini_fuzz_recycle_array_container_intersection_inplace) {
    splitmix64_seed(12345);
    uint16_t* buffer1 = (uint16_t*)malloc(DEFAULT_MAX_SIZE * sizeof(uint16_t));
    uint16_t* buffer2 = (uint16_t*)malloc(DEFAULT_MAX_SIZE * sizeof(uint16_t));
    uint16_t* buffer3 = (uint16_t*)malloc(DEFAULT_MAX_SIZE * sizeof(uint16_t));
    array_container_t* array1 = array_container_create();
    array_container_t* array2 = array_container_create();
    array_container_t* array3 = array_container_create();

    bitset_container_t* bitset1 = bitset_container_create();
    bitset_container_t* bitset2 = bitset_container_create();
    bitset_container_t* bitset3 = bitset_container_create();
    for (size_t z = 0; z < 3000; z++) {
        bitset_container_clear(bitset1);
        bitset_container_clear(bitset2);
        bitset_container_clear(bitset3);
        array1->cardinality = 0;
        array2->cardinality = 0;
        array3->cardinality = 0;
        size_t l1 = populate(buffer1, DEFAULT_MAX_SIZE);
        size_t l2 = populate(buffer2, DEFAULT_MAX_SIZE);
        size_t l3 = populate(buffer3, DEFAULT_MAX_SIZE);

        for (uint32_t i = 0; i < l1; i++) {
            array_container_add(array1, buffer1[i]);
            bitset_container_set(bitset1, buffer1[i]);
        }
        for (uint32_t i = 0; i < l2; i++) {
            array_container_add(array2, buffer2[i]);
            bitset_container_set(bitset2, buffer2[i]);
        }
        for (uint32_t i = 0; i < l3; i++) {
            array_container_add(array3, buffer3[i]);
            bitset_container_set(bitset3, buffer3[i]);
        }
        bitset1->cardinality = BITSET_UNKNOWN_CARDINALITY;

        array_container_intersection_inplace(array1, array2);
        bitset_container_and_nocard(bitset1, bitset2, bitset1);
        assert_true(array_container_equal_bitset(array1, bitset1));

        array_container_intersection_inplace(array1, array3);
        bitset_container_and_nocard(bitset1, bitset3, bitset1);
        assert_true(array_container_equal_bitset(array1, bitset1));

        for (uint32_t i = 0; i < l1; i++) {
            array_container_add(array1, buffer1[i]);
            bitset_container_set(bitset1, buffer1[i]);
        }
        bitset1->cardinality = BITSET_UNKNOWN_CARDINALITY;
        assert_true(array_container_equal_bitset(array1, bitset1));

        array_container_intersection_inplace(array1, array2);
        bitset_container_and_nocard(bitset1, bitset2, bitset1);
        assert_true(array_container_equal_bitset(array1, bitset1));

        array_container_intersection_inplace(array1, array3);
        bitset_container_and_nocard(bitset1, bitset3, bitset1);
        assert_true(array_container_equal_bitset(array1, bitset1));
    }
    array_container_free(array1);
    array_container_free(array2);
    array_container_free(array3);
    bitset_container_free(bitset1);
    bitset_container_free(bitset2);
    bitset_container_free(bitset3);

    free(buffer1);
    free(buffer2);
    free(buffer3);
}

DEFINE_TEST(shrink_to_fit_answers_bytes_test) {
    test_track_memory();
    array_container_t* B = array_container_create_given_capacity(100);
    array_container_add(B, 1);
    array_container_add(B, 5);
    array_container_add(B, 9);
    size_t held = test_memory()->bytes;

    int saved = array_container_shrink_to_fit(B);

    assert_true(saved > 0);
    assert_int_equal(saved, held - test_memory()->bytes);
    assert_int_equal(array_container_shrink_to_fit(B), 0);
    assert_int_equal(array_container_cardinality(B), 3);
    assert_true(array_container_contains(B, 5));
    array_container_free(B);
}

DEFINE_TEST(shrink_to_fit_failed_realloc_test) {
    test_track_memory();
    array_container_t* B = array_container_create_given_capacity(100);
    array_container_add(B, 1);
    array_container_add(B, 5);
    size_t held = test_memory()->bytes;

    test_fail_allocations(1, SIZE_MAX);
    int saved = array_container_shrink_to_fit(B);
    test_fail_allocations(0, 0);

    assert_int_equal(saved, 0);
    assert_int_equal(test_memory()->bytes, held);
    assert_int_equal(array_container_cardinality(B), 2);
    assert_true(array_container_contains(B, 1));
    assert_true(array_container_contains(B, 5));
    array_container_free(B);
}

// The difference written over its first operand must be the same as the one
// written elsewhere, and both must match a simple merge.
DEFINE_TEST(andnot_inplace_test) {
    static const int cards[] = {0,  1,  7,  8,   9,   15,   16,  17,
                                31, 64, 65, 100, 513, 1000, 4096};
    const int ncards = (int)(sizeof(cards) / sizeof(cards[0]));
    // Values in [offset, offset + limit), with one offset for each side: from
    // nearly identical sets to disjoint ones, one after the other or not.
    static const uint32_t limits[] = {4200, 10000, 65536, 6000,
                                      6000, 6000,  3000,  3000};
    static const uint32_t offsets[][2] = {{0, 0},    {0, 0},     {0, 0},
                                          {3000, 0}, {0, 40000}, {40000, 0},
                                          {0, 0},    {0, 7000}};
    // For the last two, there are three such ranges, this far apart: there are
    // gaps to jump over.
    static const uint32_t gaps[] = {0, 0, 0, 0, 0, 0, 25000, 14000};
    uint32_t seed = 1;
    for (int l = 0; l < 8; l++) {
        for (int i = 0; i < ncards; i++) {
            for (int j = 0; j < ncards; j++) {
                for (int rep = 0; rep < 4; rep++) {
                    array_container_t* sets[2];
                    const int want[2] = {cards[i], cards[j]};
                    for (int s = 0; s < 2; s++) {
                        sets[s] = array_container_create();
                        // Zero is a special case in the vectorized code.
                        if (((rep >> s) & 1) && want[s] > 0) {
                            array_container_add(sets[s], 0);
                        }
                        while (sets[s]->cardinality < want[s]) {
                            seed = seed * 1664525 + 1013904223;
                            array_container_add(
                                sets[s], (uint16_t)(offsets[l][s] +
                                                    (seed >> 28) % 3 * gaps[l] +
                                                    (seed >> 8) % limits[l]));
                        }
                    }
                    array_container_t* expected = array_container_create();
                    for (int k = 0; k < sets[0]->cardinality; k++) {
                        const uint16_t v = sets[0]->array[k];
                        if (!array_container_contains(sets[1], v)) {
                            array_container_append(expected, v);
                        }
                    }
                    array_container_t* out = array_container_create();
                    array_container_andnot(sets[0], sets[1], out);
                    assert_true(array_container_equals(expected, out));
                    // No spare capacity, so that sanitizers see any write past
                    // the end.
                    array_container_t* inplace =
                        array_container_create_given_capacity(want[0]);
                    if (want[0] > 0) array_container_copy(sets[0], inplace);
                    array_container_andnot(inplace, sets[1], inplace);
                    assert_true(array_container_equals(expected, inplace));

                    array_container_free(inplace);
                    array_container_free(out);
                    array_container_free(expected);
                    array_container_free(sets[0]);
                    array_container_free(sets[1]);
                }
            }
        }
    }
}

// Exercise every way to keep lanes of an eight-value block. The second
// block uses the complementary mask so it can overwrite part of itself.
// Extra values in the right input spread the matches across blocks and
// leave a long gap between two possible matches in the first block.
DEFINE_TEST(inplace_filter_masks) {
    enum { gap = 64 };
    for (unsigned mask = 0; mask < 256; ++mask) {
        array_container_t* intersection =
            array_container_create_given_capacity(16);
        array_container_t* difference =
            array_container_create_given_capacity(16);
        array_container_t* right =
            array_container_create_given_capacity(23 + gap);
        uint16_t common[8], unique[8];
        int nc = 0, nu = 0;
        for (int i = 0; i < 16; ++i) {
            const uint16_t value = i == 15 ? UINT16_MAX : (uint16_t)(128 * i);
            array_container_append(intersection, value);
            array_container_append(difference, value);
            const bool match = (mask & (1u << (i % 8))) != 0;
            if (match == (i < 8)) {
                array_container_append(right, value);
                common[nc++] = value;
            } else {
                unique[nu++] = value;
            }
            if (i < 15) {
                const int extra = i == 3 ? 1 + gap : 1;
                for (int j = 1; j <= extra; ++j) {
                    array_container_append(right, (uint16_t)(value + j));
                }
            }
        }
        array_container_intersection_inplace(intersection, right);
        array_container_andnot(difference, right, difference);
        assert_int_equal(intersection->cardinality, nc);
        assert_int_equal(difference->cardinality, nu);
        assert_memory_equal(intersection->array, common, sizeof(common));
        assert_memory_equal(difference->array, unique, sizeof(unique));
        array_container_free(intersection);
        array_container_free(difference);
        array_container_free(right);
    }
}

// The arrays start with disjoint ranges and end with the same values.
// Intersection discards the prefix. Difference keeps it in place.
DEFINE_TEST(inplace_filter_prefix) {
    for (int width = 1; width <= 16; ++width) {
        for (int first = 0; first < 2; ++first) {
            for (int tail = 0; tail <= 16; ++tail) {
                const int prefix = 2 * width, n = prefix + tail;
                array_container_t* left =
                    array_container_create_given_capacity(n);
                array_container_t* right =
                    array_container_create_given_capacity(n);
                for (int i = 0; i < 2 * prefix; ++i) {
                    array_container_append(
                        (i / width) % 2 == first ? left : right, (uint16_t)i);
                }
                for (int i = 0; i < tail; ++i) {
                    const uint16_t v = (uint16_t)(2 * prefix + i);
                    array_container_append(left, v);
                    array_container_append(right, v);
                }
                array_container_t* copy = array_container_clone(left);
                array_container_intersection_inplace(copy, right);
                assert_int_equal(copy->cardinality, tail);
                if (tail) {
                    assert_memory_equal(copy->array, left->array + prefix,
                                        tail * sizeof(uint16_t));
                }
                array_container_copy(left, copy);
                array_container_andnot(copy, right, copy);
                assert_int_equal(copy->cardinality, prefix);
                assert_memory_equal(copy->array, left->array,
                                    prefix * sizeof(uint16_t));
                array_container_free(copy);
                array_container_free(right);
                array_container_free(left);
            }
        }
    }
}

int main() {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(mini_fuzz_array_container_intersection_inplace),
        cmocka_unit_test(
            mini_fuzz_recycle_array_container_intersection_inplace),
        cmocka_unit_test(printf_test),
        cmocka_unit_test(add_contains_test),
        cmocka_unit_test(and_or_test),
        cmocka_unit_test(intersection_exact_capacity_test),
        cmocka_unit_test(andnot_inplace_test),
        cmocka_unit_test(inplace_filter_masks),
        cmocka_unit_test(inplace_filter_prefix),
        cmocka_unit_test(to_uint32_array_test),
        cmocka_unit_test(to_uint32_array_small_test),
        cmocka_unit_test(select_test),
        cmocka_unit_test(capacity_test),
        cmocka_unit_test(number_of_runs_test),
        cmocka_unit_test(validate_order_test),
        cmocka_unit_test(run_optimize_array_choice_test),
        cmocka_unit_test_teardown(shrink_to_fit_answers_bytes_test,
                                  test_reset_memory_hook_teardown),
        cmocka_unit_test_teardown(shrink_to_fit_failed_realloc_test,
                                  test_reset_memory_hook_teardown)};

    return cmocka_run_group_tests(tests, NULL, NULL);
}
