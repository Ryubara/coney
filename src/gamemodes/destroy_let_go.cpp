// SPDX-License-Identifier: GPL-3.0-or-later
// What a destroyed human lets go of (docs/research/characters/index.md#destroy).
#include "gamemodes/destroy_let_go.h"

#include <functional>
#include <utility>

#include "human/human.h"
#include "world_objects/object_services.h"
#include "world_objects/spawn_records.h"

namespace coney {

void letGoOnDestroy(human::Human& human, world_objects::SpawnRecords* records,
                    const std::function<void(double held)>& drop) {
    // Only a world object (Object_AsWorldObject): a handle with no record is a hand emptied and nothing more.
    human::ScriptState& script = human.script();
    const double held = std::exchange(script.heldObject, world_objects::kNoObject);
    script.heldObjectName.clear();
    if (held != world_objects::kNoObject && records != nullptr && records->find(held) != nullptr) {
        if (drop) {
            drop(held);
        }
        static_cast<void>(records->destroy(held));
    }
    // Stand-ins: no player is destroyed (ai::AiHumans::destroy()), so the gear (Player_RemoveGear) has nothing to
    // do; Coney links no object to a human (+0x358, Human_ReleaseLinkedObject).
    human.releaseCarriedProps();
}

} // namespace coney
