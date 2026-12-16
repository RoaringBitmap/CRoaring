#!/usr/bin/env python3
"""Structured seed generation for croaring_fuzzer64.

Builds structurally-valid roaring64 *portable* format streams from scratch
(RoaringFormatSpec "extension for 64-bit implementations"): random mutation
rarely produces valid bucket headers, so without these seeds the deep parsing
code behind roaring64_bitmap_portable_deserialize_safe/_frozen stays dark.

Usage: croaring_fuzzer64_gen_seeds.py OUTPUT_ZIP
"""

import struct
import sys
import zipfile

SERIAL_COOKIE = 12347
SERIAL_COOKIE_NO_RUNCONTAINER = 12346
NO_OFFSET_THRESHOLD = 4
DEFAULT_MAX_SIZE = 4096  # cardinality above this serializes as bitset


def array_container(values):
    """Values in [0, 65535], cardinality <= DEFAULT_MAX_SIZE."""
    vals = sorted(set(values))
    assert 0 < len(vals) <= DEFAULT_MAX_SIZE
    return b"".join(struct.pack("<H", v) for v in vals), len(vals)


def bitset_container(values):
    """Dense container: cardinality > DEFAULT_MAX_SIZE."""
    words = [0] * 1024
    for v in values:
        words[v >> 6] |= 1 << (v & 63)
    return b"".join(struct.pack("<Q", w) for w in words), len(values)


def run_container(runs):
    """Runs as (start, length) pairs covering [start, start + length]."""
    payload = struct.pack("<H", len(runs))
    for start, length in runs:
        payload += struct.pack("<H", start) + struct.pack("<H", length)
    count = sum(l + 1 for _, l in runs)
    return payload, count


def portable32(chunks):
    """chunks: list of (key, is_run, data_bytes, cardinality), keys ascending.

    Returns the 32-bit portable serialization of one bucket.
    """
    size = len(chunks)
    has_run = any(is_run for _, is_run, _, _ in chunks)
    out = b""
    if has_run:
        out += struct.pack("<I", SERIAL_COOKIE | ((size - 1) << 16))
        runbits = bytearray((size + 7) // 8)
        for i, (_, is_run, _, _) in enumerate(chunks):
            if is_run:
                runbits[i // 8] |= 1 << (i % 8)
        out += bytes(runbits)
    else:
        out += struct.pack("<I", SERIAL_COOKIE_NO_RUNCONTAINER)
        out += struct.pack("<I", size)
    for key, _, _, card in chunks:
        out += struct.pack("<H", key) + struct.pack("<H", card - 1)
    if not has_run or size >= NO_OFFSET_THRESHOLD:
        offset = len(out) + 4 * size
        for _, _, data, _ in chunks:
            out += struct.pack("<I", offset)
            offset += len(data)
    for _, _, data, _ in chunks:
        out += data
    return out


def portable64(buckets):
    """buckets: list of (high32, bitmap32_bytes), high32 strictly ascending."""
    out = struct.pack("<Q", len(buckets))
    for high32, bitmap32 in buckets:
        out += struct.pack("<I", high32) + bitmap32
    return out


def main():
    out_zip = sys.argv[1]

    seeds = {}

    # 1. Empty bitmap.
    seeds["empty64"] = portable64([])

    # 2. Single bucket with an array container.
    data, card = array_container([1, 2, 3, 1000, 65535])
    seeds["one_bucket_array"] = portable64([(0, portable32([(0, False, data, card)]))])

    # 3. Single bucket with a dense bitset container.
    data, card = bitset_container(list(range(8192)))
    seeds["one_bucket_bitset"] = portable64([(1, portable32([(5, False, data, card)]))])

    # 4. Single bucket with a run container (cookie has the run bit set).
    data, card = run_container([(0, 9), (100, 99), (1000, 2000)])
    seeds["one_bucket_run"] = portable64([(2, portable32([(7, True, data, card)]))])

    # 5. Multi-bucket, mixed container types, incl. the highest bucket.
    arr, card_a = array_container([0, 17, 999])
    bs, card_b = bitset_container(list(range(0, 8192, 2)))
    rn, card_r = run_container([(10, 20)])
    top, card_t = array_container([0, 65535])
    seeds["multi_bucket_mixed"] = portable64(
        [
            (0, portable32([(0, False, arr, card_a)])),
            (1, portable32([(5, False, bs, card_b)])),
            (2, portable32([(7, True, rn, card_r)])),
            (0xFFFFFFFF, portable32([(65535, False, top, card_t)])),
        ]
    )

    # 6. Several array-only buckets (no offsets, small size path).
    seeds["array_only_buckets"] = portable64(
        [
            (hi, portable32([(hi & 0xFFFF, False, arr, card_a)]))
            for hi in (3, 7, 11, 0x7FFFFFFF)
        ]
    )

    # 7. One bucket with several containers (keycount > 1, run + array).
    seeds["bucket_multi_container"] = portable64(
        [
            (
                4,
                portable32(
                    [
                        (0, True, rn, card_r),
                        (1, False, arr, card_a),
                        (2, True, rn, card_r),
                    ]
                ),
            )
        ]
    )

    with zipfile.ZipFile(out_zip, mode="w") as zf:
        for name, blob in sorted(seeds.items()):
            zf.writestr(name, blob)


if __name__ == "__main__":
    main()
