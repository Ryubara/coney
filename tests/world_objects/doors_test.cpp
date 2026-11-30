// SPDX-License-Identifier: GPL-3.0-or-later
// The doors and barriers (docs/research/objects.md#doors, #door-states, #door-break, #barriers, #lock-pick): the type
// set-up, the spawn's leaves and triangles, the open and close state machine and its timing, the swing away from a
// human, pickable doors, the breakable types' hits and the barriers.
#include "world_objects/doors.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "animation/anim_math.h"
#include "core/game_random.h"
#include "core/name_hash.h"
#include "raycast/collision_mesh.h"
#include "support/fixtures.h"
#include "support/object_fixtures.h"
#include "world/path_map.h"
#include "world_objects/level_objects.h"
#include "world_objects/object_list.h"
#include "world_objects/object_services.h"

using coney::world_objects::Door;
using coney::world_objects::DoorBreaking;
using coney::world_objects::DoorClass;
using coney::world_objects::Doors;
using coney::world_objects::DoorSpawn;
using coney::world_objects::HitKind;
using coney::world_objects::ObjectHit;
using coney::world_objects::ObjectTypeInfo;
namespace door_state = coney::world_objects::door_state;
namespace door_command = coney::world_objects::door_command;

namespace {

// A swinging door type's CfgObj: 2 m wide, leaves 1 m wide, `hitpoints`, material 9, `objectType`.
ObjectTypeInfo swinging(int hitpoints, int objectType = 0) {
    return ObjectTypeInfo{.className = "dyn_door_swinging",
                          .hitpoints = hitpoints,
                          .size = {2.0F, 0.1F, 2.2F},
                          .material = 9,
                          .leafWidth = 1.0F,
                          .objectType = objectType};
}

// A door of `type` at (4, 2, 0) facing along x, on triangles 0 and 1, number 7.
DoorSpawn at(std::string type) {
    return DoorSpawn{.type = std::move(type),
                     .position = {4.0F, 2.0F, 0.0F},
                     .rotation = {},
                     .triangles = {0, 1},
                     .number = coney::test::kTestDoorNumber};
}

// A plain hit of `kind` by human 50 standing at `from`.
ObjectHit hitBy(HitKind kind, coney::anim::Vec3 from = {4.0F, 0.0F, 0.0F}) {
    return ObjectHit{.attacker = 50.0, .kind = kind, .point = {4.0F, 2.0F, 1.0F}, .direction = {}, .attackerAt = from};
}

// Ticks the doors `n` times.
void tick(Doors& doors, coney::test::ObjectWorldFixture& fixture, int n) {
    for (int i = 0; i < n; ++i) {
        doors.tick(fixture.world);
    }
}

} // namespace

TEST_CASE("the swinging door types' set-up", "[world_objects][doors]") {
    // Expected: objects.md#doors, confirmed (code)
    const auto gate = coney::world_objects::swingingDoorSetup("dyn_door_big_gate");
    CHECK(gate.leaves == 2);
    CHECK(gate.openSound == 0x43e4b743U);
    CHECK(gate.leafModel == "dyn_dr_big_gate");
    const auto chain = coney::world_objects::swingingDoorSetup("dyn_door_chainlnk_pick");
    CHECK(chain.leaves == 1);
    CHECK(chain.closeSound == 0x53928f1eU);
    CHECK(chain.pickable);
    const auto ornate = coney::world_objects::swingingDoorSetup("dyn_door_ornate_single");
    CHECK(ornate.leafModel == "dyn_dr_ornate");
    CHECK(ornate.openSound == coney::world_objects::kDefaultOpenSound);
    const auto cabin = coney::world_objects::swingingDoorSetup("dyn_door_cabin_b");
    CHECK(cabin.cabin);
    CHECK(cabin.breaking == DoorBreaking::Cabin);
    CHECK(cabin.wreck[0] == "dyn_cabin_bb");
    CHECK(coney::world_objects::swingingDoorSetup("dyn_door_liz").marksLinks);
    CHECK(coney::world_objects::swingingDoorSetup("dyn_door_woodp").leaves == 0);
    CHECK(coney::world_objects::doorClassOf("dyn_door_parapet") == DoorClass::Barrier);
    CHECK(coney::world_objects::doorClassOf("dyn_door_sliding") == DoorClass::Sliding);
}

TEST_CASE("a spawned double door: leaves, triangles, hitpoints", "[world_objects][doors]") {
    // Expected: objects.md#leaves, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(100);
    const Door& door = doors.spawn(
        fixture.handle(), at("dyn_door_wood"), &info, [&fixture] { return fixture.handle(); }, fixture.world);
    REQUIRE(door.leaves.size() == 2);
    CHECK(door.leaves[0].position.x == Catch::Approx(4.0F));
    // The second leaf 2w along -x, w half the box's width.
    CHECK(door.leaves[1].position.x == Catch::Approx(2.0F));
    CHECK(door.leaves[1].base.z == Catch::Approx(1.0F)); // turned 180° about z
    CHECK(door.hitpoints == 100);
    CHECK(door.state == door_state::kClosed);
    const auto triangle = fixture.mesh->triangles()[0];
    CHECK((triangle.flags & coney::raycast::kTriangleTwoSided) != 0);
    CHECK((triangle.flags & 0x400) != 0);
    CHECK((triangle.flags & 0x40) != 0);
    CHECK(triangle.material == 9);
    CHECK(doors.findByTriangle(1) == doors.find(door.handle));
    CHECK(doors.findByLeaf(door.leaves[1].handle) == doors.find(door.handle));
}

TEST_CASE("OpenDoor swings, and collision goes 29 ticks later; CloseDoor brings it back", "[world_objects][doors]") {
    // Expected: objects.md#opening, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(100);
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_wood"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    doors.command(handle, door_command::kOpen, fixture.world);
    CHECK(doors.find(handle)->state == door_state::kOpening);
    CHECK(doors.find(handle)->angle == Catch::Approx(170.0F));
    CHECK(fixture.services.sounds == std::vector<std::uint32_t>{coney::world_objects::kDefaultOpenSound});
    tick(doors, fixture, 1);
    CHECK(doors.find(handle)->state == door_state::kSwung);
    // The leaves start their swing from the closed pose: the left turns +170°, the right -170° from its base, at a
    // constant rate over 28 ticks.
    CHECK(doors.find(handle)->leaves[0].rotation.z == Catch::Approx(0.0).margin(1e-4));
    tick(doors, fixture, 14);
    CHECK(doors.find(handle)->leaves[0].rotation.z == Catch::Approx(std::sin(42.5 * 3.14159265 / 180.0)).margin(1e-4));
    tick(doors, fixture, 13);
    CHECK(fixture.enabled(0));
    CHECK_FALSE(doors.isOpen(handle));
    tick(doors, fixture, 1);
    CHECK(doors.isOpen(handle));
    CHECK(doors.find(handle)->leaves[0].rotation.z == Catch::Approx(std::sin(85.0 * 3.14159265 / 180.0)).margin(1e-4));
    CHECK_FALSE(fixture.enabled(0));
    CHECK_FALSE(fixture.paths.edges()[0].avoid);
    CHECK((fixture.paths.polygons()[3].flags & coney::world::kPathPolygonExcluded) != 0);

    doors.command(handle, door_command::kClose, fixture.world);
    CHECK(doors.find(handle)->state == door_state::kClosing);
    CHECK(fixture.services.sounds.back() == coney::world_objects::kDefaultCloseSound);
    CHECK(fixture.enabled(0));
    CHECK(fixture.paths.edges()[0].avoid);
    CHECK((fixture.paths.polygons()[3].flags & coney::world::kPathPolygonExcluded) == 0);
    tick(doors, fixture, 2 * coney::world_objects::kDoorInterval);
    CHECK(doors.find(handle)->state == door_state::kClosed);
    CHECK(doors.find(handle)->leaves[0].rotation == doors.find(handle)->leaves[0].base);
}

TEST_CASE("DoorOpen swings away from the human, only from closed", "[world_objects][doors]") {
    // Expected: objects.md#opening, confirmed (code), but for the side's sign: unverified, #707
    // The angles' signs pin Coney's side test (a stand-in): DoorSwing_OpenBy (0x003f9910) dots the door's axis with
    // (human - door), the opposite of Coney's, and #707 corrects objects.md#opening with it.
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(100);
    const auto make = [&] {
        return doors
            .spawn(
                fixture.handle(), at("dyn_door_wood"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    };
    const double south = make();
    const double north = make();
    doors.openBy(south, {4.0F, -3.0F, 0.0F}, fixture.world);
    doors.openBy(north, {4.0F, 7.0F, 0.0F}, fixture.world);
    CHECK(doors.find(south)->angle == Catch::Approx(170.0F));
    CHECK(doors.find(north)->angle == Catch::Approx(-170.0F));
    // Not closed any more: a second DoorOpen does nothing.
    doors.openBy(south, {4.0F, 7.0F, 0.0F}, fixture.world);
    CHECK(doors.find(south)->angle == Catch::Approx(170.0F));
}

TEST_CASE("a pickable door refuses to open and keeps a DoorOpenDegree", "[world_objects][doors]") {
    // Expected: objects.md#lock-pick, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(100);
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_storeb"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    CHECK(doors.find(handle)->pickable);
    CHECK(doors.find(handle)->glint);
    doors.command(handle, door_command::kOpen, fixture.world);
    doors.openBy(handle, {}, fixture.world);
    doors.openToDegree(handle, 90.0F, fixture.world);
    CHECK(doors.find(handle)->state == door_state::kClosed);
    CHECK(doors.find(handle)->keptAngle == Catch::Approx(90.0F));

    // Unlocked by a pick, it opens to the kept angle.
    doors.lockPickSucceeded(handle, {4.0F, -3.0F, 0.0F}, fixture.world);
    CHECK_FALSE(doors.find(handle)->pickable);
    CHECK(doors.find(handle)->state == door_state::kOpening);
    CHECK(doors.find(handle)->angle == Catch::Approx(90.0F));
}

TEST_CASE("SetDoorPickable(false) stops the pickers; the third abandoned pick counts", "[world_objects][doors]") {
    // Expected: objects.md#lock-pick, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(100);
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_wood"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    doors.setPickable(handle, true, fixture.world);
    CHECK(doors.find(handle)->pickable);
    doors.setPickable(handle, false, fixture.world);
    CHECK_FALSE(doors.find(handle)->pickable);
    CHECK(fixture.services.stopped == std::vector<double>{handle});
    CHECK_FALSE(doors.lockPickAbandoned(handle));
    CHECK_FALSE(doors.lockPickAbandoned(handle));
    CHECK(doors.lockPickAbandoned(handle));
    // An open door takes no glint.
    doors.command(handle, door_command::kOpen, fixture.world);
    doors.setPickable(handle, true, fixture.world);
    CHECK_FALSE(doors.find(handle)->pickable);
}

TEST_CASE("the store door: one hit swings it open away from the attacker", "[world_objects][doors]") {
    // Expected: objects.md#door-break, confirmed (code), but for the side's sign: unverified, #707
    // The -170 pins Coney's side test (a stand-in, as in "DoorOpen swings away from the human").
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(1, coney::world_objects::object_type::kBreakAndEnterDoor);
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_store"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    CHECK(doors.hit(handle, hitBy(HitKind::Plain, {4.0F, 7.0F, 0.0F}), fixture.world));
    CHECK(doors.find(handle)->state == door_state::kOpening);
    CHECK(doors.find(handle)->angle == Catch::Approx(-170.0F));
    CHECK_FALSE(fixture.enabled(0));
    CHECK(fixture.services.sounds.front() == coney::world_objects::kDoorHitSound);
}

TEST_CASE("a cabin door: two plain hits break a leaf, three the door", "[world_objects][doors]") {
    // Expected: objects.md#door-break, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(12);
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_cabin_a"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    CHECK(doors.find(handle)->state == door_state::kCabinRest);
    CHECK((fixture.mesh->triangles()[0].flags & coney::raycast::kTriangleTestableDisabled) != 0);
    doors.hit(handle, hitBy(HitKind::Plain), fixture.world);
    CHECK_FALSE(doors.find(handle)->leavesBroken);
    doors.hit(handle, hitBy(HitKind::Plain), fixture.world);
    CHECK(doors.find(handle)->leavesBroken);
    CHECK(fixture.services.bursts == 1);
    doors.hit(handle, hitBy(HitKind::Plain), fixture.world);
    CHECK(doors.find(handle)->state == door_state::kBroken);
    CHECK(fixture.services.spawned == std::vector<std::string>{"dyn_cabin_aa", "dyn_cabin_aa"});
    CHECK_FALSE(fixture.enabled(0));
    // The next update ends the door; then it takes nothing.
    tick(doors, fixture, coney::world_objects::kCabinInterval);
    CHECK(doors.find(handle)->ended);
    CHECK_FALSE(doors.hit(handle, hitBy(HitKind::Plain), fixture.world));
}

// The model a door's leaf `index` is drawn with (doorDraws, left leaf first).
std::uint32_t drawnLeafModel(const Doors& doors, std::size_t index) {
    const std::vector<coney::world_objects::DoorDraw> draws = coney::world_objects::doorDraws(doors);
    REQUIRE(draws.size() > index);
    return draws.at(index).modelHash;
}

TEST_CASE("a cabin door's leaves take their damaged model on every hit below 7 hitpoints, the left one always",
          "[world_objects][doors]") {
    // Expected: objects.md#door-break, confirmed (code) at 0x003f9ad0 and confirmed (runtime), run
    // r-20261120-cabinet-door-leaf-models (dyn_dr_cabin_a's next model is dyn_dr_cabin_aa; the second plain hit takes
    // the 12-hitpoint door to 4 and damages the left leaf, or both when the right one is drawn); objects.md#leaf-damage
    // for the left leaf in both draws and the bursts 1 m above the chosen leaf's hinge.
    coney::test::ObjectWorldFixture fixture;
    const std::uint32_t whole = coney::crc32("dyn_dr_cabin_a");
    const std::uint32_t damaged = coney::crc32("dyn_dr_cabin_aa");
    // The Object List: dyn_dr_cabin_a's record names dyn_dr_cabin_aa as its next model.
    coney::test::Bytes chunk;
    chunk.header(2, 0, 0, 0);
    chunk.u32(whole).u32(damaged).u32(1).u32(2).u32(0).u32(0).u32(0).u32(0).u32(0);
    chunk.u32(damaged).u32(0).u32(3).u32(4).u32(0).u32(0).u32(0).u32(0).u32(0);
    auto list = coney::world_objects::ObjectList::parse(chunk.span());
    REQUIRE(list.has_value());
    fixture.world.models = &*list;
    Doors doors;
    // 13 hitpoints: 9, then 5 and 1 (two hits below 7), then the break at -3.
    const ObjectTypeInfo info = swinging(13);
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_cabin_a"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    doors.hit(handle, hitBy(HitKind::Plain), fixture.world);
    CHECK(drawnLeafModel(doors, 0) == whole);
    CHECK(drawnLeafModel(doors, 1) == whole);
    CHECK(fixture.services.bursts == 0);
    bool rightTaken = false;
    for (int hit = 0; hit < 2; ++hit) {
        // The draw the hit makes (Random_Int(1) on the effects stream): 0 the left leaf, 1 the right.
        coney::GameRandom copy = fixture.random;
        const bool right = copy.range(coney::RandomStream::Effects, 0, 1) == 1;
        rightTaken = rightTaken || right;
        doors.hit(handle, hitBy(HitKind::Plain), fixture.world);
        CHECK(drawnLeafModel(doors, 0) == damaged);
        CHECK(drawnLeafModel(doors, 1) == (rightTaken ? damaged : whole));
        REQUIRE(fixture.services.burstsAt.size() == static_cast<std::size_t>(hit + 1));
        // 1 m above the chosen leaf's hinge: the door's position, or 2w along its -x for the right leaf.
        CHECK(fixture.services.burstsAt.back().x == Catch::Approx(right ? 2.0F : 4.0F));
        CHECK(fixture.services.burstsAt.back().z == Catch::Approx(1.0F));
    }
    // The break runs the leaf step too, then its own two bursts 1 m up and the GLASS x GLASS pair.
    fixture.services.pairs.clear();
    doors.hit(handle, hitBy(HitKind::Plain), fixture.world);
    CHECK(doors.find(handle)->state == door_state::kBroken);
    CHECK(fixture.services.burstsAt.size() == 5);
    CHECK(fixture.services.pairs == std::vector<std::pair<std::uint8_t, std::uint8_t>>{{2, 2}});
}

TEST_CASE("dyn_door_liz: model stages, then wreck pieces and the links opened", "[world_objects][doors]") {
    // Expected: unverified, #707 (objects.md#door-break is out of date; the values are read at 0x003fa438)
    // DoorSwing_HitBreakable (0x003fa438) makes the dust and 20 splinters on every hit for every type, and takes one
    // model stage a hit: below 80 % model 0xbdd06de7 with (material, material), below 60 % 0x24d93c5d with
    // (material, 106), below 40 % 0x53de0ccb with (material, 36), below 20 % 0xcdba9968 with (material, 35); a hit
    // that leaves hitpoints then pairs the material with CONCRETE, the breaking one with 121.
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(100);
    const double handle =
        doors.spawn(
                 fixture.handle(), at("dyn_door_liz"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    using Pair = std::pair<std::uint8_t, std::uint8_t>;
    using Model = std::pair<double, std::uint32_t>;
    CHECK(fixture.paths.edges()[0].flags == 0x40);              // marks its links
    doors.hit(handle, hitBy(HitKind::Airborne), fixture.world); // 22: 78 left, below 80 %
    CHECK(fixture.services.models == std::vector<Model>{{handle, 0xbdd06de7U}});
    CHECK(fixture.services.pairs == std::vector<Pair>{{9, 9}, {9, 5}});
    CHECK(fixture.services.splinterCount == 20);
    CHECK(fixture.services.dusts == 2);
    doors.hit(handle, hitBy(HitKind::Airborne), fixture.world); // 56: below 60 %
    doors.hit(handle, hitBy(HitKind::Airborne), fixture.world); // 34: below 40 %
    doors.hit(handle, hitBy(HitKind::Airborne), fixture.world); // 12: below 20 %
    CHECK(
        fixture.services.models ==
        std::vector<Model>{{handle, 0xbdd06de7U}, {handle, 0x24d93c5dU}, {handle, 0x53de0ccbU}, {handle, 0xcdba9968U}});
    fixture.services.pairs.clear();
    doors.hit(handle, hitBy(HitKind::Airborne), fixture.world); // broken, past every stage
    const Door& door = *doors.find(handle);
    CHECK(door.state == door_state::kBroken);
    CHECK(fixture.services.models.size() == 4);
    CHECK(fixture.services.pairs == std::vector<Pair>{{9, 121}});
    // The break's 40 splinters twice, after the hit's 20.
    CHECK(fixture.services.splinterCount == 5 * 20 + 2 * 40);
    CHECK((door.tint & 0xffU) == 0);
    CHECK(fixture.services.spawned == std::vector<std::string>{"dyn_dre_liz_e", "dyn_dre_liz_f"});
    CHECK_FALSE(fixture.paths.edges()[0].avoid);
}

TEST_CASE("a splintering door's hit makes its 20 splinters 0.5 m above the hit point", "[world_objects][doors]") {
    // Expected: unverified, #707 (objects.md#door-break is out of date; the values are read at 0x003fa438)
    // DoorSwing_HitBreakable (0x003fa438) makes the dust at the hit point (raised at random) and the hit's 20
    // splinters at the hit point plus 0.5 m up.
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(100);
    const double handle =
        doors.spawn(
                 fixture.handle(), at("dyn_door_liz"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    doors.hit(handle, hitBy(HitKind::Plain), fixture.world);
    REQUIRE(fixture.services.splintersAt.size() == 1);
    CHECK(fixture.services.splintersAt.front().x == 4.0F);
    CHECK(fixture.services.splintersAt.front().y == 2.0F);
    CHECK(fixture.services.splintersAt.front().z == 1.5F);
}

TEST_CASE("a breaking hit on dyn_door_liz or dyn_door_dclub first takes the model stage it crosses",
          "[world_objects][doors]") {
    // Expected: unverified, #707 (objects.md#door-break is out of date; the values are read at 0x003fa438)
    // DoorSwing_HitBreakable (0x003fa438) runs the stages before the break test: one airborne hit (22) breaks a door
    // of 20 hitpoints and still takes liz's first stage only, or dclub's stage (model 0x4d67682e, a burst and
    // (material, material)), then the break's pair with 121 and its three bursts; no CONCRETE pair.
    using Pair = std::pair<std::uint8_t, std::uint8_t>;
    using Model = std::pair<double, std::uint32_t>;
    const ObjectTypeInfo info = swinging(20);
    {
        coney::test::ObjectWorldFixture fixture;
        Doors doors;
        const double handle =
            doors
                .spawn(
                    fixture.handle(), at("dyn_door_liz"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
                .handle;
        doors.hit(handle, hitBy(HitKind::Airborne), fixture.world);
        CHECK(doors.find(handle)->state == door_state::kBroken);
        CHECK(fixture.services.models == std::vector<Model>{{handle, 0xbdd06de7U}});
        CHECK(fixture.services.pairs == std::vector<Pair>{{9, 9}, {9, 121}});
    }
    {
        coney::test::ObjectWorldFixture fixture;
        Doors doors;
        const double handle = doors
                                  .spawn(
                                      fixture.handle(), at("dyn_door_dclub"), &info,
                                      [&fixture] { return fixture.handle(); }, fixture.world)
                                  .handle;
        doors.hit(handle, hitBy(HitKind::Airborne), fixture.world);
        CHECK(doors.find(handle)->state == door_state::kBroken);
        CHECK(fixture.services.models == std::vector<Model>{{handle, 0x4d67682eU}});
        CHECK(fixture.services.pairs == std::vector<Pair>{{9, 9}, {9, 121}});
        CHECK(fixture.services.bursts == 1 + 3);
        CHECK(fixture.services.spawned == std::vector<std::string>{"dyn_dre_dclub_c", "dyn_dre_dclub_d"});
    }
}

TEST_CASE("dyn_door_dclub takes its stage below half its hitpoints, not at half", "[world_objects][doors]") {
    // Expected: unverified, #707 (objects.md#door-break is out of date; the values are read at 0x003fa438)
    // 20 hitpoints: a thrown hit (10) leaves 10, at half, so no stage; a plain hit (4) then leaves 6, below half.
    using Model = std::pair<double, std::uint32_t>;
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(20);
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_dclub"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    doors.hit(handle, hitBy(HitKind::Thrown), fixture.world);
    CHECK(fixture.services.models.empty());
    doors.hit(handle, hitBy(HitKind::Plain), fixture.world);
    CHECK(fixture.services.models == std::vector<Model>{{handle, 0x4d67682eU}});
    CHECK(fixture.services.bursts == 1);
    CHECK(doors.find(handle)->state != door_state::kBroken);
}

TEST_CASE("a hit on a splintering door in state 4 takes no damage but a stage as at 0 hitpoints",
          "[world_objects][doors]") {
    // Expected: unverified, #707 (objects.md#door-break is out of date; the values are read at 0x003fa438)
    // DoorSwing_HitBreakable (0x003fa438): in state 4 no damage, dust or splinters; the stages read the hitpoints as
    // 0, so liz's first stage is taken; the door does not break, so its material pairs with CONCRETE.
    using Pair = std::pair<std::uint8_t, std::uint8_t>;
    using Model = std::pair<double, std::uint32_t>;
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(100);
    const double handle =
        doors.spawn(
                 fixture.handle(), at("dyn_door_liz"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    doors.command(handle, door_command::kOpen, fixture.world);
    tick(doors, fixture, 1);
    REQUIRE(doors.find(handle)->state == door_state::kSwung);
    doors.hit(handle, hitBy(HitKind::Airborne), fixture.world);
    CHECK(doors.find(handle)->hitpoints == 100);
    CHECK(fixture.services.dusts == 0);
    CHECK(fixture.services.splinterCount == 0);
    CHECK(fixture.services.models == std::vector<Model>{{handle, 0xbdd06de7U}});
    CHECK(fixture.services.pairs == std::vector<Pair>{{9, 9}, {9, 5}});
}

TEST_CASE("dyn_door_stall breaks on its first hit", "[world_objects][doors]") {
    // Expected: unverified, #707 (objects.md#door-break is out of date; the values are read at 0x003fa438)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(10);
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_stall"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    doors.hit(handle, hitBy(HitKind::Plain), fixture.world);
    CHECK(doors.find(handle)->state == door_state::kBroken);
}

TEST_CASE("other swinging doors ignore hits; a destroyed one hits itself", "[world_objects][doors]") {
    // Expected: objects.md#door-break, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(12);
    const double plain =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_wood"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    CHECK_FALSE(doors.hit(plain, hitBy(HitKind::Plain), fixture.world));
    CHECK(doors.hitpoints(plain) == 12);

    const double cabin =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_cabin_a"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    CHECK(doors.destroyInRadius({4.0F, 2.0F, 0.0F}, 1.0F) == 2);
    tick(doors, fixture, 2);
    CHECK(doors.hitpoints(cabin) == 8);
}

TEST_CASE("a removed swinging door takes its leaves with it (message 0x20), but not dyn_door_stall",
          "[world_objects][doors]") {
    // Expected: objects.md#door-removal, confirmed (runtime)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(100);
    const Door& wood = doors.spawn(
        fixture.handle(), at("dyn_door_wood"), &info, [&fixture] { return fixture.handle(); }, fixture.world);
    const double door = wood.handle;
    const double left = wood.leaves[0].handle;
    const double right = wood.leaves[1].handle;
    doors.remove(door);
    // The door goes first (WorldObject_Remove), then its message 0x20 removes the left leaf and the right.
    CHECK(doors.takeRemoved() == std::vector<double>{door, left, right});
    CHECK(doors.findByLeaf(left) == nullptr);
    CHECK(doors.findByLeaf(right) == nullptr);
    CHECK_FALSE(doors.hit(door, hitBy(HitKind::Plain), fixture.world));
    CHECK(coney::world_objects::doorDraws(doors).empty());
    // A second removal finds nothing to remove.
    doors.remove(door);
    CHECK(doors.takeRemoved().empty());

    const ObjectTypeInfo stallInfo = swinging(10);
    const Door& stall = doors.spawn(
        fixture.handle(), at("dyn_door_stall"), &stallInfo, [&fixture] { return fixture.handle(); }, fixture.world);
    const double stallDoor = stall.handle;
    const double leaf = stall.leaves[0].handle;
    doors.remove(stallDoor);
    CHECK(doors.takeRemoved() == std::vector<double>{stallDoor});
    // The door's handle is freed, its leaf still resolves.
    CHECK(doors.find(stallDoor) == nullptr);
    REQUIRE(doors.findByLeaf(leaf) != nullptr);
    CHECK(doors.findByLeaf(leaf)->handle == stallDoor);
    // Its leaf stays in the world, drawn where it stood.
    const std::vector<coney::world_objects::DoorDraw> draws = coney::world_objects::doorDraws(doors);
    REQUIRE(draws.size() == 1);
    CHECK(draws[0].handle == leaf);
}

TEST_CASE("a removed door no longer resolves; a door spawned on its triangles takes them", "[world_objects][doors]") {
    // Expected: objects.md#door-removal, confirmed (code): WorldObject_Delete frees the handle
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info = swinging(100);
    const double old =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_wood"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    doors.remove(old);
    CHECK(doors.find(old) == nullptr);
    CHECK(doors.findByTriangle(0) == nullptr);
    CHECK(doors.findByTriangle(1) == nullptr);
    // level86's store door: destroyed, and a new one spawned in its place on the same triangles.
    const double replacement =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_wood"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    REQUIRE(doors.findByTriangle(1) != nullptr);
    CHECK(doors.findByTriangle(1)->handle == replacement);
}

TEST_CASE("the destroy message removes a sliding door, whose leaves stay", "[world_objects][doors]") {
    // Expected: objects.md#door-removal, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info{.className = "dyn_door_sliding",
                              .hitpoints = 0,
                              .size = {3.0F, 0.2F, 3.0F},
                              .material = 9,
                              .leafWidth = 1.5F,
                              .property6 = 0.05F,
                              .property7 = 0.0F,
                              .property8 = 3.0F,
                              .objectType = 0};
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_rollup"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    const double leaf = doors.find(handle)->slidingLeaves[0].handle;
    doors.destroy(handle);
    CHECK(doors.takeRemoved() == std::vector<double>{handle});
    // Its handler has nothing for message 0x20: the leaf is an object of its own and stays drawn.
    const std::vector<coney::world_objects::DoorDraw> draws = coney::world_objects::doorDraws(doors);
    REQUIRE(draws.size() == 1);
    CHECK(draws[0].handle == leaf);
}

TEST_CASE("a barrier: links charged through, boards, hidden, then removed with its body at its next update",
          "[world_objects][doors]") {
    // Expected: objects.md#barriers, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info{
        .className = "dyn_door_fence", .hitpoints = 10, .size = {2.5F, 0.2F, 2.6F}, .material = 3};
    const double handle = doors.spawn(fixture.handle(), at("dyn_door_fence"), &info, {}, fixture.world).handle;
    CHECK(doors.find(handle)->doorClass == DoorClass::Barrier);
    CHECK(fixture.paths.edges()[0].flags == 0x40);
    CHECK((fixture.mesh->triangles()[0].flags & 0x40) != 0);
    // Commands do nothing to a barrier.
    doors.command(handle, door_command::kOpen, fixture.world);
    CHECK(doors.find(handle)->state == door_state::kClosed);

    // A hit that leaves hitpoints changes no model.
    doors.hit(handle, hitBy(HitKind::Plain), fixture.world);
    CHECK(fixture.services.models.empty());
    CHECK_FALSE(doors.find(handle)->hidden);
    // A charge (16) breaks the 6 left.
    doors.hit(handle, hitBy(HitKind::Charge), fixture.world);
    CHECK(doors.find(handle)->hidden);
    // Its triangles stand for the body the break leaves, until the removal.
    CHECK(fixture.enabled(0));
    CHECK_FALSE(fixture.paths.edges()[0].avoid);
    CHECK(fixture.services.spawned.size() == 3);
    // The three boards go on their own first update, the next tick (the hit's own update in the original), and never
    // stand for the barrier's removal 60 ticks on (docs/research/objects.md#barriers, issue #233).
    CHECK(fixture.services.destroyed.empty());
    tick(doors, fixture, 1);
    CHECK(fixture.services.destroyed == std::vector<double>{1001.0, 1002.0, 1003.0});
    tick(doors, fixture, 1);
    CHECK(fixture.services.destroyed.size() == 3);
    CHECK_FALSE(doors.hit(handle, hitBy(HitKind::Plain), fixture.world));
    // Broken, it is removed at its next update (every 60 ticks), once.
    CHECK(doors.find(handle)->broken);
    CHECK(doors.takeRemoved().empty());
    tick(doors, fixture, coney::world_objects::kBarrierInterval);
    CHECK(doors.takeRemoved() == std::vector<double>{handle});
    CHECK(doors.find(handle) == nullptr);
    CHECK_FALSE(fixture.enabled(0));
    tick(doors, fixture, coney::world_objects::kBarrierInterval);
    CHECK(doors.takeRemoved().empty());
}

TEST_CASE("a broken barrier's three boards are each dyn_wooddmg_a or _b by a draw on the effects stream",
          "[world_objects][doors]") {
    // Expected: objects.md#barriers, confirmed (code)
    // Each board draws its angle and then Random_Int(1): 0 makes dyn_wooddmg_a, 1 dyn_wooddmg_b. The table's entries
    // 1-6 give the boards the picks 1, 0, 1.
    coney::test::ObjectWorldFixture fixture;
    std::vector<std::uint32_t> table(coney::GameRandom::kTableSize, 0U);
    table[2] = 1U;
    table[6] = 1U;
    fixture.random.setTable(table);
    Doors doors;
    const ObjectTypeInfo info{.className = "dyn_door_fence", .hitpoints = 3};
    const double handle = doors.spawn(fixture.handle(), at("dyn_door_fence"), &info, {}, fixture.world).handle;
    doors.hit(handle, hitBy(HitKind::Charge), fixture.world);
    CHECK(fixture.services.spawned == std::vector<std::string>{"dyn_wooddmg_b", "dyn_wooddmg_a", "dyn_wooddmg_b"});
    // Two draws a board, all on the effects stream.
    CHECK(fixture.random.index(coney::RandomStream::Effects) == 6);
    CHECK(fixture.random.index(coney::RandomStream::Gameplay) == 0);
}

TEST_CASE("walls throw no boards; message 10 stops a barrier being hit", "[world_objects][doors]") {
    // Expected: objects.md#barriers, confirmed (code), but for dyn_door_wall_a hidden: unverified, #707
    // dyn_door_wall_a hidden pins Coney's stand-in: DoorFence_OnHit (0x003b2180) never marks it broken, so it stays
    // with its damaged model, and #707 corrects objects.md#barriers with it.
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info{.className = "dyn_door_fence", .hitpoints = 3};
    const double wall = doors.spawn(fixture.handle(), at("dyn_door_wall_a"), &info, {}, fixture.world).handle;
    doors.setHittable(wall, false);
    CHECK_FALSE(doors.hit(wall, hitBy(HitKind::Plain), fixture.world));
    doors.setHittable(wall, true);
    CHECK(doors.hit(wall, hitBy(HitKind::Plain), fixture.world));
    CHECK(doors.find(wall)->hidden);
    CHECK(fixture.services.spawned.empty());
    // dyn_door_wall_a takes its damaged model and loses its body when broken.
    REQUIRE(fixture.services.models.size() == 1);
    CHECK(fixture.services.models[0].second == coney::world_objects::kBarrierDamagedModel);

    const ObjectTypeInfo chain{.className = "dyn_door_chain_s", .hitpoints = 10};
    coney::test::ObjectWorldFixture other;
    doors.spawn(other.handle(), at("dyn_door_chain_s"), &chain, {}, other.world);
    CHECK(other.paths.edges()[0].flags == 0x10); // dyn_door_chain_s leaves its links alone
}

TEST_CASE("the doors draw their leaves at their poses and a barrier as its model until it breaks",
          "[world_objects][doors]") {
    // Expected: objects.md#leaves, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo store = swinging(1, coney::world_objects::object_type::kBreakAndEnterDoor);
    const double door =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_store"), &store, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    const ObjectTypeInfo fence{.className = "dyn_door_fence", .hitpoints = 10};
    const double barrier = doors.spawn(fixture.handle(), at("dyn_door_fence"), &fence, {}, fixture.world).handle;

    std::vector<coney::world_objects::DoorDraw> draws = coney::world_objects::doorDraws(doors);
    // The store door's two leaves (no model for its frame), then the fence.
    REQUIRE(draws.size() == 3);
    const Door& made = *doors.find(door);
    CHECK(draws[0].handle == made.leaves[0].handle);
    CHECK(draws[0].modelHash == coney::crc32(made.leaves[0].model));
    CHECK(draws[1].position.x == Catch::Approx(made.leaves[1].position.x));
    CHECK(draws[2].handle == barrier);
    CHECK(draws[2].modelHash == coney::crc32("dyn_door_fence"));

    // Hit: the store door's leaves swing to their new rotation; the fence keeps its model, then hides.
    doors.hit(door, hitBy(HitKind::Plain, {4.0F, 7.0F, 0.0F}), fixture.world);
    doors.hit(barrier, hitBy(HitKind::Plain), fixture.world);
    tick(doors, fixture, 2);
    draws = coney::world_objects::doorDraws(doors);
    REQUIRE(draws.size() == 3);
    CHECK(draws[0].rotation.w == Catch::Approx(doors.find(door)->leaves[0].rotation.w));
    CHECK(draws[0].rotation.w != Catch::Approx(1.0F));
    CHECK(draws[2].modelHash == coney::crc32("dyn_door_fence"));
    doors.hit(barrier, hitBy(HitKind::Charge), fixture.world);
    CHECK(coney::world_objects::doorDraws(doors).size() == 2);
}

TEST_CASE("a door whose model is not listed falls back to dyn_dr_ and its name, less a leading dbl",
          "[world_objects][doors]") {
    // Expected: objects.md#models, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo fence{.className = "dyn_door_fence", .hitpoints = 10};
    doors.spawn(fixture.handle(), at("dyn_door_fence"), &fence, {}, fixture.world);
    const ObjectTypeInfo wood = swinging(100);
    doors.spawn(
        fixture.handle(), at("dyn_door_dblwoodfnce_xl"), &wood, [&fixture] { return fixture.handle(); }, fixture.world);
    const std::vector<coney::world_objects::DoorDraw> draws = coney::world_objects::doorDraws(doors);
    REQUIRE(draws.size() == 3);
    CHECK(draws[0].fallbackHash == coney::crc32("dyn_dr_fence"));
    CHECK(draws[1].fallbackHash == coney::crc32("dyn_dr_woodfnce_xl"));
}

TEST_CASE("CamGhostDoor lets the camera's rays through a door's triangles, and only a door's",
          "[world_objects][doors]") {
    // Expected: camera-follow.md#collision, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    coney::world_objects::LevelObjects objects;
    objects.world = fixture.world;
    const ObjectTypeInfo door = swinging(100, 15); // TYPE_DOOR
    const double handle =
        objects.doors
            .spawn(
                fixture.handle(), at("dyn_door_wood"), &door, [&fixture] { return fixture.handle(); }, objects.world)
            .handle;
    REQUIRE((fixture.mesh->triangles()[0].flags & coney::world_objects::kCameraGhostBit) == 0);
    CHECK(objects.ghostForCamera(handle));
    CHECK((fixture.mesh->triangles()[0].flags & coney::world_objects::kCameraGhostBit) != 0);
    CHECK((fixture.mesh->triangles()[1].flags & coney::world_objects::kCameraGhostBit) != 0);
    // Not a door kind, or not a door at all: nothing.
    const ObjectTypeInfo plain = swinging(100, 0);
    coney::world_objects::DoorSpawn other = at("dyn_door_wood");
    other.triangles = {2, 3};
    const double plainHandle =
        objects.doors.spawn(
                         fixture.handle(), other, &plain, [&fixture] { return fixture.handle(); }, objects.world)
            .handle;
    CHECK_FALSE(objects.ghostForCamera(plainHandle));
    CHECK((fixture.mesh->triangles()[2].flags & coney::world_objects::kCameraGhostBit) == 0);
    CHECK_FALSE(objects.ghostForCamera(12345.0));
    CHECK(coney::world_objects::isDoorKind(25));
    CHECK(coney::world_objects::isDoorKind(30));
    CHECK(coney::world_objects::isDoorKind(33));
    CHECK_FALSE(coney::world_objects::isDoorKind(0));
}

TEST_CASE("a roll-up door: closed at its set-up, OpenDoor slides its leaf up and opens the way, CloseDoor shuts it",
          "[world_objects][doors]") {
    // Expected: script-types.md#sliding-doors, confirmed (code)
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    // dyn_door_sliding: the step twice property 6 (0.1 m), no property 7, so property 8's 3 m up the leaf's z axis.
    const ObjectTypeInfo info{.className = "dyn_door_sliding",
                              .hitpoints = 0,
                              .size = {3.0F, 0.2F, 3.0F},
                              .material = 9,
                              .leafWidth = 1.5F,
                              .property6 = 0.05F,
                              .property7 = 0.0F,
                              .property8 = 3.0F,
                              .objectType = 0};
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_rollup"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    const Door& door = *doors.find(handle);
    REQUIRE(door.doorClass == DoorClass::Sliding);
    REQUIRE(door.slidingLeaves.size() == 1);
    CHECK(door.slidingLeaves[0].model == "dyn_dr_rollup");
    CHECK(door.slideAxis == 0);
    CHECK(door.slideLength == Catch::Approx(3.0F));
    CHECK(door.slideStep == Catch::Approx(0.1F));
    CHECK(door.slidingLeaves[0].axis.z == Catch::Approx(1.0F));
    // Set up closed: triangles on, its number's links avoided, the doorway's hole in place; the close sound.
    CHECK(fixture.enabled(0));
    CHECK(fixture.paths.edges()[0].avoid);
    CHECK((fixture.paths.polygons()[3].flags & coney::world::kPathPolygonExcluded) == 0);
    CHECK_FALSE(doors.isOpen(handle));
    CHECK(fixture.services.sounds == std::vector<std::uint32_t>{coney::world_objects::kRollupDoorSound});

    // OpenDoor: the way opens at once, and the leaf climbs 0.1 m every second tick until past 3 m, then settles there.
    doors.command(handle, door_command::kOpen, fixture.world);
    CHECK(doors.isOpen(handle));
    CHECK_FALSE(fixture.enabled(0));
    CHECK_FALSE(fixture.paths.edges()[0].avoid);
    CHECK((fixture.paths.polygons()[3].flags & coney::world::kPathPolygonExcluded) != 0);
    tick(doors, fixture, 2);
    CHECK(door.slidingLeaves[0].offset == Catch::Approx(0.1F));
    CHECK(door.slidingLeaves[0].position().z == Catch::Approx(0.1F));
    tick(doors, fixture, 2 * 40);
    CHECK(door.slidingLeaves[0].offset == Catch::Approx(3.0F));
    CHECK(door.slidingLeaves[0].motion == coney::world_objects::slide_motion::kRest);

    // CloseDoor: the way shuts at once and the leaf comes down.
    doors.command(handle, door_command::kClose, fixture.world);
    CHECK_FALSE(doors.isOpen(handle));
    CHECK(fixture.enabled(0));
    CHECK(fixture.paths.edges()[0].avoid);
    tick(doors, fixture, 2 * 40);
    CHECK(door.slidingLeaves[0].offset == Catch::Approx(0.0F));
}

TEST_CASE("a lift's two-leaf door (dyn_door_ele_c) opens its leaves apart, the first up and the second down",
          "[world_objects][doors]") {
    // Expected: script-types.md#sliding-doors, confirmed (code): SlidingDoor_SpawnLeaves turns the second leaf 180
    // degrees about its y axis and places it 2w along -z; SubSlidingDoor_PlaceLeaf turns a vertical door's second leaf
    // about y, so it slides down.
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    const ObjectTypeInfo info{.className = "dyn_door_sliding",
                              .hitpoints = 0,
                              .size = {2.0F, 0.2F, 3.0F},
                              .material = 9,
                              .leafWidth = 0.0F,
                              .property6 = 0.007F,
                              .property7 = 0.0F,
                              .property8 = 1.6F,
                              .objectType = 0};
    const double handle =
        doors
            .spawn(
                fixture.handle(), at("dyn_door_ele_c"), &info, [&fixture] { return fixture.handle(); }, fixture.world)
            .handle;
    const Door& door = *doors.find(handle);
    REQUIRE(door.slidingLeaves.size() == 2);
    CHECK(door.slidingLeaves[0].axis.z == Catch::Approx(1.0F));
    CHECK(door.slidingLeaves[1].axis.z == Catch::Approx(-1.0F));
    doors.command(handle, door_command::kOpen, fixture.world);
    tick(doors, fixture, 2 * 130);
    const auto rise = [](const coney::world_objects::SlidingLeaf& leaf) { return leaf.position().z - leaf.closed.z; };
    CHECK(rise(door.slidingLeaves[0]) == Catch::Approx(1.6F));
    CHECK(rise(door.slidingLeaves[1]) == Catch::Approx(-1.6F));
}

TEST_CASE("a two-leaf sliding door's command puts its leaves back to the door's pose, the second turned about z; a "
          "lift's pair keeps its own",
          "[world_objects][doors]") {
    // Expected: armies.md#garage-door, confirmed (code): SlidingDoor_StateCommand (0x003f5608) sets, for every type
    // but dyn_door_ele_c, the first leaf's rotation to the door's and the second's to the door's turned 180 degrees
    // about z, on every command; the slide direction SubSlidingDoor_PlaceLeaf (0x003f4950) worked out from the
    // set-up's pose stays.
    coney::test::ObjectWorldFixture fixture;
    Doors doors;
    // An up-and-down door (no property 7): its second leaf is set up turned about y.
    const ObjectTypeInfo info{.className = "dyn_door_sliding",
                              .hitpoints = 0,
                              .size = {3.0F, 0.2F, 3.0F},
                              .material = 9,
                              .leafWidth = 1.5F,
                              .property6 = 0.05F,
                              .property7 = 0.0F,
                              .property8 = 3.0F,
                              .objectType = 0};
    // The door turned a quarter round, so the turn's frame shows.
    const float half = std::numbers::pi_v<float> / 4.0F;
    const auto spawnTurned = [&](std::string type) -> const Door& {
        DoorSpawn spawn = at(std::move(type));
        spawn.rotation = coney::anim::Quat{0.0F, 0.0F, std::sin(half), std::cos(half)};
        const double handle =
            doors.spawn(fixture.handle(), spawn, &info, [&fixture] { return fixture.handle(); }, fixture.world).handle;
        return *doors.find(handle);
    };
    const coney::anim::Vec3 up{0.0F, 0.0F, 1.0F};
    const coney::anim::Vec3 across{1.0F, 0.0F, 0.0F};
    const Door& portcullis = spawnTurned("dyn_door_portcullis");
    REQUIRE(portcullis.slidingLeaves.size() == 2);
    // Set up: the second leaf upside down (about y) and sliding down.
    const coney::world_objects::SlidingLeaf& second = portcullis.slidingLeaves[1];
    CHECK(coney::world_objects::rotate(second.rotation, up).z == Catch::Approx(-1.0F));
    CHECK(second.axis.z == Catch::Approx(-1.0F));
    doors.command(portcullis.handle, door_command::kOpen, fixture.world);
    // After the command: upright again, its x the door's -x (the door's x is +y here), still sliding down.
    CHECK(coney::world_objects::rotate(second.rotation, up).z == Catch::Approx(1.0F));
    CHECK(coney::world_objects::rotate(second.rotation, across).y == Catch::Approx(-1.0F));
    CHECK(second.axis.z == Catch::Approx(-1.0F));
    CHECK(portcullis.slidingLeaves[0].rotation == portcullis.rotation);

    // The lift's pair keeps the set-up's poses.
    const Door& lift = spawnTurned("dyn_door_ele_c");
    REQUIRE(lift.slidingLeaves.size() == 2);
    const coney::anim::Quat liftSecond = lift.slidingLeaves[1].rotation;
    doors.command(lift.handle, door_command::kOpen, fixture.world);
    CHECK(lift.slidingLeaves[1].rotation == liftSecond);
}
