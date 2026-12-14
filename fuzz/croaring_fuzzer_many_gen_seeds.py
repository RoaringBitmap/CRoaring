#!/usr/bin/env python3
"""Structured seed generation for croaring_fuzzer_many.

Builds structurally-valid *standard* ("croaring") format streams — the format
spoken by roaring_bitmap_serialize / roaring_bitmap_deserialize_safe, which no
harness fuzzes today. Layout: 1-byte tag (1 = uint32 array payload, 2 = a
portable roaring payload) followed by the payload. Also emits portable streams
(they double as croaring_fuzzer_many raw inputs and general corpus sharing).

Usage: croaring_fuzzer_many_gen_seeds.py OUTPUT_ZIP
"""

import struct
import sys
import zipfile

TAG_ARRAY_UINT32 = 1
TAG_CONTAINER = 2

SERIAL_COOKIE = 12347
SERIAL_COOKIE_NO_RUNCONTAINER = 12346
NO_OFFSET_THRESHOLD = 4
DEFAULT_MAX_SIZE = 4096


def array_container(values):
    vals = sorted(set(values))
    assert 0 < len(vals) <= DEFAULT_MAX_SIZE
    return b"".join(struct.pack("<H", v) for v in vals), len(vals)


def bitset_container(values):
    words = [0] * 1024
    for v in values:
        words[v >> 6] |= 1 << (v & 63)
    return b"".join(struct.pack("<Q", w) for w in words), len(values)


def run_container(runs):
    payload = struct.pack("<H", len(runs))
    for start, length in runs:
        payload += struct.pack("<H", start) + struct.pack("<H", length)
    count = sum(l + 1 for _, l in runs)
    return payload, count


def portable32(chunks):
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


def standard_from_portable(bitmap32):
    """roaring_bitmap_serialize picks the container encoding itself; the
    seeds use the container form (tag 2) so the portable parser is fuzzed."""
    return bytes([TAG_CONTAINER]) + bitmap32


def standard_array(values):
    out = bytes([TAG_ARRAY_UINT32]) + struct.pack("<I", len(values))
    return out + b"".join(struct.pack("<I", v) for v in sorted(set(values)))


def main():
    out_zip = sys.argv[1]
    seeds = {}

    arr, card_a = array_container([0, 1, 2, 42, 999, 65535])
    bs, card_b = bitset_container(list(range(8192)))
    rn, card_r = run_container([(0, 9), (100, 199)])

    # Standard format, container-tagged portable payloads of every flavour.
    seeds["std_empty"] = standard_from_portable(portable32([]))
    seeds["std_one_array"] = standard_from_portable(
        portable32([(0, False, arr, card_a)])
    )
    seeds["std_one_bitset"] = standard_from_portable(
        portable32([(1, False, bs, card_b)])
    )
    seeds["std_one_run"] = standard_from_portable(
        portable32([(2, True, rn, card_r)])
    )
    seeds["std_multi"] = standard_from_portable(
        portable32(
            [
                (0, False, arr, card_a),
                (1, False, bs, card_b),
                (2, True, rn, card_r),
                (3, False, arr, card_a),
            ]
        )
    )
    seeds["std_run_large_offset"] = standard_from_portable(
        portable32([(65000, True, rn, card_r)])
    )

    # Standard format, uint32-array payload.
    seeds["std_u32_small"] = standard_array([0, 1, 999, 65535])
    seeds["std_u32_dense"] = standard_array(list(range(5000, 5000 + 4097)))

    # Plain portable streams (shared corpus with the other harnesses).
    seeds["portable_one_array"] = portable32([(0, False, arr, card_a)])
    seeds["portable_multi_run"] = portable32(
        [
            (0, True, rn, card_r),
            (1, True, rn, card_r),
            (2, True, rn, card_r),
        ]
    )

    with zipfile.ZipFile(out_zip, mode="w") as zf:
        for name, blob in sorted(seeds.items()):
            zf.writestr(name, blob)


if __name__ == "__main__":
    main()
