// SPDX-License-Identifier: GPL-3.0-or-later
// Loose objects in flight (world_objects/loose_objects.h): the settle's eased turn and its target, the bodies' reach,
// and a dropped object's fall, bounce, settle and stop over a synthetic flat floor at z = 0; the wear by class (a
// thrown bottle's break on its first contact, a trash can's on any), the impacts' reports and a fade piece's landing.
#include "world_objects/loose_objects.h"

#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "animation/anim_math.h"
#include "world_objects/object_types.h"

using Catch::Approx;
using coney::anim::Quat;
using coney::anim::Vec3;
using coney::world_objects::LooseObject;
using coney::world_objects::LooseObjects;
using coney::world_objects::LooseShape;
using coney::world_objects::ObjectType;
using coney::world_objects::RayContact;
using coney::world_objects::settleAxis;
using coney::world_objects::settleTarget;
using coney::world_objects::SettleTurn;

namespace {

// A turn of `angle` radians about the unit axis `axis`.
Quat turn(Vec3 axis, float angle) {
    const float s = std::sin(angle / 2.0F);
    return Quat{axis.x * s, axis.y * s, axis.z * s, std::cos(angle / 2.0F)};
}

// `v` turned by `q`, through the rotation matrix.
Vec3 rotated(Quat q, Vec3 v) { return coney::anim::transformDirection(coney::anim::matrixFromQuat(q), v); }

// The level: a flat floor at z = 0, met by a ray going down from above it.
std::optional<RayContact> floorRay(Vec3 origin, Vec3 direction, float length) {
    if (direction.z >= 0.0F || origin.z < 0.0F) {
        return std::nullopt;
    }
    const float distance = origin.z / -direction.z;
    if (distance > length) {
        return std::nullopt;
    }
    return RayContact{.distance = distance, .normal = {0, 0, 1}, .body = false};
}

constexpr int kAxisZ = 4;
constexpr int kAxisXZ = 5;
constexpr int kAxisXZRound = 13;

// A synthetic brick type: an OBB 0.07 × 0.21 × 0.10 m, settling on x or z, restitution 0.1.
ObjectType brickType() {
    ObjectType type;
    type.name = "dyn_test_brick";
    type.bodyShape = coney::world_objects::kBodyBox;
    type.bodySize = {0.07F, 0.21F, 0.10F};
    type.axis = kAxisXZ;
    type.restitution = 0.1F;
    return type;
}

} // namespace

TEST_CASE("a settle's progress accelerates from rest and ends on its 11th tick", "[world_objects][physics]") {
    SettleTurn settle{.start = {}, .end = turn({1, 0, 0}, std::numbers::pi_v<float> / 2.0F)};
    for (int n = 1; n <= 10; ++n) {
        REQUIRE_FALSE(settle.tick());
        // From rest, t after n ticks is 0.01 n (n - 1).
        CHECK(settle.t == Approx(0.01F * static_cast<float>(n * (n - 1))).margin(1e-5));
    }
    CHECK(settle.tick());
    CHECK(settle.t == 1.0F);
    CHECK(std::fabs(coney::anim::dot(settle.rotation(), settle.end)) == Approx(1.0F));
}

TEST_CASE("a settle turns onto the nearest face its axis byte allows", "[world_objects][physics]") {
    const Vec3 up{0, 0, 1};
    SECTION("no allowed axis: no settle") {
        CHECK_FALSE(settleAxis({}, up, 0).has_value());
        CHECK(settleTarget(turn({1, 0, 0}, 0.3F), up, 0) == turn({1, 0, 0}, 0.3F));
    }
    SECTION("Z: the local z axis comes up") {
        const Vec3 z = rotated(settleTarget(turn({1, 0, 0}, 0.5F), up, kAxisZ), {0, 0, 1});
        CHECK(z.z == Approx(1.0F).margin(1e-5));
    }
    SECTION("an axis pointing away lines up its negative direction (the turn wrapped to 90 degrees)") {
        const Vec3 z = rotated(settleTarget(turn({1, 0, 0}, 2.8F), up, kAxisZ), {0, 0, 1});
        CHECK(z.z == Approx(-1.0F).margin(1e-5));
    }
    SECTION("the axis nearest by its positive direction wins, not the most nearly vertical") {
        // Upside down but for a 0.2 rad tilt about y: z points almost straight down and x lies nearly flat, a little
        // up. x has the smaller angle to the normal, so it is turned up through nearly 90 degrees.
        const Quat downish = turn({0, 1, 0}, std::numbers::pi_v<float> + 0.2F);
        CHECK(rotated(downish, {1, 0, 0}).z > 0.0F);
        CHECK(rotated(downish, {0, 0, 1}).z < -0.9F);
        CHECK(settleAxis(downish, up, kAxisXZ) == 0);
        CHECK(rotated(settleTarget(downish, up, kAxisXZ), {1, 0, 0}).z == Approx(1.0F).margin(1e-5));
    }
    SECTION("a _ROUND type settles like its plain axes") {
        const Quat tilted = turn(coney::anim::normalise(Vec3{1, 1, 0}), 1.1F);
        CHECK(settleTarget(tilted, up, kAxisXZRound) == settleTarget(tilted, up, kAxisXZ));
    }
}

TEST_CASE("a body's reach follows its shape and turn", "[world_objects][physics]") {
    const LooseShape box = LooseShape::of(brickType());
    CHECK(box.reach({}, {0, 0, 1}) == Approx(0.05F));
    CHECK(box.reach({}, {0, -1, 0}) == Approx(0.105F));
    const float s = std::numbers::sqrt2_v<float> / 2.0F;
    CHECK(box.reach(turn({1, 0, 0}, std::numbers::pi_v<float> / 4.0F), {0, 0, -1}) ==
          Approx((0.105F * s) + (0.05F * s)));
    ObjectType ball;
    ball.bodyShape = coney::world_objects::kBodySphere;
    ball.bodySize = {0.3F, 0.3F, 0.3F};
    CHECK(LooseShape::of(ball).reach(turn({0, 0, 1}, 1.0F), {0, 0, -1}) == Approx(0.15F));
    CHECK(LooseShape::of(ObjectType{}).reach({}, {0, 0, -1}) == 0.0F);
}

TEST_CASE("a dropped brick falls, bounces once, settles and stops on its next floor contact",
          "[world_objects][physics]") {
    LooseObjects objects;
    // Dropped tilted 15 degrees about x, with no velocity.
    objects.start(7, Vec3{1, 2, 1.18F}, turn({1, 0, 0}, std::numbers::pi_v<float> / 12.0F),
                  LooseObjects::Kind::of(brickType()));
    const LooseObject* brick = objects.find(7);
    REQUIRE(brick != nullptr);

    // The first update lasts 1/60 s; later ones 1/30 s, each taking 15.68 / 30 m/s off the vertical velocity.
    objects.step(floorRay);
    CHECK(brick->velocity.z == Approx(-15.68F / 60.0F));
    objects.step(floorRay);
    CHECK(brick->velocity.z == Approx(-15.68F / 60.0F - 15.68F / 30.0F));
    CHECK(brick->interval() == 2);

    // Falls until the floor: the first contact starts a settle and bounces it up with e = 0.1, scaled by 0.98.
    float before = brick->velocity.z;
    int steps = 2;
    while (!brick->settling && steps < 100) {
        before = brick->velocity.z;
        objects.step(floorRay);
        ++steps;
    }
    REQUIRE(brick->settling);
    CHECK(brick->airborne);
    const float impact = before - (15.68F / 30.0F);
    CHECK(brick->velocity.z == Approx(-impact * 0.1F * 0.98F));
    CHECK(objects.settlesInUse() == 1);

    // While it settles each update lasts 1/60 s, and nothing else touches the floor.
    for (int i = 0; i < 5; ++i) {
        const float vz = brick->velocity.z;
        objects.step(floorRay);
        REQUIRE(brick != nullptr);
        CHECK(brick->velocity.z == Approx(vz - (15.68F / 60.0F)));
        CHECK(brick->airborne);
    }
    // The 11th tick ended the settle; later updates last 1/30 s again, and the next floor contact stops it.
    CHECK(brick->settled);
    CHECK_FALSE(brick->settling);
    std::optional<LooseObject> rested;
    for (int i = 0; i < 10 && !rested; ++i) {
        const float vz = brick->velocity.z;
        objects.step(floorRay, [&rested](double handle, const LooseObject& object) {
            CHECK(handle == 7);
            rested = object;
        });
        if (!rested) {
            CHECK(brick->velocity.z == Approx(vz - (15.68F / 30.0F)));
        }
    }
    REQUIRE(rested.has_value());
    if (!rested) {
        return;
    }
    CHECK(objects.find(7) == nullptr);
    CHECK(rested->grounded);
    CHECK_FALSE(rested->airborne);
    CHECK_FALSE(rested->settled);
    CHECK(rested->velocity == Vec3{});
    CHECK(rested->interval() == 20);
    // Flat on its face, its origin at the floor + its half-height + the 0.01 m back-off.
    CHECK(rotated(rested->rotation, {0, 0, 1}).z == Approx(1.0F).margin(1e-4));
    CHECK(rested->position.z == Approx(0.05F + LooseObjects::kBackOff).margin(1e-4));
    CHECK(rested->position.x == Approx(1.0F));
    CHECK(rested->position.y == Approx(2.0F));
}

TEST_CASE("an object whose type has no settle axes never settles", "[world_objects][physics]") {
    LooseObjects objects;
    ObjectType chair = brickType();
    chair.axis = 0;
    objects.start(3, Vec3{0, 0, 1.0F}, {}, LooseObjects::Kind::of(chair));
    for (int i = 0; i < 60; ++i) {
        objects.step(floorRay);
    }
    const LooseObject* object = objects.find(3);
    REQUIRE(object != nullptr);
    CHECK(object->airborne);
    CHECK_FALSE(object->settling);
    CHECK_FALSE(object->settled);
    CHECK(object->position.z >= 0.05F);
}

TEST_CASE("a wall bounces a flying object with no friction and no settle", "[world_objects][physics]") {
    LooseObjects objects;
    objects.start(4, Vec3{0, 0, 5.0F}, {}, LooseObjects::Kind{.axisMask = kAxisZ, .restitution = 0.1F, .shape = {}},
                  Vec3{6.0F, 1.0F, 0});
    const auto wall = [](Vec3 origin, Vec3 direction, float length) -> std::optional<RayContact> {
        if (origin.x > 1.0F || direction.x <= 0.0F) {
            return std::nullopt;
        }
        const float distance = (1.0F - origin.x) / direction.x;
        if (distance > length) {
            return std::nullopt;
        }
        return RayContact{.distance = distance, .normal = {-1, 0, 0}};
    };
    for (int i = 0; i < 6; ++i) {
        objects.step(wall);
    }
    const LooseObject* object = objects.find(4);
    REQUIRE(object != nullptr);
    CHECK(object->velocity.x == Approx(-6.0F * 0.1F));
    CHECK(object->velocity.y == Approx(1.0F));
    CHECK(object->position.x < 1.0F);
    CHECK_FALSE(object->settling);
}

TEST_CASE("with every settle slot busy a landing starts no settle; removing an object frees its slot",
          "[world_objects][physics]") {
    LooseObjects objects;
    for (int i = 0; i < 65; ++i) {
        objects.start(100 + i, Vec3{static_cast<float>(i), 0, 0.005F}, {},
                      LooseObjects::Kind{.axisMask = kAxisZ, .shape = {}});
    }
    objects.step(floorRay);
    objects.step(floorRay);
    int settling = 0;
    for (const auto& [handle, object] : objects.all()) {
        settling += object.settling ? 1 : 0;
    }
    CHECK(settling == static_cast<int>(LooseObjects::kSettleSlots));
    CHECK(objects.settlesInUse() == LooseObjects::kSettleSlots);
    objects.remove(100);
    CHECK(objects.find(100) == nullptr);
    CHECK(objects.settlesInUse() == LooseObjects::kSettleSlots - 1);
}

TEST_CASE("a thrown bottle breaks on its first contact; dropped, or of another class, it does not",
          "[world_objects][physics][throw]") {
    // A synthetic bottle: class thrown_weapon, one hit, no second counter.
    ObjectType bottle = brickType();
    bottle.className = "thrown_weapon";
    bottle.value = 1;
    const Vec3 velocity{0.0F, 6.0F, 0.0F};
    constexpr double kThrower = 228;

    LooseObjects objects;
    objects.start(1, Vec3{0, 0, 1.0F}, {}, LooseObjects::Kind::of(bottle), velocity, {}, kThrower);
    REQUIRE(objects.find(1)->thrown);
    std::optional<LooseObject> broke;
    double brokeHandle = 0;
    for (int i = 0; i < 60 && objects.find(1) != nullptr; ++i) {
        objects.step(floorRay, {}, [&](double handle, const LooseObject& object) {
            brokeHandle = handle;
            broke = object;
        });
    }
    // It broke where its move met the floor, stopped dead (no bounce), with its thrower kept, and left the flight.
    REQUIRE(broke.has_value());
    if (!broke) {
        return;
    }
    CHECK(brokeHandle == 1);
    CHECK(objects.find(1) == nullptr);
    CHECK(broke->broken);
    CHECK(broke->counter == 0);
    CHECK(broke->thrower == kThrower);
    CHECK(broke->breakPoint.z == Approx(0.0F).margin(1e-4));
    CHECK(broke->breakPoint.y > 0.0F);
    CHECK(broke->velocity.y == 0.0F);
    CHECK(broke->velocity.z == 0.0F);

    // Dropped (no thrower), it lands and bounces whole.
    LooseObjects dropped;
    dropped.start(2, Vec3{0, 0, 1.0F}, {}, LooseObjects::Kind::of(bottle));
    bool droppedBroke = false;
    for (int i = 0; i < 20; ++i) {
        dropped.step(floorRay, {}, [&](double, const LooseObject&) { droppedBroke = true; });
    }
    CHECK_FALSE(droppedBroke);

    // Thrown, an object of another class with two hits spends one on the throw's first contact and bounces whole.
    ObjectType other = bottle;
    other.className = "simple_object";
    other.value = 2;
    LooseObjects thrownOther;
    thrownOther.start(3, Vec3{0, 0, 1.0F}, {}, LooseObjects::Kind::of(other), velocity, {}, kThrower);
    bool otherBroke = false;
    // Stepped until its first contact (a fall of 1 m takes some 14 steps).
    for (int i = 0; i < 60 && thrownOther.find(3) != nullptr && thrownOther.find(3)->thrown; ++i) {
        thrownOther.step(floorRay, {}, [&](double, const LooseObject&) { otherBroke = true; });
    }
    CHECK_FALSE(otherBroke);
    REQUIRE(thrownOther.find(3) != nullptr);
    CHECK(thrownOther.find(3)->counter == 1);
    CHECK_FALSE(thrownOther.find(3)->thrown);
    // A type whose hit count is 0 never wears.
    CHECK(LooseObjects::Kind::of(brickType()).counter == 0xff);
}

TEST_CASE("an overhead_weapon or a guitar wears on every contact, thrown or dropped",
          "[world_objects][physics][throw]") {
    // docs/research/objects.md#throws: the class overhead_weapon and the material GUITAR (154) wear on any contact.
    ObjectType can = brickType();
    can.className = "overhead_weapon";
    can.value = 1;
    ObjectType guitar = brickType();
    guitar.className = "melee_weapon";
    guitar.material = 154;
    guitar.value = 1;
    CHECK(LooseObjects::Kind::of(can).wearsAlways);
    CHECK(LooseObjects::Kind::of(guitar).wearsAlways);
    CHECK_FALSE(LooseObjects::Kind::of(brickType()).wearsAlways);
    for (const ObjectType& type : {can, guitar}) {
        LooseObjects dropped;
        dropped.start(1, Vec3{0, 0, 1.0F}, {}, LooseObjects::Kind::of(type));
        std::optional<LooseObject> broke;
        for (int i = 0; i < 30 && dropped.find(1) != nullptr; ++i) {
            dropped.step(floorRay, {}, [&](double, const LooseObject& object) { broke = object; });
        }
        REQUIRE(broke.has_value());
        if (broke) {
            CHECK(broke->thrower == 0);
            // Its contact vector: the floor's normal x the speed into it x the update.
            CHECK(broke->contactVector.x == 0.0F);
            CHECK(broke->contactVector.z > 0.0F);
        }
    }
}

TEST_CASE("each level contact that does not break an object is reported with its count and speed",
          "[world_objects][physics][sound]") {
    // docs/research/sound-events.md#objects: WorldObject_OnImpact's plain bounce, counted per object (n).
    LooseObjects objects;
    objects.start(1, Vec3{0, 0, 2.0F}, {}, LooseObjects::Kind::of(brickType()));
    std::vector<coney::world_objects::LooseImpact> impacts;
    for (int i = 0; i < 60 && objects.find(1) != nullptr; ++i) {
        objects.step(
            floorRay, {}, {},
            [&](double handle, const LooseObject& /*object*/, const coney::world_objects::LooseImpact& impact) {
                CHECK(handle == 1);
                impacts.push_back(impact);
            });
    }
    REQUIRE(impacts.size() >= 2);
    CHECK(impacts[0].index == 0);
    CHECK(impacts[1].index == 1);
    // It fell 2 m: about 7.9 m/s when it met the floor, far less on the next contact.
    CHECK(impacts[0].speed > 7.0F);
    CHECK(impacts[1].speed < impacts[0].speed);
    CHECK(impacts[0].point.z == Approx(0.0F).margin(1e-4));
}

TEST_CASE("a fade_object piece stops dead on the update after it lands", "[world_objects][physics][fade]") {
    // Expected: script-types.md#fade-object: the landing zeroes the velocity and spin; it falls from rest.
    ObjectType piece = brickType();
    piece.className = "fade_object";
    ObjectType plain = brickType();
    LooseObjects objects;
    objects.start(1, Vec3{0, 0, 0.5F}, {}, LooseObjects::Kind::of(piece), Vec3{4.0F, 0, 0}, Vec3{0, 0, 9.0F});
    objects.start(2, Vec3{0, 0, 0.5F}, {}, LooseObjects::Kind::of(plain), Vec3{4.0F, 0, 0}, Vec3{0, 0, 9.0F});
    CHECK(objects.find(1)->fades);
    CHECK_FALSE(objects.find(2)->fades);
    // Step until each has met the floor once, then once more.
    for (int i = 0; i < 30 && (objects.find(1)->impacts == 0 || objects.find(2)->impacts == 0); ++i) {
        objects.step(floorRay);
    }
    REQUIRE(objects.find(1) != nullptr);
    REQUIRE(objects.find(2) != nullptr);
    const float pieceX = objects.find(1)->position.x;
    objects.step(floorRay);
    const LooseObject* landed = objects.find(1);
    REQUIRE(landed != nullptr);
    CHECK(landed->velocity.x == 0.0F);
    CHECK(landed->angularVelocity.z == 0.0F);
    CHECK(landed->position.x == Approx(pieceX));
    // The plain object slides on.
    REQUIRE(objects.find(2) != nullptr);
    CHECK(objects.find(2)->velocity.x > 0.0F);
}

namespace {

// A human standing at (2, 0, 0) as a 2 m upright capsule of radius 0.35, and the thrower at the origin.
constexpr double kStruck = 41;
constexpr double kThrowerHandle = 7;

// The humans: the struck one at x = 2 and the thrower at the origin, each skipped when the flight passes him.
std::optional<RayContact> twoHumans(Vec3 origin, Vec3 direction, float length, double passes) {
    std::optional<RayContact> best;
    for (const auto& [handle, feet] : {std::pair{kStruck, Vec3{2.0F, 0, 0}}, std::pair{kThrowerHandle, Vec3{}}}) {
        if (handle == passes) {
            continue;
        }
        std::optional<RayContact> hit =
            coney::world_objects::rayUprightCapsule(origin, direction, length, feet, 0.35F, 2.0F);
        if (hit && (!best || hit->distance < best->distance)) {
            hit->human = handle;
            best = hit;
        }
    }
    return best;
}

} // namespace

TEST_CASE("a ray meets an upright capsule on its side, its cap or not at all", "[world_objects][physics]") {
    // Expected: objects.md#throws, Coney's stand-in for a human's body (an upright capsule): the distances and
    // normals are its geometry.
    using coney::world_objects::rayUprightCapsule;
    // Level at 1 m, from 3 m away along x: the side, 2.65 m on, its normal back along -x.
    const std::optional<RayContact> side = rayUprightCapsule({-3, 0, 1}, {1, 0, 0}, 5.0F, {}, 0.35F, 2.0F);
    REQUIRE(side.has_value());
    // NOLINTBEGIN(bugprone-unchecked-optional-access): the REQUIRE above ends the test when empty, which clang-tidy
    // does not see.
    CHECK(side->distance == Approx(2.65F));
    CHECK(side->normal.x == Approx(-1.0F));
    CHECK(side->body);
    // NOLINTEND(bugprone-unchecked-optional-access)
    // Straight down onto the top cap (centre 1.65 m up, radius 0.35): 2 m above it, met 1 m below the start.
    const std::optional<RayContact> cap = rayUprightCapsule({0, 0, 3}, {0, 0, -1}, 5.0F, {}, 0.35F, 2.0F);
    REQUIRE(cap.has_value());
    // NOLINTBEGIN(bugprone-unchecked-optional-access): the REQUIRE above ends the test when empty, which clang-tidy
    // does not see.
    CHECK(cap->distance == Approx(1.0F));
    CHECK(cap->normal.z == Approx(1.0F));
    // NOLINTEND(bugprone-unchecked-optional-access)
    // Too short, or passing beside it.
    CHECK_FALSE(rayUprightCapsule({-3, 0, 1}, {1, 0, 0}, 2.0F, {}, 0.35F, 2.0F).has_value());
    CHECK_FALSE(rayUprightCapsule({-3, 1, 1}, {1, 0, 0}, 5.0F, {}, 0.35F, 2.0F).has_value());
    // Starting inside meets nothing (the object is already through that body).
    CHECK_FALSE(rayUprightCapsule({0, 0, 1}, {1, 0, 0}, 5.0F, {}, 0.35F, 2.0F).has_value());
}

TEST_CASE("a thrown object meets a human it flies into, then breaks on the same contact",
          "[world_objects][physics][throw][object-hit]") {
    // Expected: objects.md#throws: WorldObject_OnContact hands a human's contact to ThrownObject_HitHuman, then the
    // break test, so an object that wears out on him deals its hit first and breaks there; its thrower is passed.
    ObjectType bottle = brickType();
    bottle.className = "thrown_weapon";
    bottle.value = 1;
    LooseObjects objects;
    objects.start(1, Vec3{0, 0, 1.2F}, {}, LooseObjects::Kind::of(bottle), Vec3{10.0F, 0, 0}, {}, kThrowerHandle);
    std::vector<std::string> order;
    double struck = 0;
    for (int i = 0; i < 20 && objects.find(1) != nullptr; ++i) {
        objects.step(
            floorRay, {}, [&](double, const LooseObject&) { order.emplace_back("broke"); }, {}, twoHumans,
            [&](double handle, const LooseObject& object, const coney::world_objects::LooseHumanHit& hit) {
                CHECK(handle == 1);
                CHECK(object.thrower == kThrowerHandle);
                CHECK(object.counter == 0);
                CHECK(hit.point.x == Approx(1.65F).margin(0.02F));
                struck = hit.human;
                order.emplace_back("hit");
            });
    }
    CHECK(struck == kStruck);
    REQUIRE(order.size() == 2);
    CHECK(order[0] == "hit");
    CHECK(order[1] == "broke");
}

TEST_CASE("an object that survives a human's contact bounces off and does not meet him again",
          "[world_objects][physics][throw][object-hit]") {
    // Expected: objects.md#throws: a contact that does not break the object bounces it off the body, and its moves
    // pass through the human it met from then on, so he is met once.
    ObjectType crate = brickType();
    crate.className = "simple_object";
    crate.axis = 0; // No settle: it stays in flight, bouncing.
    crate.value = 3;
    LooseObjects objects;
    objects.start(2, Vec3{0, 0, 1.2F}, {}, LooseObjects::Kind::of(crate), Vec3{10.0F, 0, 0}, {}, kThrowerHandle);
    int hits = 0;
    for (int i = 0; i < 40 && objects.find(2) != nullptr; ++i) {
        objects.step(floorRay, {}, {}, {}, twoHumans,
                     [&](double, const LooseObject&, const coney::world_objects::LooseHumanHit& hit) {
                         hits += hit.human == kStruck ? 1 : 0;
                     });
        if (hits == 1 && objects.find(2) != nullptr) {
            CHECK(objects.find(2)->velocity.x < 0.0F);
        }
    }
    CHECK(hits == 1);
}

TEST_CASE("a thrown object whose last holder is gone keeps its throw flag and wears on every contact",
          "[world_objects][physics][throw]") {
    // Expected: objects.md#throws, confirmed (code) at 0x003932c8: a loose object with body flag 1 wears on a contact,
    // and the flag goes only when it names a last holder (+0x11c).
    ObjectType crate = brickType();
    crate.className = "simple_object";
    crate.axis = 0; // No settle: it stays in flight, bouncing.
    crate.value = 3;
    LooseObjects objects;
    objects.start(1, Vec3{0, 0, 1.0F}, {}, LooseObjects::Kind::of(crate), Vec3{0.0F, 2.0F, 0.0F}, {}, 0, true);
    REQUIRE(objects.find(1)->thrown);
    // Stepped until its first contact: one hit spent, the flag kept.
    for (int i = 0; i < 60 && objects.find(1) != nullptr && objects.find(1)->counter == 3; ++i) {
        objects.step(floorRay);
    }
    REQUIRE(objects.find(1) != nullptr);
    CHECK(objects.find(1)->counter == 2);
    CHECK(objects.find(1)->thrown);
    // Its next contact (the bounce's landing) spends another.
    for (int i = 0; i < 120 && objects.find(1) != nullptr && objects.find(1)->counter == 2; ++i) {
        objects.step(floorRay);
    }
    REQUIRE(objects.find(1) != nullptr);
    CHECK(objects.find(1)->counter == 1);
    CHECK(objects.find(1)->thrown);
}

TEST_CASE("a thrown object does not wear against a glass pane and keeps its throw flag for its next contact",
          "[world_objects][physics][throw]") {
    // Expected: objects.md#throws, confirmed (code) at 0x003932c8 (its fourth argument is Object_AsGlassPane of the
    // other side, 0x00394050): a loose object never wears against a pane.
    ObjectType crate = brickType();
    crate.className = "simple_object";
    crate.axis = 0; // No settle: it stays in flight, bouncing.
    crate.value = 2;
    constexpr double kThrower = 228;
    // A pane standing at y = 0.5, met from the side the throw comes from, then the floor at z = 0.
    const auto paneThenFloor = [](Vec3 origin, Vec3 direction, float length) -> std::optional<RayContact> {
        if (origin.y < 0.5F && direction.y > 0.0F) {
            const float distance = (0.5F - origin.y) / direction.y;
            if (distance <= length) {
                return RayContact{.distance = distance, .normal = {0, -1, 0}, .body = true, .glassPane = true};
            }
        }
        return floorRay(origin, direction, length);
    };
    LooseObjects objects;
    objects.start(1, Vec3{0, 0, 1.0F}, {}, LooseObjects::Kind::of(crate), Vec3{0.0F, 6.0F, 0.0F}, {}, kThrower);
    // Stepped until it bounces back off the pane: nothing spent, the flag kept.
    for (int i = 0; i < 30 && objects.find(1) != nullptr && objects.find(1)->velocity.y > 0.0F; ++i) {
        objects.step(paneThenFloor);
    }
    REQUIRE(objects.find(1) != nullptr);
    CHECK(objects.find(1)->velocity.y < 0.0F);
    CHECK(objects.find(1)->counter == 2);
    CHECK(objects.find(1)->thrown);
    // The floor then wears it once, and its thrower's contact clears the flag.
    for (int i = 0; i < 60 && objects.find(1) != nullptr && objects.find(1)->thrown; ++i) {
        objects.step(paneThenFloor);
    }
    REQUIRE(objects.find(1) != nullptr);
    CHECK(objects.find(1)->counter == 1);
    CHECK_FALSE(objects.find(1)->thrown);
}
