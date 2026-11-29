// SPDX-License-Identifier: GPL-3.0-or-later
// A sphere, capsule or segment swept against a resting shape (physics/shape_sweeps.h):
// docs/research/physics-bodies.md's Unit 11 test ideas, the kernels and the sweep table's pairs, with the original's
// quirks pinned (start-of-move normals, swapped heights, the untested circle exit, unsorted roots, the missed straight
// drop, the inward sphere-capsule normal). Capsules are r 0.35, h 1.8 unless a test says otherwise; made-up shapes
// only.
#include "physics/shape_sweeps.h"

#include <cstdint>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "animation/anim_math.h"
#include "physics/contact.h"
#include "physics/shapes.h"

using Catch::Approx;
using coney::anim::Vec3;
using namespace coney::physics;

namespace {

constexpr double kEps = 1e-5;

// A human-sized capsule standing at `base`.
Capsule capsuleAt(Vec3 base, float height = 1.8F) { return Capsule{.base = base, .radius = 0.35F, .height = height}; }

// Whether `v` is (x, y, z) within kEps.
bool near(const Vec4& v, double x, double y, double z) {
    return v.x == Approx(x).margin(kEps) && v.y == Approx(y).margin(kEps) && v.z == Approx(z).margin(kEps);
}

} // namespace

TEST_CASE("the point-sphere kernel appends both roots, smaller first, unclamped", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-tests, confirmed (code)
    SweepRoots away;
    REQUIRE(sweepPointSphereRoots(away, Vec3{2.0F, 0.0F, 0.0F}, Vec3{-4.0F, 0.0F, 0.0F}, Vec3{}, 1.0F));
    REQUIRE(away.count == 2);
    CHECK(away.t[0] == Approx(-0.75).margin(kEps));
    CHECK(away.t[1] == Approx(-0.25).margin(kEps));
    SweepRoots toward;
    REQUIRE(sweepPointSphereRoots(toward, Vec3{2.0F, 0.0F, 0.0F}, Vec3{4.0F, 0.0F, 0.0F}, Vec3{}, 1.0F));
    REQUIRE(toward.count == 2);
    CHECK(toward.t[0] == Approx(0.25).margin(kEps));
    CHECK(toward.t[1] == Approx(0.75).margin(kEps));
    // Within the radius at the start: one root, 0. A move under 1 mm: none.
    SweepRoots inside;
    REQUIRE(sweepPointSphereRoots(inside, Vec3{0.5F, 0.0F, 0.0F}, Vec3{4.0F, 0.0F, 0.0F}, Vec3{}, 1.0F));
    CHECK(inside.count == 1);
    CHECK(inside.t[0] == 0.0F);
    SweepRoots still;
    CHECK_FALSE(sweepPointSphereRoots(still, Vec3{2.0F, 0.0F, 0.0F}, Vec3{0.0005F, 0.0F, 0.0F}, Vec3{}, 1.0F));
    CHECK(still.count == 0);
}

TEST_CASE("a sphere swept into a sphere hits at the first touch with the normal of the start", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-sphere-sphere, confirmed (code); values: physics-bodies.md#u11-tests
    const Sphere other{.centre = Vec3{2.0F, 0.0F, 0.0F}, .radius = 0.5F};
    Contact c;
    c.flags = 0x77;
    REQUIRE(sweepSphereSphere(c, Sphere{.centre = Vec3{}, .radius = 0.5F}, other, Vec3{4.0F, 0.0F, 0.0F}));
    CHECK(c.fraction == Approx(0.25).margin(kEps));
    CHECK(near(c.halves[1].normal, -1.0, 0.0, 0.0));
    CHECK(near(c.halves[0].normal, 1.0, 0.0, 0.0));
    CHECK(near(c.point, 1.0, 0.0, 0.0));
    CHECK(c.point.w == 1.0F);
    CHECK(c.flags == 0U);
    // Glancing: the normal is the start's direction, not the contact's (-0.6, 0.8, 0).
    Contact g;
    REQUIRE(
        sweepSphereSphere(g, Sphere{.centre = Vec3{0.0F, 0.8F, 0.0F}, .radius = 0.5F}, other, Vec3{4.0F, 0.0F, 0.0F}));
    CHECK(g.fraction == Approx(0.35).margin(kEps));
    CHECK(near(g.point, 1.4, 0.8, 0.0));
    CHECK(near(g.halves[1].normal, -0.92848, 0.37139, 0.0));
    Contact miss;
    CHECK_FALSE(sweepSphereSphere(miss, Sphere{.centre = Vec3{0.0F, 1.2F, 0.0F}, .radius = 0.5F}, other,
                                  Vec3{4.0F, 0.0F, 0.0F}));
}

TEST_CASE("spheres already touching hit at fraction 0 whatever the move, and a tiny move never hits",
          "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-sphere-sphere, confirmed (code); values: physics-bodies.md#u11-tests
    Contact away;
    REQUIRE(sweepSphereSphere(away, Sphere{.centre = Vec3{}, .radius = 0.5F},
                              Sphere{.centre = Vec3{0.5F, 0.0F, 0.0F}, .radius = 0.5F}, Vec3{-1.0F, 0.0F, 0.0F}));
    CHECK(away.fraction == 0.0F);
    Contact tiny;
    CHECK_FALSE(sweepSphereSphere(tiny, Sphere{.centre = Vec3{}, .radius = 0.5F},
                                  Sphere{.centre = Vec3{2.0F, 0.0F, 0.0F}, .radius = 0.5F}, Vec3{0.0005F, 0.0F, 0.0F}));
}

TEST_CASE("two circles meet between their touching times, only when closing in with the flag", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-circles, confirmed (code); values: physics-bodies.md#u11-tests
    float t0 = 0.0F;
    float t1 = 0.0F;
    REQUIRE(sweepCircles(0.35F, 0.35F, t0, t1, Vec3{}, Vec3{1.0F, 0.0F, 0.0F}, Vec3{0.5F, 0.0F, 0.0F}, true));
    CHECK(t0 == Approx(0.6).margin(kEps));
    CHECK(t1 == Approx(3.4).margin(kEps));
    REQUIRE(sweepCircles(0.35F, 0.35F, t0, t1, Vec3{}, Vec3{0.5F, 0.0F, 0.0F}, Vec3{0.1F, 0.0F, 0.0F}, true));
    CHECK(t0 == 0.0F);
    CHECK(t1 == 1.0F);
    CHECK_FALSE(sweepCircles(0.35F, 0.35F, t0, t1, Vec3{}, Vec3{0.5F, 0.0F, 0.0F}, Vec3{-0.1F, 0.0F, 0.0F}, true));
    // Without the flag a move away still gives its (negative) times.
    REQUIRE(sweepCircles(0.35F, 0.35F, t0, t1, Vec3{}, Vec3{1.0F, 0.0F, 0.0F}, Vec3{-0.5F, 0.0F, 0.0F}, false));
    CHECK(t0 == Approx(-3.4).margin(kEps));
    CHECK(t1 == Approx(-0.6).margin(kEps));
}

TEST_CASE("a moving interval narrows the times it overlaps a fixed one, and says when they never do",
          "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-interval, confirmed (code); values: physics-bodies.md#u11-tests
    float lo = 0.0F;
    float hi = 1.0F;
    CHECK_FALSE(intervalsSeparated(lo, hi, 1.0F, 0.5F, 1.0F, 2.8F, -0.2F, 0.8F));
    CHECK(lo == Approx(0.4).margin(kEps));
    CHECK(hi == 1.0F);
    lo = 0.0F;
    hi = 1.0F;
    CHECK_FALSE(intervalsSeparated(lo, hi, 1.0F, -1.0F, 0.0F, 1.8F, 2.3F, 4.1F));
    CHECK(lo == Approx(0.5).margin(kEps));
    lo = 0.0F;
    hi = 1.0F;
    CHECK(intervalsSeparated(lo, hi, 1.0F, 0.0F, 1.0F, 2.8F, -1.0F, 0.5F));
    lo = 0.0F;
    hi = 1.0F;
    CHECK(intervalsSeparated(lo, hi, 1.0F, 0.5F, 2.0F, 3.8F, -1.0F, 0.8F));
    CHECK(lo == Approx(2.4).margin(kEps));
    // Overlapping and still: the times are reset to [0, 1].
    lo = 0.3F;
    hi = 0.7F;
    CHECK_FALSE(intervalsSeparated(lo, hi, 1.0F, 0.0F, 0.0F, 1.8F, 1.0F, 2.0F));
    CHECK(lo == 0.0F);
    CHECK(hi == 1.0F);
}

TEST_CASE("two capsules meet head-on where the circles touch, the normal from the start positions",
          "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-capsule-capsule, confirmed (code); values: physics-bodies.md#u11-tests
    const Capsule other = capsuleAt(Vec3{1.0F, 0.0F, 0.0F});
    Contact c;
    c.flags = 0x77;
    REQUIRE(sweepCapsuleCapsule(c, capsuleAt(Vec3{}), other, Vec3{0.5F, 0.0F, 0.0F}, 0x40));
    CHECK(c.fraction == Approx(0.6).margin(kEps));
    CHECK(near(c.halves[1].normal, -1.0, 0.0, 0.0));
    CHECK(near(c.halves[0].normal, 1.0, 0.0, 0.0));
    CHECK(near(c.point, 0.3, 0.0, 0.0));
    CHECK(c.flags == 0U);
    Contact g;
    REQUIRE(sweepCapsuleCapsule(g, capsuleAt(Vec3{0.0F, 0.4F, 0.0F}), other, Vec3{0.5F, 0.0F, 0.0F}, 0x40));
    CHECK(g.fraction == Approx(0.85109).margin(kEps));
    CHECK(near(g.halves[1].normal, -0.92848, 0.37139, 0.0));
}

TEST_CASE("capsules within reach meet at once only while closing in", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-start-case, confirmed (code); values: physics-bodies.md#u11-tests
    const Capsule other = capsuleAt(Vec3{0.5F, 0.0F, 0.0F});
    Contact c;
    REQUIRE(sweepCapsuleCapsule(c, capsuleAt(Vec3{}), other, Vec3{0.1F, 0.0F, 0.0F}, 0x40));
    CHECK(c.fraction == 0.0F);
    CHECK(near(c.halves[1].normal, -1.0, 0.0, 0.0));
    CHECK_FALSE(sweepCapsuleCapsule(c, capsuleAt(Vec3{}), other, Vec3{-0.1F, 0.0F, 0.0F}, 0x40));
    CHECK_FALSE(sweepCapsuleCapsule(c, capsuleAt(Vec3{}), other, Vec3{}, 0x40));
}

TEST_CASE("the capsule sweep tests the heights swapped, and skips them for a type mask with 0x200",
          "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-capsule-capsule, confirmed (code); values: physics-bodies.md#u11-tests
    const Vec3 move{0.5F, 0.0F, 0.0F};
    Contact c;
    CHECK_FALSE(
        sweepCapsuleCapsule(c, capsuleAt(Vec3{0.0F, 0.0F, 2.0F}), capsuleAt(Vec3{1.0F, 0.0F, 0.0F}), move, 0x40));
    // A short mover 1.5 m up beside a tall other: [1.5, 3.3] against [0, 1.0], no hit, though the true heights meet.
    CHECK_FALSE(
        sweepCapsuleCapsule(c, capsuleAt(Vec3{0.0F, 0.0F, 1.5F}, 1.0F), capsuleAt(Vec3{1.0F, 0.0F, 0.0F}), move, 0x40));
    // A tall mover beside a short other, whose true heights do not meet: [1.5, 2.5] against [0, 1.8], a hit.
    REQUIRE(
        sweepCapsuleCapsule(c, capsuleAt(Vec3{0.0F, 0.0F, 1.5F}), capsuleAt(Vec3{1.0F, 0.0F, 0.0F}, 1.0F), move, 0x40));
    CHECK(c.fraction == Approx(0.6).margin(kEps));
    CHECK(near(c.point, 0.3, 0.0, 1.5));
    // The other body's type mask with 0x200: no height test at all.
    Contact skipped;
    REQUIRE(sweepCapsuleCapsule(skipped, capsuleAt(Vec3{0.0F, 0.0F, 2.0F}), capsuleAt(Vec3{1.0F, 0.0F, 0.0F}), move,
                                0x200));
    CHECK(skipped.fraction == Approx(0.6).margin(kEps));
}

TEST_CASE("the capsule sweep reports the later entry without testing the circles' exit", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-capsule-capsule, confirmed (code); values: physics-bodies.md#u11-tests
    Contact rising;
    REQUIRE(sweepCapsuleCapsule(rising, capsuleAt(Vec3{0.0F, 0.0F, -2.4F}), capsuleAt(Vec3{1.0F, 0.0F, 0.0F}),
                                Vec3{0.5F, 0.0F, 1.0F}, 0x40));
    CHECK(rising.fraction == Approx(0.6).margin(kEps));
    // The circles touch over [0.033, 0.5], the heights from 0.6: a contact at 0.6 with the axes 1.0 m apart.
    Contact late;
    REQUIRE(sweepCapsuleCapsule(late, capsuleAt(Vec3{-0.8F, 0.0F, -2.4F}), capsuleAt(Vec3{}), Vec3{3.0F, 0.0F, 1.0F},
                                0x40));
    CHECK(late.fraction == Approx(0.6).margin(kEps));
    CHECK(near(late.halves[1].normal, -1.0, 0.0, 0.0));
    CHECK(near(late.point, 1.0, 0.0, -1.8));
    // Coming down from outside reach: the circles' entry, the start normal, no flags.
    Contact down;
    REQUIRE(sweepCapsuleCapsule(down, capsuleAt(Vec3{1.0F, 0.0F, 2.0F}), capsuleAt(Vec3{}), Vec3{-0.5F, 0.0F, -0.5F},
                                0x40));
    CHECK(down.fraction == Approx(0.6).margin(kEps));
    CHECK(near(down.halves[1].normal, 1.0, 0.0, 0.0));
    CHECK(down.flags == 0U);
}

TEST_CASE("a capsule coming down onto another's head takes the start case: normal up, a slide, flags 2",
          "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-start-case, confirmed (code); values: physics-bodies.md#u11-tests
    const Capsule below = capsuleAt(Vec3{});
    Contact c;
    REQUIRE(sweepCapsuleCapsule(c, capsuleAt(Vec3{0.3F, 0.0F, 1.7F}), below, Vec3{0.0F, 0.0F, -0.2F}, 0x40));
    CHECK(c.fraction == 0.0F);
    CHECK(near(c.halves[1].normal, 0.0, 0.0, 1.0));
    CHECK(near(c.halves[0].normal, 0.0, 0.0, -1.0));
    CHECK(near(c.slide, 0.225, 0.0, 0.0));
    CHECK(c.flags == kContactStoreSlide);
    CHECK(near(c.point, 0.3, 0.0, 1.7));
    // Axes on top of each other: across the move, else along y; the same with the other's type mask 0x200.
    Contact onTop;
    REQUIRE(sweepCapsuleCapsule(onTop, capsuleAt(Vec3{0.0F, 0.0F, 1.7F}), below, Vec3{0.0F, 0.0F, -0.2F}, 0x40));
    CHECK(near(onTop.slide, 0.0, 0.375, 0.0));
    Contact across;
    REQUIRE(sweepCapsuleCapsule(across, capsuleAt(Vec3{0.0F, 0.0F, 1.7F}), below, Vec3{0.1F, 0.0F, -0.2F}, 0x200));
    CHECK(near(across.slide, 0.375, 0.0, 0.0));
    // Entering the heights later: the start case still, as it reads the circles' entry.
    Contact later;
    REQUIRE(sweepCapsuleCapsule(later, capsuleAt(Vec3{0.3F, 0.0F, 2.0F}), below, Vec3{0.0F, 0.0F, -0.5F}, 0x40));
    CHECK(later.fraction == Approx(0.4).margin(kEps));
    CHECK(near(later.point, 0.3, 0.0, 1.8));
    CHECK(near(later.slide, 0.225, 0.0, 0.0));
    CHECK(later.flags == kContactStoreSlide);
}

TEST_CASE("the perpendicular basis takes the larger horizontal component", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-basis, confirmed (code); values: physics-bodies.md#u11-tests
    Vec3 u;
    Vec3 v;
    perpendicularBasis(Vec3{0.0F, 1.0F, 0.0F}, u, v);
    CHECK(u.z == Approx(-1.0).margin(kEps));
    CHECK(v.x == Approx(-1.0).margin(kEps));
    perpendicularBasis(Vec3{0.6F, 0.8F, 0.0F}, u, v);
    CHECK(u.z == Approx(-1.0).margin(kEps));
    CHECK(v.x == Approx(-0.8).margin(kEps));
    CHECK(v.y == Approx(0.6).margin(kEps));
    perpendicularBasis(Vec3{0.0F, 0.0F, 1.0F}, u, v);
    CHECK(u.x == Approx(-1.0).margin(kEps));
    CHECK(v.y == Approx(-1.0).margin(kEps));
}

TEST_CASE("the ray-capsule kernel negates a straight drop's entry and stores roots out of time order",
          "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-sphere-capsule-kernel, confirmed (code); values: physics-bodies.md#u11-tests
    // The capsule of a sphere r 0.1 against the human capsule: around (0, 0, 0.35) up 1.1, radius 0.45.
    const Vec3 start{0.0F, 0.0F, 0.35F};
    const Vec3 axis{0.0F, 0.0F, 1.1F};
    SweepRoots drop;
    REQUIRE(sweepRayCapsuleRoots(drop, Vec3{0.1F, 0.0F, 3.0F}, Vec3{0.0F, 0.0F, -2.0F}, start, axis, 0.45F));
    REQUIRE(drop.count == 2);
    CHECK(drop.t[0] == Approx(1.54437).margin(kEps));
    CHECK(drop.t[1] == Approx(-0.55563).margin(kEps));
    SweepRoots side;
    REQUIRE(sweepRayCapsuleRoots(side, Vec3{-1.0F, 0.0F, 1.0F}, Vec3{1.0F, 0.0F, 0.0F}, start, axis, 0.45F));
    REQUIRE(side.count == 2);
    CHECK(side.t[0] == Approx(0.55).margin(kEps));
    CHECK(side.t[1] == Approx(1.45).margin(kEps));
    SweepRoots order;
    REQUIRE(sweepRayCapsuleRoots(order, Vec3{-0.3F, 0.0F, -0.5F}, Vec3{1.2F, 0.0F, 2.4F}, start, axis, 0.45F));
    REQUIRE(order.count == 2);
    CHECK(order.t[0] == Approx(0.625).margin(kEps));
    CHECK(order.t[1] == Approx(0.17089).margin(kEps));
}

TEST_CASE("a sphere swept into a capsule takes the first stored root, its normal pointing into the capsule",
          "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-sphere-capsule, confirmed (code); values: physics-bodies.md#u11-tests
    const Capsule capsule = capsuleAt(Vec3{});
    const Vec3 alongX{1.0F, 0.0F, 0.0F};
    auto at = [&](Vec3 centre, Vec3 move, Contact& c) {
        return sweepSphereCapsule(c, Sphere{.centre = centre, .radius = 0.1F}, capsule, move);
    };
    Contact side;
    REQUIRE(at(Vec3{-1.0F, 0.0F, 1.0F}, alongX, side));
    CHECK(side.fraction == Approx(0.55).margin(kEps));
    CHECK(near(side.halves[1].normal, 0.99504, 0.0, -0.09950));
    CHECK(near(side.halves[0].normal, -0.99504, 0.0, 0.09950));
    CHECK(near(side.point, -0.45, 0.0, 1.0));
    CHECK(side.flags == 0U);
    Contact c;
    REQUIRE(at(Vec3{-1.0F, 0.3F, 1.0F}, alongX, c));
    CHECK(c.fraction == Approx(0.66459).margin(kEps));
    REQUIRE(at(Vec3{-1.0F, 0.0F, 1.6F}, alongX, c));
    CHECK(c.fraction == Approx(0.57574).margin(kEps));
    REQUIRE(at(Vec3{-1.0F, 0.0F, -0.05F}, alongX, c));
    CHECK(c.fraction == Approx(0.79384).margin(kEps));
    CHECK_FALSE(at(Vec3{-1.0F, 0.0F, 2.0F}, alongX, c));
    // Starting inside: only an exit within the move hits.
    CHECK_FALSE(at(Vec3{0.0F, 0.0F, 1.0F}, Vec3{0.2F, 0.0F, 0.0F}, c));
    Contact inside;
    REQUIRE(at(Vec3{0.0F, 0.0F, 1.0F}, alongX, inside));
    CHECK(inside.fraction == Approx(0.45).margin(kEps));
    CHECK(near(inside.halves[1].normal, 0.0, 0.0, -1.0));
    // Straight down from above is missed; a slight tilt is met.
    CHECK_FALSE(at(Vec3{0.1F, 0.0F, 3.0F}, Vec3{0.0F, 0.0F, -2.0F}, c));
    REQUIRE(at(Vec3{0.1F, 0.0F, 3.0F}, Vec3{0.01F, 0.0F, -2.0F}, c));
    CHECK(c.fraction == Approx(0.55628).margin(kEps));
    REQUIRE(at(Vec3{0.1F, 0.0F, -1.0F}, Vec3{0.0F, 0.0F, 2.0F}, c));
    CHECK(c.fraction == Approx(0.45563).margin(kEps));
    // The first stored root, the side's exit, though the bottom entry comes first.
    REQUIRE(at(Vec3{-0.3F, 0.0F, -0.5F}, Vec3{1.2F, 0.0F, 2.4F}, c));
    CHECK(c.fraction == Approx(0.625).margin(kEps));
    REQUIRE(at(Vec3{-0.3F, 0.0F, -0.5F}, Vec3{0.6F, 0.0F, 1.2F}, c));
    CHECK(c.fraction == Approx(0.34177).margin(kEps));
}

TEST_CASE("a moving capsule against a sphere is the sphere moving the other way, halves swapped", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-mirrors, confirmed (code); values: physics-bodies.md#u11-tests
    Contact c;
    REQUIRE(sweepCapsuleSphere(c, capsuleAt(Vec3{}), Sphere{.centre = Vec3{-1.0F, 0.0F, 1.0F}, .radius = 0.1F},
                               Vec3{-1.0F, 0.0F, 0.0F}));
    CHECK(c.fraction == Approx(0.55).margin(kEps));
    CHECK(near(c.halves[0].normal, 0.99504, 0.0, -0.09950));
    CHECK(near(c.halves[1].normal, -0.99504, 0.0, 0.09950));
    CHECK(near(c.point, -0.45, 0.0, 1.0));
}

TEST_CASE("a sphere swept past a segment hits at the closest approach, not the first touch", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-sphere-segment, confirmed (code); values: physics-bodies.md#u11-tests
    const Segment bar{.start = Vec3{-1.0F, 0.0F, 0.0F}, .end = Vec3{1.0F, 0.0F, 0.0F}, .radius = 0.05F};
    const Vec3 move{0.0F, 2.0F, 0.0F};
    Contact c;
    c.flags = 0x77;
    REQUIRE(sweepSphereSegment(c, Sphere{.centre = Vec3{0.0F, -1.0F, 0.0F}, .radius = 0.1F}, bar, move));
    CHECK(c.fraction == Approx(0.5).margin(kEps));
    CHECK(c.depth == Approx(0.0).margin(kEps));
    CHECK(near(c.halves[0].normal, 0.0, 1.0, 0.0));
    CHECK(near(c.halves[1].normal, 0.0, -1.0, 0.0));
    CHECK(near(c.point, 0.0, 0.0, 0.0));
    CHECK(c.flags == 0U);
    REQUIRE(sweepSphereSegment(c, Sphere{.centre = Vec3{0.0F, -1.0F, 0.1F}, .radius = 0.1F}, bar, move));
    CHECK(c.fraction == Approx(0.5).margin(kEps));
    CHECK(c.depth == Approx(0.1).margin(kEps));
    CHECK_FALSE(sweepSphereSegment(c, Sphere{.centre = Vec3{0.0F, -1.0F, 0.2F}, .radius = 0.1F}, bar, move));
    // The segment moving instead: the same fraction, the halves swapped.
    Contact m;
    REQUIRE(
        sweepSegmentSphere(m, bar, Sphere{.centre = Vec3{0.0F, -1.0F, 0.0F}, .radius = 0.1F}, Vec3{0.0F, -2.0F, 0.0F}));
    CHECK(m.fraction == Approx(0.5).margin(kEps));
    CHECK(near(m.halves[0].normal, 0.0, -1.0, 0.0));
    CHECK(near(m.halves[1].normal, 0.0, 1.0, 0.0));
    CHECK(near(m.point, 0.0, 0.0, 0.0));
}

TEST_CASE("the segment pairs are static overlaps that leave the slot's fraction and flags", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-mirrors, confirmed (code); values: physics-bodies.md#u11-tests
    const Segment bar{.start = Vec3{-1.0F, 0.0F, 1.0F}, .end = Vec3{1.0F, 0.0F, 1.0F}, .radius = 0.05F};
    const Vec3 away{0.0F, 50.0F, 0.0F};
    Contact c;
    c.fraction = 7.0F;
    c.flags = 0x55;
    REQUIRE(sweepSegmentCapsule(c, bar, capsuleAt(Vec3{}), away));
    CHECK(c.fraction == 7.0F);
    CHECK(c.flags == 0x55U);
    REQUIRE(sweepCapsuleSegment(c, capsuleAt(Vec3{}), bar, away));
    CHECK(c.fraction == 7.0F);
    REQUIRE(sweepSegmentSegment(
        c, bar, Segment{.start = Vec3{0.0F, -1.0F, 1.0F}, .end = Vec3{0.0F, 1.0F, 1.0F}, .radius = 0.05F}, away));
    CHECK(c.flags == 0x55U);
    CHECK_FALSE(sweepSegmentCapsule(c, bar, capsuleAt(Vec3{3.0F, 0.0F, 0.0F}), away));
}
