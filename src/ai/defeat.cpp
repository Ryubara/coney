// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/defeat.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace coney::ai {

std::vector<DefeatStat> defeatStats(BrainType /*type*/, std::optional<int> /*category*/, std::uint32_t /*gameMode*/) {
    return {};
}

} // namespace coney::ai
