// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/player_brain.h"

#include "ai/brain.h"

namespace coney::ai {

void dropLostTarget(Brain& /*player*/) {}

int scanNearEnemies(std::span<Brain* const> /*humans*/, Brain& /*player*/) { return 0; }

void updatePlayerBrain(std::span<Brain* const> /*humans*/, Brain& /*player*/, std::uint64_t /*nowMs*/) {}

CrewRange checkCrewInRange(Brain& /*chief*/, bool /*quiet*/, bool /*forced*/) { return CrewRange::Unchecked; }

void refreshCrewRange(Brain& /*chief*/, bool& /*outOfRange*/) {}

} // namespace coney::ai
