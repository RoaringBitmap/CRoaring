/*
 * array.c
 *
 */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include <roaring/containers/array.h>
#include <roaring/memory.h>

#if CROARING_IS_X64
#ifndef CROARING_COMPILER_SUPPORTS_AVX512
#error "CROARING_COMPILER_SUPPORTS_AVX512 needs to be defined."
#endif  // CROARING_COMPILER_SUPPORTS_AVX512
#endif

#ifdef __cplusplus
extern "C" {
namespace roaring {
namespace internal {
#endif

extern inline uint16_t array_container_minimum(const array_container_t *arr);
extern inline uint16_t array_container_maximum(const array_container_t *arr);
extern inline int array_container_index_equalorlarger(
    const array_container_t *arr, uint16_t x);

extern inline int array_container_rank(const array_container_t *arr,
                                       uint16_t x);
extern inline uint32_t array_container_rank_many(const array_container_t *arr,
                                                 uint64_t start_rank,
                                                 const uint32_t *begin,
                                                 const uint32_t *end,
                                                 uint64_t *ans);
extern inline int array_container_get_index(const array_container_t *arr,
                                            uint16_t x);
extern inline bool array_container_contains(const array_container_t *arr,
                                            uint16_t pos);
extern inline int array_container_cardinality(const array_container_t *array);
extern inline bool array_container_nonzero_cardinality(
    const array_container_t *array);
extern inline int32_t array_container_serialized_size_in_bytes(int32_t card);
extern inline bool array_container_empty(const array_container_t *array);
extern inline bool array_container_full(const array_container_t *array);

/* Create a new array with capacity size. Return NULL in case of failure. */
array_container_t *array_container_create_given_capacity(int32_t size) {
    array_container_t *container;

    if ((container = (array_container_t *)roaring_malloc(
             sizeof(array_container_t))) == NULL) {
        return NULL;
    }

    if (size <= 0) {  // we don't want to rely on malloc(0)
        container->array = NULL;
    } else if ((container->array = (uint16_t *)roaring_malloc(sizeof(uint16_t) *
                                                              size)) == NULL) {
        roaring_free(container);
        return NULL;
    }

    container->capacity = size;
    container->cardinality = 0;

    return container;
}

/* Create a new array. Return NULL in case of failure. */
array_container_t *array_container_create(void) {
    return array_container_create_given_capacity(ARRAY_DEFAULT_INIT_SIZE);
}

/* Create a new array containing all values in [min,max). */
array_container_t *array_container_create_range(uint32_t min, uint32_t max) {
    array_container_t *answer =
        array_container_create_given_capacity(max - min + 1);
    if (answer == NULL) return answer;
    answer->cardinality = 0;
    for (uint32_t k = min; k < max; k++) {
        answer->array[answer->cardinality++] = k;
    }
    return answer;
}

/* Duplicate container */
CROARING_ALLOW_UNALIGNED
array_container_t *array_container_clone(const array_container_t *src) {
    array_container_t *newcontainer =
        array_container_create_given_capacity(src->capacity);
    if (newcontainer == NULL) return NULL;

    newcontainer->cardinality = src->cardinality;

    memcpy(newcontainer->array, src->array,
           src->cardinality * sizeof(uint16_t));

    return newcontainer;
}

void array_container_offset(const array_container_t *c, container_t **loc,
                            container_t **hic, uint16_t offset) {
    array_container_t *lo = NULL, *hi = NULL;
    int top, lo_cap, hi_cap;

    top = (1 << 16) - offset;

    const uint16_t *array = c->array;
    lo_cap = count_less(array, c->cardinality, top);
    if (loc && lo_cap) {
        lo = array_container_create_given_capacity(lo_cap);
        uint16_t *out = lo->array;
        for (int i = 0; i < lo_cap; ++i) {
            out[i] = array[i] + offset;
        }
        lo->cardinality = lo_cap;
        *loc = (container_t *)lo;
    }

    hi_cap = c->cardinality - lo_cap;
    if (hic && hi_cap) {
        hi = array_container_create_given_capacity(hi_cap);
        uint16_t *out = hi->array;
        for (int i = 0; i < hi_cap; ++i) {
            out[i] = array[lo_cap + i] + offset;
        }
        hi->cardinality = hi_cap;
        *hic = (container_t *)hi;
    }
}

int array_container_shrink_to_fit(array_container_t *src) {
    int32_t cardinality = src->cardinality;
    int32_t capacity = src->capacity;
    if (cardinality == capacity) return 0;  // nothing to do
    bool shrunk;
    src->array = (uint16_t *)croaring_realloc_shrink(
        src->array, cardinality * sizeof(uint16_t), &shrunk);
    if (!shrunk) return 0;
    src->capacity = cardinality;
    return (capacity - cardinality) * (int)sizeof(uint16_t);
}

/* Free memory. */
void array_container_free(array_container_t *arr) {
    if (arr == NULL) return;
    roaring_free(arr->array);
    roaring_free(arr);
}

static inline int32_t grow_capacity(int32_t capacity) {
    return (capacity <= 0)   ? ARRAY_DEFAULT_INIT_SIZE
           : capacity < 64   ? capacity * 2
           : capacity < 1024 ? capacity * 3 / 2
                             : capacity * 5 / 4;
}

static inline int32_t clamp(int32_t val, int32_t min, int32_t max) {
    return ((val < min) ? min : (val > max) ? max : val);
}

void array_container_grow(array_container_t *container, int32_t min,
                          bool preserve) {
    int32_t max = (min <= DEFAULT_MAX_SIZE ? DEFAULT_MAX_SIZE : 65536);
    int32_t new_capacity = clamp(grow_capacity(container->capacity), min, max);

    container->capacity = new_capacity;
    uint16_t *array = container->array;

    if (preserve) {
        container->array =
            (uint16_t *)roaring_realloc(array, new_capacity * sizeof(uint16_t));
        if (container->array == NULL) roaring_free(array);
    } else {
        roaring_free(array);
        container->array =
            (uint16_t *)roaring_malloc(new_capacity * sizeof(uint16_t));
    }

    // if realloc fails, we have container->array == NULL.
}

/* Copy one container into another. We assume that they are distinct. */
CROARING_ALLOW_UNALIGNED
void array_container_copy(const array_container_t *src,
                          array_container_t *dst) {
    const int32_t cardinality = src->cardinality;
    if (cardinality > dst->capacity) {
        array_container_grow(dst, cardinality, false);
    }

    dst->cardinality = cardinality;
    memcpy(dst->array, src->array, cardinality * sizeof(uint16_t));
}

void array_container_add_from_range(array_container_t *arr, uint32_t min,
                                    uint32_t max, uint16_t step) {
    for (uint32_t value = min; value < max; value += step) {
        array_container_append(arr, value);
    }
}

/* Computes the union of array1 and array2 and write the result to arrayout.
 * It is assumed that arrayout is distinct from both array1 and array2.
 */
void array_container_union(const array_container_t *array_1,
                           const array_container_t *array_2,
                           array_container_t *out) {
    const int32_t card_1 = array_1->cardinality, card_2 = array_2->cardinality;
    const int32_t max_cardinality = card_1 + card_2;

    if (out->capacity < max_cardinality) {
        array_container_grow(out, max_cardinality, false);
    }
    out->cardinality = (int32_t)fast_union_uint16(
        array_1->array, card_1, array_2->array, card_2, out->array);
}

#if CROARING_NEON_ARRAY_FILTER
// Short or skewed inputs are better left to the scalar merge and gallop.
static inline bool use_neon_filter(int32_t na, int32_t nb) {
    return na >= 8 && nb >= 8 && !croaring_skewed_sizes(na, nb) &&
           !croaring_skewed_sizes(nb, na);
}
#endif

/* Computes the  difference of array1 and array2 and write the result
 * to array out.
 * Array out does not need to be distinct from array_1
 */
void array_container_andnot(const array_container_t *array_1,
                            const array_container_t *array_2,
                            array_container_t *out) {
    if (out->capacity < array_1->cardinality)
        array_container_grow(out, array_1->cardinality, false);
#if CROARING_NEON_ARRAY_FILTER
    if (out == array_1 && out != array_2 &&
        use_neon_filter(array_1->cardinality, array_2->cardinality)) {
        out->cardinality = difference_vector16_inplace(
            out->array, out->cardinality, array_2->array, array_2->cardinality);
        return;
    }
#endif
#if CROARING_IS_X64
    if (out == array_1 && out != array_2 &&
        (croaring_hardware_support() & ROARING_SUPPORTS_AVX2)) {
        out->cardinality = difference_vector16_inplace(
            out->array, out->cardinality, array_2->array, array_2->cardinality);
        return;
    }
    // difference_vector16 only vectorizes while 8 values remain on each
    // side, and loses to the galloping scalar code when one side is
    // much shorter.
    const int32_t card_1 = array_1->cardinality, card_2 = array_2->cardinality;
    const int32_t card_min = card_1 < card_2 ? card_1 : card_2;
    const int32_t card_max = card_1 < card_2 ? card_2 : card_1;
    const bool skewed = card_min < 8 || card_min * 128 < card_max;
    if (!skewed && (croaring_hardware_support() & ROARING_SUPPORTS_AVX2) &&
        (out != array_1) && (out != array_2)) {
        out->cardinality = difference_vector16(
            array_1->array, array_1->cardinality, array_2->array,
            array_2->cardinality, out->array);
    } else {
        out->cardinality =
            difference_uint16(array_1->array, array_1->cardinality,
                              array_2->array, array_2->cardinality, out->array);
    }
#else
    out->cardinality =
        difference_uint16(array_1->array, array_1->cardinality, array_2->array,
                          array_2->cardinality, out->array);
#endif
}

/* Computes the symmetric difference of array1 and array2 and write the
 * result
 * to arrayout.
 * It is assumed that arrayout is distinct from both array1 and array2.
 */
void array_container_xor(const array_container_t *array_1,
                         const array_container_t *array_2,
                         array_container_t *out) {
    const int32_t card_1 = array_1->cardinality, card_2 = array_2->cardinality;
    const int32_t max_cardinality = card_1 + card_2;
    if (out->capacity < max_cardinality) {
        array_container_grow(out, max_cardinality, false);
    }

#if CROARING_IS_X64
    if (!(card_1 * CROARING_SKEWED_VECTOR_MERGE_RATIO < card_2 ||
          card_2 * CROARING_SKEWED_VECTOR_MERGE_RATIO < card_1) &&
        (croaring_hardware_support() & ROARING_SUPPORTS_AVX2)) {
        out->cardinality =
            xor_vector16(array_1->array, array_1->cardinality, array_2->array,
                         array_2->cardinality, out->array);
    } else {
        out->cardinality =
            xor_uint16(array_1->array, array_1->cardinality, array_2->array,
                       array_2->cardinality, out->array);
    }
#else
    out->cardinality =
        xor_uint16(array_1->array, array_1->cardinality, array_2->array,
                   array_2->cardinality, out->array);
#endif
}

static inline int32_t minimum_int32(int32_t a, int32_t b) {
    return (a < b) ? a : b;
}

/* computes the intersection of array1 and array2 and write the result to
 * arrayout.
 * It is assumed that arrayout is distinct from both array1 and array2.
 * */
void array_container_intersection(const array_container_t *array1,
                                  const array_container_t *array2,
                                  array_container_t *out) {
    int32_t card_1 = array1->cardinality, card_2 = array2->cardinality,
            min_card = minimum_int32(card_1, card_2);
    const int threshold = 64;  // subject to tuning
#if CROARING_IS_X64
    // intersect_vector16 stores eight lanes on a partial match.
    const int32_t spare = (int32_t)(sizeof(__m128i) / sizeof(uint16_t));
    if (out->capacity < min_card + spare) {
        array_container_grow(out, min_card + spare, false);
    }
#else
    if (out->capacity < min_card) {
        array_container_grow(out, min_card, false);
    }
#endif

    if (card_1 * threshold < card_2) {
        out->cardinality = intersect_skewed_uint16(
            array1->array, card_1, array2->array, card_2, out->array);
    } else if (card_2 * threshold < card_1) {
        out->cardinality = intersect_skewed_uint16(
            array2->array, card_2, array1->array, card_1, out->array);
    } else {
#if CROARING_IS_X64
        if (croaring_hardware_support() & ROARING_SUPPORTS_AVX2) {
            out->cardinality = intersect_vector16(
                array1->array, card_1, array2->array, card_2, out->array);
        } else {
            out->cardinality = intersect_uint16(
                array1->array, card_1, array2->array, card_2, out->array);
        }
#else
        out->cardinality = intersect_uint16(array1->array, card_1,
                                            array2->array, card_2, out->array);
#endif
    }
}

/* computes the size of the intersection of array1 and array2
 * */
int array_container_intersection_cardinality(const array_container_t *array1,
                                             const array_container_t *array2) {
    int32_t card_1 = array1->cardinality, card_2 = array2->cardinality;
    const int threshold = 64;  // subject to tuning
    if (card_1 * threshold < card_2) {
        return intersect_skewed_uint16_cardinality(array1->array, card_1,
                                                   array2->array, card_2);
    } else if (card_2 * threshold < card_1) {
        return intersect_skewed_uint16_cardinality(array2->array, card_2,
                                                   array1->array, card_1);
    } else {
#if CROARING_IS_X64
        if (croaring_hardware_support() & ROARING_SUPPORTS_AVX2) {
            return intersect_vector16_cardinality(array1->array, card_1,
                                                  array2->array, card_2);
        } else {
            return intersect_uint16_cardinality(array1->array, card_1,
                                                array2->array, card_2);
        }
#else
        return intersect_uint16_cardinality(array1->array, card_1,
                                            array2->array, card_2);
#endif
    }
}

#if CROARING_IS_X64
// Compares blocks of eight values and sets *index1 and *index2 to the first
// values not yet compared.
// We add 1 to the values because pcmpistr treats a zero as the end of the
// block: only 65535 becomes zero, and it can only be the last value of an
// array, so it hides no other value. If it is in both arrays, the maxima are
// equal.
CROARING_TARGET_AVX2
CROARING_ALLOW_UNALIGNED
static bool array_container_intersect_vector16_nonempty(
    const uint16_t *array1, size_t size1, const uint16_t *array2, size_t size2,
    size_t *index1, size_t *index2) {
    size_t i = 0, j = 0;
    const __m128i one = _mm_set1_epi16(1);
    const size_t lanes = sizeof(__m128i) / sizeof(uint16_t);
    while (i + lanes <= size1 && j + lanes <= size2) {
        const __m128i a = _mm_loadu_si128((const __m128i *)(array1 + i));
        const __m128i b = _mm_loadu_si128((const __m128i *)(array2 + j));
        // The carry flag is set when there is at least one match.
        if (_mm_cmpistrc(_mm_add_epi16(b, one), _mm_add_epi16(a, one),
                         _SIDD_UWORD_OPS | _SIDD_CMP_EQUAL_ANY)) {
            return true;
        }

        const uint16_t max1 = array1[i + lanes - 1];
        const uint16_t max2 = array2[j + lanes - 1];
        if (max1 == max2) return true;
        if (max1 < max2) {
            i += lanes;
        } else {
            j += lanes;
        }
    }
    *index1 = i;
    *index2 = j;
    return false;
}
CROARING_UNTARGET_AVX2
#endif

CROARING_ALLOW_UNALIGNED
bool array_container_intersect(const array_container_t *array1,
                               const array_container_t *array2) {
    int32_t card_1 = array1->cardinality, card_2 = array2->cardinality;
    const int threshold = 64;  // subject to tuning
    if (card_1 * threshold < card_2) {
        return intersect_skewed_uint16_nonempty(array1->array, card_1,
                                                array2->array, card_2);
    } else if (card_2 * threshold < card_1) {
        return intersect_skewed_uint16_nonempty(array2->array, card_2,
                                                array1->array, card_1);
    } else {
#if CROARING_IS_X64
        if (card_1 >= 8 && card_2 >= 8) {
            // Keep an immediate hit on the scalar path, before the feature
            // gate.
            if (array1->array[0] == array2->array[0]) return true;
            if (croaring_hardware_support() & ROARING_SUPPORTS_AVX2) {
                size_t i = 0, j = 0;
                if (array_container_intersect_vector16_nonempty(
                        array1->array, card_1, array2->array, card_2, &i, &j))
                    return true;
                if (i == (size_t)card_1 || j == (size_t)card_2) return false;
                return intersect_uint16_nonempty(
                    array1->array + i, (size_t)card_1 - i, array2->array + j,
                    (size_t)card_2 - j);
            }
        }
#endif
        return intersect_uint16_nonempty(array1->array, card_1, array2->array,
                                         card_2);
    }
}

/* computes the intersection of array1 and array2 and write the result to
 * array1.
 * */
void array_container_intersection_inplace(array_container_t *src_1,
                                          const array_container_t *src_2) {
    int32_t card_1 = src_1->cardinality, card_2 = src_2->cardinality;
    const int threshold = 64;  // subject to tuning
    if (card_1 * threshold < card_2) {
        src_1->cardinality = intersect_skewed_uint16(
            src_1->array, card_1, src_2->array, card_2, src_1->array);
    } else if (card_2 * threshold < card_1) {
        src_1->cardinality = intersect_skewed_uint16(
            src_2->array, card_2, src_1->array, card_1, src_1->array);
    } else {
#if CROARING_NEON_ARRAY_FILTER
        if (use_neon_filter(card_1, card_2)) {
            src_1->cardinality = intersect_vector16_inplace(
                src_1->array, card_1, src_2->array, card_2);
            return;
        }
#endif
#if CROARING_IS_X64
        if (croaring_hardware_support() & ROARING_SUPPORTS_AVX2) {
            src_1->cardinality = intersect_vector16_inplace(
                src_1->array, card_1, src_2->array, card_2);
        } else {
            src_1->cardinality = intersect_uint16(
                src_1->array, card_1, src_2->array, card_2, src_1->array);
        }
#else
        src_1->cardinality = intersect_uint16(
            src_1->array, card_1, src_2->array, card_2, src_1->array);
#endif
    }
}

/* Constant n: one or two vector operations on every compiler. */
CROARING_ALLOW_UNALIGNED
static inline void array_put(uint32_t *out, const uint16_t *array,
                             uint32_t base, size_t n) {
    for (size_t k = 0; k < n; ++k) {
        out[k] = base + array[k];
    }
}

CROARING_ALLOW_UNALIGNED
int array_container_to_uint32_array(void *vout, const array_container_t *cont,
                                    uint32_t base) {
#if CROARING_IS_X64
    int support = croaring_hardware_support();
#if CROARING_COMPILER_SUPPORTS_AVX512
    if (support & ROARING_SUPPORTS_AVX512) {
        return avx512_array_container_to_uint32_array(vout, cont->array,
                                                      cont->cardinality, base);
    }
#endif
    if (support & ROARING_SUPPORTS_AVX2) {
        return array_container_to_uint32_array_vector16(
            vout, cont->array, cont->cardinality, base);
    }
#endif  // CROARING_IS_X64
    const size_t cardinality = (size_t)cont->cardinality;
    const uint16_t *array = cont->array;
    // Typed stores vectorize on every compiler; all callers but
    // roaring_bitmap_serialize pass an aligned vout.
    if (cardinality >= 4 && ((uintptr_t)vout & 3) == 0) {
        uint32_t *out = (uint32_t *)vout;
        uint32_t *out_end = out + cardinality;
        const uint16_t *array_end = array + cardinality;
        if (cardinality < 8) {  // overlapping writes end at cardinality
            array_put(out, array, base, 4);
            array_put(out_end - 4, array_end - 4, base, 4);
            return (int)cardinality;
        }
        const size_t full = cardinality & ~(size_t)15;
        for (size_t i = 0; i < full; i += 16) {
            array_put(out + i, array + i, base, 16);
        }
        if (cardinality - full > 8) {
            array_put(out + full, array + full, base, 8);
        }
        if (full != cardinality) {
            array_put(out_end - 8, array_end - 8, base, 8);
        }
        return (int)cardinality;
    }
    int outpos = 0;
    uint32_t *out = (uint32_t *)vout;
    size_t i = 0;
    for (; i < (size_t)cont->cardinality; ++i) {
        const uint32_t val = base + cont->array[i];
        memcpy(out + outpos, &val,
               sizeof(uint32_t));  // should be compiled as a MOV on x64
        outpos++;
    }
    return outpos;
}

void array_container_printf(const array_container_t *v) {
    if (v->cardinality == 0) {
        printf("{}");
        return;
    }
    printf("{");
    printf("%d", v->array[0]);
    for (int i = 1; i < v->cardinality; ++i) {
        printf(",%d", v->array[i]);
    }
    printf("}");
}

void array_container_printf_as_uint32_array(const array_container_t *v,
                                            uint32_t base) {
    if (v->cardinality == 0) {
        return;
    }
    printf("%u", v->array[0] + base);
    for (int i = 1; i < v->cardinality; ++i) {
        printf(",%u", v->array[i] + base);
    }
}

// GCC only vectorizes at -O2 since version 12. With AVX2, we leave the loop to
// the compiler, which uses wider vectors at -O3.
#if CROARING_IS_X64 && defined(__GNUC__) && !defined(__clang__) && \
    __GNUC__ < 12 && !defined(__AVX2__)
#define CROARING_VALIDATE_ARRAY_SSE2 1

// Whether each value is larger than the previous one.
CROARING_ALLOW_UNALIGNED
static bool sse2_array_is_increasing(const uint16_t *array, int32_t card) {
    __m128i bad = _mm_setzero_si128();
    int32_t i = 1;
    for (; i + 8 <= card; i += 8) {
        __m128i cur = _mm_loadu_si128((const __m128i *)(array + i));
        __m128i prev = _mm_loadu_si128((const __m128i *)(array + i - 1));
        // the saturated difference is zero unless cur > prev
        bad = _mm_or_si128(bad, _mm_cmpeq_epi16(_mm_subs_epu16(cur, prev),
                                                _mm_setzero_si128()));
    }
    int out_of_order = _mm_movemask_epi8(bad);
    for (; i < card; ++i) {
        out_of_order |= (array[i] <= array[i - 1]);
    }
    return out_of_order == 0;
}
#endif

/*
 * Validate the container. Returns true if valid.
 */
CROARING_ALLOW_UNALIGNED
bool array_container_validate(const array_container_t *v, const char **reason) {
    if (v->capacity < 0) {
        *reason = "negative capacity";
        return false;
    }
    if (v->cardinality < 0) {
        *reason = "negative cardinality";
        return false;
    }
    if (v->cardinality > v->capacity) {
        *reason = "cardinality exceeds capacity";
        return false;
    }
    if (v->cardinality > DEFAULT_MAX_SIZE) {
        *reason = "cardinality exceeds DEFAULT_MAX_SIZE";
        return false;
    }
    if (v->cardinality == 0) {
        *reason = "zero cardinality";
        return false;
    }

    if (v->array == NULL) {
        *reason = "NULL array pointer";
        return false;
    }
#if CROARING_VALIDATE_ARRAY_SSE2
    const bool out_of_order =
        !sse2_array_is_increasing(v->array, v->cardinality);
#else
    // No early exit, so that compilers can vectorize the loop.
    const uint16_t *array = v->array;
    uint16_t out_of_order = 0;
    for (int i = 1; i < v->cardinality; ++i) {
        out_of_order |= (uint16_t)(array[i] <= array[i - 1]);
    }
#endif
    if (out_of_order) {
        *reason = "array elements not strictly increasing";
        return false;
    }

    return true;
}

/* Compute the number of runs */
int32_t array_container_number_of_runs(const array_container_t *ac) {
    return array_container_number_of_runs_up_to(ac, INT32_MAX);
}

// The limit is checked every ARRAY_RUNS_CHUNK values.
#define ARRAY_RUNS_CHUNK 256

// Every value starts a run unless it follows its predecessor. The values are
// strictly increasing, so array[i - 1] + 1 cannot wrap around to a match.
// Counts the runs started by array[start..card), adding them to runs. The
// loop has no branch on the data and compilers vectorize it.
static int32_t scalar_array_number_of_runs_up_to(const uint16_t *array,
                                                 int32_t card, int32_t start,
                                                 int32_t runs, int32_t limit) {
    for (int32_t i = start; i < card;) {
        int32_t end = card - i > ARRAY_RUNS_CHUNK ? i + ARRAY_RUNS_CHUNK : card;
        int32_t continuing = 0;
        for (int32_t j = i; j < end; ++j) {
            continuing += (array[j] == (uint16_t)(array[j - 1] + 1));
        }
        runs += (end - i) - continuing;
        i = end;
        if (runs > limit) return runs;
    }
    return runs;
}

#if CROARING_IS_X64
CROARING_TARGET_AVX2
// Compilers vectorize the scalar loop, but counting continuations in 16-bit
// lanes, as here, is 2 to 4 times faster.
static int32_t avx2_array_number_of_runs_up_to(const uint16_t *array,
                                               int32_t card, int32_t limit) {
    const __m256i one = _mm256_set1_epi16(1);
    int32_t runs = 1;
    int32_t i = 1;
    while (card - i >= 16) {
        int32_t n = card - i;
        if (n > ARRAY_RUNS_CHUNK) n = ARRAY_RUNS_CHUNK;
        n &= ~15;
        // each lane counts at most ARRAY_RUNS_CHUNK / 16 continuations
        __m256i continuing = _mm256_setzero_si256();
        for (int32_t j = i; j < i + n; j += 16) {
            __m256i cur = _mm256_loadu_si256((const __m256i *)(array + j));
            __m256i prev = _mm256_loadu_si256((const __m256i *)(array + j - 1));
            continuing = _mm256_sub_epi16(
                continuing,
                _mm256_cmpeq_epi16(cur, _mm256_add_epi16(prev, one)));
        }
        // the lanes fit in their low bytes
        __m256i sums = _mm256_sad_epu8(continuing, _mm256_setzero_si256());
        __m128i t = _mm_add_epi64(_mm256_castsi256_si128(sums),
                                  _mm256_extracti128_si256(sums, 1));
        runs += n - (int32_t)(_mm_cvtsi128_si64(t) + _mm_extract_epi64(t, 1));
        i += n;
        if (runs > limit) return runs;
    }
    return scalar_array_number_of_runs_up_to(array, card, i, runs, limit);
}
CROARING_UNTARGET_AVX2
#elif defined(CROARING_USENEON)
static int32_t neon_array_number_of_runs_up_to(const uint16_t *array,
                                               int32_t card, int32_t limit) {
    const uint16x8_t one = vdupq_n_u16(1);
    int32_t runs = 1;
    int32_t i = 1;
    while (card - i >= 8) {
        int32_t n = card - i;
        if (n > ARRAY_RUNS_CHUNK) n = ARRAY_RUNS_CHUNK;
        n &= ~7;
        // each lane counts at most ARRAY_RUNS_CHUNK / 8 continuations
        uint16x8_t continuing = vdupq_n_u16(0);
        for (int32_t j = i; j < i + n; j += 8) {
            uint16x8_t cur = vld1q_u16(array + j);
            uint16x8_t prev = vld1q_u16(array + j - 1);
            continuing =
                vsubq_u16(continuing, vceqq_u16(cur, vaddq_u16(prev, one)));
        }
        uint64x2_t sums = vpaddlq_u32(vpaddlq_u16(continuing));
        runs +=
            n - (int32_t)(vgetq_lane_u64(sums, 0) + vgetq_lane_u64(sums, 1));
        i += n;
        if (runs > limit) return runs;
    }
    return scalar_array_number_of_runs_up_to(array, card, i, runs, limit);
}
#endif

int32_t array_container_number_of_runs_up_to(const array_container_t *ac,
                                             int32_t limit) {
    const uint16_t *array = ac->array;
    const int32_t card = ac->cardinality;
    if (card < 16) {
        // Too short for vectors; many containers are tiny, so this path
        // skips the dispatch.
        if (card == 0) return 0;
        int32_t runs = card;
        for (int32_t i = 1; i < card; ++i) {
            runs -= (array[i] == (uint16_t)(array[i - 1] + 1));
        }
        return runs;
    }
#if CROARING_IS_X64
    if (croaring_hardware_support() & ROARING_SUPPORTS_AVX2) {
        return avx2_array_number_of_runs_up_to(array, card, limit);
    }
#elif defined(CROARING_USENEON)
    return neon_array_number_of_runs_up_to(array, card, limit);
#endif
    return scalar_array_number_of_runs_up_to(array, card, 1, 1, limit);
}

/**
 * Writes the underlying array to buf, outputs how many bytes were written.
 * The number of bytes written should be
 * array_container_size_in_bytes(container).
 *
 */
CROARING_ALLOW_UNALIGNED
int32_t array_container_write(const array_container_t *container, char *buf) {
#if CROARING_IS_BIG_ENDIAN
    for (int32_t i = 0; i < container->cardinality; ++i) {
        uint16_t v_le = croaring_htole16(container->array[i]);
        memcpy(buf + i * sizeof(uint16_t), &v_le, sizeof(uint16_t));
    }
#else
    memcpy(buf, container->array, container->cardinality * sizeof(uint16_t));
#endif
    return array_container_size_in_bytes(container);
}

CROARING_ALLOW_UNALIGNED
bool array_container_is_subset(const array_container_t *container1,
                               const array_container_t *container2) {
    if (container1->cardinality > container2->cardinality) {
        return false;
    }
    int i1 = 0, i2 = 0;
    while (i1 < container1->cardinality && i2 < container2->cardinality) {
        if (container1->array[i1] == container2->array[i2]) {
            i1++;
            i2++;
        } else if (container1->array[i1] > container2->array[i2]) {
            i2++;
        } else {  // container1->array[i1] < container2->array[i2]
            return false;
        }
    }
    if (i1 == container1->cardinality) {
        return true;
    } else {
        return false;
    }
}

int32_t array_container_read(int32_t cardinality, array_container_t *container,
                             const char *buf) {
    if (container->capacity < cardinality) {
        array_container_grow(container, cardinality, false);
    }
    container->cardinality = cardinality;
#if CROARING_IS_BIG_ENDIAN
    for (int32_t i = 0; i < cardinality; ++i) {
        uint16_t v_le;
        memcpy(&v_le, buf + i * sizeof(uint16_t), sizeof(uint16_t));
        container->array[i] = croaring_letoh16(v_le);
    }
#else
    memcpy(container->array, buf, container->cardinality * sizeof(uint16_t));
#endif

    return array_container_size_in_bytes(container);
}

CROARING_ALLOW_UNALIGNED
bool array_container_iterate(const array_container_t *cont, uint32_t base,
                             roaring_iterator iterator, void *ptr) {
    for (int i = 0; i < cont->cardinality; i++)
        if (!iterator(cont->array[i] + base, ptr)) return false;
    return true;
}

CROARING_ALLOW_UNALIGNED
bool array_container_iterate64(const array_container_t *cont, uint32_t base,
                               roaring_iterator64 iterator, uint64_t high_bits,
                               void *ptr) {
    for (int i = 0; i < cont->cardinality; i++)
        if (!iterator(high_bits | (uint64_t)(cont->array[i] + base), ptr))
            return false;
    return true;
}

#ifdef __cplusplus
}
}
}  // extern "C" { namespace roaring { namespace internal {
#endif
