// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <span>

// The original's C library sort (a BSD qsort) and its keyed-list wrapper, which decide the order of equal keys
// wherever the game sorts a list nearest first. Research: docs/research/ai-code.md#library-sort

namespace coney {

/// An item and its sort key, as the original's keyed lists hold them (8 bytes: the item, then a float key).
template <typename T> struct KeyedItem {
    T item{};        ///< What was listed.
    float key = 0.F; ///< Its key, smallest first after sortByKeyAscending().
};

/// Sorts `items` in place as the original's C library qsort does (stub: leaves them as they are).
/// @orig 0x00433fd8 Libc_QsortBsd (unknown)
template <typename T, typename Compare> void bsdQsort(std::span<T> items, Compare compare) {
    static_cast<void>(items);
    static_cast<void>(compare);
}

/// Cmp_KeyAscending (stub: 0).
/// @orig 0x00386860 Cmp_KeyAscending (unknown)
template <typename T> [[nodiscard]] int compareKeyAscending(const KeyedItem<T>& a, const KeyedItem<T>& b) {
    static_cast<void>(a);
    static_cast<void>(b);
    return 0;
}

/// Sorts a keyed list by its keys, smallest first (stub: leaves it).
/// @orig 0x003868d0 SortByKeyAscending (unknown)
template <typename T> void sortByKeyAscending(std::span<KeyedItem<T>> items) {
    bsdQsort(items, compareKeyAscending<T>);
}

} // namespace coney
