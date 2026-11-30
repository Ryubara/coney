// SPDX-License-Identifier: GPL-3.0-or-later
// What a destroyed human lets go of (docs/research/characters/index.md#destroy).
#include "gamemodes/destroy_let_go.h"

#include <functional>

#include "human/human.h"
#include "world_objects/spawn_records.h"

namespace coney {

void letGoOnDestroy(human::Human& /*human*/, world_objects::SpawnRecords* /*records*/,
                    const std::function<void(double held)>& /*drop*/) {}

} // namespace coney
