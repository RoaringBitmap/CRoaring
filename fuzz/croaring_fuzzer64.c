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

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "roaring/roaring.h"
#include "roaring/roaring64.h"

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t pos;
} reader_t;

static uint8_t rd_u8(reader_t *r) {
    if (r->pos >= r->size) return 0;
    return r->data[r->pos++];
}

static uint16_t rd_u16(reader_t *r) {
    uint16_t v = 0;
    for (int i = 0; i < 2; i++) v |= ((uint16_t)rd_u8(r)) << (8 * i);
    return v;
}

static uint32_t rd_u32(reader_t *r) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= ((uint32_t)rd_u8(r)) << (8 * i);
    return v;
}

static uint64_t rd_u64(reader_t *r) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= ((uint64_t)rd_u8(r)) << (8 * i);
    return v;
}

// A bounded range [lo, lo + width) with width in [0, 65536).
static void rd_range(reader_t *r, uint64_t *lo, uint64_t *hi) {
    *lo = rd_u64(r);
    *hi = *lo + (rd_u32(r) >> 16);
}

// ---- iteration counter ----------------------------------------------------

static bool count_iter(uint64_t value, void *ptr) {
    (void)value;
    uint64_t *n = (uint64_t *)ptr;
    (*n)++;
    return *n < (1u << 20);  // bounded walk
}

// ---- one fuzz-driven operation on the persistent bitmap -------------------

static void do_op(reader_t *r, roaring64_bitmap_t *r1, roaring64_bitmap_t **r2,
                  uint8_t op) {
    uint64_t v1 = rd_u64(r);
    uint64_t v2 = rd_u64(r);
    uint64_t lo, hi;
    switch (op % 20) {
        case 0:  // single-value add/remove, checked variants
            if (v2 & 1) {
                roaring64_bitmap_add(r1, v1);
            } else {
                roaring64_bitmap_add_checked(r1, v1);
            }
            break;
        case 1:
            if (v2 & 1) {
                roaring64_bitmap_remove(r1, v1);
            } else {
                roaring64_bitmap_remove_checked(r1, v1);
            }
            break;
        case 2:  // membership
            roaring64_bitmap_contains(r1, v1);
            rd_range(r, &lo, &hi);
            roaring64_bitmap_contains_range(r1, lo, hi);
            roaring64_bitmap_contains_range_closed(r1, lo, hi);
            break;
        case 3:  // bulk context ops (same high 48 bits in a row)
        case 4: {
            roaring64_bulk_context_t context;
            memset(&context, 0, sizeof(context));
            uint64_t base = v1 & 0xFFFFFFFFFFFF0000ull;
            for (int i = 0; i < 32; i++) {
                uint64_t val = base | (uint64_t)rd_u16(r);
                if (op % 20 == 3) {
                    roaring64_bitmap_add_bulk(r1, &context, val);
                } else {
                    roaring64_bitmap_remove_bulk(r1, &context, val);
                }
            }
            memset(&context, 0, sizeof(context));
            roaring64_bitmap_contains_bulk(r1, &context, v1);
            break;
        }
        case 5:  // range add/remove
            rd_range(r, &lo, &hi);
            if (v2 & 1) {
                roaring64_bitmap_add_range(r1, lo, hi);
                roaring64_bitmap_add_range_closed(r1, lo, hi);
            } else {
                roaring64_bitmap_remove_range(r1, lo, hi);
                roaring64_bitmap_remove_range_closed(r1, lo, hi);
            }
            break;
        case 6:  // flips
            rd_range(r, &lo, &hi);
            if (v2 & 3) {
                roaring64_bitmap_flip_inplace(r1, lo, hi);
                roaring64_bitmap_flip_closed_inplace(r1, lo, hi);
            } else {
                roaring64_bitmap_t *f = roaring64_bitmap_flip(r1, lo, hi);
                if (f) {
                    roaring64_bitmap_flip_closed_inplace(f, lo, hi);
                    roaring64_bitmap_free(f);
                }
            }
            break;
        case 7: {  // rank/select/index/range cardinality
            uint64_t element = 0;
            roaring64_bitmap_rank(r1, v1);
            roaring64_bitmap_select(r1, v2, &element);
            roaring64_bitmap_get_index(r1, v1, &element);
            lo = v1;
            hi = v1 + (v2 >> 48);
            roaring64_bitmap_range_cardinality(r1, lo, hi);
            roaring64_bitmap_range_closed_cardinality(r1, lo, hi);
            break;
        }
        case 8:  // extrema
            roaring64_bitmap_minimum(r1);
            roaring64_bitmap_maximum(r1);
            roaring64_bitmap_get_cardinality(r1);
            roaring64_bitmap_is_empty(r1);
            break;
        case 9:   // second bitmap maintenance
        case 10:  // set operations against r2
            if (*r2 == NULL) *r2 = roaring64_bitmap_create();
            if (roaring64_bitmap_get_cardinality(*r2) == 0 || (op % 20) == 9) {
                for (int i = 0; i < 16; i++) {
                    roaring64_bitmap_add(*r2, rd_u64(r));
                }
                break;
            }
            roaring64_bitmap_and_cardinality(r1, *r2);
            roaring64_bitmap_or_cardinality(r1, *r2);
            roaring64_bitmap_xor_cardinality(r1, *r2);
            roaring64_bitmap_andnot_cardinality(r1, *r2);
            roaring64_bitmap_intersect(r1, *r2);
            roaring64_bitmap_intersect_with_range(r1, v1, v1 + (v2 >> 40));
            roaring64_bitmap_jaccard_index(r1, *r2);
            roaring64_bitmap_is_subset(r1, *r2);
            roaring64_bitmap_is_strict_subset(r1, *r2);
            switch (v2 % 4) {
                case 0: {
                    roaring64_bitmap_t *t = roaring64_bitmap_and(r1, *r2);
                    roaring64_bitmap_free(t);
                    roaring64_bitmap_and_inplace(r1, *r2);
                    break;
                }
                case 1: {
                    roaring64_bitmap_t *t = roaring64_bitmap_or(r1, *r2);
                    roaring64_bitmap_free(t);
                    roaring64_bitmap_or_inplace(r1, *r2);
                    break;
                }
                case 2: {
                    roaring64_bitmap_t *t = roaring64_bitmap_xor(r1, *r2);
                    roaring64_bitmap_free(t);
                    roaring64_bitmap_xor_inplace(r1, *r2);
                    break;
                }
                default: {
                    roaring64_bitmap_t *t = roaring64_bitmap_andnot(r1, *r2);
                    roaring64_bitmap_free(t);
                    roaring64_bitmap_andnot_inplace(r1, *r2);
                    break;
                }
            }
            break;
        case 11:  // container type maintenance
            roaring64_bitmap_run_optimize(r1);
            roaring64_bitmap_shrink_to_fit(r1);
            roaring64_bitmap_remove_run_compression(r1);
            break;
        case 12:  // iterators
        case 13: {
            roaring64_iterator_t *it = (op % 20 == 12)
                                           ? roaring64_iterator_create(r1)
                                           : roaring64_iterator_create_last(r1);
            uint64_t buf[256];
            for (int i = 0; i < 64 && it; i++) {
                if (!roaring64_iterator_has_value(it)) break;
                (void)roaring64_iterator_value(it);
                switch (rd_u8(r) % 6) {
                    case 0:
                        roaring64_iterator_advance(it);
                        break;
                    case 1:
                        roaring64_iterator_previous(it);
                        break;
                    case 2:
                        roaring64_iterator_move_equalorlarger(it, v1);
                        break;
                    case 3:
                        roaring64_iterator_read(it, buf, 256);
                        break;
                    case 4:
                        roaring64_iterator_read_backward(it, buf, 256);
                        break;
                    default: {
                        roaring64_range_closed_t ranges[64];
                        roaring64_iterator_read_ranges(it, ranges, 64);
                        roaring64_iterator_read_prev_ranges(it, ranges, 64);
                        break;
                    }
                }
            }
            roaring64_iterator_t *copy =
                it ? roaring64_iterator_copy(it) : NULL;
            if (copy) {
                roaring64_iterator_reinit(r1, copy);
                roaring64_iterator_free(copy);
            }
            if (it) {
                roaring64_iterator_reinit_last(r1, it);
                roaring64_iterator_free(it);
            }
            break;
        }
        case 14: {  // iterate + materialize (bounded)
            uint64_t n = 0;
            roaring64_bitmap_iterate(r1, count_iter, &n);
            uint64_t card = roaring64_bitmap_get_cardinality(r1);
            if (card <= (1u << 20)) {
                uint64_t *vals = (uint64_t *)malloc(card * sizeof(uint64_t));
                if (vals) {
                    roaring64_bitmap_to_uint64_array(r1, vals);
                    free(vals);
                }
            }
            break;
        }
        case 15: {  // add_offset_signed (overflow-dropping per docs)
            bool positive = (v2 & 1) != 0;
            uint64_t offset = v1 >> 8;  // allow large shifts incl. overflow
            roaring64_bitmap_t *t =
                roaring64_bitmap_add_offset_signed(r1, positive, offset);
            if (t) {
                const char *reason = NULL;
                (void)roaring64_bitmap_internal_validate(t, &reason);
                roaring64_bitmap_free(t);
            }
            break;
        }
        case 16: {  // from_range with a stepped domain
            rd_range(r, &lo, &hi);
            uint64_t step = (v2 >> 48) + 1;
            roaring64_bitmap_t *t = roaring64_bitmap_from_range(lo, hi, step);
            if (t) roaring64_bitmap_free(t);
            break;
        }
        case 17: {  // 32 -> 64 conversion
            uint32_t vals32[32];
            for (int i = 0; i < 32; i++) vals32[i] = rd_u32(r);
            roaring_bitmap_t *b32 = roaring_bitmap_of_ptr(32, vals32);
            if (b32) {
                roaring64_bitmap_t *t =
                    roaring64_bitmap_move_from_roaring32(b32);
                roaring64_bitmap_free(t);
                roaring_bitmap_free(b32);  // b32 is emptied, freeing is fine
            }
            break;
        }
        case 18: {  // copy/overwrite/equals/subset + internal_validate
            roaring64_bitmap_t *c = roaring64_bitmap_copy(r1);
            if (c) {
                roaring64_bitmap_equals(r1, c);
                roaring64_bitmap_is_subset(r1, c);
                roaring64_bitmap_overwrite(c, r1);
                roaring64_bitmap_equals(r1, c);
                const char *reason = NULL;
                (void)roaring64_bitmap_internal_validate(c, &reason);
                roaring64_bitmap_free(c);
            }
            break;
        }
        default:  // clear
            roaring64_bitmap_clear(r1);
            break;
    }
}

// ---- in-place operations with a serialized bitmap -------------------------

typedef struct {
    size_t (*portable)(roaring64_bitmap_t *, const char *, size_t);
    void (*inplace)(roaring64_bitmap_t *, const roaring64_bitmap_t *);
} portable_inplace_t;

static const portable_inplace_t portable_inplace[] = {
    {roaring64_bitmap_portable_or_inplace, roaring64_bitmap_or_inplace},
    {roaring64_bitmap_portable_and_inplace, roaring64_bitmap_and_inplace},
    {roaring64_bitmap_portable_andnot_inplace, roaring64_bitmap_andnot_inplace},
    {roaring64_bitmap_portable_xor_inplace, roaring64_bitmap_xor_inplace},
};

// Compare the in-place operations with a serialized bitmap with the ones with
// a deserialized bitmap, for any input.
static void check_portable_inplace(const roaring64_bitmap_t *x, const char *buf,
                                   size_t size) {
    roaring64_bitmap_t *y =
        roaring64_bitmap_portable_deserialize_safe(buf, size);
    if (y != NULL && !roaring64_bitmap_internal_validate(y, NULL)) {
        roaring64_bitmap_free(y);
        y = NULL;
    }
    const size_t expected_read =
        y == NULL ? 0 : roaring64_bitmap_portable_deserialize_size(buf, size);
    const size_t n = sizeof(portable_inplace) / sizeof(portable_inplace[0]);
    for (size_t i = 0; i < n; i++) {
        roaring64_bitmap_t *expected = roaring64_bitmap_copy(x);
        roaring64_bitmap_t *actual = roaring64_bitmap_copy(x);
        if (y != NULL) portable_inplace[i].inplace(expected, y);
        if (portable_inplace[i].portable(actual, buf, size) != expected_read) {
            abort();
        }
        if (!roaring64_bitmap_internal_validate(actual, NULL)) abort();
        if (!roaring64_bitmap_equals(actual, expected)) abort();
        roaring64_bitmap_free(expected);
        roaring64_bitmap_free(actual);
    }
    roaring64_bitmap_free(y);
}

// ---- portable/frozen round-trip property checks ---------------------------

static void roundtrip_portable(const roaring64_bitmap_t *r1) {
    size_t size = roaring64_bitmap_portable_size_in_bytes(r1);
    char *buf = (char *)malloc(size ? size : 1);
    if (!buf) return;
    size_t written = roaring64_bitmap_portable_serialize(r1, buf);
    if (written != size) {
        free(buf);
        return;
    }
    if (roaring64_bitmap_portable_deserialize_size(buf, size) != size) {
        free(buf);
        return;
    }
    roaring64_bitmap_t *copy =
        roaring64_bitmap_portable_deserialize_safe(buf, size);
    if (copy) {
        const char *reason = NULL;
        if (roaring64_bitmap_internal_validate(copy, &reason)) {
            // A bitmap we just serialized must survive the round trip
            // unchanged once it validates.
            if (!roaring64_bitmap_equals(r1, copy)) {
                abort();  // real serialization bug
            }
            (void)roaring64_bitmap_get_cardinality(copy);
            uint64_t n = 0;
            roaring64_bitmap_iterate(copy, count_iter, &n);
        }
        roaring64_bitmap_free(copy);
    }
    // Frozen view of the portable buffer: read-only operations only.
    roaring64_bitmap_t *frozen =
        roaring64_bitmap_portable_deserialize_frozen(buf, size);
    if (frozen) {
        const char *reason = NULL;
        if (roaring64_bitmap_internal_validate(frozen, &reason)) {
            if (!roaring64_bitmap_equals(r1, frozen)) {
                abort();  // real serialization bug
            }
        }
        roaring64_bitmap_free(frozen);
    }
    free(buf);
}

static void roundtrip_frozen(const roaring64_bitmap_t *r1) {
    size_t size = roaring64_bitmap_frozen_size_in_bytes(r1);
    if (size == 0) return;
    // frozen_view requires a 64-byte aligned buffer.
    size_t padded = (size + 63) / 64 * 64;
    char *buf = (char *)aligned_alloc(64, padded);
    if (!buf) return;
    roaring64_bitmap_frozen_serialize(r1, buf);
    roaring64_bitmap_t *v = roaring64_bitmap_frozen_view(buf, size);
    if (v) {
        const char *reason = NULL;
        if (roaring64_bitmap_internal_validate(v, &reason)) {
            if (!roaring64_bitmap_equals(r1, v)) {
                abort();  // real frozen-view bug
            }
            (void)roaring64_bitmap_minimum(v);
        }
        roaring64_bitmap_free(v);
    }
    free(buf);
}

// Raw streams straight from the fuzz data: the parser must reject garbage
// without crashing, and anything that parses must survive validate plus
// read-only use.
static void fuzz_raw_streams(const uint8_t *data, size_t size) {
    if (size < 8) return;
    roaring64_bitmap_t *a =
        roaring64_bitmap_portable_deserialize_safe((const char *)data, size);
    if (a) {
        const char *reason = NULL;
        if (roaring64_bitmap_internal_validate(a, &reason)) {
            (void)roaring64_bitmap_get_cardinality(a);
            (void)roaring64_bitmap_minimum(a);
            uint64_t n = 0;
            roaring64_bitmap_iterate(a, count_iter, &n);
        }
        roaring64_bitmap_free(a);
    }
    roaring64_bitmap_t *b =
        roaring64_bitmap_portable_deserialize_frozen((const char *)data, size);
    if (b) {
        const char *reason = NULL;
        if (roaring64_bitmap_internal_validate(b, &reason)) {
            (void)roaring64_bitmap_contains(b, 0);
        }
        roaring64_bitmap_free(b);  // read-only use only
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    reader_t r = {data, size, 0};
    if (size < 16) return 0;

    roaring64_bitmap_t *r1 = roaring64_bitmap_create();
    roaring64_bitmap_t *r2 = NULL;

    // Seed the persistent bitmap with a few values.
    unsigned n_init = rd_u8(&r) % 8;
    for (unsigned i = 0; i < n_init && r.pos + 8 <= r.size; i++) {
        roaring64_bitmap_add(r1, rd_u64(&r));
    }

    int ops_remaining = 256;
    while (r.pos + 1 < r.size && ops_remaining-- > 0) {
        uint8_t op = rd_u8(&r);
        do_op(&r, r1, &r2, op);
    }

    roundtrip_portable(r1);
    roundtrip_frozen(r1);
    fuzz_raw_streams(data, size);

    check_portable_inplace(r1, (const char *)data, size);
    if (r2) {
        size_t size2 = roaring64_bitmap_portable_size_in_bytes(r2);
        char *buf = (char *)malloc(size2);
        if (buf) {
            roaring64_bitmap_portable_serialize(r2, buf);
            check_portable_inplace(r1, buf, size2);
            // corrupted
            size_t at = data[size - 1] | ((size_t)data[size - 2] << 8);
            buf[at % size2] ^= (char)(1 << (data[size - 3] % 8));
            check_portable_inplace(r1, buf, size2);
            free(buf);
        }
    }

    roaring64_bitmap_free(r1);
    if (r2) roaring64_bitmap_free(r2);
    return 0;
}
