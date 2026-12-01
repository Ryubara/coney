// SPDX-License-Identifier: GPL-3.0-or-later
#include "human/human_contacts.h"

#include <optional>

#include "physics/body_sweep.h"
#include "physics/contact.h"
#include "physics/shape_sweeps.h"
#include "physics/shapes.h"

namespace coney::human {

namespace {

// Half of the move into the one met goes into his push-out (code 4).
constexpr float kPushShare = 0.5F;

} // namespace

std::optional<CapsuleContact> sweepCapsules(const UprightCapsule& mover, anim::Vec3 move, const UprightCapsule& other) {
    // The physics world's capsule pair, the other a human's body (its type mask has no 0x200, so the heights count).
    physics::Contact contact;
    const physics::Capsule own{.base = mover.feet, .radius = mover.radius, .height = mover.top};
    const physics::Capsule theirs{.base = other.feet, .radius = other.radius, .height = other.top};
    if (!physics::sweepCapsuleCapsule(contact, own, theirs, move, physics::kTypeHuman)) {
        return std::nullopt;
    }
    return CapsuleContact{.fraction = contact.fraction,
                          .normal = physics::xyz(contact.halves[1].normal),
                          .slide = physics::xyz(contact.slide),
                          .storesSlide = (contact.flags & physics::kContactStoreSlide) != 0};
}

std::optional<CapsuleContact> sweepCapsulesAtContact(const UprightCapsule& mover, anim::Vec3 move,
                                                     const UprightCapsule& other) {
    // stub for the failing test: the capsule pair, as Human::meetHumans() asks today.
    return sweepCapsules(mover, move, other);
}

anim::Vec3 contactPush(anim::Vec3 move, anim::Vec3 normal, float pushWeight) {
    const float into = anim::dot(move, normal);
    if (into >= 0.0F || pushWeight <= 0.0F) {
        return anim::Vec3{};
    }
    // (d · n) n is the part of the move into the one met; it points away from the mover, so he is pushed on.
    return anim::scale(normal, kPushShare * into / pushWeight);
}

} // namespace coney::human
