// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/defeat.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace coney::ai {

namespace {

// The combat, mission and crime events a defeat counts (docs/references/statistics.md).
constexpr std::size_t kGangDefeated = 7;
constexpr std::size_t kBossDefeated = 1;
constexpr std::size_t kCopAssaulted = 4;
constexpr std::size_t kCivilianAssaulted = 2;
// The category of the bosses and big fighters (CfgChar +0x11b), and the story's game mode.
constexpr int kBossCategory = 13;
constexpr std::uint32_t kStoryMode = 0;

} // namespace

std::vector<DefeatStat> defeatStats(BrainType type, std::optional<int> category, std::uint32_t gameMode) {
    switch (type) {
    case BrainType::Gang: {
        std::vector<DefeatStat> stats{{.category = StatCategory::Combat, .event = kGangDefeated}};
        if (gameMode == kStoryMode && category == kBossCategory) {
            stats.push_back({.category = StatCategory::Mission, .event = kBossDefeated});
        }
        return stats;
    }
    case BrainType::Cop:
        return {{.category = StatCategory::Crime, .event = kCopAssaulted}};
    case BrainType::Civilian:
    case BrainType::Dealer:
        return {{.category = StatCategory::Crime, .event = kCivilianAssaulted}};
    case BrainType::Player:
    case BrainType::Warrior:
    case BrainType::CivilianDi:
        break;
    }
    return {};
}

} // namespace coney::ai
