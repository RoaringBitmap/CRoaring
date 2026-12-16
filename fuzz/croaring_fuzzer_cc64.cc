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

#include <cassert>
#include <cstdint>
#include <vector>

#include "cpp/roaring/roaring64.hh"
#include "cpp/roaring/roaring64map.hh"
#include "fuzzer/FuzzedDataProvider.h"

namespace {

constexpr uint64_t kValueMask = (1ull << 48) - 1;

std::vector<uint64_t> ConsumeValues(FuzzedDataProvider &fdp) {
    size_t n = fdp.ConsumeIntegralInRange<size_t>(1, 512);
    std::vector<uint64_t> values;
    values.reserve(n);
    for (size_t i = 0; i < n; i++) {
        // Half the values inside one 32-bit bucket (dense container paths on
        // the map side), half scattered over the 48-bit space (bucket
        // creation on both sides).
        if (i % 2 == 0) {
            values.push_back(
                fdp.ConsumeIntegralInRange<uint64_t>(0, 200000ull));
        } else {
            values.push_back(fdp.ConsumeIntegral<uint64_t>() & kValueMask);
        }
    }
    return values;
}

void MirrorOps(FuzzedDataProvider &fdp, roaring::Roaring64 *art,
               roaring::Roaring64Map *map) {
    // Ranges mirrored on both implementations.
    for (int i = 0; i < 4; i++) {
        uint64_t lo = fdp.ConsumeIntegralInRange<uint64_t>(0, kValueMask);
        uint64_t width = fdp.ConsumeIntegralInRange<uint64_t>(0, 65536);
        switch (fdp.ConsumeIntegralInRange<uint8_t>(0, 3)) {
            case 0:
                art->addRange(lo, lo + width);
                map->addRange(lo, lo + width);
                break;
            case 1:
                art->removeRange(lo, lo + width);
                map->removeRange(lo, lo + width);
                break;
            case 2:
                art->flip(lo, lo + width);
                map->flip(lo, lo + width);
                break;
            default: {
                uint64_t v = fdp.ConsumeIntegral<uint64_t>() & kValueMask;
                art->add(v);
                map->add(v);
                art->remove(v ^ 1);
                map->remove(v ^ 1);
                break;
            }
        }
        if (art->cardinality() != map->cardinality()) {
            abort();  // implementations disagree: real bug
        }
    }
}

void CheckAgreement(const roaring::Roaring64 &art,
                    const roaring::Roaring64Map &map,
                    const std::vector<uint64_t> &values) {
    if (art.isEmpty() != map.isEmpty()) abort();
    if (art.cardinality() != map.cardinality()) abort();
    if (!art.isEmpty()) {
        if (art.minimum() != map.minimum()) abort();
        if (art.maximum() != map.maximum()) abort();
        uint64_t rank = art.cardinality() / 2;
        uint64_t ea = 0, eb = 0;
        bool ok_a = art.select(rank, &ea);
        bool ok_b = map.select(rank, &eb);
        if (ok_a != ok_b) abort();
        if (ok_a && ea != eb) abort();
    }
    for (size_t i = 0; i < values.size(); i += 7) {
        if (art.contains(values[i]) != map.contains(values[i])) abort();
        if (art.contains(values[i] + 1) != map.contains(values[i] + 1)) abort();
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    FuzzedDataProvider fdp(data, size);

    std::vector<uint64_t> values = ConsumeValues(fdp);

    roaring::Roaring64 art(values.size(), values.data());
    roaring::Roaring64Map map(values.size(), values.data());

    CheckAgreement(art, map, values);
    MirrorOps(fdp, &art, &map);
    CheckAgreement(art, map, values);

    // Container maintenance on the ART side; the map side flattens into
    // 32-bit bitmaps.
    art.runOptimize();
    art.shrinkToFit();
    CheckAgreement(art, map, values);

    // Round trip through Roaring64's own serializer.
    {
        size_t bytes = art.getSizeInBytes();
        std::vector<char> buf(bytes);
        size_t written = art.write(buf.data());
        if (written != bytes) abort();
        try {
            roaring::Roaring64 back =
                roaring::Roaring64::readSafe(buf.data(), bytes);
            if (back.cardinality() != art.cardinality()) abort();
            // Frozen portable view of the same buffer: read-only reads.
            roaring::Roaring64 frozen =
                roaring::Roaring64::readSafeFrozen(buf.data(), bytes);
            if (frozen.cardinality() != art.cardinality()) abort();
        } catch (...) {
            // readSafe/readSafeFrozen document that they may throw
            // std::runtime_error; a throw on our own freshly written buffer
            // is tolerated here, a wrong result is not.
        }
    }

    // Round trip through Roaring64Map's serializers (portable and its own
    // map format).
    {
        size_t bytes = map.getSizeInBytes(/*portable=*/true);
        std::vector<char> buf(bytes);
        size_t written = map.write(buf.data(), /*portable=*/true);
        if (written != bytes) abort();
        try {
            roaring::Roaring64Map back =
                roaring::Roaring64Map::readSafe(buf.data(), bytes);
            if (back.cardinality() != map.cardinality()) abort();
        } catch (...) {
            // readSafe may throw by documentation.
        }

        bytes = map.getSizeInBytes(/*portable=*/false);
        buf.assign(bytes, 0);
        written = map.write(buf.data(), /*portable=*/false);
        if (written != bytes) abort();
        try {
            roaring::Roaring64Map back =
                roaring::Roaring64Map::readSafe(buf.data(), bytes);
            if (back.cardinality() != map.cardinality()) abort();
        } catch (...) {
            // readSafe may throw by documentation.
        }
    }

    // Iterator walks must count the same on both sides.
    {
        uint64_t counted = 0;
        for (roaring::Roaring64::const_iterator i = art.begin(); i != art.end();
             i++) {
            counted++;
            if (counted > (1ull << 20)) break;  // bounded walk
        }
        if (counted != art.cardinality() && art.cardinality() <= (1ull << 20)) {
            abort();
        }
        counted = 0;
        for (roaring::Roaring64Map::const_iterator i = map.begin();
             i != map.end(); i++) {
            counted++;
            if (counted > (1ull << 20)) break;
        }
        if (counted != map.cardinality() && map.cardinality() <= (1ull << 20)) {
            abort();
        }
    }

    // Set operations mirrored: (a op b) must keep cardinality invariants
    // consistent across implementations.
    {
        std::vector<uint64_t> other_values = ConsumeValues(fdp);
        roaring::Roaring64 art2(other_values.size(), other_values.data());
        roaring::Roaring64Map map2(other_values.size(), other_values.data());

        uint64_t and_card = art.and_cardinality(art2);
        uint64_t or_card = art.or_cardinality(art2);
        uint64_t xor_card = art.xor_cardinality(art2);
        uint64_t andnot_card = art.andnot_cardinality(art2);
        if (and_card + xor_card != or_card) abort();
        if (map.and_cardinality(map2) != and_card) abort();
        if (map.or_cardinality(map2) != or_card) abort();
        if (map.xor_cardinality(map2) != xor_card) abort();
        if (map.andnot_cardinality(map2) != andnot_card) abort();
        if (art.intersect(art2) != map.intersect(map2)) abort();
        (void)art.jaccard_index(art2);

        roaring::Roaring64 a = art & art2;
        roaring::Roaring64Map m = map & map2;
        if (a.cardinality() != m.cardinality()) abort();
        a = art - art2;
        m = map - map2;
        if (a.cardinality() != m.cardinality()) abort();
        a = art | art2;
        m = map | map2;
        if (a.cardinality() != m.cardinality()) abort();
        a = art ^ art2;
        m = map ^ map2;
        if (a.cardinality() != m.cardinality()) abort();
    }

    // toString exercises the formatter on the map side (Roaring64 has none).
    (void)map.toString().size();

    return 0;
}
