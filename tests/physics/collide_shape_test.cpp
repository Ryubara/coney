// SPDX-License-Identifier: GPL-3.0-or-later
// Shapes swept against the physics world's bodies (physics/physics_world.h): the sweep table's Unit 11 entries, a
// moving body's body pass (PhysicsBody_SweepHumanMask) and the shape query IPhysics_CollideShape with its option bits,
// from docs/research/physics-bodies.md's Unit 11 test ideas. Made-up bodies of capsules and spheres; owners are
// distinct tags.
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <variant>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "animation/anim_math.h"
#include "physics/body_sweep.h"
#include "physics/contact.h"
#include "physics/physics_world.h"
#include "physics/shapes.h"

using Catch::Approx;
using coney::anim::Vec3;
using namespace coney::physics;

namespace {

constexpr double kEps = 1e-5;
constexpr std::uint32_t kHuman = 0x40;

// A capsule record (r 0.35, h 1.8) standing at `base`.
ShapeId addCapsule(PhysicsWorld& world, Vec3 base) {
    ShapeRecord record = makeShape(ShapeType::Capsule);
    record.posed = Capsule{.base = base, .radius = 0.35F, .height = 1.8F};
    return world.addShapeRecord(record);
}

// A sphere record of `radius` at `centre`.
ShapeId addSphereAt(PhysicsWorld& world, Vec3 centre, float radius) {
    ShapeRecord record = makeShape(ShapeType::Sphere);
    record.posed = Sphere{.centre = centre, .radius = radius};
    return world.addShapeRecord(record);
}

// A listed body of owner `owner` and type mask `typeMask` with the shapes `shapes`, its flags `flags`.
BodyId addBody(PhysicsWorld& world, OwnerId owner, std::uint32_t typeMask, const std::vector<ShapeId>& shapes,
               std::uint32_t flags) {
    const BodyId id = world.createBodyForOwner(owner, typeMask);
    for (const ShapeId s : shapes) {
        world.addShape(id, s);
    }
    world.computeBounds(world.body(id).box, shapes.front());
    for (std::size_t i = 1; i < shapes.size(); ++i) {
        world.addShapeBounds(world.body(id).box, shapes[i]);
    }
    world.body(id).flags = flags;
    world.addBody(id);
    return id;
}

// The box a capsule at the origin sweeps moving 1 m along x.
Aabb sweptBox() { return Aabb{.min = {-0.35F, -0.35F, 0.0F}, .max = {1.35F, 0.35F, 1.8F}}; }

// A walking human mover at the origin (owner 1) and one capsule body ahead at x 0.9 (owner 2) with body flags
// `flags`, run through the body pass moving 1 m along x: how many contacts it gives.
std::size_t passCount(std::uint32_t flags, const BodyPassAsk& ask, std::uint32_t moverType = kHuman,
                      std::uint16_t moverShapeFlags = kShapeEnabled) {
    PhysicsWorld world;
    const ShapeId mine = addCapsule(world, Vec3{});
    world.shape(mine).flags = moverShapeFlags;
    const BodyId me = addBody(world, 1, moverType, {mine}, 0);
    std::ignore = addBody(world, 2, kHuman, {addCapsule(world, Vec3{0.9F, 0.0F, 0.0F})}, flags);
    ContactList list;
    world.sweepBodyPass(sweptBox(), me, mine, Vec3{1.0F, 0.0F, 0.0F}, ask, list);
    return list.sorted.size();
}

} // namespace

TEST_CASE("the world's sweep table holds the sphere, capsule and segment pairs", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-summary, confirmed (code)
    PhysicsWorld world;
    for (const ShapeType own : {ShapeType::Sphere, ShapeType::Capsule, ShapeType::Segment}) {
        for (const ShapeType other : {ShapeType::Sphere, ShapeType::Capsule, ShapeType::Segment}) {
            CHECK(static_cast<bool>(world.sweepTest(own, other)));
        }
    }
    // The capsule pair through the table reads the other body's type mask: 0x200 skips the heights.
    Contact c;
    const Shape mover = Capsule{.base = Vec3{0.0F, 0.0F, 2.0F}, .radius = 0.35F, .height = 1.8F};
    const Shape other = Capsule{.base = Vec3{1.0F, 0.0F, 0.0F}, .radius = 0.35F, .height = 1.8F};
    CHECK_FALSE(world.sweepTest(ShapeType::Capsule, ShapeType::Capsule)(c, mover, other, Vec3{0.5F, 0.0F, 0.0F}, 0x40));
    CHECK(world.sweepTest(ShapeType::Capsule, ShapeType::Capsule)(c, mover, other, Vec3{0.5F, 0.0F, 0.0F}, 0x200));
}

TEST_CASE("the body pass selects the bodies by the mover's mask", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-body-pass, confirmed (code); values: physics-bodies.md#u11-tests
    const BodyPassAsk walking;
    CHECK(passCount(0x4, walking) == 1);
    CHECK(passCount(0x40, walking) == 0);
    BodyPassAsk airborne;
    airborne.airborne = true;
    CHECK(passCount(0x40, airborne) == 1);
    CHECK(passCount(0x4, airborne) == 1);
    BodyPassAsk holding;
    holding.holding = true;
    CHECK(passCount(0x40, holding) == 1);
    // A charging capsule (shape flag 2) also meets CHARGETARGET bodies.
    CHECK(passCount(0x20, walking, kHuman, kShapeEnabled | kShapeFlag2) == 1);
    CHECK(passCount(0x20, walking) == 0);
    BodyPassAsk running;
    running.gait = 4;
    CHECK(passCount(0x40000, running) == 1);
    running.gait = 3;
    CHECK(passCount(0x40000, running) == 0);
    BodyPassAsk player;
    player.player = 1;
    CHECK(passCount(0x100000, player) == 1);
    CHECK(passCount(0x100000, walking) == 0);
    // A mover that is not a human: mask 2 alone.
    CHECK(passCount(0x2, walking, 1) == 1);
    CHECK(passCount(0x4, walking, 1) == 0);
}

TEST_CASE("the body pass gives one contact per body, the first shape of its chain that hits", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-body-pass, confirmed (code); values: physics-bodies.md#u11-tests
    PhysicsWorld world;
    const ShapeId mine = addCapsule(world, Vec3{});
    const BodyId me = addBody(world, 1, kHuman, {mine}, 0);
    const ShapeId far = addCapsule(world, Vec3{1.1F, 0.0F, 0.0F});
    const ShapeId near = addCapsule(world, Vec3{0.9F, 0.0F, 0.0F});
    std::ignore = addBody(world, 2, kHuman, {far, near}, 0x4);
    ContactList list;
    world.sweepBodyPass(sweptBox(), me, mine, Vec3{1.0F, 0.0F, 0.0F}, BodyPassAsk{}, list);
    REQUIRE(list.sorted.size() == 1);
    const Contact& c = *list.sorted.front();
    CHECK(c.halves[1].shapeId == far);
    CHECK(c.halves[1].ownerId == 2U);
    CHECK(c.halves[0].ownerId == 1U);
    CHECK(c.halves[0].shapeId == mine);
    CHECK(c.fraction == Approx(0.4).margin(kEps));
    CHECK_FALSE(c.triangle.has_value());
    // A switched-off shape is passed over for the next one.
    world.shape(far).flags = 0;
    list.clear();
    world.sweepBodyPass(sweptBox(), me, mine, Vec3{1.0F, 0.0F, 0.0F}, BodyPassAsk{}, list);
    REQUIRE(list.sorted.size() == 1);
    CHECK(list.sorted.front()->halves[1].shapeId == near);
    CHECK(list.sorted.front()->fraction == Approx(0.2).margin(kEps));
}

TEST_CASE("the body pass skips the mover's own group and the owners it refuses", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-body-pass, confirmed (code)
    PhysicsWorld world;
    const ShapeId mine = addCapsule(world, Vec3{});
    const BodyId me = addBody(world, 1, kHuman, {mine}, 0);
    const BodyId other = addBody(world, 2, kHuman, {addCapsule(world, Vec3{0.9F, 0.0F, 0.0F})}, 0x4);
    ContactList list;
    world.body(me).group = 3;
    world.body(other).group = 3;
    world.sweepBodyPass(sweptBox(), me, mine, Vec3{1.0F, 0.0F, 0.0F}, BodyPassAsk{}, list);
    CHECK(list.sorted.empty());
    world.body(other).group = 4;
    world.sweepBodyPass(sweptBox(), me, mine, Vec3{1.0F, 0.0F, 0.0F}, BodyPassAsk{}, list);
    CHECK(list.sorted.size() == 1);
    list.clear();
    BodyPassAsk refusing;
    refusing.accepts = [](OwnerId mover, OwnerId candidate) { return !(mover == 1 && candidate == 2); };
    world.sweepBodyPass(sweptBox(), me, mine, Vec3{1.0F, 0.0F, 0.0F}, refusing, list);
    CHECK(list.sorted.empty());
}

TEST_CASE("the shape query inserts every shape that hits and returns the nearest max", "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-collide-shape, confirmed (code); values: physics-bodies.md#u11-tests
    PhysicsWorld world;
    const ShapeId mine = addCapsule(world, Vec3{});
    const BodyId me = addBody(world, 1, kHuman, {mine}, 0);
    const ShapeId far = addCapsule(world, Vec3{1.1F, 0.0F, 0.0F});
    const ShapeId near = addCapsule(world, Vec3{0.9F, 0.0F, 0.0F});
    std::ignore = addBody(world, 2, kHuman, {far, near}, 0x4);
    CollideQuery q;
    q.body = me;
    q.shape = mine;
    q.options = kCollideBodies;
    q.max = 8;
    std::vector<Contact> out;
    REQUIRE(world.collideShape(out, q, Vec3{1.0F, 0.0F, 0.0F}) == 2);
    REQUIRE(out.size() == 2);
    CHECK(out[0].halves[1].shapeId == near);
    CHECK(out[0].fraction == Approx(0.2).margin(kEps));
    CHECK(out[1].halves[1].shapeId == far);
    out.clear();
    q.max = 1;
    REQUIRE(world.collideShape(out, q, Vec3{1.0F, 0.0F, 0.0F}) == 1);
    CHECK(out[0].halves[1].shapeId == near);
    // A given box away from the bodies finds none.
    out.clear();
    q.options = kCollideBodies | kCollideGivenBox;
    q.box = Aabb{.min = {10.0F, 10.0F, 10.0F}, .max = {11.0F, 11.0F, 11.0F}};
    CHECK(world.collideShape(out, q, Vec3{1.0F, 0.0F, 0.0F}) == 0);
}

TEST_CASE("the shape query's options drop its own owner, bodies without a flag and airborne owners",
          "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-collide-shape, confirmed (code); values: physics-bodies.md#u11-tests
    PhysicsWorld world;
    // Spheres, so the querying body's own shape meets itself at fraction 0.
    const ShapeId mine = addSphereAt(world, Vec3{}, 0.5F);
    const BodyId me = addBody(world, 1, 1, {mine}, 0);
    const BodyId other = addBody(world, 2, 1, {addSphereAt(world, Vec3{2.0F, 0.0F, 0.0F}, 0.5F)}, 0x4);
    CollideQuery q;
    q.body = me;
    q.shape = mine;
    q.options = kCollideBodies;
    q.max = 8;
    const Vec3 move{2.0F, 0.0F, 0.0F};
    std::vector<Contact> out;
    REQUIRE(world.collideShape(out, q, move) == 2);
    CHECK(out[0].halves[1].ownerId == 1U);
    CHECK(out[0].fraction == 0.0F);
    CHECK(out[1].fraction == Approx(0.5).margin(kEps));
    out.clear();
    q.options = kCollideBodies | kCollideIgnoredOwner;
    q.ignored = 1;
    REQUIRE(world.collideShape(out, q, move) == 1);
    CHECK(out[0].halves[1].ownerId == 2U);
    // Required flags 4 (BLOCKHUMANS): kept while the body has it.
    out.clear();
    q.options = kCollideBodies | kCollideIgnoredOwner | kCollideRequiredFlags;
    q.requiredFlags = 0x4;
    CHECK(world.collideShape(out, q, move) == 1);
    world.body(other).flags = 0x2;
    out.clear();
    CHECK(world.collideShape(out, q, move) == 0);
    world.body(other).flags = 0x4;
    // An airborne owner's body is dropped with the excluded state.
    q.options = kCollideBodies | kCollideIgnoredOwner | kCollideExcludedState;
    q.excludedState = 0x4000000;
    q.stateOf = [](OwnerId owner) -> std::uint64_t { return owner == 2 ? 0x4000000U : 0U; };
    out.clear();
    CHECK(world.collideShape(out, q, move) == 0);
    // The same group is skipped with or without 0x80; a refusing owner too.
    q.options = kCollideBodies | kCollideIgnoredOwner | 0x80;
    world.body(me).group = 5;
    world.body(other).group = 5;
    out.clear();
    CHECK(world.collideShape(out, q, move) == 0);
    q.options = kCollideBodies | kCollideIgnoredOwner;
    out.clear();
    CHECK(world.collideShape(out, q, move) == 0);
    world.body(other).group = 0;
    q.accepts = [](OwnerId /*mine*/, OwnerId theirs) { return theirs != 2; };
    out.clear();
    CHECK(world.collideShape(out, q, move) == 0);
}

TEST_CASE("the shape query sorts the level's contacts with the bodies', a body's first at an equal fraction",
          "[physics][sweeps]") {
    // Expected: physics-bodies.md#u11-collide-shape, confirmed (code); values: physics-bodies.md#u11-tests
    PhysicsWorld world;
    const ShapeId mine = addSphereAt(world, Vec3{}, 0.5F);
    const BodyId me = addBody(world, 1, 1, {mine}, 0);
    std::ignore = addBody(world, 2, 1, {addSphereAt(world, Vec3{2.0F, 0.0F, 0.0F}, 0.5F)}, 0x4);
    std::uint32_t optionsSeen = 0;
    world.meshSweep(ShapeType::Sphere) = [&](Contact& contact, const ShapeRecord& /*shape*/, Vec3 /*move*/,
                                             const Aabb& /*box*/, BodyId /*body*/, std::uint32_t options, float /*low*/,
                                             float /*high*/) {
        optionsSeen = options;
        contact.fraction = 0.5F;
        contact.triangle = 9;
        return true;
    };
    CollideQuery q;
    q.body = me;
    q.shape = mine;
    q.options = kCollideBodies | kCollideMesh | kCollideIgnoredOwner | 0x4;
    q.ignored = 1;
    q.max = 8;
    std::vector<Contact> out;
    REQUIRE(world.collideShape(out, q, Vec3{2.0F, 0.0F, 0.0F}) == 2);
    CHECK_FALSE(out[0].triangle.has_value());
    CHECK(out[0].halves[1].ownerId == 2U);
    REQUIRE(out[1].triangle.has_value());
    CHECK(out[1].halves[1].ownerId == kNoOwner);
    CHECK_FALSE(out[1].halves[1].shape);
    CHECK(optionsSeen == q.options);
}
