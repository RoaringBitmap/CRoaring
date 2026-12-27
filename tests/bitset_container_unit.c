/*
 * bitset_container_unit.c
 *
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <roaring/bitset_util.h>
#include <roaring/containers/bitset.h>
#include <roaring/containers/containers.h>
#include <roaring/containers/convert.h>
#include <roaring/misc/configreport.h>

#ifdef __cplusplus  // stronger type checking errors if C built in C++ mode
using namespace roaring::internal;
#endif

#include "test.h"

DEFINE_TEST(hamming_test) {
    assert_true(roaring_hamming(0xffffffffffffffffULL) == 64);
    for (int k = 0; k < 64; k++) {
        assert_true(roaring_hamming(1ULL << k) == 1);
    }
    for (int k = 0; k < 64; k++) {
        for (int l = 0; l < 64; l++) {
            assert_true(roaring_hamming((1ULL << k) | (1ULL << l)) ==
                        2 - (k == l));
        }
    }
}

DEFINE_TEST(test_bitset_lenrange_cardinality) {
    uint64_t words[] = {
        ~UINT64_C(0), ~UINT64_C(0), ~UINT64_C(0), ~UINT64_C(0), 0, 0, 0, 0};
    for (int k = 0; k < 64 * 4; k++) {
        assert_true(bitset_lenrange_cardinality(words, 0, k) == k + 1);  // ok
    }
    for (int k = 64 * 4; k < 64 * 8; k++) {
        assert_true(bitset_lenrange_cardinality(words, 0, k) == 4 * 64);  // ok
    }
}

DEFINE_TEST(test_bitset_compute_cardinality) {
    // check that overflow doesn't happen
    bitset_container_t* b = bitset_container_create();
    bitset_container_add_from_range(b, 0, 0x10000, 1);
    assert_true(bitset_container_compute_cardinality(b) == 0x10000);
    bitset_container_free(b);
}

DEFINE_TEST(printf_test) {
    bitset_container_t* B = bitset_container_create();
    assert_non_null(B);

    bitset_container_set(B, 1U);
    bitset_container_set(B, 2U);
    bitset_container_set(B, 3U);
    bitset_container_set(B, 10U);
    bitset_container_set(B, 10000U);

    bitset_container_printf(B);  // does it crash?
    printf("\n");

    bitset_container_free(B);
}

DEFINE_TEST(set_get_test) {
    bitset_container_t* B = bitset_container_create();
    assert_non_null(B);

    for (size_t x = 0; x < 1 << 16; x++) {
        assert_false(bitset_container_get(B, x));
    }

    for (size_t x = 0; x < 1 << 16; x += 3) {
        assert_int_equal(bitset_container_cardinality(B), x / 3);

        assert_false(bitset_container_get(B, x));
        bitset_container_set(B, x);
        assert_true(bitset_container_get(B, x));

        assert_int_equal(bitset_container_cardinality(B), x / 3 + 1);
    }

    for (size_t x = 0; x < 1 << 16; x++) {
        assert_int_equal(bitset_container_get(B, x), (x / 3 * 3 == x));
    }

    assert_int_equal(bitset_container_cardinality(B), (1 << 16) / 3 + 1);
    assert_int_equal(bitset_container_compute_cardinality(B),
                     (1 << 16) / 3 + 1);

    for (size_t x = 0; x < 1 << 16; x += 3) {
        bitset_container_remove(B, x);
    }

    assert_int_equal(bitset_container_cardinality(B), 0);
    assert_int_equal(bitset_container_compute_cardinality(B), 0);

    bitset_container_free(B);
}

DEFINE_TEST(and_or_test) {
    bitset_container_t* B1 = bitset_container_create();
    bitset_container_t* B2 = bitset_container_create();
    bitset_container_t* BI = bitset_container_create();
    bitset_container_t* BO = bitset_container_create();
    assert_true(bitset_container_compute_cardinality(B1) == 0);
    assert_true(bitset_container_compute_cardinality(B2) == 0);
    assert_true(bitset_container_compute_cardinality(BI) == 0);
    assert_true(bitset_container_compute_cardinality(BO) == 0);

    assert_non_null(B1);
    assert_non_null(B2);
    assert_non_null(BI);
    assert_non_null(BO);

    size_t max_value = 60000;

    int b1_count = 0;
    int bi_count = 0;
    for (size_t x = 0; x < max_value; x += 3) {
        bitset_container_set(B1, x);
        bitset_container_set(BI, x);
        b1_count++;
        bi_count++;
    }
    for (size_t x = 0; x < max_value; x += 3) {
        assert_true(bitset_container_get(B1, x));
        assert_true(bitset_container_get(BI, x));
    }

    assert_true(bitset_container_compute_cardinality(B1) == b1_count);
    assert_true(bitset_container_compute_cardinality(BI) == bi_count);

    int b2_count = 0;
    // important: 62 is not divisible by 3
    for (size_t x = 0; x < max_value; x += 62) {
        bi_count += !bitset_container_get(BI, x);

        bitset_container_set(B2, x);
        bitset_container_set(BI, x);
        b2_count++;
    }

    assert_true(bitset_container_compute_cardinality(B2) == b2_count);
    assert_true(bitset_container_compute_cardinality(BI) == bi_count);
    int bo_count = 0;
    for (size_t x = 0; x < max_value; x += 62 * 3) {
        bitset_container_set(BO, x);
        bo_count++;
    }

    assert_true(bitset_container_compute_cardinality(BO) == bo_count);
    assert_true(bitset_container_compute_cardinality(BI) == bi_count);
    const int card_union = bitset_container_compute_cardinality(BI);
    const int card_inter = bitset_container_compute_cardinality(BO);
    assert_true(bitset_container_compute_cardinality(BI) == card_union);
    assert_true(bi_count == card_union);
    assert_true(bitset_container_compute_cardinality(BO) == bo_count);
    assert_true(bitset_container_compute_cardinality(BO) ==
                bitset_container_compute_cardinality(BO));
    assert_true(card_inter == bo_count);
    bitset_container_printf(B1);  // does it crash?
    bitset_container_printf(B2);  // does it crash?
    bitset_container_printf(BI);  // does it crash?

    bitset_container_andnot_nocard(B1, B2, BI);

    bitset_container_printf(B1);  // does it crash?
    bitset_container_printf(B2);  // does it crash?
    bitset_container_printf(BI);  // does it crash?
    int interc = 0;
    for (size_t x = 0; x < max_value; x++) {
        bool in1 = bitset_container_get(B1, x);
        bool in2 = bitset_container_get(B2, x);
        bool ini = bitset_container_get(BI, x);
        assert_true(ini == (in1 & !in2));
        interc += ini;
    }
    assert_true(bitset_container_compute_cardinality(BI) == interc);
    assert_int_not_equal(bitset_container_compute_cardinality(BI), card_union);
    assert_int_not_equal(bitset_container_and(B1, B2, BI), card_union);
    bitset_container_or_nocard(B1, B2, BO);
    assert_int_not_equal(bitset_container_compute_cardinality(BO), card_inter);
    assert_int_not_equal(bitset_container_or(B1, B2, BO), card_inter);

    bitset_container_free(B1);
    bitset_container_free(B2);
    bitset_container_free(BI);
    bitset_container_free(BO);
}

DEFINE_TEST(xor_test) {
    bitset_container_t* B1 = bitset_container_create();
    bitset_container_t* B2 = bitset_container_create();
    bitset_container_t* BI = bitset_container_create();
    bitset_container_t* TMP = bitset_container_create();

    assert_non_null(B1);
    assert_non_null(B2);
    assert_non_null(BI);
    assert_non_null(TMP);

    for (size_t x = 0; x < (1 << 16); x += 3) {
        bitset_container_set(B1, x);
        bitset_container_set(BI, x);
    }

    // important: 62 is not divisible by 3
    for (size_t x = 0; x < (1 << 16); x += 62) {
        bitset_container_set(B2, x);
        bitset_container_set(BI, x);
    }

    for (size_t x = 0; x < (1 << 16); x += 62 * 3) {
        bitset_container_remove(BI, x);
    }

    bitset_container_xor(B1, B2, TMP);
    assert_true(bitset_container_equals(TMP, BI));

    bitset_container_free(B1);
    bitset_container_free(B2);
    bitset_container_free(BI);
    bitset_container_free(TMP);
}

DEFINE_TEST(andnot_test) {
    bitset_container_t* B1 = bitset_container_create();
    bitset_container_t* B2 = bitset_container_create();
    bitset_container_t* BI = bitset_container_create();
    bitset_container_t* TMP = bitset_container_create();

    assert_non_null(B1);
    assert_non_null(B2);
    assert_non_null(BI);
    assert_non_null(TMP);

    for (size_t x = 0; x < (1 << 16); x += 3) {
        bitset_container_set(B1, x);
        bitset_container_set(BI, x);
    }

    // important: 62 is not divisible by 3
    for (size_t x = 0; x < (1 << 16); x += 62) {
        bitset_container_set(B2, x);
        bitset_container_remove(BI, x);
    }

    const int expected = bitset_container_compute_cardinality(BI);

    bitset_container_andnot_nocard(B1, B2, TMP);

    assert_int_equal(expected, bitset_container_compute_cardinality(TMP));
    assert_true(bitset_container_equals(BI, TMP));

    assert_int_equal(expected, bitset_container_andnot(B1, B2, TMP));
    assert_true(bitset_container_equals(BI, TMP));

    bitset_container_free(B1);
    bitset_container_free(B2);
    bitset_container_free(BI);
    bitset_container_free(TMP);
}

DEFINE_TEST(to_uint32_array_test) {
    for (size_t offset = 1; offset < 128; offset *= 2) {
        bitset_container_t* B = bitset_container_create();
        assert_non_null(B);

        for (size_t k = 0; k < (1 << 16); k += offset) {
            bitset_container_set(B, k);
        }

        int card = bitset_container_cardinality(B);

        uint32_t* out = (uint32_t*)malloc(sizeof(uint32_t) * card);
        assert_non_null(out);

        int nc = bitset_container_to_uint32_array(out, B, 0);

        assert_int_equal(card, nc);

        for (int k = 1; k < nc; ++k) {
            assert_int_equal(out[k], offset + out[k - 1]);
        }

        free(out);
        bitset_container_free(B);
    }
}

DEFINE_TEST(select_test) {
    bitset_container_t* B = bitset_container_create();
    assert_non_null(B);
    uint16_t base = 27;
    for (uint16_t value = base; value < base + 200; value += 5) {
        bitset_container_add(B, value);
    }
    uint32_t i = 0;
    uint32_t element = 0;
    uint32_t start_rank;
    for (uint16_t value = base; value < base + 200; value += 5) {
        start_rank = 12;
        assert_true(bitset_container_select(B, &start_rank, i + 12, &element));
        assert_int_equal(element, value);
        i++;
    }
    start_rank = 12;
    assert_false(bitset_container_select(B, &start_rank, i + 12, &element));
    assert_int_equal(start_rank, i + 12);
    bitset_container_free(B);
}

DEFINE_TEST(select_overflow_test) {
    bitset_container_t* b = bitset_container_create();
    assert_non_null(b);
    bitset_container_add_from_range(b, 0, 0x10000, 1);
    const uint32_t starts[] = {UINT32_MAX - 65536, UINT32_MAX - 65535,
                               UINT32_MAX};
    const uint32_t offsets[] = {0, 63, 64, 511, 512, 65535};
    for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); ++i) {
        for (size_t j = 0; j < sizeof(offsets) / sizeof(offsets[0]); ++j) {
            if ((uint64_t)starts[i] + offsets[j] > UINT32_MAX) continue;
            uint32_t start_rank = starts[i];
            uint32_t rank = start_rank + offsets[j];
            uint32_t element = UINT32_MAX;
            assert_true(
                bitset_container_select(b, &start_rank, rank, &element));
            assert_int_equal(element, offsets[j]);
            assert_int_equal(start_rank, rank);
        }
        if (i != 0) {
            const uint32_t ranks[] = {0, starts[i] - 1};
            for (size_t j = 0; j < sizeof(ranks) / sizeof(ranks[0]); ++j) {
                uint32_t start_rank = starts[i];
                uint32_t element = UINT32_MAX;
                assert_false(bitset_container_select(b, &start_rank, ranks[j],
                                                     &element));
                assert_int_equal(start_rank, (uint32_t)(starts[i] + 65536));
                assert_int_equal(element, UINT32_MAX);
            }
        }
    }
    uint32_t start_rank = starts[0];
    uint32_t element = UINT32_MAX;
    assert_false(bitset_container_select(b, &start_rank, UINT32_MAX, &element));
    assert_int_equal(start_rank, UINT32_MAX);
    assert_int_equal(element, UINT32_MAX);
    bitset_container_free(b);
}

// Position, in the words of a bitset, of the byte that contains the value.
static int byte_of_value(int value) {
#if CROARING_IS_BIG_ENDIAN
    return (value / 8) ^ 7;
#else
    return value / 8;
#endif
}

DEFINE_TEST(min_max_test) {
    bitset_container_t* B = bitset_container_create();
    assert_non_null(B);
    // values confined to the first word
    bitset_container_add(B, 3);
    bitset_container_add(B, 5);
    assert_int_equal(bitset_container_minimum(B), 3);
    assert_int_equal(bitset_container_maximum(B), 5);
    bitset_container_clear(B);
    bitset_container_add(B, 0);
    assert_int_equal(bitset_container_minimum(B), 0);
    assert_int_equal(bitset_container_maximum(B), 0);
    bitset_container_add(B, 63);
    assert_int_equal(bitset_container_maximum(B), 63);
    bitset_container_add(B, 64);
    assert_int_equal(bitset_container_maximum(B), 64);
    bitset_container_add(B, 65535);
    assert_int_equal(bitset_container_maximum(B), 65535);
    bitset_container_free(B);

    // One value in each word, and a second value at some distance, with words
    // at any address
    const size_t size = BITSET_CONTAINER_SIZE_IN_WORDS * sizeof(uint64_t);
    char* buffer = (char*)malloc(size + 16);
    assert_non_null(buffer);
    for (int offset = 0; offset < 16; offset += 3) {
        bitset_container_t view;
        view.cardinality = 2;
        view.words = (uint64_t*)(buffer + offset);
        memset(buffer, 0xff, size + 16);
        memset(buffer + offset, 0, size);
        for (int low = 0; low < 65536; low += 61) {
            for (int gap = 0; low + gap < 65536; gap = gap * 7 + 1) {
                const int high = low + gap;
                buffer[offset + byte_of_value(low)] |= (char)(1 << (low % 8));
                buffer[offset + byte_of_value(high)] |= (char)(1 << (high % 8));
                assert_int_equal(bitset_container_minimum(&view), low);
                assert_int_equal(bitset_container_maximum(&view), high);
                buffer[offset + byte_of_value(low)] = 0;
                buffer[offset + byte_of_value(high)] = 0;
            }
        }
    }
    free(buffer);
}

static uint64_t runs_test_rng(uint64_t* rng_state) {
    // splitmix64
    uint64_t z = (*rng_state += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

static int32_t brute_force_number_of_runs(const bitset_container_t* B) {
    int32_t runs = 0;
    bool prev = false;
    for (uint32_t i = 0; i < 65536; i++) {
        bool cur = bitset_container_get(B, (uint16_t)i);
        if (cur && !prev) runs++;
        prev = cur;
    }
    return runs;
}

// Random ranges, optionally sprinkled with random words, so that runs cross
// word and 8-word block boundaries and some blocks are empty.
static void fill_random_runs(bitset_container_t* B, uint64_t* rng_state,
                             int iter) {
    bitset_container_clear(B);
    int nranges = (int)(runs_test_rng(rng_state) % 200);
    for (int k = 0; k < nranges; k++) {
        uint32_t s = (uint32_t)(runs_test_rng(rng_state) % 65536);
        uint32_t e = s + 1 + (uint32_t)(runs_test_rng(rng_state) % 700);
        if (e > 65536) e = 65536;
        bitset_container_set_range(B, s, e);
    }
    if (iter % 3 == 0) {
        for (uint32_t i = (uint32_t)(runs_test_rng(rng_state) % 1024); i < 1024;
             i += 1 + (uint32_t)(runs_test_rng(rng_state) % 40)) {
            B->words[i] = runs_test_rng(rng_state);
        }
    }
    if (iter % 7 == 0) B->words[1023] |= UINT64_C(1) << 63;
    if (iter % 11 == 0) B->words[0] |= 1;
    B->cardinality = bitset_container_compute_cardinality(B);
}

DEFINE_TEST(number_of_runs_test) {
    bitset_container_t* B = bitset_container_create();
    assert_non_null(B);
    assert_int_equal(bitset_container_number_of_runs(B), 0);
    bitset_container_set_range(B, 0, 65536);
    B->cardinality = bitset_container_compute_cardinality(B);
    assert_int_equal(bitset_container_number_of_runs(B), 1);

    uint64_t rng_state = 1;
    const int32_t limits[] = {0, 1, 100, 2048, 40000};
    for (int iter = 0; iter < 2000; iter++) {
        fill_random_runs(B, &rng_state, iter);
        int32_t expected = brute_force_number_of_runs(B);
        assert_int_equal(bitset_container_number_of_runs(B), expected);
        for (size_t l = 0; l < sizeof(limits) / sizeof(limits[0]); l++) {
            int32_t got = bitset_container_number_of_runs_up_to(B, limits[l]);
            if (expected <= limits[l]) {
                assert_int_equal(got, expected);
            } else {
                assert_true(got > limits[l]);
                assert_true(got <= expected);
            }
        }
    }
    bitset_container_free(B);
}

// convert_run_optimize must pick a run container exactly when it is smaller
// than the bitset, around the threshold of ~2048 runs.
DEFINE_TEST(run_optimize_bitset_choice_test) {
    uint64_t rng_state = 2;
    for (int iter = 0; iter < 3000; iter++) {
        bitset_container_t* B = bitset_container_create();
        assert_non_null(B);
        int nruns = 1 + (int)(runs_test_rng(&rng_state) % 5000);
        int step = 65536 / nruns;
        int max_len = 1 + (int)(runs_test_rng(&rng_state) % (uint64_t)step);
        for (int k = 0; k < nruns; k++) {
            int l = 1 + (int)(runs_test_rng(&rng_state) % (uint64_t)max_len);
            if (l > step - 1) l = step - 1;
            if (l < 1) l = 1;
            int s = k * step +
                    (int)(runs_test_rng(&rng_state) % (uint64_t)(step - l + 1));
            bitset_container_set_range(B, (uint32_t)s, (uint32_t)(s + l));
        }
        B->cardinality = bitset_container_compute_cardinality(B);
        int32_t card = B->cardinality;
        int32_t runs = brute_force_number_of_runs(B);
        uint8_t expected_type =
            run_container_serialized_size_in_bytes(runs) <
                    bitset_container_serialized_size_in_bytes()
                ? RUN_CONTAINER_TYPE
                : BITSET_CONTAINER_TYPE;
        uint8_t type_after;
        container_t* c =
            convert_run_optimize(B, BITSET_CONTAINER_TYPE, &type_after);
        assert_int_equal(type_after, expected_type);
        assert_int_equal(container_get_cardinality(c, type_after), card);
        if (type_after == RUN_CONTAINER_TYPE) {
            assert_int_equal(CAST_run(c)->n_runs, runs);
        }
        container_free(c, type_after);
    }
}

int main() {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(hamming_test),
        cmocka_unit_test(test_bitset_lenrange_cardinality),
        cmocka_unit_test(printf_test),
        cmocka_unit_test(set_get_test),
        cmocka_unit_test(and_or_test),
        cmocka_unit_test(xor_test),
        cmocka_unit_test(andnot_test),
        cmocka_unit_test(to_uint32_array_test),
        cmocka_unit_test(select_test),
        cmocka_unit_test(select_overflow_test),
        cmocka_unit_test(min_max_test),
        cmocka_unit_test(test_bitset_compute_cardinality),
        cmocka_unit_test(number_of_runs_test),
        cmocka_unit_test(run_optimize_bitset_choice_test),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
