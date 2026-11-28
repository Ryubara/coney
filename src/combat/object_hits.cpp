// SPDX-License-Identifier: GPL-3.0-or-later
#include "combat/object_hits.h"

namespace coney::combat {

// Stub for the test commit: no hit yet.
ObjectHitDamage objectHitDamage(const ObjectHitInput& /*input*/) { return {}; }

// Stub for the test commit: no reaction yet.
ObjectHitReaction objectHitReaction(int /*animSet*/, int /*objectKind*/, int /*weight*/) { return {}; }

} // namespace coney::combat
