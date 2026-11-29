// SPDX-License-Identifier: GPL-3.0-or-later
#include "gamemodes/landed_hits.h"

#include <algorithm>

namespace coney {

// The difference from his last count, then his count kept for the next step.
// @coney-only the held wear's landed-hit count (docs/research/objects.md#held-break)
int LandedHits::since(double handle, int landed) {
    const auto [seen, first] = m_landed.try_emplace(handle, landed);
    const int hits = first ? 0 : landed - seen->second;
    seen->second = landed;
    return hits;
}

// Each counted human not among `present` is dropped.
// @coney-only the held wear's landed-hit count (docs/research/objects.md#held-break)
void LandedHits::keepOnly(std::span<const double> present) {
    std::erase_if(m_landed,
                  [present](const auto& entry) { return std::ranges::find(present, entry.first) == present.end(); });
}

} // namespace coney
