// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "ai/brain.h"
#include "warriors/player_stats.h"

// What a human's defeat is worth to the player who beat him (`Human_CreditDefeat`, `0x00230740`): the statistics
// events by the beaten human's brain type and class. Research: docs/research/characters/index.md#credit-defeat

namespace coney::ai {

/// One statistics event a defeat credits: its category and its index in that category's table, one count.
struct DefeatStat {
    StatCategory category = StatCategory::Combat;
    std::size_t event = 0;

    friend bool operator==(const DefeatStat&, const DefeatStat&) = default;
};

/// The events `Human_CreditDefeat` adds to the foe player's statistics for a human of brain type `type` whose class has
/// the `CfgChar` category `category` (`+0x11b`; nothing for none), in game mode `gameMode` (game state `+0x158`, 0 in
/// the story): a gang soldier (type 2) combat event 7, and in the story with category 13 (the bosses) mission event 1
/// too; a cop (type 1) crime event 4; a civilian or a dealer (types 4 and 5) crime event 2; any other type none.
/// @orig 0x00230740 Human_CreditDefeat (unknown)
[[nodiscard]] std::vector<DefeatStat> defeatStats(BrainType type, std::optional<int> category, std::uint32_t gameMode);

} // namespace coney::ai
