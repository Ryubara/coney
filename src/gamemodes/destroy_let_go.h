// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>

// What a destroyed human lets go of before his credit and his removal (`Human_Destroy`, `0x0021c7c8`): the world
// object in his hand and his carried props (docs/research/characters/index.md#destroy).

namespace coney::human {
class Human;
} // namespace coney::human

namespace coney::world_objects {
class SpawnRecords;
} // namespace coney::world_objects

namespace coney {

/// What `human`, destroyed, lets go of: his hand is emptied; a held handle that names a world object's record
/// (`Object_AsWorldObject`) is dropped (`drop`, the play mode's drop from the hand) and its record then destroyed
/// (gone for good, as `ObjDestroy`), so it does not stay on the ground; a handle with no record is a hand emptied and
/// nothing more. Then his carried props are released (human::Human::releaseCarriedProps()). With no `records`, nothing
/// is dropped or destroyed. Research: docs/research/characters/index.md#destroy
/// @orig 0x0021c7c8 Human_Destroy (unknown)
void letGoOnDestroy(human::Human& human, world_objects::SpawnRecords* records,
                    const std::function<void(double held)>& drop);

} // namespace coney
