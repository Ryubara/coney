// SPDX-License-Identifier: GPL-3.0-or-later
#include "gamemodes/landed_hits.h"

namespace coney {

int LandedHits::since(double handle, int landed) {
    const auto [seen, first] = m_landed.try_emplace(handle, landed);
    const int hits = first ? 0 : landed - seen->second;
    seen->second = landed;
    return hits;
}

void LandedHits::keepOnly(std::span<const double> /*present*/) {}

} // namespace coney
