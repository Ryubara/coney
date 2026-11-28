// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/fight_goal.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ai/ai_config.h"
#include "ai/attack_kinds.h"
#include "ai/attack_views.h"
#include "ai/brain.h"
#include "ai/brains.h"
#include "ai/engage_goals.h"
#include "ai/gangs.h"
#include "ai/idle_goals.h"
#include "ai/melee_goal.h"
#include "ai/move_to_human_action.h"
#include "combat/commands.h"
#include "combat/reactions.h"
#include "human/human.h"
#include "human/human_flags.h"
#include "human/humans.h"
#include "support/ai_fixtures.h"
#include "support/collision_fixtures.h"
#include "support/fight_fixtures.h"
#include "support/human_fixtures.h"

// The fight goal with the attack choice: the active-attacker places that make a gang take turns, and the tackle try.
// Synthetic clips only; game time is the steps run (1/30 s each).
// Research: docs/research/ai-fights.md#fight

using coney::ai::Brain;
using coney::ai::BrainType;
using coney::ai::FightSettings;
using coney::human::Human;

namespace {

// A floor with a player at (40, 40) facing +y, and the AI humans added to it.
struct Scene {
    coney::test::FightCharacter character;
    std::unique_ptr<coney::raycast::CollisionMesh> mesh =
        coney::test::makeMesh(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F));
    std::vector<std::unique_ptr<Human>> humans;
    coney::human::Humans step;
    coney::ai::Brains brains;

    Scene() {
        add(coney::anim::Vec3{40.0F, 40.0F, 0.0F}, 0.0F, BrainType::Player, FightSettings{});
        step.setBrains(brains.hook());
    }

    // A human with its feet at `feet` facing `headingDegrees`, with a brain of `type` and `settings`.
    Brain& add(coney::anim::Vec3 feet, float headingDegrees, BrainType type, const FightSettings& settings) {
        humans.push_back(std::make_unique<Human>(character.anims, coney::human::AnimSlots::player(),
                                                 coney::test::identityBind(), 1.0F, &character.ranges));
        Human& made = *humans.back();
        const bool player = type == BrainType::Player;
        made.setFighterProfile(coney::human::FighterProfile{
            .player = player, .powerClass = coney::ai::kWarriorPowerClass, .health = 1400});
        made.spawn(mesh.get(), feet, headingDegrees);
        step.add(made, player);
        return brains.add(made, type, settings, static_cast<std::uint32_t>(humans.size()));
    }

    Brain& playerBrain() { return brains.at(0); }
    void run(int steps) {
        for (int k = 0; k < steps; ++k) {
            step.update(mesh.get());
        }
    }
};

// Settings whose attack table holds only `kind`.
FightSettings onlyKind(int kind) {
    FightSettings settings;
    settings.attackWeights = coney::ai::AttackWeights{};
    settings.attackWeights[static_cast<std::size_t>(kind)] = 10;
    return settings;
}

} // namespace

TEST_CASE("two attackers on a man with a spacing of one take turns at his one active place", "[ai]") {
    // Expected: ai-fights.md#attack-places, confirmed (code) at 0x00291008 and 0x002b3ab0
    Scene scene;
    const FightSettings square = onlyKind(1);
    Brain& front = scene.add({40.0F, 40.9F, 0.0F}, 180.0F, BrainType::Gang, square);
    Brain& back = scene.add({40.0F, 39.1F, 0.0F}, 0.0F, BrainType::Gang, square);
    for (Brain* brain : {&front, &back}) {
        brain->setTarget(&scene.playerBrain());
        REQUIRE(brain->pushGoal(std::make_unique<coney::ai::FightGoal>(coney::test::kLongFightMs)));
    }
    REQUIRE(scene.playerBrain().fightBook().spacing.inUse(false) == 1);
    bool frontPressed = false;
    bool backPressed = false;
    for (int k = 0; k < 300; ++k) {
        scene.run(1);
        // Never both in the place at once, by the man's places: a goal's own flag (`+0x28`) can lag, as the man's
        // target may take the place from the other, whose flag FightGoal_Process (0x002b3ab0) clears only once his
        // queued actions are over.
        CHECK(scene.playerBrain().fightBook().places.held() <= 1);
        frontPressed = frontPressed || front.human().record().command == coney::combat::command::kSquarePressed;
        backPressed = backPressed || back.human().record().command == coney::combat::command::kSquarePressed;
    }
    // Each had his turn.
    CHECK(frontPressed);
    CHECK(backPressed);
}

TEST_CASE("the fight goal tackles once the tackle meter passes the gang's threshold", "[ai]") {
    Scene scene;
    FightSettings settings = onlyKind(1);
    settings.attackWeights[21] = 10;
    constexpr int kKind = 3;
    settings.gangFight[kKind].tackle = 6; // fires above (7 - 6) × 6 = 6
    Brain& gang = scene.add({40.0F, 40.9F, 0.0F}, 180.0F, BrainType::Gang, settings);
    const int id = scene.brains.gangs().create(kKind, "tacklers");
    scene.brains.gangs().addMember(id, gang);
    REQUIRE(gang.gangFight().tackle == 6);
    gang.setTarget(&scene.playerBrain());
    // A target who keeps running off fills the meter by his gait each think.
    gang.fightBook().tackle.think(true, 4);
    gang.fightBook().tackle.think(true, 4); // one more: the brain's own think may lower it by 2 first
    gang.fightBook().tackle.think(true, 4);
    REQUIRE(gang.fightBook().tackle.ready(6));
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::FightGoal>(coney::test::kLongFightMs)));
    scene.run(1);
    coney::combat::CombatRandom random(1);
    CHECK(gang.human().record().command == coney::ai::commandOf(21, random));
    CHECK(gang.fightBook().tackle.value() == 0);
}

TEST_CASE("without the gang's tackle value the meter is emptied and the fight goal never tackles", "[ai]") {
    Scene scene;
    FightSettings settings = onlyKind(21);
    Brain& gang = scene.add({40.0F, 40.9F, 0.0F}, 180.0F, BrainType::Gang, settings);
    gang.setTarget(&scene.playerBrain());
    gang.fightBook().tackle.think(true, 4);
    gang.fightBook().tackle.think(true, 4);
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::FightGoal>(coney::test::kLongFightMs)));
    scene.run(1);
    CHECK(gang.fightBook().tackle.value() == 0);
}

TEST_CASE("a rear-grabbed man is the grab's, and a man is behind another as the near one in his sectors 3-5", "[ai]") {
    Scene scene;
    Brain& behindHim = scene.add({40.0F, 39.0F, 0.0F}, 0.0F, BrainType::Gang, onlyKind(1));
    Brain& before = scene.add({40.0F, 41.0F, 0.0F}, 180.0F, BrainType::Gang, onlyKind(1));
    CHECK(coney::ai::behind(behindHim, scene.playerBrain()));
    CHECK_FALSE(coney::ai::behind(before, scene.playerBrain()));
    // A second man farther back in the same sector is not the near one.
    Brain& farther = scene.add({40.0F, 38.7F, 0.0F}, 0.0F, BrainType::Gang, onlyKind(1));
    scene.run(31); // past the record's 1 s age
    CHECK_FALSE(coney::ai::behind(farther, scene.playerBrain()));
    CHECK_FALSE(coney::ai::grabbedFromRear(scene.playerBrain()));
    CHECK(coney::ai::rearGrabberOf(scene.playerBrain()) == nullptr);
    CHECK(coney::ai::capsuleRadius(scene.playerBrain()) > 0.0F);
}

TEST_CASE("the snap aims at the first attacker behind, then at a side, of the man's sector record", "[ai]") {
    Scene scene;
    Brain& player = scene.playerBrain();
    // One attacker on his left (sector 2): the snap's sector.
    Brain& left = scene.add({39.0F, 40.0F, 0.0F}, 270.0F, BrainType::Gang, onlyKind(1));
    left.setTarget(&player);
    REQUIRE(coney::ai::snapSectorOf(player) == 2);
    // A man behind him who does not attack him is passed over. The record is rebuilt at once rather than by running
    // the scene past its 1 s age: over those steps the man turns to face the one behind him, which would move both
    // of them to other sectors.
    Brain& idle = scene.add({40.0F, 39.0F, 0.0F}, 0.0F, BrainType::Gang, onlyKind(1));
    (void)player.sectors(0);
    CHECK(coney::ai::snapSectorOf(player) == 2);
    // Once he attacks, behind comes first (the record is unchanged: only the attack slots are).
    idle.setTarget(&player);
    CHECK(coney::ai::snapSectorOf(player) == 4);
    CHECK(coney::ai::attackerViewOf(player, &left).snapTargetAside);
}

TEST_CASE("the Melee goal's and the dealer's spectate arguments are the research's", "[ai]") {
    const coney::ai::SpectateArgs melee = coney::ai::SpectateArgs::melee(0.0F);
    CHECK(melee.join);
    CHECK(melee.mayEngage);
    CHECK(melee.taunt);
    CHECK(melee.shortestPauseMs == 1000);
    CHECK(melee.longestPauseMs == 3000);
    CHECK(melee.timeLimitMs == 2000);
    const coney::ai::SpectateArgs wary = coney::ai::SpectateArgs::dealerWary();
    CHECK(wary.keepDistance == 8.0F);
    CHECK_FALSE(wary.join);
    CHECK(wary.timeLimitMs == 8000);
}

TEST_CASE("a joining spectator watches his nearest enemy without an attack slot and ends at his time limit", "[ai]") {
    // Expected: ai-fights.md#spectate, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 42.0F, 0.0F}, 180.0F, BrainType::Gang, onlyKind(1));
    gang.addEnemy(scene.playerBrain());
    // Threat response 0, so his think starts no fight of its own on the enemy listed (ai-brain-types.md#think-gang).
    gang.setThreatResponse(0);
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::SpectateGoal>(coney::ai::SpectateArgs::melee(0.0F))));
    scene.run(2);
    const auto* spectate = dynamic_cast<const coney::ai::SpectateGoal*>(gang.topGoal());
    REQUIRE(spectate != nullptr);
    CHECK(spectate->watched() == &scene.playerBrain());
    CHECK(scene.playerBrain().attackSlots().empty());
    // 2 s is 60 steps.
    scene.run(62);
    CHECK(gang.topGoal() == nullptr);
}

TEST_CASE("a spectator too close backs out toward his keep distance", "[ai]") {
    // Expected: ai-fights.md#spectate, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.0F, 0.0F}, 180.0F, BrainType::Gang, onlyKind(1));
    gang.addEnemy(scene.playerBrain());
    // Threat response 0, so his think starts no fight of its own on the enemy listed (ai-brain-types.md#think-gang).
    gang.setThreatResponse(0);
    coney::ai::SpectateArgs args = coney::ai::SpectateArgs::melee(4.0F);
    args.mayEngage = false;
    args.timeLimitMs = 6000;
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::SpectateGoal>(args)));
    const float before = gang.distanceTo(scene.playerBrain());
    scene.run(90);
    CHECK(gang.distanceTo(scene.playerBrain()) > before + 1.0F);
}

TEST_CASE("the Melee goal with enemies but none to fight spectates", "[ai]") {
    Scene scene;
    Brain& gang = scene.add({40.0F, 42.0F, 0.0F}, 180.0F, BrainType::Gang, onlyKind(1));
    gang.addEnemy(scene.playerBrain());
    // The player may not be picked as a target (flag::kNoTarget), but stays on the enemy list.
    scene.playerBrain().human().setFlag(coney::human::flag::kNoTarget, true);
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::MeleeGoal>()));
    scene.run(1);
    REQUIRE(gang.topGoal() != nullptr);
    CHECK(gang.topGoal()->type() == coney::ai::GoalType::Spectate);
}

TEST_CASE("the EngageEnemy run-in raises the turn boost by one until it ends", "[ai]") {
    Scene scene;
    Brain& gang = scene.add({40.0F, 50.0F, 0.0F}, 180.0F, BrainType::Gang, onlyKind(1));
    gang.setTarget(&scene.playerBrain());
    REQUIRE(gang.turnBoost() == 0);
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>()));
    scene.run(1);
    REQUIRE(gang.topGoal() != nullptr);
    REQUIRE(gang.topGoal()->type() == coney::ai::GoalType::EngageEnemy);
    CHECK(gang.turnBoost() == 1);
    gang.clearGoals();
    CHECK(gang.turnBoost() == 0);
}
// FightGoal_Process (0x002b3ab0): past its deadline a fight goal ends once its fighter holds none of the man's active
// places (a place is given up after each press), and a class-13 fighter ends whatever he holds.
TEST_CASE("past its deadline the fight goal ends for a fighter out of the man's places, and for a boss", "[ai]") {
    // Expected: ai-fights.md#fight-order (steps 8 and 9), #fight-durations and #attack-places, confirmed (code) at
    // 0x002b3ab0 and 0x00291008
    Scene scene;
    const FightSettings square = onlyKind(1);
    Brain& front = scene.add({40.0F, 40.9F, 0.0F}, 180.0F, BrainType::Gang, square);
    Brain& back = scene.add({40.0F, 39.1F, 0.0F}, 0.0F, BrainType::Gang, square);
    for (Brain* brain : {&front, &back}) {
        brain->setTarget(&scene.playerBrain());
        REQUIRE(brain->pushGoal(std::make_unique<coney::ai::FightGoal>(1000)));
    }
    // Before the deadline both fight on.
    scene.run(20);
    CHECK(front.findGoal(coney::ai::GoalType::Fight) != nullptr);
    CHECK(back.findGoal(coney::ai::GoalType::Fight) != nullptr);
    // Within 3 s both have ended: each is out of the one place once its turn is over.
    scene.run(90);
    CHECK(front.findGoal(coney::ai::GoalType::Fight) == nullptr);
    CHECK(back.findGoal(coney::ai::GoalType::Fight) == nullptr);

    Scene bossScene;
    Brain& boss = bossScene.add({40.0F, 40.9F, 0.0F}, 180.0F, BrainType::Gang, square);
    boss.setCharacterClass(13);
    boss.setTarget(&bossScene.playerBrain());
    REQUIRE(boss.pushGoal(std::make_unique<coney::ai::FightGoal>(500)));
    bossScene.run(60);
    CHECK(boss.findGoal(coney::ai::GoalType::Fight) == nullptr);
}

// A stunned fighter's way back into the fight (docs/research/combat-reactions.md#stun-end): the reaction, the stun's
// enter 355 and loop 356 all still stunned; the stun ends as 357 starts, the stunned reaction goal ends the update
// after, and the fight goal queues its next action in that same update, while 357 still plays.
TEST_CASE("a stunned fighter stays stunned through 355 and 356 and fights on the update its reaction goal ends",
          "[ai][stun]") {
    // Expected: combat-reactions.md#stun-end and ai/index.md#reaction-goals, confirmed (code) at 0x00256a60,
    // 0x0025f770, 0x002b4bb8 and 0x002240e8; the order confirmed (runtime): 357, the goal's end and the move in run
    // r-20261031-civ-stun, 355 then 356 in task 691's civ_knockdown trace (combat-reactions.md#stun-end)
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.5F, 0.0F}, 180.0F, BrainType::Gang, onlyKind(1));
    gang.setTarget(&scene.playerBrain());
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::FightGoal>(coney::test::kLongFightMs)));
    scene.run(2);
    // A stunning S1 from the player in front of it.
    coney::human::IncomingHit hit;
    hit.damage = 30;
    hit.attackAnim = 12;
    hit.code = 0x0a;
    hit.flags = coney::combat::kRangeFlagStun;
    hit.attacker = scene.playerBrain().human().position();
    gang.human().hit(hit);
    // The first update of each event, from the hit's update (-1: never).
    int enter = -1;
    int loop = -1;
    int cleared = -1;
    int goalEnded = -1;
    bool hadGoal = false;
    bool stunnedThroughClips = true;
    bool actedAtGoalEnd = false;
    bool exitAtClear = false;
    for (int k = 0; k < 120; ++k) {
        scene.run(1);
        const Human& human = gang.human();
        const std::uint32_t clip = human.animator().animId();
        const bool stunned = human.fighter().victim().stunned();
        if (enter < 0 && clip == 355U) {
            enter = k;
        }
        if (loop < 0 && clip == 356U) {
            loop = k;
        }
        // 355 and 356 still count as stunned.
        if (clip == 355U || clip == 356U) {
            stunnedThroughClips = stunnedThroughClips && stunned;
        }
        if (cleared < 0 && loop >= 0 && !stunned) {
            cleared = k;
            exitAtClear = clip == 357U;
        }
        const bool hasGoal = gang.reactionGoal() != nullptr;
        if (goalEnded < 0 && hadGoal && !hasGoal) {
            goalEnded = k;
            actedAtGoalEnd = gang.actionCount() > 0;
        }
        hadGoal = hadGoal || hasGoal;
    }
    REQUIRE(enter >= 0);
    REQUIRE(loop > enter);
    CHECK(stunnedThroughClips);
    REQUIRE(cleared > loop);
    // The stun's bit clears as 357 starts.
    CHECK(exitAtClear);
    // The reaction goal ends the update after, and the fight goal acts in that update.
    CHECK(goalEnded == cleared + 1);
    CHECK(actedAtGoalEnd);
}

TEST_CASE("an attacker waiting his turn on a man not fighting him backs off to the 4-4.75 m band", "[ai]") {
    // Expected: ai-fights.md#fight-reposition, confirmed (code)
    Scene scene;
    const FightSettings square = onlyKind(1);
    Brain& front = scene.add({40.0F, 40.9F, 0.0F}, 180.0F, BrainType::Gang, square);
    Brain& back = scene.add({40.0F, 39.1F, 0.0F}, 0.0F, BrainType::Gang, square);
    for (Brain* brain : {&front, &back}) {
        brain->setTarget(&scene.playerBrain());
        REQUIRE(brain->pushGoal(std::make_unique<coney::ai::FightGoal>(coney::test::kLongFightMs)));
    }
    // The man has no target, so the first in his slot list is close in; the other waits in the wide band: inner
    // (near + far) / 2, outer 0.95 × far.
    Brain* waiter = nullptr;
    const coney::ai::MoveToHumanAction* band = nullptr;
    for (int k = 0; k < 120 && band == nullptr; ++k) {
        scene.run(1);
        for (Brain* brain : {&front, &back}) {
            const auto* move = dynamic_cast<const coney::ai::MoveToHumanAction*>(brain->frontAction());
            if (move != nullptr && move->band() && move->bandNear() > 2.0F) {
                waiter = brain;
                band = move;
            }
        }
    }
    REQUIRE(band != nullptr);
    REQUIRE(waiter != nullptr);
    CHECK(band->bandNear() == (waiter->meleeNear() + waiter->meleeFar()) / 2.0F);
    CHECK(band->bandFar() == 0.95F * waiter->meleeFar());
    CHECK(band->limitMs() == 2000);
    // He walks back out of the taunt's 2.75 m (a quarter of (1.1 x far) squared) within a few band moves.
    float farthest = 0.0F;
    for (int k = 0; k < 90; ++k) {
        scene.run(1);
        farthest = std::max(farthest, waiter->distanceTo(scene.playerBrain()));
    }
    CHECK(farthest > 2.75F);
}

TEST_CASE("an ended fight goal clears the actions it queued", "[ai]") {
    // Expected: ai-goals.md#goal-fight, confirmed (code) at 0x002b2dd8 (FightGoal_End clears the actions when any are
    // queued)
    Scene scene;
    Brain& gang = scene.add({40.0F, 44.0F, 0.0F}, 180.0F, BrainType::Gang, onlyKind(1));
    gang.setTarget(&scene.playerBrain());
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::FightGoal>(coney::test::kLongFightMs)));
    // 4 m off, out of the kind's reach: the goal queues its move in.
    for (int k = 0; k < 10 && gang.actionCount() == 0; ++k) {
        scene.run(1);
    }
    REQUIRE(gang.actionCount() > 0);
    gang.popGoal();
    CHECK(gang.actionCount() == 0);
}

TEST_CASE("at the side of a man a mate holds from behind, a grabber steps in with the band-keeping move", "[ai]") {
    // Expected: ai-fights.md#try-grab, confirmed (code) at 0x002b3360 (the band from 2 x his radius to the grab's
    // reach, 1500 ms)
    Scene scene;
    // The man is held from behind (his grabber's numbers given straight to his fighter).
    scene.humans.front()->catchInGrab(coney::human::GrabCatch{
        .grabberAnims = &scene.character.anims,
        .fromRear = true,
        .grabber = coney::combat::GrabberState{.power = 200, .powerMax = 200, .hurt = false, .struggleDivisor = 4}});
    scene.run(1);
    REQUIRE(coney::ai::grabbedFromRear(scene.playerBrain()));
    // A grabber at his left side, nearer than 2 x his radius (inside the band's near edge, so the step-in does not
    // end at once: the plain move it replaces ends at once there).
    Brain& grabber = scene.add({39.55F, 40.0F, 0.0F}, 270.0F, BrainType::Gang, onlyKind(22));
    REQUIRE(grabber.distanceTo(scene.playerBrain()) < 2.0F * coney::ai::capsuleRadius(scene.playerBrain()));
    grabber.setTarget(&scene.playerBrain());
    REQUIRE(grabber.pushGoal(std::make_unique<coney::ai::FightGoal>(coney::test::kLongFightMs)));
    const coney::ai::MoveToHumanAction* step = nullptr;
    for (int k = 0; k < 30 && step == nullptr; ++k) {
        scene.run(1);
        const auto* move = dynamic_cast<const coney::ai::MoveToHumanAction*>(grabber.frontAction());
        if (move != nullptr && move->limitMs() == 1500) {
            step = move;
        }
    }
    REQUIRE(step != nullptr);
    CHECK(step->band());
    const float inner = 2.0F * coney::ai::capsuleRadius(scene.playerBrain());
    CHECK(step->bandNear() == inner);
    CHECK(step->bandFar() >= inner + 0.1F);
}
