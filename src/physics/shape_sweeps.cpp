// SPDX-License-Identifier: GPL-3.0-or-later
#include "physics/shape_sweeps.h"

namespace coney::physics {

// Stubs for the tests written first; the port replaces them.

bool sweepPointSphereRoots(SweepRoots& /*hits*/, anim::Vec3 /*point*/, anim::Vec3 /*move*/, anim::Vec3 /*centre*/,
                           float /*radius*/) {
    return false;
}

bool sweepCircles(float /*r1*/, float /*r2*/, float& /*t0*/, float& /*t1*/, anim::Vec3 /*c1*/, anim::Vec3 /*c2*/,
                  anim::Vec3 /*move*/, bool /*closingOnly*/) {
    return false;
}

bool intervalsSeparated(float& /*lo*/, float& /*hi*/, float /*maxT*/, float /*v*/, float /*a0*/, float /*a1*/,
                        float /*b0*/, float /*b1*/) {
    return true;
}

void perpendicularBasis(anim::Vec3 /*w*/, anim::Vec3& u, anim::Vec3& v) {
    u = anim::Vec3{};
    v = anim::Vec3{};
}

bool sweepRayCapsuleRoots(SweepRoots& /*hits*/, anim::Vec3 /*origin*/, anim::Vec3 /*direction*/, anim::Vec3 /*start*/,
                          anim::Vec3 /*axis*/, float /*radius*/) {
    return false;
}

bool sweepSphereSphere(Contact& /*contact*/, const Sphere& /*own*/, const Sphere& /*other*/, anim::Vec3 /*move*/) {
    return false;
}

bool sweepCapsuleCapsule(Contact& /*contact*/, const Capsule& /*own*/, const Capsule& /*other*/, anim::Vec3 /*move*/,
                         std::uint32_t /*otherTypeMask*/) {
    return false;
}

bool sweepSphereCapsule(Contact& /*contact*/, const Sphere& /*own*/, const Capsule& /*other*/, anim::Vec3 /*move*/) {
    return false;
}

bool sweepCapsuleSphere(Contact& /*contact*/, const Capsule& /*own*/, const Sphere& /*other*/, anim::Vec3 /*move*/) {
    return false;
}

bool sweepSphereSegment(Contact& /*contact*/, const Sphere& /*own*/, const Segment& /*other*/, anim::Vec3 /*move*/) {
    return false;
}

bool sweepSegmentSphere(Contact& /*contact*/, const Segment& /*own*/, const Sphere& /*other*/, anim::Vec3 /*move*/) {
    return false;
}

bool sweepSegmentSegment(Contact& /*contact*/, const Segment& /*own*/, const Segment& /*other*/, anim::Vec3 /*move*/) {
    return false;
}

bool sweepCapsuleSegment(Contact& /*contact*/, const Capsule& /*own*/, const Segment& /*other*/, anim::Vec3 /*move*/) {
    return false;
}

bool sweepSegmentCapsule(Contact& /*contact*/, const Segment& /*own*/, const Capsule& /*other*/, anim::Vec3 /*move*/) {
    return false;
}

} // namespace coney::physics
