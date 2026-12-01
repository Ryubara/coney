// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <functional>
#include <optional>
#include <vector>

#include "animation/anim_math.h"

// What a walking human meets of another human: one upright capsule swept against another, and the push the contact
// gives the one met. Pure functions, so each rule can be tested on its own; Human::meetHumans() runs them over the
// step's humans.
// Research: docs/research/physics.md#human-contacts

namespace coney::human {

/// A human's capsule as another human's walking sweep meets it: upright from `feet` to `top` above them, of `radius`
/// (the shape's own radius, 0.35 × the scale, without the walking sphere's body factor).
struct UprightCapsule {
    anim::Vec3 feet;
    float top = 0.0F;
    float radius = 0.0F;
};

/// Where a capsule moving by `move` first meets a standing one: the fraction of the move (0 to 1) and the contact's
/// normal, across the ground from the one met to the mover.
struct CapsuleContact {
    float fraction = 0.0F;
    anim::Vec3 normal;
    anim::Vec3 slide;         ///< The start case's slide, kept as the mover's next push-out (`storesSlide`).
    bool storesSlide = false; ///< The contact's flag kContactStoreSlide: a capsule dropping onto another's head.
};

/// Sweeps `mover` by `move` against `other` as the original's capsule pair does (docs/research/physics-bodies.md
/// #u11-capsule-capsule): the circles across the ground must meet within the move and the heights overlap, tested
/// swapped (the other's feet with the mover's height); the fraction is the later of the two entries and the normal
/// the direction from the other to the mover at the **start** of the move. Already within reach, a move that goes in
/// is met at once and one that leaves is not; coming down onto the other from above is met at once with an upward
/// normal and a slide to keep (`storesSlide`). Two axes on top of each other, walking, are not met.
/// @coney-only Coney's humans are in no physics world: their upright capsules go through physics::sweepCapsuleCapsule
/// (0x00343cd8)
[[nodiscard]] std::optional<CapsuleContact> sweepCapsules(const UprightCapsule& mover, anim::Vec3 move,
                                                          const UprightCapsule& other);

/// Sweeps `mover` by `move` against `other` as Coney's walking contacts did before the capsule pair was ported: the
/// heights must overlap somewhere along the move (the mover's own, not swapped), the circles across the ground meet at
/// the first root within the move, and the normal is the direction from the other to the mover **at the contact**.
/// Already within reach, a move that goes in is met at once and one that leaves is not; two axes on top of each other,
/// or no move across the ground, meet nothing. **Coney's stand-in** for PhysicsSweep_CapsuleCapsule (0x00343cd8) in
/// Human::meetHumans() only, whose slide is Coney's own and was written for a contact normal: fed the pair's normal at
/// the start of the move it changed who the player's swings reach (#1779), and the original's resolution runs with the
/// body pass in the world's sweep (#1763).
/// @coney-only the walking contacts' stand-in for the capsule pair until #1763
/// (docs/research/physics.md#contacts-stand-in)
[[nodiscard]] std::optional<CapsuleContact> sweepCapsulesAtContact(const UprightCapsule& mover, anim::Vec3 move,
                                                                   const UprightCapsule& other);

/// The push a contact (code 4) adds to the pending push-out of the human met: half of the mover's move `move` into it,
/// along the `normal` (pointing at the mover), over the met human's push weight `pushWeight` (attribute 7: 1, or 1e9
/// while it must not move). The movers' weights (attribute 1, 82 for every human) cancel. Zero when the move does not
/// go in.
/// @orig 0x0033d9d8 PhysicsBody_ResolveContacts (unknown)
[[nodiscard]] anim::Vec3 contactPush(anim::Vec3 move, anim::Vec3 normal, float pushWeight);

/// Puts `items` in the order the original's physics world gives the bodies whose boxes overlap a query box
/// (docs/research/physics-bodies.md#u7-querybox): its list is sorted by each box's min x (`minX(item)`), and a query
/// from a body (`start`, that body's min x) first reads the list back from it towards the head, then on from it; a
/// query from none (`start` empty) reads it from the head. So with a start, the items whose box begins before it come
/// first, the nearest first, then the rest in x order; without, all in x order. **Coney's stand-in**: `items`
/// come in slot order, which stands in for the list's order of equal min x (the original's is the order its bodies
/// were last placed in), so going back equals come in reverse slot order; one beginning where the start does counts as
/// after it. Stable and deterministic.
/// @coney-only Coney's humans are in no physics world: this gives them the order of IPhysics_QueryBox (0x0033feb0)
template <class T, class MinX> void sortAsBoxQuery(std::vector<T>& items, std::optional<float> start, MinX minX) {
    // The list: x order, equals in slot order.
    std::ranges::stable_sort(items, std::ranges::less{}, minX);
    if (!start) {
        return;
    }
    // The walk back from the start reads the part before it from its end.
    const auto after = std::ranges::find_if(items, [&](const T& item) { return !(minX(item) < *start); });
    std::reverse(items.begin(), after);
}

} // namespace coney::human
