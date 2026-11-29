// SPDX-License-Identifier: GPL-3.0-or-later
#include "world_objects/melee_weapons.h"

namespace coney::world_objects {

ContactWear contactWear(const ContactWearInput& /*input*/) { return {}; }

MeleeBreak meleeWeaponBreak(const MeleeBreakInput& /*input*/, GameRandom* /*random*/) { return {}; }

} // namespace coney::world_objects
