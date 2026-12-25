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

#include "roaring/roaring.h"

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

static uint64_t rd_u64(reader_t *r) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= ((uint64_t)rd_u8(r)) << (8 * i);
    return v;
}

// ---- helpers --------------------------------------------------------------

static bool eq_abort(const roaring_bitmap_t *a, const roaring_bitmap_t *b,
                     const char *what) {
    if (!roaring_bitmap_equals(a, b)) {
        // Property violation on a library-produced bitmap: real bug.
        abort();
    }
    (void)what;
    return true;
}

static roaring_bitmap_t *fold_dummy_or(const roaring_bitmap_t *a,
                                       const roaring_bitmap_t *b) {
    roaring_bitmap_t *r = roaring_bitmap_copy(a);
    if (r) roaring_bitmap_or_inplace(r, b);
    return r;
}

static roaring_bitmap_t *fold_dummy_xor(const roaring_bitmap_t *a,
                                        const roaring_bitmap_t *b) {
    roaring_bitmap_t *r = roaring_bitmap_copy(a);
    if (r) roaring_bitmap_xor_inplace(r, b);
    return r;
}

typedef struct {
    size_t (*portable)(roaring_bitmap_t *, const char *, size_t);
    void (*inplace)(roaring_bitmap_t *, const roaring_bitmap_t *);
} portable_inplace_t;

static const portable_inplace_t portable_inplace[] = {
    {roaring_bitmap_portable_or_inplace, roaring_bitmap_or_inplace},
    {roaring_bitmap_portable_and_inplace, roaring_bitmap_and_inplace},
    {roaring_bitmap_portable_andnot_inplace, roaring_bitmap_andnot_inplace},
    {roaring_bitmap_portable_xor_inplace, roaring_bitmap_xor_inplace},
};

// Compare the in-place operations with a serialized bitmap with the ones with
// a deserialized bitmap, for any input.
static void check_portable_inplace(const roaring_bitmap_t *x, const char *buf,
                                   size_t size) {
    roaring_bitmap_t *y = roaring_bitmap_portable_deserialize_safe(buf, size);
    if (y != NULL && !roaring_bitmap_internal_validate(y, NULL)) {
        roaring_bitmap_free(y);
        y = NULL;
    }
    const size_t n = sizeof(portable_inplace) / sizeof(portable_inplace[0]);
    for (size_t i = 0; i < n; i++) {
        roaring_bitmap_t *expected = roaring_bitmap_copy(x);
        roaring_bitmap_t *actual = roaring_bitmap_copy(x);
        if (y != NULL) portable_inplace[i].inplace(expected, y);
        size_t read = portable_inplace[i].portable(actual, buf, size);
        size_t expected_read =
            y == NULL ? 0 : roaring_bitmap_portable_deserialize_size(buf, size);
        if (read != expected_read) abort();
        if (!roaring_bitmap_internal_validate(actual, NULL)) abort();
        eq_abort(actual, expected, "portable in-place operation");
        roaring_bitmap_free(expected);
        roaring_bitmap_free(actual);
    }
    roaring_bitmap_free(y);
}

// ---- main body ------------------------------------------------------------

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    reader_t r = {data, size, 0};
    const size_t size_of_input = size;
    if (size < 8) return 0;

    // Build up to 8 bitmaps; bitmap 0 stays alive as a workhorse, the rest
    // form the operand vector for the many-way operations.
    enum { MAX_BMPS = 8 };
    unsigned n_bmps = 2 + (rd_u8(&r) % (MAX_BMPS - 1));
    roaring_bitmap_t *bmps[MAX_BMPS] = {0};
    for (unsigned b = 0; b < n_bmps; b++) {
        unsigned n_vals = rd_u8(&r) % 64;
        uint32_t vals[64];
        for (unsigned i = 0; i < n_vals; i++) {
            vals[i] = rd_u32(&r) % 100000u;
        }
        if (n_vals) {
            bmps[b] = roaring_bitmap_of_ptr(n_vals, vals);
        } else {
            bmps[b] = roaring_bitmap_create();
        }
        if (!bmps[b]) {
            for (unsigned k = 0; k < b; k++) roaring_bitmap_free(bmps[k]);
            return 0;
        }
    }

    // ---- many-way operations ---------------------------------------------
    roaring_bitmap_t *fold = roaring_bitmap_copy(bmps[0]);
    roaring_bitmap_t *fold_xor = roaring_bitmap_copy(bmps[0]);
    for (unsigned b = 1; b < n_bmps && fold && fold_xor; b++) {
        roaring_bitmap_or_inplace(fold, bmps[b]);
        roaring_bitmap_xor_inplace(fold_xor, bmps[b]);
    }
    if (fold) {
        roaring_bitmap_t *m =
            roaring_bitmap_or_many(n_bmps, (const roaring_bitmap_t **)bmps);
        if (m) eq_abort(fold, m, "or_many vs fold");
        roaring_bitmap_free(m);
        m = roaring_bitmap_or_many_heap((uint32_t)n_bmps,
                                        (const roaring_bitmap_t **)bmps);
        if (m) eq_abort(fold, m, "or_many_heap vs fold");
        roaring_bitmap_free(m);
        roaring_bitmap_free(fold);
    }
    if (fold_xor) {
        roaring_bitmap_t *m =
            roaring_bitmap_xor_many(n_bmps, (const roaring_bitmap_t **)bmps);
        if (m) eq_abort(fold_xor, m, "xor_many vs fold");
        roaring_bitmap_free(m);
        roaring_bitmap_free(fold_xor);
    }

    // ---- lazy operations --------------------------------------------------
    {
        bool conv = (rd_u8(&r) & 1) != 0;
        roaring_bitmap_t *l = roaring_bitmap_lazy_or(bmps[0], bmps[1], conv);
        if (l) {
            roaring_bitmap_repair_after_lazy(l);
            roaring_bitmap_t *eager = fold_dummy_or(bmps[0], bmps[1]);
            if (eager) {
                eq_abort(l, eager, "lazy_or repaired");
                roaring_bitmap_free(eager);
            }
            roaring_bitmap_free(l);
        }
        l = roaring_bitmap_lazy_xor(bmps[0], bmps[1]);
        if (l) {
            roaring_bitmap_repair_after_lazy(l);
            roaring_bitmap_t *eager = fold_dummy_xor(bmps[0], bmps[1]);
            if (eager) {
                eq_abort(l, eager, "lazy_xor repaired");
                roaring_bitmap_free(eager);
            }
            roaring_bitmap_free(l);
        }
        // In-place lazy variants return void: operate on copies.
        l = roaring_bitmap_copy(bmps[0]);
        if (l) {
            roaring_bitmap_lazy_or_inplace(l, bmps[1], conv);
            roaring_bitmap_repair_after_lazy(l);
            roaring_bitmap_t *eager = fold_dummy_or(bmps[0], bmps[1]);
            if (eager) {
                eq_abort(l, eager, "lazy_or_inplace");
                roaring_bitmap_free(eager);
            }
            roaring_bitmap_free(l);
        }
        l = roaring_bitmap_copy(bmps[0]);
        if (l) {
            roaring_bitmap_lazy_xor_inplace(l, bmps[1]);
            roaring_bitmap_repair_after_lazy(l);
            roaring_bitmap_t *eager = fold_dummy_xor(bmps[0], bmps[1]);
            if (eager) {
                eq_abort(l, eager, "lazy_xor_inplace");
                roaring_bitmap_free(eager);
            }
            roaring_bitmap_free(l);
        }
    }
    // ---- add_offset documented overflow behaviour -------------------------
    {
        int64_t offset = (int64_t)(rd_u64(&r) % 200000ull) - 100000ll;
        roaring_bitmap_t *shifted = roaring_bitmap_add_offset(bmps[0], offset);
        if (shifted) {
            // Values survive only if v + offset stays inside [0, UINT32_MAX]:
            // a positive offset drops v > UINT32_MAX - offset, a negative
            // offset drops v < -offset.
            uint64_t kept;
            if (offset >= 0) {
                uint64_t hi = 4294967295ull - (uint64_t)offset + 1;
                kept = roaring_bitmap_range_cardinality(bmps[0], 0, hi);
            } else {
                kept = roaring_bitmap_range_cardinality(
                    bmps[0], (uint64_t)(-offset), 4294967296ull);
            }
            if (roaring_bitmap_get_cardinality(shifted) != kept) {
                abort();  // real add_offset bug
            }
            const char *reason = NULL;
            (void)roaring_bitmap_internal_validate(shifted, &reason);
            roaring_bitmap_free(shifted);
        }
    }

    // ---- standard-format round trip ---------------------------------------
    {
        // The standard format is either a portable payload (portable size +
        // 1 tag byte) or a uint32 array (5 + 4*cardinality). Allocate an
        // upper bound and trust serialize()'s return value.
        size_t bound = roaring_bitmap_portable_size_in_bytes(bmps[0]) +
                       4ull * roaring_bitmap_get_cardinality(bmps[0]) + 64;
        char *buf = (char *)malloc(bound);
        if (buf) {
            size_t written = roaring_bitmap_serialize(bmps[0], buf);
            if (written > 0 && written <= bound) {
                roaring_bitmap_t *back =
                    roaring_bitmap_deserialize_safe(buf, written);
                if (back) {
                    eq_abort(bmps[0], back, "standard round trip");
                    const char *reason = NULL;
                    (void)roaring_bitmap_internal_validate(back, &reason);
                    roaring_bitmap_free(back);
                }
            }
            free(buf);
        }
    }

    // ---- frozen round trip (32-byte aligned, exact length) ----------------
    {
        size_t size = roaring_bitmap_frozen_size_in_bytes(bmps[0]);
        if (size > 0) {
            size_t padded = (size + 31) / 32 * 32;
            char *buf = (char *)aligned_alloc(32, padded);
            if (buf) {
                roaring_bitmap_frozen_serialize(bmps[0], buf);
                const roaring_bitmap_t *view =
                    roaring_bitmap_frozen_view(buf, size);
                if (view) {
                    eq_abort(bmps[0], view, "frozen round trip");
                    (void)roaring_bitmap_minimum(view);
                    // The view owns its header allocation; free it before
                    // the backing buffer goes away.
                    roaring_bitmap_free((roaring_bitmap_t *)view);
                }
                free(buf);
            }
        }
    }

    // ---- portable round trips ---------------------------------------------
    {
        size_t size = roaring_bitmap_portable_size_in_bytes(bmps[0]);
        char *buf = (char *)malloc(size ? size : 1);
        if (buf) {
            size_t written = roaring_bitmap_portable_serialize(bmps[0], buf);
            if (written == size) {
                roaring_bitmap_t *back =
                    roaring_bitmap_portable_deserialize_safe(buf, size);
                if (back) {
                    eq_abort(bmps[0], back, "portable round trip");
                    roaring_bitmap_free(back);
                }
                // 32-bit portable_deserialize_frozen takes no length: only
                // ever called on a buffer we just produced ourselves.
                const roaring_bitmap_t *frozen =
                    roaring_bitmap_portable_deserialize_frozen(buf);
                if (frozen) {
                    eq_abort(bmps[0], frozen, "portable frozen view");
                }
                roaring_bitmap_free((roaring_bitmap_t *)frozen);
            }
            free(buf);
        }
    }
    // ---- misc ops on the workhorse: rank_many/select/flip/add-remove ------
    {
        uint32_t probes[8];
        uint64_t ans[8];
        for (int i = 0; i < 8; i++) probes[i] = rd_u32(&r) % 100000u;
        // rank_many requires ascending input.
        for (int i = 1; i < 8; i++)
            if (probes[i] < probes[i - 1]) probes[i] = probes[i - 1];
        roaring_bitmap_rank_many(bmps[0], probes, probes + 8, ans);
        for (int i = 1; i < 8; i++) {
            if (ans[i] < ans[i - 1]) abort();  // ranks must be monotonic
        }
        uint32_t element = 0;
        (void)roaring_bitmap_select(bmps[0], (uint32_t)ans[7], &element);
        uint32_t flip_start = rd_u32(&r) % 100000u;
        uint32_t flip_len = (rd_u32(&r) % 65536u);
        roaring_bitmap_t *flipped = roaring_bitmap_copy(bmps[0]);
        if (flipped) {
            roaring_bitmap_flip_inplace(flipped, flip_start,
                                        flip_start + flip_len);
            roaring_bitmap_flip_inplace_closed(flipped, flip_start,
                                               flip_start + flip_len);
            const char *reason = NULL;
            (void)roaring_bitmap_internal_validate(flipped, &reason);
            roaring_bitmap_free(flipped);
        }
        uint32_t more[32];
        for (int i = 0; i < 32; i++) more[i] = rd_u32(&r) % 100000u;
        roaring_bitmap_add_many(bmps[0], 32, more);
        roaring_bitmap_remove_many(bmps[0], 32, more);
        (void)roaring_bitmap_add_checked(bmps[0], more[0]);
        (void)roaring_bitmap_remove_checked(bmps[0], more[1]);
        (void)roaring_bitmap_contains(bmps[0], more[2]);
        (void)roaring_bitmap_get_cardinality(bmps[0]);
        (void)roaring_bitmap_minimum(bmps[0]);
        (void)roaring_bitmap_maximum(bmps[0]);
        (void)roaring_bitmap_rank(bmps[0], more[3]);
        (void)roaring_bitmap_jaccard_index(bmps[0], bmps[1]);
        (void)roaring_bitmap_intersect(bmps[0], bmps[1]);
    }

    // ---- raw streams: the standard-format parser gets no fuzzing today ----
    {
        roaring_bitmap_t *m = roaring_bitmap_deserialize_safe(data, size);
        if (m) {
            const char *reason = NULL;
            if (roaring_bitmap_internal_validate(m, &reason)) {
                (void)roaring_bitmap_get_cardinality(m);
                (void)roaring_bitmap_minimum(m);
            }
            roaring_bitmap_free(m);
        }
    }

    // ---- in-place operations with a serialized bitmap ----------------------
    {
        size_t size = roaring_bitmap_portable_size_in_bytes(bmps[1]);
        char *buf = (char *)malloc(size);
        if (buf) {
            roaring_bitmap_portable_serialize(bmps[1], buf);
            check_portable_inplace(bmps[0], buf, size);
            // Corrupt a few bytes.
            for (int i = 0; i < 4; i++) {
                buf[rd_u32(&r) % size] ^= (char)rd_u8(&r);
            }
            check_portable_inplace(bmps[0], buf, size);
            free(buf);
        }
        check_portable_inplace(bmps[0], (const char *)data, size_of_input);
    }

    for (unsigned b = 0; b < n_bmps; b++) roaring_bitmap_free(bmps[b]);
    return 0;
}
