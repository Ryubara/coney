// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <utility>

// The original's C library sort (a BSD qsort) and its keyed-list wrapper, which decide the order of equal keys
// wherever the game sorts a list nearest first: an insertion sort below 7 entries, which keeps equal keys in order, and
// from 7 a partition that does not. The sort is the C runtime's (`Libc_QsortBsd` 0x00433fd8, middleware, so its port
// carries no `@orig` tag: core code needs none); each step below is one of the original's, in its order. Research:
// docs/research/ai-code.md#library-sort

namespace coney {

/// An item and its sort key, as the original's keyed lists hold them (8 bytes: the item, then a float key).
template <typename T> struct KeyedItem {
    T item{};        ///< What was listed.
    float key = 0.F; ///< Its key, smallest first after sortByKeyAscending().
};

namespace detail {

// The sort's insertion pass over all of `items`: each entry moves back only past a greater one.
template <typename T, typename Compare> void insertionSort(std::span<T> items, Compare& compare) {
    using std::swap;
    for (std::size_t m = 1; m < items.size(); ++m) {
        for (std::size_t l = m; l > 0 && compare(items[l - 1], items[l]) > 0; --l) {
            swap(items[l], items[l - 1]);
        }
    }
}

// The median of the entries at `a`, `b` and `c` of `items`, as the sort picks it: up to three comparisons, so of
// three equal keys the third.
template <typename T, typename Compare>
std::size_t medianOfThree(std::span<T> items, std::size_t a, std::size_t b, std::size_t c, Compare& compare) {
    if (compare(items[a], items[b]) < 0) {
        if (compare(items[b], items[c]) < 0) {
            return b;
        }
        return compare(items[a], items[c]) < 0 ? c : a;
    }
    if (compare(items[b], items[c]) > 0) {
        return b;
    }
    return compare(items[a], items[c]) < 0 ? a : c;
}

// Swaps the `count` entries from `a` with the `count` from `b`, in order.
template <typename T> void swapRuns(std::span<T> items, std::size_t a, std::size_t b, std::size_t count) {
    using std::swap;
    for (std::size_t k = 0; k < count; ++k) {
        swap(items[a + k], items[b + k]);
    }
}

} // namespace detail

/// Sorts `items` in place as the original's C library `qsort` does (the 4.4BSD one), with `compare(a, b)` answering
/// negative, 0 or positive. Below 7 entries an insertion sort, which keeps equal entries in order; from 7 a pivot (the
/// middle entry, from 8 the median of the first, middle and last, past 40 the median of three such medians) swapped to
/// the front and a partition that gathers the entries equal to it at both ends, then moves them to the middle; a
/// partition that swapped nothing ends with the insertion sort. So from 7 entries which of equals comes first depends
/// on the whole list, as in the original.
template <typename T, typename Compare> void bsdQsort(std::span<T> items, Compare compare) {
    using std::swap;
    // The part of smaller keys is sorted by a recursive call, the part of greater keys by going round again, whatever
    // their sizes.
    while (true) {
        const std::size_t n = items.size();
        if (n < 7) {
            detail::insertionSort(items, compare);
            return;
        }
        // The pivot, swapped to the front.
        std::size_t pivot = n / 2;
        if (n > 7) {
            std::size_t low = 0;
            std::size_t high = n - 1;
            if (n > 40) {
                const std::size_t step = n / 8;
                low = detail::medianOfThree(items, low, low + step, low + (2 * step), compare);
                pivot = detail::medianOfThree(items, pivot - step, pivot, pivot + step, compare);
                high = detail::medianOfThree(items, high - (2 * step), high - step, high, compare);
            }
            pivot = detail::medianOfThree(items, low, pivot, high, compare);
        }
        swap(items[0], items[pivot]);
        // The partition: entries equal to the pivot gather behind it (up to `equalLow`) and at the end (from
        // `equalHigh` + 1); the front scan stops at a greater entry, the back scan at a smaller one, and the two swap.
        std::size_t equalLow = 1;
        std::size_t front = 1;
        std::size_t back = n - 1;
        std::size_t equalHigh = n - 1;
        bool swapped = false;
        while (true) {
            while (front <= back) {
                const int order = compare(items[front], items[0]);
                if (order > 0) {
                    break;
                }
                if (order == 0) {
                    swapped = true;
                    swap(items[equalLow], items[front]);
                    ++equalLow;
                }
                ++front;
            }
            while (front <= back) {
                const int order = compare(items[back], items[0]);
                if (order < 0) {
                    break;
                }
                if (order == 0) {
                    swapped = true;
                    swap(items[back], items[equalHigh]);
                    --equalHigh;
                }
                --back;
            }
            if (front > back) {
                break;
            }
            swap(items[front], items[back]);
            swapped = true;
            ++front;
            --back;
        }
        // Nothing swapped: the insertion sort finishes the list.
        if (!swapped) {
            detail::insertionSort(items, compare);
            return;
        }
        // The equal runs into the middle, then the smaller keys sorted and the greater ones next.
        std::size_t run = std::min(equalLow, front - equalLow);
        detail::swapRuns(items, 0, front - run, run);
        run = std::min(equalHigh - back, n - 1 - equalHigh);
        detail::swapRuns(items, front, n - run, run);
        const std::size_t smaller = front - equalLow;
        const std::size_t greater = equalHigh - back;
        if (smaller > 1) {
            bsdQsort(items.first(smaller), compare);
        }
        if (greater <= 1) {
            return;
        }
        items = items.last(greater);
    }
}

/// The keyed lists' comparator (`Cmp_KeyAscending`): −1 unless `b`'s key is at most `a`'s, then 1 unless `a`'s is at
/// most `b`'s, else 0; so a NaN key on either side answers −1.
/// @orig 0x00386860 Cmp_KeyAscending (unknown)
template <typename T> [[nodiscard]] int compareKeyAscending(const KeyedItem<T>& a, const KeyedItem<T>& b) {
    if (!(b.key <= a.key)) {
        return -1;
    }
    return a.key <= b.key ? 0 : 1;
}

/// Sorts a keyed list by its keys, smallest first (`SortByKeyAscending`): bsdQsort() with compareKeyAscending().
/// @orig 0x003868d0 SortByKeyAscending (unknown)
template <typename T> void sortByKeyAscending(std::span<KeyedItem<T>> items) {
    bsdQsort(items, compareKeyAscending<T>);
}

/// A keyed list of at most `Capacity` entries, filed in order, whose first is the one sortByKeyAscending() puts first:
/// how the original's target searches pick, filling a fixed list (their list functions stop filing when it is full, so
/// a candidate past it is never seen) and taking its first entry after the sort. Below 7 entries that is the earliest
/// of the smallest keys; from 7 the sort's partition decides. Research: docs/research/combat-targets.md#searches-coney
template <typename T, std::size_t Capacity> class KeyedList {
  public:
    /// Files `item` at `key` after the entries already filed; false, and nothing filed, once the list is full.
    bool add(T item, float key) {
        if (full()) {
            return false;
        }
        m_items[m_size] = KeyedItem<T>{.item = item, .key = key};
        ++m_size;
        return true;
    }

    /// Whether the list holds `Capacity` entries, where the original's list functions stop.
    [[nodiscard]] bool full() const { return m_size == Capacity; }

    /// How many entries are filed.
    [[nodiscard]] std::size_t size() const { return m_size; }

    /// Sorts the entries with sortByKeyAscending() and returns the first one's item, or `none` when nothing is filed.
    /// Called once per search, after the last add(): it sorts in place, and from 7 entries sorting a sorted list again
    /// can put another of equal keys first, which the original's searches (one sort each) never do.
    [[nodiscard]] T first(T none) {
        if (m_size == 0) {
            return none;
        }
        sortByKeyAscending(std::span<KeyedItem<T>>(m_items.data(), m_size));
        return m_items[0].item;
    }

  private:
    std::array<KeyedItem<T>, Capacity> m_items{}; // the filed entries come first, in filing order until first()
    std::size_t m_size = 0;                       // how many are filed
};

} // namespace coney
