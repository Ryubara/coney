// SPDX-License-Identifier: GPL-3.0-or-later

// The think step that turns a list of enemies into a fight: a gang soldier's step 3, a cop's step 3 and a Warrior's
// step 1 push the fight goals (Brain_PushFightGoal(-1)) when the brain has a threat response, no fight goal and an
// enemy listed; and the spot test the three thinks start with (Brain_MaybeSpotPlayers 0x0028fae8 and Brain_SpotPlayers
// 0x0028ac80): every 1.5 s each player in sight is noted, a newly seen one is spotted (event 10 to the spotter about
// himself), and the gang's first spot says the spot line. Synthetic humans on the test floor; no game data.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "ai/brain.h"
#include "ai/gangs.h"
#include "ai/goal.h"
#include "ai/tactic.h"
#include "support/ai_fixtures.h"

using coney::ai::Brain;
using coney::ai::BrainType;
using coney::ai::Gang;
using coney::ai::Gangs;
using coney::ai::GoalType;
using coney::anim::Vec3;

namespace {

// Whether `brain` has the fight's three goals: Goal_Melee's FindEnemy and Melee, and the fight goal on top.
bool fightPushed(Brain& brain) {
    return brain.findGoal(GoalType::FindEnemy) != nullptr && brain.findGoal(GoalType::Melee) != nullptr &&
           brain.findGoal(GoalType::Fight) != nullptr;
}

// A scripted tactic of `type` that does nothing of its own: what Tactic_Start does for every type is the base's.
class PlainTactic final : public coney::ai::Tactic {
  public:
    explicit PlainTactic(int type) : Tactic(type, "") {}
};

// How many events 10 `brain` has been sent about himself.
std::size_t spottedEvents(const coney::test::AiScene& scene, const Brain& brain) {
    return static_cast<std::size_t>(std::ranges::count_if(scene.services.humanEvents, [&brain](const auto& sent) {
        return sent.first == &brain && sent.second.id == coney::ai::kEventSpottedPlayer && sent.second.victim == &brain;
    }));
}

// How many times `brain` has said the spot line.
std::size_t spotLines(const coney::test::AiScene& scene, const Brain& brain) {
    return static_cast<std::size_t>(std::ranges::count_if(scene.services.said, [&brain](const auto& said) {
        return said.first == &brain && said.second == static_cast<std::uint32_t>(coney::ai::kSpotLine);
    }));
}

// The player in a gang of his own and a gang of kind 19 hostile to it; returns the hostile gang's id.
int hostileGang(coney::test::AiScene& scene) {
    Gangs& gangs = scene.brains.gangs();
    const int warriors = gangs.create(20, "Warriors");
    gangs.addMember(warriors, scene.player());
    const int punks = gangs.create(19, "Punks");
    gangs.makeEnemies(warriors, punks);
    return punks;
}

// A brain of `type` 10 m north of the player (who stands at (40, 40)), facing him, with the scene's services.
Brain& facingPlayer(coney::test::AiScene& scene, BrainType type, float x = 40.0F) {
    Brain& brain = scene.add(Vec3{x, 50.0F, 0.0F}, 180.0F, type);
    brain.setServices(&scene.services);
    return brain;
}

} // namespace

TEST_CASE("a gang soldier, a cop or a Warrior with an enemy listed starts a fight at his think", "[ai][think]") {
    // Expected: ai-brain-types.md#think-gang, confirmed (code)
    // Expected: ai-brain-types.md#think-cop, confirmed (code)
    // Expected: ai-brain-types.md#think-warrior, confirmed (code)
    // Expected: ai-brain-types.md#think-civilian, confirmed (code)
    for (const BrainType type : std::array{BrainType::Gang, BrainType::Cop, BrainType::Warrior}) {
        coney::test::AiScene scene;
        Brain& thinker = scene.add(coney::anim::Vec3{40.0F, 40.0F, 0.0F}, 0.0F, type);
        Brain& enemy = scene.add(coney::anim::Vec3{40.0F, 50.0F, 0.0F}, 180.0F, BrainType::Gang);
        // An empty list starts nothing.
        thinker.think(1000);
        CHECK(thinker.goalCount() == 0);
        // One enemy listed: the fight is pushed with no target picked (the Melee goal picks), at the next think.
        thinker.addEnemy(enemy);
        thinker.think(1200);
        CHECK(fightPushed(thinker));
        CHECK(thinker.target() == nullptr);
        CHECK(thinker.goalCount() == 3);
    }
    // Not a civilian's (his think only calms him down), nor a dead brain's (BrDead: its think handler is a stub).
    coney::test::AiScene scene;
    Brain& civilian = scene.add(coney::anim::Vec3{40.0F, 40.0F, 0.0F}, 0.0F, BrainType::Civilian);
    Brain& dead = scene.add(coney::anim::Vec3{44.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    Brain& enemy = scene.add(coney::anim::Vec3{40.0F, 50.0F, 0.0F}, 180.0F, BrainType::Gang);
    civilian.addEnemy(enemy);
    dead.addEnemy(enemy);
    dead.setDead(true);
    civilian.think(1000);
    dead.think(1000);
    CHECK(civilian.goalCount() == 0);
    CHECK(dead.goalCount() == 0);
}

TEST_CASE("a think pushes no second fight, and none without a threat response", "[ai][think]") {
    // Expected: ai-brain-types.md#think-gang, confirmed (code)
    coney::test::AiScene scene;
    Brain& soldier = scene.add(coney::anim::Vec3{40.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    Brain& enemy = scene.add(coney::anim::Vec3{40.0F, 50.0F, 0.0F}, 180.0F, BrainType::Gang);
    soldier.addEnemy(enemy);
    // Threat response 0 (GangSetThreatResponse 0): never fights.
    soldier.setThreatResponse(0);
    soldier.think(1000);
    CHECK(soldier.goalCount() == 0);
    // Back to 2: one fight, and a later think with Melee still on the stack leaves it as it is.
    soldier.setThreatResponse(2);
    soldier.think(1200);
    REQUIRE(fightPushed(soldier));
    soldier.popGoal();
    REQUIRE(soldier.goalCount() == 2);
    soldier.think(1400);
    CHECK(soldier.goalCount() == 2);
    CHECK(soldier.findGoal(GoalType::Fight) == nullptr);
}

TEST_CASE("a gang soldier, a cop or a Warrior spots a player in view at his think and sends himself event 10",
          "[ai][think][spot]") {
    // Expected: ai-brain-types.md#spotting, confirmed (code)
    for (const BrainType type : std::array{BrainType::Gang, BrainType::Cop, BrainType::Warrior}) {
        coney::test::AiScene scene;
        Brain& spotter = facingPlayer(scene, type);
        spotter.think(1600);
        CHECK(spottedEvents(scene, spotter) == 1);
        CHECK(spotter.seesPlayer(0));
        CHECK(spotter.hasSeenPlayer(0));
        CHECK(spotter.lastSpotMs() == 1600);
    }
    // A civilian's think is not built, and a dead brain's think is a stub: neither tests.
    coney::test::AiScene scene;
    Brain& civilian = facingPlayer(scene, BrainType::Civilian);
    Brain& dead = facingPlayer(scene, BrainType::Gang, 42.0F);
    dead.setDead(true);
    civilian.think(1600);
    dead.think(1600);
    CHECK(scene.services.humanEvents.empty());
}

TEST_CASE("the spot test runs only once 1.5 s have passed since the last", "[ai][think][spot]") {
    // Expected: ai-brain-types.md#spotting, confirmed (code)
    coney::test::AiScene scene;
    Brain& soldier = facingPlayer(scene, BrainType::Gang);
    // The last test's time is 0 when the brain is made, and the interval must be passed, not reached.
    soldier.think(1500);
    CHECK(soldier.lastSpotMs() == 0);
    CHECK_FALSE(soldier.seesPlayer(0));
    soldier.think(1501);
    CHECK(soldier.lastSpotMs() == 1501);
    soldier.think(3001);
    CHECK(soldier.lastSpotMs() == 1501);
    soldier.think(3002);
    CHECK(soldier.lastSpotMs() == 3002);
}

TEST_CASE("a player still in sight is not spotted again; out of sight and back he is", "[ai][think][spot]") {
    // Expected: ai-brain-types.md#spotting, confirmed (code)
    coney::test::AiScene scene;
    Brain& soldier = facingPlayer(scene, BrainType::Gang);
    soldier.think(1600);
    soldier.think(3200);
    CHECK(spottedEvents(scene, soldier) == 1);
    CHECK(soldier.seesPlayer(0));
    // Turned away, 10 m off: out of the field of view, so not seen, but seen once stays noted.
    soldier.human().place(scene.mesh.get(), Vec3{40.0F, 50.0F, 0.0F}, 0.0F);
    soldier.think(4800);
    CHECK_FALSE(soldier.seesPlayer(0));
    CHECK(soldier.hasSeenPlayer(0));
    // Facing him again: a new spot.
    soldier.human().place(scene.mesh.get(), Vec3{40.0F, 50.0F, 0.0F}, 180.0F);
    soldier.think(6400);
    CHECK(soldier.seesPlayer(0));
    CHECK(spottedEvents(scene, soldier) == 2);
}

TEST_CASE("the spot test sees all round within 3 m and only in the field of view beyond", "[ai][think][spot]") {
    // Expected: ai-brain-types.md#spotting, confirmed (code)
    coney::test::AiScene scene;
    // Both facing away from the player (north): one 2.5 m off, one 4 m off.
    Brain& near = scene.add(Vec3{40.0F, 42.5F, 0.0F}, 0.0F);
    Brain& far = scene.add(Vec3{41.0F, 44.0F, 0.0F}, 0.0F);
    near.think(1600);
    far.think(1600);
    CHECK(near.seesPlayer(0));
    CHECK_FALSE(far.seesPlayer(0));
    // Beyond the sight range (30 m when a brain is made) nobody is seen, even straight ahead.
    Brain& distant = scene.add(Vec3{40.0F, 75.0F, 0.0F}, 180.0F);
    distant.think(1600);
    CHECK_FALSE(distant.seesPlayer(0));
}

TEST_CASE("the gang's first spot says the spot line at an enemy player, once for the gang", "[ai][think][spot]") {
    // Expected: ai-brain-types.md#spotting, confirmed (code)
    coney::test::AiScene scene;
    const int punks = hostileGang(scene);
    Gangs& gangs = scene.brains.gangs();
    Brain& first = facingPlayer(scene, BrainType::Gang);
    Brain& second = facingPlayer(scene, BrainType::Gang, 43.0F);
    gangs.addMember(punks, first);
    gangs.addMember(punks, second);
    const Gang& gang = *first.gang();
    REQUIRE_FALSE(gang.spottedPlayer());
    REQUIRE(gang.spotLineArmed());
    first.think(1600);
    second.think(1600);
    CHECK(spotLines(scene, first) == 1);
    CHECK(spotLines(scene, second) == 0);
    CHECK(spottedEvents(scene, second) == 1); // he still spots him
    CHECK(gang.spottedPlayer());
    CHECK_FALSE(gang.spotLineArmed());
}

TEST_CASE("a cop spends the spot line unsaid; a tactic, a friendly player or the switch off keeps it",
          "[ai][think][spot]") {
    // Expected: ai-brain-types.md#spotting, confirmed (code)
    SECTION("a cop") {
        coney::test::AiScene scene;
        const int punks = hostileGang(scene);
        Brain& cop = facingPlayer(scene, BrainType::Cop);
        scene.brains.gangs().addMember(punks, cop);
        cop.think(1600);
        CHECK(scene.services.said.empty());
        CHECK_FALSE(cop.gang()->spotLineArmed());
    }
    SECTION("the player's gang not an enemy") {
        coney::test::AiScene scene;
        Gangs& gangs = scene.brains.gangs();
        gangs.addMember(gangs.create(20, "Warriors"), scene.player());
        Brain& soldier = facingPlayer(scene, BrainType::Gang);
        gangs.addMember(gangs.create(19, "Punks"), soldier);
        soldier.think(1600);
        CHECK(scene.services.said.empty());
        CHECK(soldier.gang()->spottedPlayer());
        CHECK(soldier.gang()->spotLineArmed());
    }
    SECTION("the switch off") {
        coney::test::AiScene scene;
        const int punks = hostileGang(scene);
        Brain& soldier = facingPlayer(scene, BrainType::Gang);
        scene.brains.gangs().addMember(punks, soldier);
        scene.services.spotting = false;
        soldier.think(1600);
        CHECK(scene.services.said.empty());
        CHECK(soldier.gang()->spottedPlayer());
        CHECK(soldier.gang()->spotLineArmed());
    }
    SECTION("a gang under a tactic: marked spotted, the line kept") {
        coney::test::AiScene scene;
        const int punks = hostileGang(scene);
        Brain& soldier = facingPlayer(scene, BrainType::Gang);
        scene.brains.gangs().addMember(punks, soldier);
        scene.brains.gangs().setTactic(punks, std::make_unique<PlainTactic>(0x20));
        soldier.think(1600);
        CHECK(scene.services.said.empty());
        CHECK(soldier.gang()->spottedPlayer());
        CHECK(soldier.gang()->spotLineArmed());
    }
}

TEST_CASE("a wandering, travelling, hanging-out or flag tactic's start makes the gang's next spot its first again",
          "[ai][spot]") {
    // Expected: ai-gangs.md#tactic-kinds, confirmed (code)
    for (const int type : std::array{0x16, 0x17, 0x18, 0x21}) {
        coney::test::AiScene scene;
        Gangs& gangs = scene.brains.gangs();
        const int punks = gangs.create(19, "Punks");
        Gang& gang = *gangs.find(punks);
        gang.setSpottedPlayer(true);
        gang.setSpotLineArmed(false);
        gangs.setTactic(punks, std::make_unique<PlainTactic>(type));
        static_cast<void>(gang.tactic()->process(gang));
        CHECK_FALSE(gang.spottedPlayer());
        CHECK(gang.spotLineArmed());
    }
    // Another type leaves them.
    coney::test::AiScene scene;
    Gangs& gangs = scene.brains.gangs();
    const int punks = gangs.create(19, "Punks");
    Gang& gang = *gangs.find(punks);
    gang.setSpottedPlayer(true);
    gang.setSpotLineArmed(false);
    gangs.setTactic(punks, std::make_unique<PlainTactic>(0x19));
    static_cast<void>(gang.tactic()->process(gang));
    CHECK(gang.spottedPlayer());
    CHECK_FALSE(gang.spotLineArmed());
}

TEST_CASE("a soldier wounded drops his target at his think", "[ai][think][spot]") {
    // Expected: gang-fights.md#set-target-causes, confirmed (runtime)
    // Expected: ai-brain-types.md#spotting, confirmed (code)
    coney::test::AiScene scene;
    Brain& soldier = facingPlayer(scene, BrainType::Gang);
    Brain& other = scene.add(Vec3{20.0F, 20.0F, 0.0F}, 0.0F);
    soldier.setTarget(&other);
    soldier.think(1000);
    CHECK(soldier.target() == &other);
    soldier.human().setWounded(true);
    soldier.think(1200);
    CHECK(soldier.target() == nullptr);
}

TEST_CASE("a hidden player is spotted only within 2 m, from the same ground, and off shadow ground only in view",
          "[ai][think][spot]") {
    // Expected: ai-brain-types.md#spotting, confirmed (code)
    // Expected: ai-fights.md#sight, confirmed (code)
    {
        coney::test::AiScene scene;
        scene.player().human().enterHiding();
        REQUIRE(scene.player().human().hidden());
        // The player stands off shadow ground (the test floor has none), as do the spotters.
        Brain& near = scene.add(Vec3{40.0F, 41.5F, 0.0F}, 180.0F);
        Brain& far = scene.add(Vec3{40.0F, 43.0F, 0.0F}, 180.0F);
        // Within the 3 m all round, so the sight test asks no field of view; off shadow ground the spot test does.
        Brain& away = scene.add(Vec3{41.5F, 40.0F, 0.0F}, 270.0F);
        near.think(1600);
        far.think(1600);
        away.think(1600);
        CHECK(near.seesPlayer(0));
        CHECK_FALSE(far.seesPlayer(0));
        CHECK_FALSE(away.seesPlayer(0));
    }
    {
        // A floor whose half below x = 40 is shadow ground; the player hides on it at (39, 40).
        coney::test::AiScene scene;
        scene.mesh = coney::test::makeMesh(
            coney::test::join(coney::test::floorAt(0.0F, 0.0F, 40.0F, 0.0F, 80.0F, 1, coney::raycast::kTriangleShadow),
                              coney::test::floorAt(0.0F, 40.0F, 80.0F, 0.0F, 80.0F)));
        scene.brains.setCollision(scene.mesh.get());
        scene.player().human().place(Vec3{39.0F, 40.0F, 0.0F}, 0.0F);
        // On the shadow too, facing him, and facing away (on shadow ground no field of view is asked); off it, facing
        // him, all within 2 m.
        Brain& facing = scene.add(Vec3{38.0F, 40.0F, 0.0F}, 270.0F);
        Brain& away = scene.add(Vec3{37.5F, 40.0F, 0.0F}, 90.0F);
        Brain& offShadow = scene.add(Vec3{40.5F, 40.0F, 0.0F}, 90.0F);
        scene.run(1);
        scene.player().human().enterHiding();
        REQUIRE(scene.player().human().hidden());
        REQUIRE(scene.player().human().onShadowGround());
        REQUIRE(facing.human().onShadowGround());
        REQUIRE_FALSE(offShadow.human().onShadowGround());
        facing.think(1600);
        away.think(1600);
        offShadow.think(1600);
        CHECK(facing.seesPlayer(0));
        CHECK(away.seesPlayer(0));
        CHECK_FALSE(offShadow.seesPlayer(0));
    }
}
