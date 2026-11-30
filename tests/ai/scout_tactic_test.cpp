// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactic_scout.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ai/gangs.h"
#include "ai/tactic_attack.h"
#include "scripting/story_bindings.h"
#include "support/ai_fixtures.h"

// TacticScout (docs/research/stealth.md#scouts): the guards' posts, the scan that spots the player, the fight and the
// run to the phone that calls the gang. Synthetic floor; the player (slot 0) in one gang, the guards in another.

using coney::ai::Brain;
using coney::ai::GoalType;
using coney::anim::Vec3;
using coney::test::AiScene;

namespace {

// A call to the gang the services record.
struct Called {
    int count = 0;
    int delaySeconds = 0;
    Vec3 point;
};

// The level's side of the scouts: a responder spawner when `ready`, a phone at `phone`, and the calls and wanted gangs
// recorded.
struct Level {
    coney::ai::ScoutServices services;
    std::vector<Called> calls;
    std::vector<int> wanted;

    Level(bool ready, std::optional<Vec3> phone) {
        services.responderReady = [ready] { return ready; };
        services.phone = [phone](Vec3 /*from*/, float /*radius*/) { return phone; };
        services.queueGangCall = [this](int count, int delay, Vec3 point) {
            calls.push_back(Called{count, delay, point});
        };
        services.secondWanted = [this](int gang) { return std::ranges::find(wanted, gang) != wanted.end(); };
        services.setSecondWanted = [this](int gang) { wanted.push_back(gang); };
    }
};

// The player's gang and the guards' gang, enemies; returns the guards' gang id and puts the player's in `players`.
int makeSides(AiScene& scene, const std::vector<Brain*>& guards, int& players) {
    auto& gangs = scene.brains.gangs();
    players = gangs.create(0, "Players");
    const int enemies = gangs.create(2, "Guards");
    gangs.addMember(players, scene.player());
    for (Brain* guard : guards) {
        gangs.addMember(enemies, *guard);
    }
    gangs.makeEnemies(players, enemies);
    return enemies;
}

// The scout call: 3 responders after 2 s, phones within 20 m, roaming 4 m.
coney::script::TacticCall scoutCall(int gang) {
    coney::script::TacticCall call;
    call.gang = gang;
    call.kind = coney::script::TacticKind::Scout;
    call.range = 20.0F;
    call.range2 = 4.0F;
    call.count = 3;
    call.count2 = 2;
    return call;
}

} // namespace

TEST_CASE("TacticScout posts each guard, and a guard pushed off his post walks back", "[ai][scout]") {
    AiScene scene;
    scene.brains.setCollision(scene.mesh.get());
    // The guard at (20, 20) faces -y, away from the player at (40, 40).
    Brain& guard = scene.add(Vec3{20.0F, 20.0F, 0.0F}, 180.0F);
    int players = -1;
    const int gang = makeSides(scene, {&guard}, players);
    Level level(true, std::nullopt);
    const coney::ai::TacticServices services{.scripts = &scene.services, .scout = &level.services};
    auto owned = std::make_unique<coney::ai::ScoutTactic>(scoutCall(gang), services);
    scene.brains.gangs().setTactic(gang, std::move(owned));
    scene.run(1);
    REQUIRE(guard.topGoal() != nullptr);
    CHECK(guard.topGoal()->type() == GoalType::Scout);
    CHECK(guard.threatResponse() == 0);
    CHECK(scene.brains.gangs().scans().interval(guard) == coney::ai::kScoutScanMs);

    // Moved 2 m off, he walks back within the slack.
    guard.human().place(Vec3{22.0F, 20.0F, 0.0F}, 180.0F);
    scene.run(150);
    CHECK(std::hypot(guard.human().position().x - 20.0F, guard.human().position().y - 20.0F) <= 0.5F);
    CHECK(level.calls.empty());
}

TEST_CASE("TacticScout posts a guard knocked down alive, and not one knocked out", "[ai][scout]") {
    // Expected: ai-gangs.md#warrior-follow, confirmed (code) at 0x0031a660: ScoutTactic_GiveGoals skips a member who is
    // knocked out, cuffed, or down or dead (Human_IsDownOrDead 0x00227e60, whose states hold no knocked-down bit).
    AiScene scene;
    scene.brains.setCollision(scene.mesh.get());
    Brain& floored = scene.add(Vec3{20.0F, 20.0F, 0.0F}, 180.0F);
    Brain& out = scene.add(Vec3{24.0F, 20.0F, 0.0F}, 180.0F);
    int players = -1;
    const int gang = makeSides(scene, {&floored, &out}, players);
    scene.run(2);
    // One guard takes a knock-down hit with health to spare; the script knocks the other out.
    coney::test::knockDown(scene, floored);
    out.human().script().knockedOut = true;
    REQUIRE(floored.human().state() == coney::human::TargetState::Grounded);
    REQUIRE_FALSE(floored.human().fighter().health().depleted());

    Level level(true, std::nullopt);
    const coney::ai::TacticServices services{.scripts = &scene.services, .scout = &level.services};
    scene.brains.gangs().setTactic(gang, std::make_unique<coney::ai::ScoutTactic>(scoutCall(gang), services));
    scene.run(1);
    CHECK(floored.findGoal(GoalType::Scout) != nullptr);
    CHECK(out.findGoal(GoalType::Scout) == nullptr);
}

TEST_CASE("TacticScout posts no cuffed guard", "[ai][scout]") {
    // Expected: ai-gangs.md#warrior-follow, confirmed (code) at 0x0031a660: ScoutTactic_GiveGoals skips a member
    // Human_IsCuffed (0x00223b70) holds.
    AiScene scene;
    scene.brains.setCollision(scene.mesh.get());
    Brain& guard = scene.add(Vec3{20.0F, 20.0F, 0.0F}, 180.0F);
    Brain& cuffed = scene.add(Vec3{24.0F, 20.0F, 0.0F}, 180.0F);
    int players = -1;
    const int gang = makeSides(scene, {&guard, &cuffed}, players);
    scene.run(2);
    cuffed.human().script().arrested = true;

    Level level(true, std::nullopt);
    const coney::ai::TacticServices services{.scripts = &scene.services, .scout = &level.services};
    scene.brains.gangs().setTactic(gang, std::make_unique<coney::ai::ScoutTactic>(scoutCall(gang), services));
    scene.run(1);
    CHECK(guard.findGoal(GoalType::Scout) != nullptr);
    CHECK(cuffed.findGoal(GoalType::Scout) == nullptr);
}

TEST_CASE("a guard who spots the player fights him and one runs to the phone to call the gang", "[ai][scout]") {
    AiScene scene;
    scene.brains.setCollision(scene.mesh.get());
    // The guard at (40, 50) faces -y, toward the player at (40, 40); the phone 6 m behind him.
    Brain& guard = scene.add(Vec3{40.0F, 50.0F, 0.0F}, 180.0F);
    int players = -1;
    const int gang = makeSides(scene, {&guard}, players);
    Level level(true, Vec3{40.0F, 56.0F, 0.0F});
    const coney::ai::TacticServices services{.scripts = &scene.services, .scout = &level.services};
    scene.brains.gangs().setTactic(gang, std::make_unique<coney::ai::ScoutTactic>(scoutCall(gang), services));
    scene.run(2);
    CHECK(guard.findGoal(coney::ai::kMeleeGoal) != nullptr);
    REQUIRE(guard.findGoal(GoalType::CallGang) != nullptr);
    CHECK(level.services.callerActive);

    // He runs there, calls for 1.5 s, and the player's gang is wanted.
    for (int k = 0; k < 300 && level.calls.empty(); ++k) {
        scene.run(1);
    }
    REQUIRE(level.calls.size() == 1);
    CHECK(level.calls[0].count == 3);
    CHECK(level.calls[0].delaySeconds == 2);
    CHECK(level.wanted == std::vector<int>{players});
    scene.run(1);
    CHECK_FALSE(level.services.callerActive);
    CHECK(guard.findGoal(GoalType::CallGang) == nullptr);
}

TEST_CASE("with no responder spawner, or the gang called on already, the spotting guard only fights", "[ai][scout]") {
    for (const bool ready : {false, true}) {
        AiScene scene;
        scene.brains.setCollision(scene.mesh.get());
        Brain& guard = scene.add(Vec3{40.0F, 50.0F, 0.0F}, 180.0F);
        int players = -1;
        const int gang = makeSides(scene, {&guard}, players);
        Level level(ready, Vec3{40.0F, 56.0F, 0.0F});
        if (ready) {
            level.wanted.push_back(players);
        }
        const coney::ai::TacticServices services{.scripts = &scene.services, .scout = &level.services};
        scene.brains.gangs().setTactic(gang, std::make_unique<coney::ai::ScoutTactic>(scoutCall(gang), services));
        scene.run(2);
        CHECK(guard.findGoal(coney::ai::kMeleeGoal) != nullptr);
        CHECK(guard.findGoal(GoalType::CallGang) == nullptr);
    }
}

TEST_CASE("a CallGang goal with no phone calls where the caller stands", "[ai][scout]") {
    // Expected: stealth.md#spotted, confirmed (code)
    AiScene scene;
    Brain& caller = scene.add(Vec3{30.0F, 30.0F, 0.0F}, 0.0F);
    Level level(true, std::nullopt);
    caller.pushGoal(std::make_unique<coney::ai::CallGangGoal>(
        coney::ai::CallOrder{.gang = 4, .radius = 10.0F, .count = 1, .delaySeconds = 0}, level.services));
    scene.run(1);
    CHECK(level.calls.empty());
    scene.run(60);
    REQUIRE(level.calls.size() == 1);
    CHECK(level.calls[0].point.x == 30.0F);
    CHECK(level.wanted == std::vector<int>{4});
}

namespace {

// A guard of a ScoutTactic gang, posted at (20, 20) and facing away from the player at (40, 40), and his gang's
// tactic, for events sent to the tactic directly (ScoutTactic::event, docs/research/stealth.md#spotted).
struct PostedGuard {
    AiScene scene;
    Level level{true, Vec3{20.0F, 26.0F, 0.0F}};
    Brain* guard = nullptr;
    coney::ai::Gang* gang = nullptr;

    PostedGuard() {
        scene.brains.setCollision(scene.mesh.get());
        guard = &scene.add(Vec3{20.0F, 20.0F, 0.0F}, 180.0F);
        int players = -1;
        const int id = makeSides(scene, {guard}, players);
        const coney::ai::TacticServices services{.scripts = &scene.services, .scout = &level.services};
        scene.brains.gangs().setTactic(id, std::make_unique<coney::ai::ScoutTactic>(scoutCall(id), services));
        scene.run(1);
        gang = scene.brains.gangs().find(id);
    }

    // The tactic's answer to event `id` naming the player.
    bool send(int id) {
        return gang->tactic()->event(*gang, *guard, coney::ai::BrainEvent{.id = id, .other = &scene.player()});
    }
};

} // namespace

TEST_CASE("a guard with no goal who sees an enemy fights him and runs to call the gang, with no help call",
          "[ai][scout]") {
    // Expected: stealth.md#spotted, confirmed (code)
    PostedGuard posted;
    posted.guard->clearGoals();
    REQUIRE(posted.guard->topGoal() == nullptr);
    CHECK(posted.send(coney::ai::kEventEnemyAdded));
    CHECK(posted.guard->findGoal(coney::ai::kMeleeGoal) != nullptr);
    CHECK(posted.guard->findGoal(GoalType::CallGang) != nullptr);
    CHECK(posted.guard->helpCalls() == 0);
}

TEST_CASE("a posted guard told of a sighting or an attack calls for help; a hit does not", "[ai][scout]") {
    // Expected: stealth.md#spotted, confirmed (code)
    for (const int id : {coney::ai::kEventEnemyAdded, coney::ai::kEventAttackWarning, coney::ai::kEventDamaged}) {
        PostedGuard posted;
        // In sight for the hit: the player before him.
        posted.scene.player().human().place(Vec3{20.0F, 17.0F, 0.0F}, 0.0F);
        CHECK(posted.send(id));
        CHECK(posted.guard->findGoal(coney::ai::kMeleeGoal) != nullptr);
        CHECK(posted.guard->helpCalls() == (id == coney::ai::kEventDamaged ? 0 : 1));
    }
}

TEST_CASE("a cuffed guard does nothing about an enemy", "[ai][scout]") {
    // Expected: stealth.md#spotted, confirmed (code)
    PostedGuard posted;
    posted.guard->human().script().arrested = true;
    CHECK(posted.send(coney::ai::kEventEnemyAdded));
    CHECK(posted.guard->findGoal(coney::ai::kMeleeGoal) == nullptr);
    CHECK(posted.guard->findGoal(GoalType::CallGang) == nullptr);
    CHECK(posted.guard->helpCalls() == 0);
}

namespace {

// A wall at y = 18.5 between the posted guard at (20, 20) and a hitter at (20, 17) behind him.
std::unique_ptr<coney::raycast::CollisionMesh> wallBehindGuard() {
    return coney::test::makeMesh(coney::test::join(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F),
                                                   coney::test::wallFacingPlusY(18.5F, 10.0F, 30.0F, 0.0F, 4.0F)));
}

} // namespace

TEST_CASE("a posted guard hit from out of sight by a hurting hit fights back and runs to call the gang",
          "[ai][scout]") {
    // A hurting hit takes the hitter with no sight test (0x0031a818, the +0x11 read at 0x0031a8d0).
    // Expected: stealth.md#spotted, confirmed (code)
    const auto walled = wallBehindGuard();
    PostedGuard posted;
    posted.guard->setCollision(walled.get());
    posted.scene.player().human().place(Vec3{20.0F, 17.0F, 0.0F}, 0.0F);
    REQUIRE_FALSE(posted.guard->hasLineOfSight(posted.scene.player()));
    CHECK(posted.gang->tactic()->event(
        *posted.gang, *posted.guard,
        coney::ai::BrainEvent{.id = coney::ai::kEventDamaged, .other = &posted.scene.player(), .hurt = true}));
    CHECK(posted.guard->findGoal(coney::ai::kMeleeGoal) != nullptr);
    CHECK(posted.guard->findGoal(GoalType::CallGang) != nullptr);
    CHECK(posted.guard->target() == &posted.scene.player());
    CHECK(posted.guard->helpCalls() == 0);
}

TEST_CASE("a hit that does not hurt from out of sight names no one: no fight, no listing, no target", "[ai][scout]") {
    // A hit that does not hurt takes the hitter only when seen (0x0031a818); unseen, no one is taken: a posted guard
    // would investigate (a Coney stand-in: nothing), and one already fighting does nothing.
    // Expected: stealth.md#spotted, confirmed (code)
    const auto walled = wallBehindGuard();
    PostedGuard posted;
    posted.guard->setCollision(walled.get());
    Brain& hitter = posted.scene.add(Vec3{20.0F, 17.0F, 0.0F}, 0.0F);
    posted.scene.brains.gangs().addMember(posted.scene.player().gang()->id(), hitter);
    REQUIRE_FALSE(posted.guard->hasLineOfSight(hitter));
    const coney::ai::BrainEvent soft{.id = coney::ai::kEventDamaged, .other = &hitter, .hurt = false};

    SECTION("posted") {
        CHECK(posted.gang->tactic()->event(*posted.gang, *posted.guard, soft));
        CHECK(posted.guard->findGoal(coney::ai::kMeleeGoal) == nullptr);
        CHECK(posted.guard->findGoal(GoalType::CallGang) == nullptr);
    }
    SECTION("already fighting") {
        // The player at (40, 40), in sight, warns of an attack: the guard fights him.
        REQUIRE(posted.send(coney::ai::kEventAttackWarning));
        REQUIRE(posted.guard->findGoal(coney::ai::kMeleeGoal) != nullptr);
        CHECK(posted.gang->tactic()->event(*posted.gang, *posted.guard, soft));
        CHECK(std::ranges::find(posted.guard->enemies(), &hitter) == posted.guard->enemies().end());
        CHECK(posted.guard->target() == &posted.scene.player());
    }
}
