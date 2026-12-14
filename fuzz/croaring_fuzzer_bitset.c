// Copyright 2026 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
////////////////////////////////////////////////////////////////////////////////

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "roaring/bitset/bitset.h"

// ---- input reader ---------------------------------------------------------

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t pos;
} reader_t;

static uint8_t rd_u8(reader_t *r) {
    if (r->pos >= r->size) return 0;
    return r->data[r->pos++];
}

static uint32_t rd_u32(reader_t *r) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= ((uint32_t)rd_u8(r)) << (8 * i);
    return v;
}

static size_t rd_words(reader_t *r) {
    // Word count in [1, 8192].
    return 1 + (rd_u32(r) % 8192u);
}

static size_t rd_bit(reader_t *r) {
    // Bit index within [0, 64 * 8192).
    return (size_t)(rd_u32(r) % (8192u * 64));
}

// ---- property helpers -----------------------------------------------------

static bool count_iter(size_t value, void *param) {
    (void)value;
    (*(uint64_t *)param)++;
    return true;
}

static void check_count_matches_iteration(const bitset_t *b) {
    size_t counted = bitset_count(b);
    uint64_t iter = 0;
    bitset_for_each(b, count_iter, &iter);
    if ((uint64_t)counted != iter) {
        abort();  // SIMD/scalar disagreement: real bug
    }
    // bitset_next_set_bit walk must agree as well.
    size_t i = 0, walked = 0;
    while (bitset_next_set_bit(b, &i)) {
        walked++;
        i++;
        if (walked > counted) abort();
    }
    if (walked != counted) abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    reader_t r = {data, size, 0};
    if (size < 16) return 0;

    bitset_t *a = bitset_create_with_capacity(rd_words(&r));
    bitset_t *b = bitset_create_with_capacity(rd_words(&r));
    if (!a || !b) {
        bitset_free(a);
        bitset_free(b);
        return 0;
    }

    int ops = 8 + (int)(rd_u8(&r) % 56);
    for (int k = 0; k < ops; k++) {
        uint8_t op = rd_u8(&r);
        size_t i = rd_bit(&r);
        switch (op % 14) {
            case 0:
                bitset_set(a, i);
                break;
            case 1:
                bitset_set_to_value(a, i, (rd_u8(&r) & 1) != 0);
                break;
            case 2:
                bitset_set(b, i);
                break;
            case 3: {
                bool got = bitset_get(a, i);
                if (got && !bitset_count(a)) abort();
                break;
            }
            case 4: {  // resize/grow/trim cycle
                size_t nw = rd_words(&r);
                bitset_resize(a, nw, (rd_u8(&r) & 1) != 0);
                bitset_grow(a, nw + 1);
                bitset_trim(a);
                break;
            }
            case 5: {  // shifts (may silently fail to resize: still bounded)
                size_t s = rd_u32(&r) % 4096u;
                if (rd_u8(&r) & 1) {
                    bitset_shift_left(a, s);
                } else {
                    bitset_shift_right(a, s);
                }
                break;
            }
            case 6:
                if (rd_u8(&r) & 1) {
                    bitset_fill(a);
                } else {
                    bitset_clear(a);
                }
                break;
            case 7: {  // in-place union vs reported union count
                // Documented failure mode: inplace_union returns false and
                // leaves b1 unchanged when growing it fails.
                if (bitset_inplace_union(a, b)) {
                    size_t counted = bitset_union_count(a, b);
                    if (counted != bitset_count(a)) abort();
                }
                break;
            }
            case 8: {  // in-place intersection vs reported intersection count
                bitset_inplace_intersection(a, b);
                size_t counted = bitset_intersection_count(a, b);
                if (counted != bitset_count(a)) abort();
                break;
            }
            case 9: {  // in-place difference vs reported difference count
                bitset_inplace_difference(a, b);
                size_t counted = bitset_difference_count(a, b);
                if (counted != bitset_count(a)) abort();
                break;
            }
            case 10: {  // in-place symmetric difference vs reported count
                // The symmetric difference is its own inverse, so the
                // expected count must be taken BEFORE the in-place op.
                size_t expected = bitset_symmetric_difference_count(a, b);
                // Documented failure mode: returns false, b1 unchanged.
                if (bitset_inplace_symmetric_difference(a, b)) {
                    if (expected != bitset_count(a)) abort();
                }
                break;
            }
            case 11: {  // predicates must be consistent with counts
                bool disjoint = bitsets_disjoint(a, b);
                bool intersect = bitsets_intersect(a, b);
                if (disjoint == intersect) abort();
                (void)bitset_contains_all(a, b);
                (void)bitset_empty(a);
                (void)bitset_minimum(a);
                (void)bitset_maximum(a);
                break;
            }
            case 12: {  // copy + next_set_bits batching
                bitset_t *c = bitset_copy(a);
                if (c) {
                    if (bitset_count(c) != bitset_count(a)) abort();
                    size_t buffer[64];
                    size_t startfrom = rd_bit(&r);
                    size_t howmany =
                        bitset_next_set_bits(c, buffer, 64, &startfrom);
                    if (howmany > 64) abort();
                    bitset_free(c);
                }
                break;
            }
            default: {  // move bits between a and b, then re-check identities
                size_t counted = bitset_count(b);
                for (size_t bit = 0; bit < counted && bit < 32; bit++) {
                    size_t idx = rd_bit(&r);
                    if (bitset_get(b, idx)) bitset_set(a, idx);
                }
                break;
            }
        }
        check_count_matches_iteration(a);
    }

    bitset_free(a);
    bitset_free(b);
    return 0;
}
