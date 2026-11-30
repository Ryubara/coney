// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/enemy_scan.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ai/gangs.h"
#include "ai/sectors.h"
#include "ai/steering.h"
#include "ai/tactic.h"
#include "core/crowd_limits.h"
#include "core/engine_limits.h"
#include "raycast/collision_mesh.h"
#include "support/ai_fixtures.h"
#include "support/collision_fixtures.h"

// The AI's enemy scan (docs/research/ai-fights.md#enemy-scan): what a scanner lists, what it keeps and drops, and when
// it scans. Synthetic floors; the player (slot 0) in one gang, the guards in an enemy gang.

using coney::ai::Brain;
using coney::ai::kScanMaxEnemies;
using coney::ai::nearestSeen;
using coney::ai::scanEnemies;
using coney::ai::scanSees;
using coney::ai::SightCandidate;
using coney::anim::Vec3;

namespace {

// Puts the player in gang "Players" and `guards` in gang "Guards", enemies of each other.
void makeSides(coney::test::AiScene& scene, const std::vector<Brain*>& guards) {
    auto& gangs = scene.brains.gangs();
    const int players = gangs.create(0, "Players");
    const int enemies = gangs.create(2, "Guards");
    gangs.addMember(players, scene.player());
    for (Brain* guard : guards) {
        gangs.addMember(enemies, *guard);
    }
    gangs.makeEnemies(players, enemies);
}

// Whether `brain` lists `other`.
bool lists(const Brain& brain, const Brain& other) {
    return std::ranges::find(brain.enemies(), &other) != brain.enemies().end();
}

} // namespace

TEST_CASE("a guard lists an enemy in his cone and sight, and only behind him within the near radius", "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code)
    coney::test::AiScene scene;
    scene.brains.setCollision(scene.mesh.get());
    // The guard at (40, 50) faces -y, toward the player at (40, 40).
    Brain& guard = scene.add(Vec3{40.0F, 50.0F, 0.0F}, 180.0F);
    makeSides(scene, {&guard});
    scene.run(1);
    CHECK(scanSees(guard, scene.player()));
    // His own update's scan has listed him already; forgotten, a scan lists him again.
    CHECK(lists(guard, scene.player()));
    guard.forget(scene.player());
    CHECK(scanEnemies(scene.brains.gangs(), guard) == 1);
    CHECK(lists(guard, scene.player()));
    CHECK(scanEnemies(scene.brains.gangs(), guard) == 0); // listed already

    // Turned away he no longer sees him 10 m off, but does within 1.5 m of a standing player.
    coney::test::AiScene behind;
    behind.brains.setCollision(behind.mesh.get());
    Brain& far = behind.add(Vec3{40.0F, 50.0F, 0.0F}, 0.0F);
    Brain& near = behind.add(Vec3{40.0F, 41.2F, 0.0F}, 0.0F);
    makeSides(behind, {&far, &near});
    behind.run(1);
    CHECK_FALSE(scanSees(far, behind.player()));
    CHECK(scanSees(near, behind.player()));
}

TEST_CASE("a wall hides an enemy, and a friend or an enemy beyond the sight range is never listed", "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code)
    coney::test::AiScene scene;
    scene.mesh =
        coney::test::makeMesh(coney::test::join(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F),
                                                coney::test::wallFacingPlusY(45.0F, 30.0F, 50.0F, 0.0F, 4.0F)));
    scene.brains.setCollision(scene.mesh.get());
    Brain& walled = scene.add(Vec3{40.0F, 50.0F, 0.0F}, 180.0F);
    Brain& distant = scene.add(Vec3{70.0F, 40.0F, 0.0F}, 90.0F);
    distant.setSight(25.0F, distant.fieldOfView());
    makeSides(scene, {&walled, &distant});
    Brain& friendly = scene.add(Vec3{45.0F, 40.0F, 0.0F}, 90.0F);
    scene.run(1);
    CHECK_FALSE(scanSees(walled, scene.player()));
    CHECK_FALSE(scanSees(distant, scene.player()));
    CHECK(scanEnemies(scene.brains.gangs(), friendly) == 0);
}

TEST_CASE("an enemy out of sight is dropped beyond 3 m and kept within it", "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code)
    coney::test::AiScene scene;
    scene.mesh =
        coney::test::makeMesh(coney::test::join(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F),
                                                coney::test::wallFacingPlusY(45.0F, 30.0F, 50.0F, 0.0F, 4.0F)));
    scene.brains.setCollision(scene.mesh.get());
    Brain& guard = scene.add(Vec3{40.0F, 50.0F, 0.0F}, 180.0F);
    makeSides(scene, {&guard});
    scene.run(1);
    // Listed by hand, then behind the wall 10 m off: the scan drops him.
    guard.addEnemy(scene.player());
    scanEnemies(scene.brains.gangs(), guard);
    CHECK_FALSE(lists(guard, scene.player()));
    // Within 3 m (behind the guard, unseen) he stays.
    scene.player().human().place(Vec3{40.0F, 52.5F, 0.0F}, 0.0F);
    scene.run(1);
    guard.addEnemy(scene.player());
    scanEnemies(scene.brains.gangs(), guard);
    CHECK(lists(guard, scene.player()));
}

TEST_CASE("an enemy the scan drops loses only his place in the list: target, attack slot and detour stay",
          "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code): Brain_ScanEnemies 0x0028b358 drops an old entry out of sight
    // beyond 3 m by clearing his slot of the list (HandleArray16_ClearAt 0x004de238) and nothing else; the target
    // (+0x124) goes later, through the fight and Melee goals (ai-fights.md#enemy-scan, "What drops the target"). Issue
    // 1743.
    coney::test::AiScene scene;
    scene.mesh =
        coney::test::makeMesh(coney::test::join(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F),
                                                coney::test::wallFacingPlusY(45.0F, 30.0F, 50.0F, 0.0F, 4.0F)));
    scene.brains.setCollision(scene.mesh.get());
    Brain& guard = scene.add(Vec3{40.0F, 50.0F, 0.0F}, 180.0F);
    makeSides(scene, {&guard});
    scene.run(1);
    Brain& player = scene.player();
    // Listed, his target (an attack slot on the player), the player's target (an attack slot on the guard), a detour.
    guard.addEnemy(player);
    guard.setTarget(&player);
    player.setTarget(&guard);
    coney::ai::setAvoiding(guard, &player);
    REQUIRE(guard.target() == &player);
    REQUIRE(std::ranges::find(guard.attackSlots(), &player) != guard.attackSlots().end());
    const bool inSectors = guard.sectorRecord().heldBy(player);
    // Behind the wall 10 m off: dropped from the list, the rest kept.
    scanEnemies(scene.brains.gangs(), guard);
    CHECK_FALSE(lists(guard, player));
    CHECK(guard.target() == &player);
    CHECK(std::ranges::find(guard.attackSlots(), &player) != guard.attackSlots().end());
    CHECK(guard.steering().avoiding == &player);
    CHECK(guard.sectorRecord().heldBy(player) == inSectors);
}

TEST_CASE("a wounded scanner's emptied list leaves his target", "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code): for a scanner Human_IsDownOrDead 0x00227e60 calls down,
    // Brain_ScanEnemies 0x0028b358 only clears the list (HandleArray16_Clear); the target (+0x124) stays. Issue 1743.
    coney::test::AiScene scene;
    scene.brains.setCollision(scene.mesh.get());
    Brain& guard = scene.add(Vec3{40.0F, 50.0F, 0.0F}, 180.0F);
    makeSides(scene, {&guard});
    scene.run(1);
    REQUIRE(lists(guard, scene.player()));
    guard.setTarget(&scene.player());
    REQUIRE(guard.target() == &scene.player());
    guard.human().setWounded(true);
    scanEnemies(scene.brains.gangs(), guard);
    CHECK(guard.enemies().empty());
    CHECK(guard.target() == &scene.player());
}

TEST_CASE("the schedule scans each brain once an interval, at most five an update", "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code)
    coney::test::AiScene scene;
    std::vector<Brain*> guards;
    guards.reserve(7);
    for (int k = 0; k < 7; ++k) {
        guards.push_back(&scene.add(Vec3{30.0F + static_cast<float>(k), 60.0F, 0.0F}, 180.0F));
    }
    makeSides(scene, guards);
    coney::ai::ScanSchedule schedule;
    schedule.setInterval(*guards[0], 500);
    CHECK(schedule.interval(*guards[0]) == 500);
    CHECK(schedule.interval(*guards[1]) == coney::ai::kScanIntervalMs);
    schedule.beginUpdate();
    int scanned = 0;
    for (Brain* guard : guards) {
        scanned += schedule.maybeScan(scene.brains.gangs(), *guard, 0) ? 1 : 0;
    }
    CHECK(scanned == coney::ai::kScanTokens);
    // The next update the two refused scan; the first not before its 500 ms.
    schedule.beginUpdate();
    CHECK(schedule.maybeScan(scene.brains.gangs(), *guards[5], 33));
    CHECK_FALSE(schedule.maybeScan(scene.brains.gangs(), *guards[0], 33));
    CHECK(schedule.maybeScan(scene.brains.gangs(), *guards[0], 500));
}

TEST_CASE("a gang always seen is listed anywhere in sight range, behind the scanner and behind a wall", "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code). Brain_ScanEnemies 0x0028b358 reads the member's gang's
    // always-seen byte (+0xdc, GangSetAlwaysSeen 0x0016bde8): set, it skips Human_MaySpectate and the whole sight step
    // (near radius, view cone, line of sight); the shadow rule and the filter still apply.
    coney::test::AiScene scene;
    scene.mesh =
        coney::test::makeMesh(coney::test::join(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F),
                                                coney::test::wallFacingPlusY(45.0F, 30.0F, 50.0F, 0.0F, 4.0F)));
    scene.brains.setCollision(scene.mesh.get());
    // 10 m off, facing away, a wall between them.
    Brain& guard = scene.add(Vec3{40.0F, 50.0F, 0.0F}, 0.0F);
    makeSides(scene, {&guard});
    scene.run(1);
    REQUIRE_FALSE(scanSees(guard, scene.player()));
    auto& gangs = scene.brains.gangs();
    REQUIRE(scene.player().gang() != nullptr);
    gangs.setAlwaysSeen(scene.player().gang()->id(), true);
    CHECK(scanSees(guard, scene.player()));
    guard.forget(scene.player());
    CHECK(scanEnemies(gangs, guard) == 1);
    CHECK(lists(guard, scene.player()));
}

TEST_CASE("a wounded scanner's list goes, an arrested one's stays", "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan and characters-locomotion.md#ai-locomotion (Human_IsWounded 0x00227d98: state
    // 0x10000), confirmed (code). Brain_ScanEnemies 0x0028b358 empties the list of a scanner Human_IsDownOrDead
    // 0x00227e60 calls down: states 0x180050000, dead, dying, knocked out or wounded (0x10000); arrested is none of
    // them.
    for (const bool wounded : {true, false}) {
        INFO((wounded ? "wounded" : "arrested"));
        coney::test::AiScene scene;
        scene.brains.setCollision(scene.mesh.get());
        Brain& guard = scene.add(Vec3{40.0F, 50.0F, 0.0F}, 180.0F);
        makeSides(scene, {&guard});
        scene.run(1);
        REQUIRE(lists(guard, scene.player()));
        if (wounded) {
            guard.human().setWounded(true);
        } else {
            guard.human().setArrested(true);
        }
        scanEnemies(scene.brains.gangs(), guard);
        CHECK(lists(guard, scene.player()) != wounded);
    }
}

TEST_CASE("a scanner whose gang is fighting lists an enemy more than 1.9 m above him, unless his class role is 10",
          "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code). Human_MaySpectate 0x002225d8 passes a scanner that may not
    // start a fight (Brain_MayStartFight 0x002904e0 is 0: here his gang's alert state +0x32 is 1, fighting, as
    // Gang_SetAlertState 0x00164a28 sets it) unless his class role (+0x11b) is 10; else the 1.9 m height limit
    // applies. A role Coney does not know is not counted as a pass: the limit applies (a Coney stand-in, #1011).
    struct Case {
        int alert;
        std::optional<int> role;
        bool listed;
    };
    for (const Case c :
         {Case{coney::ai::kGangCalm, 3, false}, Case{coney::ai::kGangFighting, 3, true},
          Case{coney::ai::kGangFighting, 10, false}, Case{coney::ai::kGangFighting, std::nullopt, false}}) {
        INFO("alert " << c.alert << ", role " << c.role.value_or(-1));
        coney::test::AiScene scene;
        scene.brains.setCollision(scene.mesh.get());
        Brain& guard = scene.add(Vec3{40.0F, 50.0F, 0.0F}, 180.0F);
        makeSides(scene, {&guard});
        auto& gangs = scene.brains.gangs();
        coney::ai::GangLookups lookups;
        lookups.role = [&guard, role = c.role](const Brain& brain) {
            return &brain == &guard ? role : std::optional<int>{};
        };
        gangs.setLookups(std::move(lookups));
        scene.run(1);
        REQUIRE(guard.gang() != nullptr);
        guard.gang()->setAlertState(c.alert);
        // Up on something 2.5 m high, 10 m ahead of the guard and in his sight.
        scene.player().human().place(Vec3{40.0F, 40.0F, 2.5F}, 0.0F);
        CHECK(scanSees(guard, scene.player()) == c.listed);
    }
}

namespace {

// The player's gang and `guards` guards in enemy gangs of ten, the guards in rows north of the player; returns the
// scene's members in table order (the player first).
std::vector<Brain*> crowdOfGuards(coney::test::AiScene& scene, int guards) {
    auto& gangs = scene.brains.gangs();
    const int players = gangs.create(0, "Players");
    gangs.addMember(players, scene.player());
    std::vector<Brain*> members{&scene.player()};
    int gang = -1;
    for (int k = 0; k < guards; ++k) {
        if (k % 10 == 0) {
            gang = gangs.create(2, "Guards " + std::to_string(k / 10));
            gangs.makeEnemies(players, gang);
        }
        const int column = k % 40;
        const int row = k / 40;
        members.push_back(
            &scene.add(Vec3{20.0F + static_cast<float>(column), 50.0F + static_cast<float>(row), 0.0F}, 180.0F));
        gangs.addMember(gang, *members.back());
    }
    return members;
}

// One gangs' update at `nowMs`, then every member in table order asks the schedule; returns how many scanned.
int scansOfOneUpdate(coney::test::AiScene& scene, const std::vector<Brain*>& members, std::uint64_t nowMs) {
    auto& gangs = scene.brains.gangs();
    gangs.update(nowMs);
    int scanned = 0;
    for (Brain* member : members) {
        scanned += gangs.scans().maybeScan(gangs, *member, nowMs) ? 1 : 0;
    }
    return scanned;
}

} // namespace

TEST_CASE("with the original's 60 brains in gangs an update scans five", "[ai][scan][crowd]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code): AI_TakeScanToken 0x00293cd0, 5 an update
    coney::test::AiScene scene;
    const std::vector<Brain*> members = crowdOfGuards(scene, 59);
    REQUIRE(members.size() == 60);
    CHECK(scansOfOneUpdate(scene, members, 0) == coney::crowd::kOrigScanTokens);
    CHECK(scansOfOneUpdate(scene, members, 33) == coney::crowd::kOrigScanTokens);
}

TEST_CASE("past 60 brains in gangs an update scans five per 60, at most twenty, and the refused scan next",
          "[ai][scan][crowd]") {
    // Expected: unverified, #1569 (Coney's own rule past the original's 60 humans: docs/engine/crowd-rules.md)
    coney::test::AiScene scene;
    const std::vector<Brain*> members = crowdOfGuards(scene, 120);
    REQUIRE(members.size() == 121);
    // 121 brains: 11 tokens an update; every brain has scanned after 11 updates, in table order.
    int total = 0;
    for (int update = 0; update < 11; ++update) {
        const int scanned = scansOfOneUpdate(scene, members, static_cast<std::uint64_t>(update) * 33U);
        CHECK(scanned == 11);
        total += scanned;
    }
    CHECK(total == 121);
    // None is due again before its 2 s.
    CHECK(scansOfOneUpdate(scene, members, 400) == 0);

    coney::test::AiScene big;
    const std::vector<Brain*> crowd = crowdOfGuards(big, 300);
    CHECK(scansOfOneUpdate(big, crowd, 0) == coney::crowd::kCrowdScanTokenCap);
}

TEST_CASE("the scan casts its lines of sight nearest first and stops once 16 are seen", "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code): step 4 of Brain_ScanEnemies 0x0028b358 keeps the nearest 16
    // of all it found, so a member farther than 16 found ones leaves the list whatever his line of sight; issue 1555.
    // 24 candidates 1 m to 24 m away, listed farthest first.
    std::vector<SightCandidate> candidates;
    for (int metres = 24; metres >= 1; --metres) {
        candidates.push_back(SightCandidate{.distance = static_cast<float>(metres), .needsRay = true});
    }
    std::vector<float> cast;
    std::vector<float> blocked;
    const auto line = [&](std::size_t k) {
        cast.push_back(candidates[k].distance);
        return std::ranges::find(blocked, candidates[k].distance) == blocked.end();
    };
    // Every line clear: 16 cast, nearest first, and the 16 nearest found.
    std::vector<bool> found = nearestSeen(candidates, kScanMaxEnemies, line);
    CHECK(cast == std::vector<float>{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
    for (std::size_t k = 0; k < candidates.size(); ++k) {
        CHECK(found[k] == (candidates[k].distance <= 16.0F));
    }
    // A blocked line is not counted: with 2, 5 and 7 m blocked the rays go on to 19 m.
    cast.clear();
    blocked = {2.0F, 5.0F, 7.0F};
    found = nearestSeen(candidates, kScanMaxEnemies, line);
    CHECK(cast.size() == 19);
    CHECK(cast.back() == 19.0F);
    CHECK_FALSE(found[candidates.size() - 2]);  // 2 m
    CHECK(found[candidates.size() - 19]);       // 19 m
    CHECK_FALSE(found[candidates.size() - 20]); // 20 m: never cast
    // A member whose gang is always seen counts without a ray; one the scanner refers to is cast however far, and so
    // is one as far as the 16th found.
    cast.clear();
    blocked.clear();
    candidates[candidates.size() - 1].needsRay = false; // 1 m
    candidates[0].referred = true;                      // 24 m
    candidates.push_back(SightCandidate{.distance = 16.0F, .needsRay = true});
    found = nearestSeen(candidates, kScanMaxEnemies, line);
    CHECK(cast == std::vector<float>{2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 16, 24});
    CHECK(found[candidates.size() - 2]); // 1 m, no ray
    CHECK(found[0]);                     // 24 m, referred to
    CHECK(found.back());                 // the second at 16 m
    CHECK_FALSE(found[1]);               // 23 m
}

TEST_CASE("a brain refers to another through its target, enemy list, attack slots, sectors and detour", "[ai][scan]") {
    // Expected: ai-fights.md#in-coney, confirmed (code): the fields Brain::forget() clears, which the scan keeps
    // testing
    coney::test::AiScene scene;
    Brain& owner = scene.add(Vec3{40.0F, 60.0F, 0.0F}, 180.0F);
    Brain& other = scene.add(Vec3{40.0F, 61.0F, 0.0F}, 0.0F); // 1 m off: in a sector of owner's
    Brain& stranger = scene.add(Vec3{60.0F, 60.0F, 0.0F}, 0.0F);
    CHECK_FALSE(owner.refersTo(stranger));
    // The sectors: other is the nearest in one, until forgotten.
    static_cast<void>(owner.sectors(coney::ai::kSectorAgeMs));
    REQUIRE(owner.sectorRecord().heldBy(other));
    CHECK(owner.refersTo(other));
    owner.forget(other);
    CHECK_FALSE(owner.refersTo(other));
    // The enemy list.
    owner.addEnemy(other);
    CHECK(owner.refersTo(other));
    owner.forget(other);
    CHECK_FALSE(owner.refersTo(other));
    // The target, and the attack slot it takes on the target.
    owner.setTarget(&other);
    REQUIRE(owner.target() == &other);
    CHECK(owner.refersTo(other));
    REQUIRE(std::ranges::find(other.attackSlots(), &owner) != other.attackSlots().end());
    CHECK(other.refersTo(owner));
    owner.forget(other);
    other.forget(owner);
    CHECK_FALSE(owner.refersTo(other));
    CHECK_FALSE(other.refersTo(owner));
    // The detour.
    coney::ai::setAvoiding(owner, &other);
    CHECK(owner.refersTo(other));
    owner.forget(other);
    CHECK_FALSE(owner.refersTo(other));
}

TEST_CASE("with more than 16 enemies in sight a scan lists the nearest 16 and keeps a farther target", "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code): more than 16 found, the 16 nearest are kept and the rest
    // lose their slot of the list (Brain_ScanEnemies 0x0028b358, step 4), nothing more: a target among them stays the
    // target. Corrected by issue 1743: task 1555 pinned the target's drop, which was Coney's stand-in
    // (Brain::forget()), not the original's.
    coney::test::AiScene scene;
    Brain& guard = scene.add(Vec3{40.0F, 70.0F, 0.0F}, 180.0F);
    // 20 enemies straight ahead, 2 m to 21 m off, listed farthest first.
    std::vector<Brain*> enemies;
    enemies.reserve(20);
    for (int k = 19; k >= 0; --k) {
        const float side = (k % 2 == 0) ? 0.3F : -0.3F;
        enemies.push_back(&scene.add(Vec3{40.0F + side, 68.0F - static_cast<float>(k), 0.0F}, 0.0F));
    }
    auto& gangs = scene.brains.gangs();
    // Two gangs of 10 (a gang's most members), both enemies of the guard's.
    const int guards = gangs.create(2, "Guards");
    const int far = gangs.create(3, "Far");
    const int near = gangs.create(3, "Near");
    gangs.addMember(guards, guard);
    for (std::size_t k = 0; k < enemies.size(); ++k) {
        gangs.addMember(k < 10 ? far : near, *enemies[k]);
    }
    scene.run(1);
    gangs.makeEnemies(guards, far);
    gangs.makeEnemies(guards, near);
    Brain& farthest = *enemies.front();
    guard.setTarget(&farthest);
    REQUIRE(guard.target() == &farthest);
    CHECK(scanEnemies(gangs, guard) == static_cast<int>(kScanMaxEnemies));
    // The nearest 16, nearest first; the farthest, his target, off the list and still the target.
    REQUIRE(guard.enemies().size() == kScanMaxEnemies);
    for (std::size_t k = 0; k < kScanMaxEnemies; ++k) {
        CHECK(guard.enemies()[k] == enemies[enemies.size() - 1 - k]);
    }
    CHECK(guard.target() == &farthest);
    CHECK_FALSE(lists(guard, farthest));
}

TEST_CASE("under the engine limits preset past 60 brains in gangs an update scans the original's five",
          "[ai][scan][crowd][engine-limits]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code): AI_TakeScanToken 0x00293cd0, 5 an update; the preset pins
    // the lift at it (docs/guides/running-options.md#engine-limits)
    coney::test::AiScene scene;
    scene.brains.setEngineLimits(coney::EngineLimits::Original);
    const std::vector<Brain*> members = crowdOfGuards(scene, 120);
    REQUIRE(members.size() == 121);
    CHECK(scansOfOneUpdate(scene, members, 0) == coney::crowd::kOrigScanTokens);
    CHECK(scansOfOneUpdate(scene, members, 33) == coney::crowd::kOrigScanTokens);
}

TEST_CASE("the gang's shared target is filed at distance 0, so past 16 found it is listed first and kept",
          "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code): Brain_ScanEnemies 0x0028b358 step 2 files the gang's shared
    // target, when valid and not found already, with key 0; past 16 found the list is sorted by key (SortByKeyAscending
    // 0x003868d0) and the first 16 kept.
    coney::test::AiScene scene;
    Brain& guard = scene.add(Vec3{40.0F, 70.0F, 0.0F}, 180.0F); // faces -y
    // 19 enemies straight ahead, 2 m to 20 m off, listed farthest first; the shared target 9 m behind him, unseen.
    std::vector<Brain*> ahead;
    for (int k = 18; k >= 0; --k) {
        const float side = (k % 2 == 0) ? 0.3F : -0.3F;
        ahead.push_back(&scene.add(Vec3{40.0F + side, 68.0F - static_cast<float>(k), 0.0F}, 0.0F));
    }
    Brain& shared = scene.add(Vec3{40.0F, 79.0F, 0.0F}, 0.0F);
    auto& gangs = scene.brains.gangs();
    const int guards = gangs.create(2, "Guards");
    const int far = gangs.create(3, "Far");
    const int near = gangs.create(3, "Near");
    gangs.addMember(guards, guard);
    for (std::size_t k = 0; k < ahead.size(); ++k) {
        gangs.addMember(k < 9 ? far : near, *ahead[k]);
    }
    gangs.addMember(far, shared);
    scene.run(1);
    gangs.makeEnemies(guards, far);
    gangs.makeEnemies(guards, near);
    gangs.find(guards)->setChosenTarget(&shared);
    REQUIRE_FALSE(scanSees(guard, shared));
    CHECK(scanEnemies(gangs, guard) == static_cast<int>(kScanMaxEnemies));
    // The shared target first, then the 15 nearest; the 16th nearest (17 m) is left out.
    REQUIRE(guard.enemies().size() == kScanMaxEnemies);
    CHECK(guard.enemies()[0] == &shared);
    for (std::size_t k = 1; k < kScanMaxEnemies; ++k) {
        CHECK(guard.enemies()[k] == ahead[ahead.size() - k]);
    }
    CHECK_FALSE(lists(guard, *ahead[ahead.size() - kScanMaxEnemies]));
}

TEST_CASE("with 16 or fewer found the list and the new-enemy events keep the gangs' order", "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code): Brain_ScanEnemies 0x0028b358 sorts only when more than 16
    // are found; otherwise event 0xb goes to each new one in the order found (gang by gang, slot by slot) and the list
    // is rewritten in that order.
    coney::test::AiScene scene;
    Brain& guard = scene.add(Vec3{40.0F, 70.0F, 0.0F}, 180.0F); // faces -y
    Brain& first = scene.add(Vec3{40.0F, 60.0F, 0.0F}, 0.0F);   // 10 m
    Brain& second = scene.add(Vec3{40.3F, 66.0F, 0.0F}, 0.0F);  // 4 m
    Brain& third = scene.add(Vec3{39.7F, 63.0F, 0.0F}, 0.0F);   // 7 m
    Brain& fourth = scene.add(Vec3{40.6F, 65.0F, 0.0F}, 0.0F);  // 5 m, in the next gang
    auto& gangs = scene.brains.gangs();
    const int guards = gangs.create(2, "Guards");
    const int others = gangs.create(3, "Others");
    const int last = gangs.create(3, "Last");
    gangs.addMember(guards, guard);
    for (Brain* member : {&first, &second, &third}) {
        gangs.addMember(others, *member);
    }
    gangs.addMember(last, fourth);
    scene.run(1);
    gangs.makeEnemies(guards, others);
    gangs.makeEnemies(guards, last);
    guard.setServices(&scene.services);
    // The third listed before the scan: he is not new, and the rewrite puts him in his place.
    guard.addEnemy(third);
    scene.services.humanEvents.clear();
    CHECK(scanEnemies(gangs, guard) == 3);
    CHECK(guard.enemies() == std::vector<Brain*>{&first, &second, &third, &fourth});
    std::vector<Brain*> told;
    for (const auto& [human, event] : scene.services.humanEvents) {
        if (human == &guard && event.id == coney::ai::kEventEnemyAdded) {
            told.push_back(event.other);
        }
    }
    CHECK(told == std::vector<Brain*>{&first, &second, &fourth});
}

TEST_CASE("a scanner a handler moves to another gang keeps the scan's enemies, and a human it deletes is not listed",
          "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code): after the new-enemy events Brain_ScanEnemies 0x0028b358
    // writes every scanned entry back into the list (lines 157-175 of its decompile), so a handler that empties the
    // list meanwhile (Gang_AddMember 0x00166308, moving him to another gang, clears +0x164) leaves him the scan's
    // enemies. A human a handler deleted is the one left off (Coney's brains are pointers; the original's handles go
    // dead).
    coney::test::AiScene scene;
    Brain& guard = scene.add(Vec3{40.0F, 70.0F, 0.0F}, 180.0F); // faces -y
    Brain& first = scene.add(Vec3{40.0F, 60.0F, 0.0F}, 0.0F);   // 10 m
    Brain& second = scene.add(Vec3{40.3F, 66.0F, 0.0F}, 0.0F);  // 4 m
    Brain& third = scene.add(Vec3{39.7F, 63.0F, 0.0F}, 0.0F);   // 7 m
    auto& gangs = scene.brains.gangs();
    const int guards = gangs.create(2, "Guards");
    const int others = gangs.create(3, "Others");
    const int turncoats = gangs.create(2, "Turncoats");
    gangs.addMember(guards, guard);
    for (Brain* member : {&first, &second, &third}) {
        gangs.addMember(others, *member);
    }
    scene.run(1);
    gangs.makeEnemies(guards, others);
    guard.setServices(&scene.services);
    // Told of the second, his handler moves him to the turncoats and deletes the first (told already).
    const Brain* deleted = &first;
    scene.services.onHumanEvent = [&](Brain& human, const coney::ai::BrainEvent& event) {
        if (&human == &guard && event.id == coney::ai::kEventEnemyAdded && event.other == &second) {
            gangs.addMember(turncoats, guard);
            scene.brains.remove(first.human());
        }
    };
    CHECK(scanEnemies(gangs, guard) == 3);
    scene.services.onHumanEvent = nullptr;
    CHECK(guard.gang() == gangs.find(turncoats));
    CHECK(guard.enemies() == std::vector<Brain*>{&second, &third});
    CHECK(std::ranges::find(guard.enemies(), deleted) == guard.enemies().end());
}

TEST_CASE("past 16 found with equal distances the scan lists what sorting every member it sees gives", "[ai][scan]") {
    // Expected: ai-code.md#library-sort and ai-fights.md#enemy-scan, confirmed (code): Brain_ScanEnemies 0x0028b358
    // lists every member it sees in the gangs' order, keyed by squared distance, and past 16 sorts the list with the
    // library's qsort (Libc_QsortBsd 0x00433fd8), which orders equal keys by the whole list: the order below is that
    // sort's for 3 farther members followed by 17 at one distance. Coney skips the rays of members farther than the
    // 17th found only when that cannot change the list, so here it casts them.
    coney::test::AiScene scene;
    Brain& guard = scene.add(Vec3{40.0F, 45.0F, 0.0F}, 0.0F); // faces +y
    guard.setSight(40.0F, 6.2F);                              // all round but straight behind
    // 3 members 28, 29 and 30 m off, then 17 exactly 25 m off (whole-metre offsets: equal squared distances).
    const std::vector<std::pair<int, int>> offsets{
        {0, 28}, {29, 0},  {-30, 0}, {0, 25},   {25, 0},  {-25, 0},  {7, 24},   {-7, 24},   {7, -24}, {-7, -24},
        {24, 7}, {-24, 7}, {24, -7}, {-24, -7}, {15, 20}, {-15, 20}, {15, -20}, {-15, -20}, {20, 15}, {-20, 15}};
    std::vector<Brain*> seen;
    seen.reserve(offsets.size());
    for (const auto& [x, y] : offsets) {
        seen.push_back(&scene.add(Vec3{40.0F + static_cast<float>(x), 45.0F + static_cast<float>(y), 0.0F}, 0.0F));
    }
    auto& gangs = scene.brains.gangs();
    const int guards = gangs.create(2, "Guards");
    const int one = gangs.create(3, "One");
    const int two = gangs.create(3, "Two");
    gangs.addMember(guards, guard);
    for (std::size_t k = 0; k < seen.size(); ++k) {
        gangs.addMember(k < 10 ? one : two, *seen[k]);
    }
    scene.run(1);
    gangs.makeEnemies(guards, one);
    gangs.makeEnemies(guards, two);
    CHECK(scanEnemies(gangs, guard) == static_cast<int>(kScanMaxEnemies));
    // The qsort's order of the 20 (by their place in the gangs' order); with the 3 farther left out of the list it
    // would be 19, then 4 to 18.
    const std::vector<std::size_t> order{19, 16, 17, 18, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    std::vector<Brain*> expected;
    expected.reserve(order.size());
    for (const std::size_t k : order) {
        expected.push_back(seen[k]);
    }
    CHECK(guard.enemies() == expected);
}

namespace {

// A gang tactic of type 5 (below 0x12: Brain::addEnemy() offers it no new enemy) that records each event 0xb it hears:
// the new enemy and the list his scanner holds at that moment.
class EnemyHearingTactic final : public coney::ai::Tactic {
  public:
    struct Heard {
        Brain* other;
        std::vector<Brain*> list;
    };
    explicit EnemyHearingTactic(std::vector<Heard>& heard) : Tactic(5, ""), m_heard(&heard) {}
    bool event(coney::ai::Gang& /*gang*/, Brain& member, const coney::ai::BrainEvent& event) override {
        if (event.id == coney::ai::kEventEnemyAdded) {
            m_heard->push_back(Heard{.other = event.other, .list = member.enemies()});
        }
        return false;
    }

  private:
    std::vector<Heard>* m_heard;
};

} // namespace

TEST_CASE("a new enemy's event finds the scanner's list unchanged and reaches the gang's tactic through the gang",
          "[ai][scan]") {
    // Expected: ai-fights.md#enemy-scan, confirmed (code): Brain_ScanEnemies 0x0028b358 lists no one before the events
    // (it never calls Brain_AddEnemy 0x0028d538) and sends 0xb through Human_OnEvent 0x0021d480: the scanner's script
    // handler, then Gang_OnEvent 0x00164c20 (the gang's tactic, vtable +0x4c, with no +0x3c test), then his brain.
    // The list is written only by the rewrite after the events, in the order found (16 or fewer: no sort).
    coney::test::AiScene scene;
    Brain& guard = scene.add(Vec3{40.0F, 70.0F, 0.0F}, 180.0F); // faces -y
    Brain& first = scene.add(Vec3{40.0F, 60.0F, 0.0F}, 0.0F);   // 10 m
    Brain& second = scene.add(Vec3{40.3F, 66.0F, 0.0F}, 0.0F);  // 4 m
    auto& gangs = scene.brains.gangs();
    const int guards = gangs.create(2, "Guards");
    const int others = gangs.create(3, "Others");
    gangs.addMember(guards, guard);
    gangs.addMember(others, first);
    gangs.addMember(others, second);
    scene.run(1);
    gangs.makeEnemies(guards, others);
    std::vector<EnemyHearingTactic::Heard> heard;
    gangs.setTactic(guards, std::make_unique<EnemyHearingTactic>(heard));
    guard.setServices(&scene.services);
    // The scanner's own (script) handler records the list it sees, and how many the tactic had heard by then.
    std::vector<std::vector<Brain*>> handlerSaw;
    std::vector<std::size_t> tacticHeardBefore;
    scene.services.onHumanEvent = [&](Brain& human, const coney::ai::BrainEvent& event) {
        if (&human == &guard && event.id == coney::ai::kEventEnemyAdded) {
            handlerSaw.push_back(guard.enemies());
            tacticHeardBefore.push_back(heard.size());
        }
    };
    CHECK(scanEnemies(gangs, guard) == 2);
    scene.services.onHumanEvent = nullptr;
    // Both events found the list as it was before the scan: empty.
    CHECK(handlerSaw == std::vector<std::vector<Brain*>>{{}, {}});
    // The tactic heard each once, after the script handler, in the order found, with the list still empty.
    CHECK(tacticHeardBefore == std::vector<std::size_t>{0, 1});
    REQUIRE(heard.size() == 2);
    CHECK(heard[0].other == &first);
    CHECK(heard[1].other == &second);
    CHECK(heard[0].list.empty());
    CHECK(heard[1].list.empty());
    // Then the rewrite lists them in the order found.
    CHECK(guard.enemies() == std::vector<Brain*>{&first, &second});

    // A script handler that takes the event: the gang's tactic hears nothing, and the rewrite still lists him.
    guard.clearEnemies();
    heard.clear();
    scene.services.humanEventTaken = true;
    CHECK(scanEnemies(gangs, guard) == 2);
    scene.services.humanEventTaken = false;
    CHECK(heard.empty());
    CHECK(guard.enemies() == std::vector<Brain*>{&first, &second});
}
