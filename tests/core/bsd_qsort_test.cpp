// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/bsd_qsort.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

#include <catch2/catch_test_macros.hpp>

// The original's C library sort and its keyed-list wrapper (docs/research/ai-code.md#library-sort): ascending keys,
// and the order it leaves equal keys in, which is not the order a stable sort keeps from 7 entries.

using coney::KeyedItem;

namespace {

// `keys` as a keyed list whose items are their indices.
std::vector<KeyedItem<int>> keyed(const std::vector<float>& keys) {
    std::vector<KeyedItem<int>> list;
    list.reserve(keys.size());
    for (std::size_t k = 0; k < keys.size(); ++k) {
        list.push_back(KeyedItem<int>{.item = static_cast<int>(k), .key = keys[k]});
    }
    return list;
}

// The items of `list` in its order.
std::vector<int> items(const std::vector<KeyedItem<int>>& list) {
    std::vector<int> out;
    out.reserve(list.size());
    for (const KeyedItem<int>& entry : list) {
        out.push_back(entry.item);
    }
    return out;
}

// The keyed list sorted by SortByKeyAscending.
std::vector<int> sorted(const std::vector<float>& keys) {
    std::vector<KeyedItem<int>> list = keyed(keys);
    coney::sortByKeyAscending(std::span<KeyedItem<int>>(list));
    return items(list);
}

} // namespace

TEST_CASE("the keyed comparator orders keys ascending, equal keys and a NaN as the original does", "[core][sort]") {
    // Expected: ai-code.md#library-sort, confirmed (code): Cmp_KeyAscending 0x00386860 answers -1 unless the second key
    // is at most the first, then 1 unless the first is at most the second, else 0; so a NaN on either side is -1.
    const auto entry = [](float key) { return KeyedItem<int>{.item = 0, .key = key}; };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(coney::compareKeyAscending(entry(1.0F), entry(2.0F)) == -1);
    CHECK(coney::compareKeyAscending(entry(2.0F), entry(1.0F)) == 1);
    CHECK(coney::compareKeyAscending(entry(2.0F), entry(2.0F)) == 0);
    CHECK(coney::compareKeyAscending(entry(nan), entry(1.0F)) == -1);
    CHECK(coney::compareKeyAscending(entry(1.0F), entry(nan)) == -1);
}

TEST_CASE("below 7 entries the library sort is an insertion sort that keeps equal keys in order", "[core][sort]") {
    // Expected: ai-code.md#library-sort, confirmed (code): Libc_QsortBsd 0x00433fd8 sorts fewer than 7 entries by
    // insertion, moving an entry back only past a greater key.
    CHECK(sorted({3.0F, 1.0F, 2.0F, 1.0F, 3.0F, 0.0F}) == std::vector<int>{5, 1, 3, 2, 0, 4});
    CHECK(sorted({}).empty());
    CHECK(sorted({4.0F}) == std::vector<int>{0});
}

TEST_CASE("from 7 entries the library sort's pivot puts a later equal key first", "[core][sort]") {
    // Expected: ai-code.md#library-sort, confirmed (code): Libc_QsortBsd 0x00433fd8 from 7 entries swaps its pivot to
    // the front (the middle entry for 7, the median of the first, middle and last for 8 to 40, which for equal keys
    // is the last) and partitions; with every key equal nothing else moves.
    CHECK(sorted(std::vector<float>(7, 1.0F)) == std::vector<int>{3, 1, 2, 0, 4, 5, 6});
    CHECK(sorted(std::vector<float>(8, 1.0F)) == std::vector<int>{7, 1, 2, 3, 4, 5, 6, 0});
}

TEST_CASE("the library sort orders any list ascending and keeps every entry", "[core][sort]") {
    // Expected: ai-code.md#library-sort, confirmed (code): Libc_QsortBsd 0x00433fd8 is a full sort (insertion below 7
    // entries or when a partition swapped nothing, the median of three to 40, the ninther past 40, then recursion on
    // the part of smaller keys and a loop on the part of greater keys). Keys from a fixed sequence, with many repeats.
    std::uint32_t state = 12345;
    for (const std::size_t count :
         {std::size_t{7}, std::size_t{9}, std::size_t{17}, std::size_t{41}, std::size_t{60}, std::size_t{200}}) {
        std::vector<float> keys;
        for (std::size_t k = 0; k < count; ++k) {
            state = state * 1103515245U + 12345U;
            keys.push_back(static_cast<float>((state >> 16) % 23));
        }
        const std::vector<int> order = sorted(keys);
        REQUIRE(order.size() == count);
        for (std::size_t k = 1; k < count; ++k) {
            CHECK(keys[static_cast<std::size_t>(order[k - 1])] <= keys[static_cast<std::size_t>(order[k])]);
        }
        std::vector<int> every = order;
        std::ranges::sort(every);
        for (std::size_t k = 0; k < count; ++k) {
            CHECK(every[k] == static_cast<int>(k));
        }
    }
    // Already sorted and reversed lists, which take the insertion sort and the partition's swaps.
    std::vector<float> rising;
    rising.reserve(50);
    for (int k = 0; k < 50; ++k) {
        rising.push_back(static_cast<float>(k));
    }
    std::vector<int> expected(50);
    for (int k = 0; k < 50; ++k) {
        expected[static_cast<std::size_t>(k)] = k;
    }
    CHECK(sorted(rising) == expected);
    std::ranges::reverse(rising);
    std::ranges::reverse(expected);
    CHECK(sorted(rising) == expected);
}

TEST_CASE("on fifty entries with five keys the library sort gives the original's order", "[core][sort]") {
    // Expected: ai-code.md#library-sort, confirmed (runtime), run r-20261129-scan-sort-lists: SortByKeyAscending
    // 0x003868d0 on fifty pairs, item k keyed ((k - 1) x 7) mod 5, returned this order (the ninther's path past 40).
    std::vector<float> keys;
    keys.reserve(50);
    for (int k = 0; k < 50; ++k) {
        keys.push_back(static_cast<float>((k * 7) % 5));
    }
    const std::vector<int> original{31, 46, 26, 6,  1, 41, 11, 36, 16, 21, 19, 49, 29, 24, 39, 14, 34,
                                    44, 9,  4,  7,  2, 12, 17, 22, 27, 32, 37, 42, 47, 30, 50, 35, 15,
                                    40, 10, 45, 25, 5, 20, 23, 3,  33, 18, 43, 8,  48, 38, 13, 28};
    std::vector<int> order = sorted(keys);
    for (int& item : order) {
        ++item; // the run numbered the items from 1
    }
    CHECK(order == original);
}

TEST_CASE("a keyed list takes the entries filed up to its capacity and gives the sort's first", "[core][sort]") {
    // Expected: ai-code.md#library-sort, confirmed (code) at 0x00433fd8 and confirmed (runtime), run
    // r-20261128-sort-equal-keys: of eight equal keys the sort puts the last first (the pivot, the median of three
    // equal keys, is the third), of seven the middle one, and below 7 the earliest of the smallest keys. The searches'
    // list functions stop filing when the list is full (Humans_FindInRange 0x00227598,
    // combat-targets.md#searches-coney).
    coney::KeyedList<int, 4> small;
    CHECK(small.first(-1) == -1);
    CHECK(small.add(10, 2.0F));
    CHECK(small.add(11, 1.0F));
    CHECK(small.add(12, 1.0F));
    CHECK_FALSE(small.full());
    CHECK(small.add(13, 0.5F));
    CHECK(small.full());
    CHECK_FALSE(small.add(14, 0.1F)); // the list is full: never filed, though nearest
    CHECK(small.size() == 4);
    CHECK(small.first(-1) == 13);

    const auto equalKeys = [](int count) {
        coney::KeyedList<int, 32> list;
        for (int k = 0; k < count; ++k) {
            list.add(k, 1.0F);
        }
        return list.first(-1);
    };
    CHECK(equalKeys(2) == 0);
    CHECK(equalKeys(6) == 0);
    CHECK(equalKeys(7) == 3);
    CHECK(equalKeys(8) == 7);
}
