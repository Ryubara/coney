// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/brain.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ai/ai_config.h"
#include "ai/attack_action.h"
#include "ai/attack_kinds.h"
#include "ai/attack_places.h"
#include "ai/block_goal.h"
#include "ai/brains.h"
#include "ai/fight_goal.h"
#include "ai/gangs.h"
#include "ai/goal.h"
#include "ai/reaction_goals.h"
#include "ai/tactic.h"
#include "combat/ai_counter.h"
#include "combat/anim_ids.h"
#include "combat/commands.h"
#include "combat/reactions.h"
#include "core/engine_limits.h"
#include "core/log.h"
#include "human/human.h"
#include "human/human_flags.h"
#include "human/humans.h"
#include "human/locomotion_gate.h"
#include "support/ai_fixtures.h"
#include "support/collision_fixtures.h"
#include "support/fight_fixtures.h"
#include "support/human_fixtures.h"

// The brain shell, its goal stack and action queue, the think stagger, the attack action's pacing and press, the block
// goal and the reaction goals (docs/research/ai/index.md). Synthetic clips only; game time is the steps run (1/30 s
// each).

using coney::ai::Brain;
using coney::ai::BrainType;
using coney::human::Human;
namespace command = coney::combat::command;

namespace {

// One step of game time, ms, as Brains counts it.
std::uint64_t stepMs(std::uint64_t step) { return step * 1000 / 30; }

// A goal that logs its hooks into `log` and returns `status` from process(); it keeps the attack warnings it saw.
class LoggingGoal final : public coney::ai::Goal {
  public:
    LoggingGoal(std::string name, std::vector<std::string>& log)
        : Goal(coney::ai::GoalType::Fight), m_name(std::move(name)), m_log(&log) {}
    void start(Brain& /*brain*/) override { m_log->push_back(m_name + " start"); }
    void resume(Brain& /*brain*/) override { m_log->push_back(m_name + " resume"); }
    void suspend(Brain& /*brain*/) override { m_log->push_back(m_name + " suspend"); }
    void end(Brain& /*brain*/) override { m_log->push_back(m_name + " end"); }
    coney::ai::GoalStatus process(Brain& brain) override {
        m_log->push_back(m_name + " process");
        warnings.push_back(brain.attackWarnings());
        return status;
    }
    coney::ai::GoalStatus status = coney::ai::GoalStatus::Stop;
    std::vector<int> warnings;

  private:
    std::string m_name;
    std::vector<std::string>* m_log;
};

// An action that logs its start and updates into `log`, is done after `updates` updates, and may refuse to abort.
class LoggingAction final : public coney::ai::Action {
  public:
    LoggingAction(std::string name, std::vector<std::string>& log, std::int16_t delayMs = 0, int updates = 1000,
                  bool refuses = false)
        : Action(delayMs), m_name(std::move(name)), m_log(&log), m_updates(updates), m_refuses(refuses) {}
    coney::ai::ActionStatus start(Brain& brain) override {
        m_log->push_back(m_name + " start@" + std::to_string(brain.nowMs()));
        return coney::ai::ActionStatus::Running;
    }
    coney::ai::ActionStatus update(Brain& /*brain*/) override {
        m_log->push_back(m_name + " update");
        return --m_updates <= 0 ? coney::ai::ActionStatus::Done : coney::ai::ActionStatus::Running;
    }
    bool abort(Brain& /*brain*/) override { return !m_refuses; }

  private:
    std::string m_name;
    std::vector<std::string>* m_log;
    int m_updates;
    bool m_refuses;
};

// An action that counts the aborts it is asked for and answers each with `answer`.
class AbortCountingAction final : public coney::ai::Action {
  public:
    AbortCountingAction(int& aborts, bool answer) : Action(0), m_aborts(&aborts), m_answer(answer) {}
    coney::ai::ActionStatus update(Brain& /*brain*/) override { return coney::ai::ActionStatus::Running; }
    bool abort(Brain& /*brain*/) override {
        ++*m_aborts;
        return m_answer;
    }

  private:
    int* m_aborts;
    bool m_answer;
};

// A 30-damage S1 from a human standing at (40, 40), with the range flags `flags`.
coney::human::IncomingHit strikeFromFront(std::uint16_t flags) {
    coney::human::IncomingHit hit;
    hit.damage = 30;
    hit.attackAnim = 12;
    hit.code = 0x0a;
    hit.flags = flags;
    hit.attacker = coney::anim::Vec3{40.0F, 40.0F, 0.0F};
    return hit;
}

// The synthetic fighting character's humans on a floor: slot 0 the pad's player at (40, 40) facing +y, then AI humans
// on side 1, each with a brain, stepped through the characters' step with the brains at their place.
struct Scene {
    coney::test::FightCharacter character;
    std::unique_ptr<coney::raycast::CollisionMesh> mesh =
        coney::test::makeMesh(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F));
    std::vector<std::unique_ptr<Human>> humans;
    coney::human::Humans step;
    coney::ai::Brains brains;

    Scene() {
        add(coney::anim::Vec3{40.0F, 40.0F, 0.0F}, 0.0F, BrainType::Player);
        step.setBrains(brains.hook());
    }

    // A human with its feet at `feet` facing `headingDegrees`, with a brain of `type` and power class `power` (the
    // Warriors' by default).
    Brain& add(coney::anim::Vec3 feet, float headingDegrees, BrainType type,
               const coney::combat::PowerClass& power = coney::ai::kWarriorPowerClass) {
        humans.push_back(std::make_unique<Human>(character.anims, coney::human::AnimSlots::player(),
                                                 coney::test::identityBind(), 1.0F, &character.ranges));
        Human& made = *humans.back();
        const bool player = type == BrainType::Player;
        made.setFighterProfile(coney::human::FighterProfile{.player = player, .powerClass = power, .health = 1400});
        made.spawn(mesh.get(), feet, headingDegrees);
        step.add(made, player);
        return brains.add(made, type, coney::ai::FightSettings{}, static_cast<std::uint32_t>(humans.size()));
    }

    Human& player() { return *humans.front(); }
    Brain& playerBrain() { return brains.at(0); }
    void run(int steps) {
        for (int k = 0; k < steps; ++k) {
            step.update(mesh.get());
        }
    }
};

} // namespace

TEST_CASE("a goal starts only once the action queue is empty, and a push suspends the top and clears the actions",
          "[ai]") {
    // Expected: ai/index.md#update-goals, confirmed (code)
    Scene scene;
    Brain& brain = scene.add({45.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    std::vector<std::string> log;
    REQUIRE(brain.queueAction(std::make_unique<LoggingAction>("a", log, 0, 2)));
    REQUIRE(brain.pushGoal(std::make_unique<LoggingGoal>("g", log)));
    // Pushing a goal clears the queue, so the action queued before it is gone; queue one after.
    CHECK(brain.actionCount() == 0);
    REQUIRE(brain.queueAction(std::make_unique<LoggingAction>("b", log, 0, 2)));
    brain.update(stepMs(1));
    // The goal waits for the queue: the action starts and runs, the goal does not.
    CHECK(log == std::vector<std::string>{"b start@33", "b update"});
    brain.update(stepMs(2));
    brain.update(stepMs(3));
    CHECK(log == std::vector<std::string>{"b start@33", "b update", "b update", "g start", "g process"});

    // A second goal suspends the first; when it is popped, the first is resumed before its next process.
    log.clear();
    REQUIRE(brain.pushGoal(std::make_unique<LoggingGoal>("h", log)));
    brain.update(stepMs(4));
    brain.popGoal();
    brain.update(stepMs(5));
    CHECK(log == std::vector<std::string>{"g suspend", "h start", "h process", "h end", "g resume", "g process"});
    brain.popGoal();
    CHECK(brain.goalCount() == 0);
    CHECK(brain.goalsRanOut() == 1);
}

// A goal whose End pushes the next goal, as a script handler the End reaches may.
class PushingGoal final : public coney::ai::Goal {
  public:
    PushingGoal(std::vector<std::string>& log) : Goal(coney::ai::GoalType::Fight), m_log(&log) {}
    void end(Brain& brain) override {
        m_log->push_back("pusher end");
        REQUIRE(brain.pushGoal(std::make_unique<LoggingGoal>("next", *m_log)));
    }
    coney::ai::GoalStatus process(Brain& /*brain*/) override { return coney::ai::GoalStatus::Stop; }

  private:
    std::vector<std::string>* m_log;
};

// A goal that records the brain's update count each time it is processed.
class CountingGoal final : public coney::ai::Goal {
  public:
    CountingGoal() : Goal(coney::ai::GoalType::Fight) {}
    coney::ai::GoalStatus process(Brain& brain) override {
        seen.push_back(brain.updates());
        return coney::ai::GoalStatus::Stop;
    }
    std::vector<std::uint64_t> seen;
};

TEST_CASE("a brain counts its update before its goals run and sets the face's mood on every fifth count", "[ai]") {
    Scene scene;
    Brain& brain = scene.add({45.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    auto goal = std::make_unique<CountingGoal>();
    const CountingGoal& counting = *goal;
    REQUIRE(brain.pushGoal(std::move(goal)));
    // A new human's face is angry until its brain sets the mood; nothing makes this one more than neutral.
    // Expected: face.md#mood, confirmed (code)
    for (std::uint64_t step = 1; step <= 4; ++step) {
        brain.update(stepMs(step));
        CHECK(brain.human().faceState().value() == static_cast<int>(coney::human::FaceMood::Angry));
    }
    brain.update(stepMs(5));
    CHECK(brain.human().faceState().value() == static_cast<int>(coney::human::FaceMood::Neutral));
    // The goals read the count this update has already added to.
    // Expected: face.md#mood, confirmed (code)
    CHECK(counting.seen == std::vector<std::uint64_t>{1, 2, 3, 4, 5});
}

TEST_CASE("a goal pushed from a popped goal's End stays on the stack", "[ai]") {
    // Expected: ai/index.md#update-goals, confirmed (code)
    Scene scene;
    Brain& brain = scene.add({45.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    std::vector<std::string> log;
    REQUIRE(brain.pushGoal(std::make_unique<LoggingGoal>("base", log)));
    REQUIRE(brain.pushGoal(std::make_unique<PushingGoal>(log)));
    REQUIRE(brain.goalCount() == 2);
    // Started, so its End runs when it is popped (a goal never started is freed without it).
    brain.update(stepMs(1));
    brain.popGoal();
    // The pusher is gone and the goal its End pushed is on top of the base, not popped in the pusher's place; the pop
    // started it, as the new top, so the next update processes it.
    CHECK(brain.goalCount() == 2);
    log.clear();
    brain.update(stepMs(2));
    CHECK(log == std::vector<std::string>{"next process"});
}

TEST_CASE("a done goal is popped and the new top is processed in the same update", "[ai]") {
    // Expected: ai/index.md#update-goals, confirmed (code)
    Scene scene;
    Brain& brain = scene.add({45.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    std::vector<std::string> log;
    REQUIRE(brain.pushGoal(std::make_unique<LoggingGoal>("low", log)));
    auto high = std::make_unique<LoggingGoal>("high", log);
    high->status = coney::ai::GoalStatus::Done;
    REQUIRE(brain.pushGoal(std::move(high)));
    brain.update(stepMs(1));
    CHECK(log == std::vector<std::string>{"low suspend", "high start", "high process", "high end", "low start",
                                          "low process"});
    CHECK(brain.goalCount() == 1);
}

TEST_CASE("the stack holds ten goals and the queue eight actions; a refused abort keeps the actions from it on",
          "[ai]") {
    // Expected: ai/index.md#brain, confirmed (code)
    Scene scene;
    Brain& brain = scene.add({45.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    std::vector<std::string> log;
    for (std::size_t k = 0; k < coney::ai::kGoalStackSize; ++k) {
        REQUIRE(brain.pushGoal(std::make_unique<LoggingGoal>("g", log)));
    }
    CHECK_FALSE(brain.pushGoal(std::make_unique<LoggingGoal>("g", log)));
    brain.flush();
    CHECK(brain.goalCount() == 0);

    // The refusing action starts at the front (only a started action is asked to stop).
    REQUIRE(brain.queueAction(std::make_unique<LoggingAction>("busy", log, 0, 1000, true)));
    brain.update(stepMs(1));
    for (std::size_t k = 1; k < coney::ai::kActionQueueSize; ++k) {
        REQUIRE(brain.queueAction(std::make_unique<LoggingAction>("more", log)));
    }
    CHECK_FALSE(brain.queueAction(std::make_unique<LoggingAction>("over", log)));
    // Clearing frees from the front and stops at the action that refuses (an attack under way is never cut).
    CHECK_FALSE(brain.clearActions());
    CHECK(brain.actionCount() == coney::ai::kActionQueueSize);
}

TEST_CASE("a brain torn down asks its started action to abort before freeing it, and frees the actions never started "
          "unasked",
          "[ai][destroy]") {
    // Expected: characters/index.md#credit-defeat, confirmed (code) at 0x0028c4f8 (Brain_TearDown pops every action
    // with Brain_PopAction(brain, 0)), 0x0028da60 and 0x002f9de0 (Action_AbortAndDestroy calls a started action's
    // abort, vtable +0x1c, before destroying it; one never started is destroyed unasked)
    Scene scene;
    Brain& brain = scene.add({45.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    int startedAborts = 0;
    int waitingAborts = 0;
    REQUIRE(brain.queueAction(std::make_unique<AbortCountingAction>(startedAborts, true)));
    brain.update(stepMs(1));
    REQUIRE(brain.queueAction(std::make_unique<AbortCountingAction>(waitingAborts, true)));

    brain.tearDown();
    CHECK(startedAborts == 1);
    CHECK(waitingAborts == 0);
    CHECK(brain.actionCount() == 0);
}

TEST_CASE("an action's delay counts down against the time of the brain's last update", "[ai]") {
    // Expected: ai/index.md#actions, confirmed (code)
    Scene scene;
    Brain& brain = scene.add({45.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    std::vector<std::string> log;
    REQUIRE(brain.queueAction(std::make_unique<LoggingAction>("a", log, 100)));
    for (std::uint64_t step = 1; step <= 4; ++step) {
        brain.update(stepMs(step));
    }
    // 33 + 33 + 34 ms: the third update's elapsed time ends the 100 ms delay.
    REQUIRE(!log.empty());
    CHECK(log.front() == "a start@100");
}

TEST_CASE("each brain thinks one character step in five, staggered by its slot, and updates every step", "[ai]") {
    // Expected: ai/index.md#update, confirmed (runtime)
    Scene scene;
    for (int k = 0; k < 6; ++k) {
        scene.add({30.0F + static_cast<float>(k), 30.0F, 0.0F}, 0.0F, BrainType::Gang);
    }
    std::vector<std::vector<std::uint64_t>> thinks(scene.brains.size());
    for (std::uint64_t step = 1; step <= 20; ++step) {
        std::vector<std::uint64_t> before(scene.brains.size());
        for (std::size_t i = 0; i < scene.brains.size(); ++i) {
            before[i] = scene.brains.at(i).thinks();
        }
        scene.brains.update();
        for (std::size_t i = 0; i < scene.brains.size(); ++i) {
            if (scene.brains.at(i).thinks() != before[i]) {
                thinks[i].push_back(step);
            }
        }
    }
    for (std::size_t i = 0; i < scene.brains.size(); ++i) {
        INFO("brain " << i);
        REQUIRE(thinks[i].size() == 4);
        for (const std::uint64_t step : thinks[i]) {
            CHECK(step % coney::ai::kThinkPeriod == i % coney::ai::kThinkPeriod);
        }
        CHECK(scene.brains.at(i).updates() == 20);
    }
}

TEST_CASE("a Warrior waits the attack delay times its class's factor, halved when its target targets it", "[ai]") {
    // Expected: ai-fights.md#attack-action, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({41.0F, 40.0F, 0.0F}, 270.0F, BrainType::Gang);
    // 200 ms × 20 = 4 s; a kind of 1000 ms × 20; halved, 2 s.
    CHECK(gang.attackDelayMs(1, false, false) == 4000);
    CHECK(gang.attackDelayMs(20, false, false) == 20000);
    CHECK(gang.attackDelayMs(1, false, true) == 2000);

    // The attack action: the next attack is now + the delay; the target's is now + the kind's swing time over his
    // spacing (1).
    gang.setTarget(&scene.playerBrain());
    REQUIRE(gang.queueAction(std::make_unique<coney::ai::AttackAction>(1, 0)));
    gang.update(stepMs(30));
    CHECK(gang.nextAttackMs() == stepMs(30) + 4000);
    CHECK(scene.playerBrain().attackableAtMs() ==
          stepMs(30) + static_cast<std::uint64_t>(coney::ai::swingTimeMs(1, false, gang.human().anims())));
    // Targeted back by the target's brain: halved.
    scene.playerBrain().setTarget(&gang);
    REQUIRE(gang.queueAction(std::make_unique<coney::ai::AttackAction>(1, 0)));
    gang.update(stepMs(31));
    CHECK(gang.nextAttackMs() == stepMs(31) + 2000);
    // A type-3 brain (an ally Warrior): always halved.
    Brain& ally = scene.add({39.0F, 40.0F, 0.0F}, 90.0F, BrainType::Warrior);
    ally.setTarget(&gang);
    REQUIRE(ally.queueAction(std::make_unique<coney::ai::AttackAction>(1, 0)));
    ally.update(stepMs(32));
    CHECK(ally.nextAttackMs() == stepMs(32) + 2000);
}

TEST_CASE("an attack on a busy target leaves the target's attackable time alone", "[ai]") {
    // Expected: ai-fights.md#attack-action, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({41.0F, 40.0F, 0.0F}, 270.0F, BrainType::Gang);
    gang.setTarget(&scene.playerBrain());
    // Stunned, the player is busy by his state alone (no record bit): the strike leaves +0x1ec where it was, so the
    // others do not wait out swings landed while he could not answer.
    scene.player().stunFor(stepMs(30), 5000);
    REQUIRE((scene.player().animator().flags() & coney::human::kBusyFlags) == 0);
    REQUIRE(coney::ai::humanBusy(scene.player()));
    const std::uint64_t before = scene.playerBrain().attackableAtMs();
    REQUIRE(gang.queueAction(std::make_unique<coney::ai::AttackAction>(1, 0)));
    gang.update(stepMs(30));
    CHECK(gang.nextAttackMs() == stepMs(30) + 4000);
    CHECK(scene.playerBrain().attackableAtMs() == before);
}

TEST_CASE("the attack action writes its command once, as it starts, and waits on the attack's held flags", "[ai]") {
    // Expected: ai-fights.md#attack-action, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.0F, 0.0F}, 180.0F, BrainType::Gang);
    gang.setTarget(&scene.playerBrain());
    REQUIRE(gang.queueAction(std::make_unique<coney::ai::AttackAction>(1, 0)));
    // What the record holds once the brains have run, each step.
    std::vector<coney::combat::CommandId> written;
    scene.step.setBrains([&scene, &written, &gang](std::span<Human* const> /*humans*/) {
        scene.brains.update();
        written.push_back(gang.human().record().command);
    });
    bool playedS1 = false;
    for (int k = 0; k < 20; ++k) {
        scene.step.update(scene.mesh.get());
        playedS1 = playedS1 ||
                   gang.human().animator().animId() == static_cast<std::uint32_t>(coney::combat::anim_id::kAttackS1);
    }
    REQUIRE(written.size() == 20);
    CHECK(written[0] == command::kSquarePressed);
    for (std::size_t k = 1; k < written.size(); ++k) {
        CHECK(written[k] == command::kNone);
    }
    // The square started S1 through the dispatcher.
    CHECK(playedS1);
}

TEST_CASE("an attack action runs through the update that pressed it, so the next press waits an update", "[ai]") {
    // Expected: ai-fights.md#attack-action, confirmed (code): AttackAction_Init (0x002fa918) sets +0x20 to 1, and
    // AttackAction_Update (0x002fad70) clears it and says running, before it looks at the held flags.
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.0F, 0.0F}, 180.0F, BrainType::Gang);
    gang.setTarget(&scene.playerBrain());
    REQUIRE(gang.queueAction(std::make_unique<coney::ai::AttackAction>(1, 0)));
    REQUIRE(gang.queueAction(std::make_unique<coney::ai::AttackAction>(2, 0)));
    // Only the brain runs: no human takes the press and no clip sets a held flag.
    gang.update(stepMs(30));
    CHECK(gang.actionCount() == 2);
    CHECK(gang.human().record().command == command::kSquarePressed);
    // The next update ends the first (its flags are clear) and starts the second in the same update.
    gang.human().record().command = command::kNone;
    gang.update(stepMs(31));
    CHECK(gang.actionCount() == 1);
    CHECK(gang.human().record().command == command::kCrossPressed);
}

TEST_CASE("a brain counts the attack starts its range and field of view take in", "[ai]") {
    // Expected: ai-fights.md#block, confirmed (code)
    Scene scene;
    // The AI at (40, 50) facing +y (heading 0).
    Brain& gang = scene.add({40.0F, 50.0F, 0.0F}, 0.0F, BrainType::Gang);
    std::vector<std::string> log;
    auto goal = std::make_unique<LoggingGoal>("g", log);
    LoggingGoal& seen = *goal;
    REQUIRE(gang.pushGoal(std::move(goal)));
    Human& ai = gang.human();
    ai.announceAttack({40.0F, 52.0F, 0.0F}); // ahead, 2 m: counted
    ai.announceAttack({42.0F, 50.5F, 0.0F}); // to the side, within 1.92 rad: counted
    ai.announceAttack({40.0F, 48.0F, 0.0F}); // behind (π off): not counted
    ai.announceAttack({40.0F, 85.0F, 0.0F}); // ahead, 35 m: beyond the 30 m range
    gang.update(stepMs(1));
    gang.update(stepMs(2));
    REQUIRE(seen.warnings.size() == 2);
    CHECK(seen.warnings[0] == 2);
    // Counted per update: none were announced since.
    CHECK(seen.warnings[1] == 0);
    CHECK(gang.attackWarnings() == 0);
}

TEST_CASE("a brain does not count an attack start it has no line of sight to", "[ai][sight]") {
    // Expected: ai-fights.md#block, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 50.0F, 0.0F}, 0.0F, BrainType::Gang);
    // A wall 1 m ahead of the AI, between it and the attacker 2 m ahead.
    const auto walled =
        coney::test::makeMesh(coney::test::join(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F),
                                                coney::test::wallFacingMinusY(51.0F, 30.0F, 50.0F, 0.0F, 4.0F, 0, 5)));
    gang.setCollision(walled.get());
    std::vector<std::string> log;
    auto goal = std::make_unique<LoggingGoal>("g", log);
    LoggingGoal& seen = *goal;
    REQUIRE(gang.pushGoal(std::move(goal)));
    gang.human().announceAttack({40.0F, 52.0F, 0.0F});
    gang.update(stepMs(1));
    REQUIRE(seen.warnings.size() == 1);
    CHECK(seen.warnings[0] == 0);
    // In the open the same start is counted.
    gang.setCollision(scene.mesh.get());
    gang.human().announceAttack({40.0F, 52.0F, 0.0F});
    gang.update(stepMs(2));
    CHECK(seen.warnings[1] == 1);
}

TEST_CASE("an AI's block goal writes R1 held but never blocks; it has no pad", "[ai]") {
    // Expected: ai-fights.md#block, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.5F, 0.0F}, 180.0F, BrainType::Gang);
    gang.setTarget(&scene.playerBrain());
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::BlockGoal>()));
    std::vector<coney::combat::CommandId> written;
    scene.step.setBrains([&scene, &written, &gang](std::span<Human* const> /*humans*/) {
        scene.brains.update();
        written.push_back(gang.human().record().command);
    });
    bool blocked = false;
    for (int k = 0; k < 25; ++k) {
        scene.step.update(scene.mesh.get());
        blocked = blocked || gang.human().fighter().combat().blocking();
        CHECK(gang.human().record().buttons == 0);
    }
    // The player stands idle: no grab or tackle to counter, so R1 held on every update of the block.
    REQUIRE(written.size() == 25);
    for (const coney::combat::CommandId command : written) {
        CHECK(command == command::kR1Held);
    }
    CHECK_FALSE(blocked);
}

TEST_CASE("the block goal turns hit reactions off until its sixth update and ends one update after its time", "[ai]") {
    // Expected: ai-fights.md#block, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 45.0F, 0.0F}, 180.0F, BrainType::Gang);
    gang.setTarget(&scene.playerBrain());
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::BlockGoal>()));
    const auto* block = dynamic_cast<const coney::ai::BlockGoal*>(gang.topGoal());
    REQUIRE(block != nullptr);
    std::uint64_t step = 1;
    gang.update(stepMs(step));
    // 1-3 s from the start.
    CHECK(block->untilMs() >= stepMs(1) + coney::ai::kBlockMinMs);
    CHECK(block->untilMs() <= stepMs(1) + coney::ai::kBlockMaxMs);
    for (; step < coney::ai::kBlockReactionsBackUpdate; ++step) {
        CHECK(gang.human().fighter().hitReactionsOff());
        gang.update(stepMs(step + 1));
    }
    CHECK_FALSE(gang.human().fighter().hitReactionsOff());
    // The target not attacking: the update after the time has run out ends the block, and the next one pops it.
    const std::uint64_t until = block->untilMs();
    while (stepMs(step) <= until) {
        gang.update(stepMs(++step));
    }
    CHECK(gang.goalCount() == 1);
    CHECK_FALSE(block->active());
    CHECK_FALSE(block->patterned());
    gang.update(stepMs(++step));
    CHECK(gang.goalCount() == 0);
}

TEST_CASE("a block goal without a target leaves the hit reactions on", "[ai]") {
    // Expected: ai-fights.md#block, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 45.0F, 0.0F}, 180.0F, BrainType::Gang);
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::BlockGoal>()));
    gang.update(stepMs(1));
    CHECK_FALSE(gang.human().fighter().hitReactionsOff());
    CHECK(gang.human().record().command == command::kR1Held);
}

TEST_CASE("a hit with reactions off takes health and plays no reaction", "[ai]") {
    // Expected: ai-fights.md#block, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.0F, 0.0F}, 180.0F, BrainType::Gang);
    Human& ai = gang.human();
    scene.run(2);
    const std::uint32_t idle = ai.animator().animId();
    ai.fighter().setHitReactionsOff(true);
    ai.hit(strikeFromFront(0));
    scene.run(1);
    CHECK(ai.fighter().health().value() == 1370);
    CHECK(ai.animator().animId() == idle);
}

TEST_CASE("a hit keeps an AI busy for his class's +0x32 ms; a player is never kept busy so", "[ai]") {
    // Expected: characters-classes.md#power-class-bytes, confirmed (code): Human_ApplyPendingDamage (0x00265f70) sets
    // the record's +0x108 to the game time + the class's +0x32 for a human whose brain kind is not 0, and Human_IsBusy
    // (0x00228258) is true while the game time is below it. 750 ms is class 2's on normal
    // (references/power-classes.md).
    coney::combat::PowerClass power = coney::ai::kWarriorPowerClass;
    power.busyAfterHitMs = 750;
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.0F, 0.0F}, 180.0F, BrainType::Gang, power);
    Human& ai = gang.human();
    scene.run(2);
    // With reactions off the hit only takes health, so neither a reaction's flags nor its state make him busy.
    ai.fighter().setHitReactionsOff(true);
    Human& player = scene.player();
    player.fighter().setHitReactionsOff(true);
    REQUIRE_FALSE(coney::ai::humanBusy(ai));

    // The player (brain kind 0) takes the hit first and is not busy.
    player.hit(strikeFromFront(0));
    scene.run(1);
    REQUIRE(player.fighter().health().value() == 1370);
    CHECK_FALSE(coney::ai::humanBusy(player));
    CHECK(player.fighter().busyUntilMs() == 0);

    ai.hit(strikeFromFront(0));
    scene.run(1);
    REQUIRE(ai.fighter().health().value() == 1370);
    CHECK(coney::ai::humanBusy(ai));
    // The timer itself, since the hit also starts his fight with the player, whose swings keep him busy too: 21
    // updates later (700 ms) it is still ahead of the game time; 24 updates (800 ms) after the hit it is not.
    scene.run(21);
    CHECK(ai.nowMs() < ai.fighter().busyUntilMs());
    scene.run(3);
    CHECK(ai.nowMs() >= ai.fighter().busyUntilMs());
}

TEST_CASE("a hit's own event 1 reads the hit timer from before the hit, so a gang soldier hit once fights back",
          "[ai]") {
    // Expected: characters-classes.md#power-class-bytes, confirmed (code): Strike_Contact (0x0021b290) calls
    // Human_DealDamage (0x0021d680), which sends event 1 through Human_OnEvent (0x0021d480) at the strike, before the
    // victim's update writes record +0x108 (Human_ApplyPendingDamage 0x00265f70). So GangBrain_OnEvent (0x00304fa8)
    // finds the hit soldier not busy and fights the hitter, though the hit then keeps him busy for +0x32 ms.
    coney::combat::PowerClass power = coney::ai::kWarriorPowerClass;
    power.busyAfterHitMs = 750;
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.0F, 0.0F}, 180.0F, BrainType::Gang, power);
    Human& ai = gang.human();
    scene.run(2);
    ai.fighter().setHitReactionsOff(true);
    REQUIRE(gang.findGoal(coney::ai::GoalType::Fight) == nullptr);
    ai.hit(strikeFromFront(0));
    // The hit is applied in the human's update; event 1 goes at the brains' next step.
    scene.run(2);
    REQUIRE(ai.fighter().health().value() == 1370);
    REQUIRE(coney::ai::humanBusy(ai));
    // Event 1 read the timer as it was before the hit: not busy, so he fights the player.
    CHECK(gang.findGoal(coney::ai::GoalType::Fight) != nullptr);
    CHECK(gang.target() == &scene.playerBrain());
    // The timer reads as the record again once the event is sent.
    CHECK(ai.fighter().busyUntilMs() > ai.nowMs());
}

namespace {

// Whether `human` plays a grab's intro (69-71).
bool inGrabIntro(const Human& human) {
    const auto clip = static_cast<int>(human.animator().animId());
    return clip >= coney::combat::anim_id::kGrabMiss && clip <= coney::combat::anim_id::kGrabPlayerIntro;
}

} // namespace

TEST_CASE("the counter test passes only for a Warrior's brain against a grab's or a tackle's intro aimed at it",
          "[ai]") {
    // Expected: ai-fights.md#block, confirmed (code)
    Scene scene;
    Brain& warrior = scene.add({40.0F, 41.2F, 0.0F}, 180.0F, BrainType::Warrior);
    warrior.setTarget(&scene.playerBrain());
    scene.run(2);
    // The player idle: nothing to counter.
    CHECK_FALSE(coney::ai::counterTest(warrior));
    // The player starts a grab (circle tapped); while its intro plays and it aims at the AI, the test passes.
    scene.playerBrain().setTarget(&warrior);
    scene.player().record().command = command::kCircleTapped;
    bool sawGrab = false;
    for (int k = 0; k < 20; ++k) {
        scene.step.update(scene.mesh.get());
        scene.player().record().command = command::kNone;
        sawGrab = sawGrab || inGrabIntro(scene.player());
        CHECK(coney::ai::counterTest(warrior) == inGrabIntro(scene.player()));
    }
    CHECK(sawGrab);
    // A counter chance of 0 never counters.
    coney::human::FighterProfile profile = warrior.human().fighterProfile();
    profile.powerClass.counterChance = 0.0F;
    warrior.human().setFighterProfile(profile);
    CHECK_FALSE(coney::ai::counterTest(warrior));
}

TEST_CASE("only a type-3 brain facing the grabber may counter", "[ai]") {
    // Expected: ai-fights.md#block, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.2F, 0.0F}, 180.0F, BrainType::Gang);
    Brain& turned = scene.add({39.0F, 40.0F, 0.0F}, 90.0F, BrainType::Warrior);
    gang.setTarget(&scene.playerBrain());
    turned.setTarget(&scene.playerBrain());
    scene.playerBrain().setTarget(&gang);
    scene.run(2);
    scene.player().record().command = command::kCircleTapped;
    scene.step.update(scene.mesh.get());
    scene.player().record().command = command::kNone;
    REQUIRE(inGrabIntro(scene.player()));
    // A gang soldier (type 2) never counters, and a Warrior the player does not aim at does not either.
    CHECK_FALSE(coney::ai::counterTest(gang));
    CHECK_FALSE(coney::ai::counterTest(turned));
    // The face-to-face test alone: the player faces +y, a human 1.2 m ahead facing it passes, one beside it fails.
    CHECK(coney::combat::faceToFace({40.0F, 40.0F, 0.0F}, 0.0F, {40.0F, 41.2F, 0.0F}, std::numbers::pi_v<float>));
    CHECK_FALSE(
        coney::combat::faceToFace({40.0F, 40.0F, 0.0F}, 0.0F, {38.8F, 40.0F, 0.0F}, -std::numbers::pi_v<float> / 2));
}

TEST_CASE("an AI's counter in the block time answers the player's grab with 76, the player playing 77", "[ai]") {
    // Expected: ai-fights.md#block, confirmed (code)
    Scene scene;
    Brain& warrior = scene.add({40.0F, 41.2F, 0.0F}, 180.0F, BrainType::Warrior);
    coney::human::FighterProfile profile = warrior.human().fighterProfile();
    profile.powerClass.counterChance = 1.0F; // rand100 is always under 100
    warrior.human().setFighterProfile(profile);
    warrior.setTarget(&scene.playerBrain());
    scene.playerBrain().setTarget(&warrior);
    scene.run(2);
    REQUIRE(warrior.pushGoal(std::make_unique<coney::ai::BlockGoal>()));
    const int health = scene.player().fighter().health().value();
    scene.run(3);
    scene.player().record().command = command::kCircleTapped;
    scene.step.update(scene.mesh.get());
    scene.player().record().command = command::kNone;
    REQUIRE(inGrabIntro(scene.player()));
    // The AI presses R1 (command 3) in the intro; the player's next update plays the pair.
    bool countered = false;
    for (int k = 0; k < 6 && !countered; ++k) {
        scene.run(1);
        countered = warrior.human().animator().animId() == coney::combat::kAiGrabCounter;
    }
    REQUIRE(countered);
    CHECK(scene.player().animator().animId() == coney::combat::kAiGrabCounter + 1);
    // Never held: the grab ended with the counter. The player takes 76's damage (30) and is stunned.
    CHECK_FALSE(warrior.human().fighter().holdState().has_value());
    CHECK(scene.player().fighter().pairStage() == coney::human::PairStage::None);
    scene.run(1);
    CHECK(scene.player().fighter().health().value() == health - 30);
    CHECK(scene.player().fighter().victim().stunned());
}

TEST_CASE("a block extended while the target attacks punishes in its last second", "[ai]") {
    // Expected: ai-fights.md#block, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.2F, 0.0F}, 180.0F, BrainType::Gang);
    gang.setTarget(&scene.playerBrain());
    scene.playerBrain().setTarget(&gang);
    // Reactions off before the goal (so they stay off): the player's hit does not stun the AI out of its goal.
    gang.human().fighter().setHitReactionsOff(true);
    // The block runs over a fight, as a fight pushes it (FindEnemy, Melee, the fight goal): the player's hit then only
    // keeps him as the target, and with Melee on the stack his think starts no second fight.
    gang.pushFightGoals(coney::test::kLongFightMs);
    REQUIRE(gang.pushGoal(std::make_unique<coney::ai::BlockGoal>()));
    scene.run(1);
    const auto* block = dynamic_cast<const coney::ai::BlockGoal*>(gang.topGoal());
    REQUIRE(block != nullptr);
    // The player presses square two updates before the block time runs out, so it is winding up at that update.
    const std::uint64_t firstUntil = block->untilMs();
    while (scene.brains.nowMs() + 3 * 1000 / 30 <= firstUntil) {
        scene.run(1);
    }
    scene.player().record().command = command::kSquarePressed;
    scene.run(1);
    scene.player().record().command = command::kNone;
    while (scene.brains.nowMs() <= firstUntil + 1000 / 30) {
        scene.run(1);
        CHECK(gang.human().record().command == command::kR1Held);
    }
    // Extended: no counter roll from now on, and in the new block time's last second a punishing attack is queued.
    REQUIRE(gang.topGoal() == block);
    CHECK(block->patterned());
    CHECK(block->untilMs() > firstUntil);
    const std::uint64_t lastSecond = block->untilMs() - coney::ai::kBlockLastMs;
    while (block->active()) {
        CHECK(gang.actionCount() == 0);
        scene.run(1);
    }
    CHECK(scene.brains.nowMs() >= lastSecond);
    // The punishing attack pressed at once: one of Att_Normal's kinds in the punishing set that can start (31 or 42,
    // square; the tackle 21; the grab 22).
    coney::combat::CombatRandom random(1);
    const coney::combat::CommandId pressed = gang.human().record().command;
    CHECK((pressed == command::kSquarePressed || pressed == coney::ai::commandOf(21, random) ||
           pressed == coney::ai::commandOf(22, random)));
}

TEST_CASE("a reaction goal comes and goes one update after the state that calls for it", "[ai]") {
    // Expected: ai/index.md#reaction-goals, confirmed (code)
    Scene scene;
    Brain& gang = scene.add({40.0F, 41.0F, 0.0F}, 180.0F, BrainType::Gang);
    Human& ai = gang.human();
    scene.run(2);
    // A stunning hit from the player standing in front.
    ai.hit(strikeFromFront(coney::combat::kRangeFlagStun));
    bool heldBefore = false;
    bool sawReaction = false;
    for (int k = 0; k < 150; ++k) {
        scene.step.update(scene.mesh.get());
        // The reaction goal after this step's brains is the state at the end of the step before.
        CHECK((gang.reactionGoal() != nullptr) == heldBefore);
        sawReaction = sawReaction || gang.reactionGoal() != nullptr;
        heldBefore = coney::ai::reactionGoalFor(ai) != nullptr;
    }
    CHECK(sawReaction);
    CHECK_FALSE(heldBefore);
}

TEST_CASE("a human starts with its brain type's flags, and a player handed back to the AI takes them again",
          "[ai][revive]") {
    // Expected: combat/index.md#human-flags, confirmed (code)
    namespace flag = coney::human::flag;
    using coney::ai::releasedFlags;
    using coney::ai::startingFlags;
    // Human_Init (docs/research/combat/index.md#human-flags): the player and every Warrior revivable (0x4) with 0x2;
    // the player may rage (0x2000000); cops and dealers 0x2000 and 0x40000; the others none of these.
    CHECK(startingFlags(BrainType::Player) == (flag::kRageAllowed | flag::kFastClimber | flag::kRevivable));
    CHECK(startingFlags(BrainType::Warrior) == (flag::kFastClimber | flag::kRevivable));
    CHECK(startingFlags(BrainType::Cop) == 0x42000U);
    CHECK(startingFlags(BrainType::Dealer) == 0x42000U);
    CHECK(startingFlags(BrainType::Gang) == 0U);
    CHECK(startingFlags(BrainType::Civilian) == 0U);
    CHECK(startingFlags(BrainType::CivilianDi) == 0U);

    // Brains::add gives them to the human, on top of what it has.
    Scene scene;
    const Brain& warrior = scene.add({42.0F, 40.0F, 0.0F}, 0.0F, BrainType::Warrior);
    const Brain& soldier = scene.add({44.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    CHECK(warrior.human().hasFlag(flag::kRevivable));
    CHECK(warrior.human().hasFlag(flag::kFastClimber));
    CHECK_FALSE(soldier.human().hasFlag(flag::kRevivable));
    CHECK(scene.player().hasFlag(flag::kRevivable));

    // Human_ReleasePlayer: 0x2, 0x4 and 0x2000000 cleared, then 0x2 | 0x4 for a player or Warrior left behind, 0x2000
    // for a cop; the other bits stay.
    constexpr std::uint64_t kPlayer = flag::kPlayerFlags | flag::kGod;
    CHECK(releasedFlags(kPlayer, BrainType::Warrior) ==
          (flag::kComboStrength | flag::kGod | flag::kFastClimber | flag::kRevivable));
    CHECK(releasedFlags(kPlayer, BrainType::Player) ==
          (flag::kComboStrength | flag::kGod | flag::kFastClimber | flag::kRevivable));
    CHECK(releasedFlags(kPlayer, BrainType::Cop) == (flag::kComboStrength | flag::kGod | 0x2000U));
    CHECK(releasedFlags(kPlayer, BrainType::Gang) == (flag::kComboStrength | flag::kGod));
}

TEST_CASE("the brains' variation moves every brain's and the gangs' rolls, the same for the same variation", "[ai]") {
    // Expected: rumble.md#coney, Coney's choice (the per-brain generators are Coney's own)
    Scene scene;
    Human& human = scene.player();
    // Three scenes' brains for the same slot seed: the default (variation 0), and two runs of variation 9.
    coney::ai::Brains plain;
    coney::ai::Brains varied(9);
    coney::ai::Brains again(9);
    CHECK(plain.variation() == 0);
    CHECK(varied.variation() == 9);
    Brain& a = plain.add(human, BrainType::Gang, coney::ai::FightSettings{}, 3);
    Brain& b = varied.add(human, BrainType::Gang, coney::ai::FightSettings{}, 3);
    Brain& c = again.add(human, BrainType::Gang, coney::ai::FightSettings{}, 3);
    // Variation 0 keeps the slot seed as it was: the same rolls as a brain made directly with it.
    Brain direct(human, BrainType::Gang, coney::ai::FightSettings{}, 3);
    bool brainDiffers = false;
    bool gangDiffers = false;
    for (int i = 0; i < 20; ++i) {
        const int rolled = a.rand100();
        CHECK(rolled == direct.rand100());
        const int rolledVaried = b.rand100();
        CHECK(rolledVaried == c.rand100());
        brainDiffers = brainDiffers || rolled != rolledVaried;
        const std::uint32_t gang = varied.gangs().random().next();
        CHECK(gang == again.gangs().random().next());
        gangDiffers = gangDiffers || plain.gangs().random().next() != gang;
    }
    CHECK(brainDiffers);
    CHECK(gangDiffers);
    // Two brains of one scene still roll apart: the variation does not make slot seeds collide.
    CHECK(coney::ai::variedSeed(3, 9) != coney::ai::variedSeed(4, 9));
    CHECK(coney::ai::variedSeed(3, 0) == 3U);
}

TEST_CASE("a player released to the AI takes his class's brain, loses his goals, actions and pad, keeps fighting flags",
          "[ai][revive]") {
    // Expected: characters-players.md#players, confirmed (code)
    namespace flag = coney::human::flag;
    Scene scene;
    Brain& player = scene.playerBrain();
    // The pad's switch, as the play mode gives a player's brain: BrDead turns it.
    int padCalls = 0;
    player.setPadControl([&padCalls](bool /*padControlled*/) { ++padCalls; });
    std::vector<std::string> log;
    REQUIRE(player.pushGoal(std::make_unique<LoggingGoal>("g", log)));
    REQUIRE(player.queueAction(std::make_unique<LoggingAction>("a", log)));
    REQUIRE(player.goalCount() == 1);
    REQUIRE(scene.player().hasFlag(flag::kRageAllowed));

    // Human_ReleasePlayer as a Warrior: his class's brain type, the goals and actions gone, the released flags.
    coney::ai::releaseToAi(player, BrainType::Warrior);
    CHECK(player.type() == BrainType::Warrior);
    CHECK(player.goalCount() == 0);
    CHECK(player.actionCount() == 0);
    CHECK(scene.player().hasFlag(flag::kRevivable));
    CHECK_FALSE(scene.player().hasFlag(flag::kRageAllowed));
    // The pad is no longer his: a brain set dead and alive again does not hand it back.
    player.setDead(true);
    player.setDead(false);
    CHECK(padCalls == 0);
    // He thinks as an AI from now on: an update runs a goal pushed after the release.
    REQUIRE(player.pushGoal(std::make_unique<LoggingGoal>("h", log)));
    log.clear();
    scene.run(5);
    CHECK(std::ranges::find(log, std::string("h start")) != log.end());
}

// docs/research/ai-fights.md#fight-reposition: the gesture slots' kind (`Brain_GetReactionKind` 0x00291d48) and how
// many a brain may take (`Brain_GetHelpLevel` 0x00291db8).
TEST_CASE("a brain's reaction kind is its type, the player's a Warrior's; cops and Warriors take one gesture slot",
          "[ai]") {
    // Expected: ai-fights.md#fight-reposition, confirmed (code)
    coney::test::AiScene scene;
    using coney::ai::BrainType;
    const coney::ai::Brain& player = scene.player();
    const coney::ai::Brain& cop = scene.add(coney::anim::Vec3{41.0F, 40.0F, 0.0F}, 0.0F, BrainType::Cop);
    const coney::ai::Brain& warrior = scene.add(coney::anim::Vec3{42.0F, 40.0F, 0.0F}, 0.0F, BrainType::Warrior);
    const coney::ai::Brain& thug = scene.add(coney::anim::Vec3{43.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    const coney::ai::Brain& dealer = scene.add(coney::anim::Vec3{44.0F, 40.0F, 0.0F}, 0.0F, BrainType::Dealer);
    CHECK(coney::ai::reactionKind(player) == 3);
    CHECK(coney::ai::reactionKind(cop) == 1);
    CHECK(coney::ai::reactionKind(warrior) == 3);
    CHECK(coney::ai::reactionKind(thug) == 2);
    CHECK(coney::ai::reactionKind(dealer) == 5);
    CHECK(coney::ai::helpLevel(player) == 2);
    CHECK(coney::ai::helpLevel(cop) == 1);
    CHECK(coney::ai::helpLevel(warrior) == 1);
    CHECK(coney::ai::helpLevel(thug) == 2);
    CHECK(coney::ai::helpLevel(dealer) == 2);
}

// Expected: unverified, #1031 (Coney's own lookup: the brains' table is Coney's container, the original indexes its 60
// brains by slot)
TEST_CASE("each human's brain is found after brains are added and removed", "[ai]") {
    coney::test::AiScene scene;
    Brain& first = scene.add({40.0F, 42.0F, 0.0F}, 180.0F);
    Brain& middle = scene.add({40.0F, 44.0F, 0.0F}, 180.0F);
    Brain& last = scene.add({40.0F, 46.0F, 0.0F}, 180.0F);
    Human& middleHuman = middle.human();
    CHECK(scene.brains.find(first.human()) == &first);
    CHECK(scene.brains.find(middleHuman) == &middle);
    CHECK(scene.brains.find(last.human()) == &last);
    // A removed brain is gone; the others keep theirs as the slots after it close up.
    scene.brains.remove(middleHuman);
    CHECK(scene.brains.find(middleHuman) == nullptr);
    CHECK(scene.brains.find(first.human()) == &first);
    CHECK(scene.brains.find(last.human()) == &last);
    CHECK(last.slot() == 2);
    // Given a brain again, the human is found with the new one.
    Brain& again = scene.brains.add(middleHuman, BrainType::Gang, {}, 9);
    CHECK(scene.brains.find(middleHuman) == &again);
    // A human with no brain has none.
    Human stranger(scene.character.anims, coney::human::AnimSlots::player(), coney::test::identityBind(), 1.0F,
                   &scene.character.ranges);
    CHECK(scene.brains.find(stranger) == nullptr);
}

// Expected: unverified, #1551 (Coney's own lookup, as above: the first brain in slot order is the one found)
TEST_CASE("a human with two brains is found with his first, then with the next once the first is removed", "[ai]") {
    coney::test::AiScene scene;
    Brain& before = scene.add({40.0F, 42.0F, 0.0F}, 180.0F);
    Brain& first = scene.add({40.0F, 44.0F, 0.0F}, 180.0F);
    Human& twice = first.human();
    Brain& between = scene.add({40.0F, 46.0F, 0.0F}, 180.0F);
    Brain& second = scene.brains.add(twice, BrainType::Gang, {}, 11);
    Brain& after = scene.add({40.0F, 48.0F, 0.0F}, 180.0F);
    Human& beforeHuman = before.human();
    CHECK(scene.brains.find(twice) == &first);
    // remove() takes his first brain; the slots after it close up and his second is found in its new slot.
    scene.brains.remove(twice);
    CHECK(scene.brains.find(twice) == &second);
    CHECK(second.slot() == 3);
    CHECK(scene.brains.find(beforeHuman) == &before);
    CHECK(scene.brains.find(between.human()) == &between);
    CHECK(scene.brains.find(after.human()) == &after);
    CHECK(after.slot() == 4);
    // An earlier slot removed moves both later ones down, and each is still found.
    scene.brains.remove(beforeHuman);
    CHECK(scene.brains.find(twice) == &second);
    CHECK(scene.brains.find(after.human()) == &after);
    CHECK(scene.brains.find(beforeHuman) == nullptr);
    scene.brains.remove(twice);
    CHECK(scene.brains.find(twice) == nullptr);
    CHECK(scene.brains.find(between.human()) == &between);
}

// Expected: unverified, #1551 (Coney's own lookup: each table of brains finds only its own)
TEST_CASE("a human with brains in two tables is found in each, and in the one left after the other ends", "[ai]") {
    coney::test::AiScene scene;
    Brain& mine = scene.add({40.0F, 42.0F, 0.0F}, 180.0F);
    Human& shared = mine.human();
    Human& other = scene.add({40.0F, 44.0F, 0.0F}, 180.0F).human();
    {
        coney::ai::Brains elsewhere;
        Brain& theirs = elsewhere.add(shared, BrainType::Gang, {}, 5);
        CHECK(elsewhere.find(shared) == &theirs);
        CHECK(scene.brains.find(shared) == &mine);
        // A human only the scene's table has a brain for is not found in the other.
        CHECK(elsewhere.find(other) == nullptr);
        // Removed from the scene's table, he is still found in the other.
        scene.brains.remove(shared);
        CHECK(scene.brains.find(shared) == nullptr);
        CHECK(elsewhere.find(shared) == &theirs);
        Brain& again = scene.brains.add(shared, BrainType::Gang, {}, 6);
        CHECK(scene.brains.find(shared) == &again);
        CHECK(elsewhere.find(shared) == &theirs);
    }
    // The other table gone, the scene's still finds its brains.
    REQUIRE(scene.brains.find(shared) != nullptr);
    CHECK(&scene.brains.find(shared)->human() == &shared);
    CHECK(scene.brains.find(other) != nullptr);
}

// Expected: unverified, #1551 review (Coney's own lookup: the table holding a human's slot ending leaves the other's)
TEST_CASE("a human is still found in the other table once the table holding his slot ends", "[ai]") {
    coney::test::AiScene scene;
    Human shared(scene.character.anims, coney::human::AnimSlots::player(), coney::test::identityBind(), 1.0F,
                 &scene.character.ranges);
    Human other(scene.character.anims, coney::human::AnimSlots::player(), coney::test::identityBind(), 1.0F,
                &scene.character.ranges);
    // Declared after the humans, so the tables end before them.
    coney::ai::Brains rest;
    rest.add(other, BrainType::Gang, {}, 3);
    auto holder = std::make_unique<coney::ai::Brains>();
    Brain& held = holder->add(shared, BrainType::Gang, {}, 4);
    Brain& theirs = rest.add(shared, BrainType::Gang, {}, 5);
    CHECK(holder->find(shared) == &held);
    CHECK(rest.find(shared) == &theirs);
    holder.reset();
    CHECK(rest.find(shared) == &theirs);
    // The slots closing up in the table left still find him.
    rest.remove(other);
    CHECK(rest.find(shared) == &theirs);
    CHECK(theirs.slot() == 0);
    CHECK(rest.find(other) == nullptr);
    // A third table is free to take him.
    coney::ai::Brains third;
    Brain& again = third.add(shared, BrainType::Gang, {}, 6);
    CHECK(third.find(shared) == &again);
    CHECK(rest.find(shared) == &theirs);
}

// Expected: unverified, #1551 review (Coney's own lookup: removing a brain in the table not holding the slot)
TEST_CASE("removing the brain of a human another table holds the slot of leaves both tables right", "[ai]") {
    coney::test::AiScene scene;
    Human shared(scene.character.anims, coney::human::AnimSlots::player(), coney::test::identityBind(), 1.0F,
                 &scene.character.ranges);
    Human other(scene.character.anims, coney::human::AnimSlots::player(), coney::test::identityBind(), 1.0F,
                &scene.character.ranges);
    coney::ai::Brains holder;
    Brain& held = holder.add(shared, BrainType::Gang, {}, 3);
    coney::ai::Brains rest;
    Brain& theirs = rest.add(shared, BrainType::Gang, {}, 4);
    Brain& otherBrain = rest.add(other, BrainType::Gang, {}, 5);
    CHECK(rest.find(shared) == &theirs);
    rest.remove(shared);
    CHECK(rest.find(shared) == nullptr);
    CHECK(holder.find(shared) == &held);
    CHECK(rest.find(other) == &otherBrain);
    CHECK(otherBrain.slot() == 0);
    // Given a brain there again, he is found in both.
    Brain& again = rest.add(shared, BrainType::Gang, {}, 6);
    CHECK(rest.find(shared) == &again);
    CHECK(holder.find(shared) == &held);
    // The slot holder removing him leaves the other table's brain found.
    holder.remove(shared);
    CHECK(holder.find(shared) == nullptr);
    CHECK(rest.find(shared) == &again);
}

// Expected: unverified, #1551 review (Coney's own lookup: a table ending takes its slots off its humans)
TEST_CASE("a table that ends takes its slots off its humans, which another table can then take", "[ai]") {
    coney::test::AiScene scene;
    Human first(scene.character.anims, coney::human::AnimSlots::player(), coney::test::identityBind(), 1.0F,
                &scene.character.ranges);
    Human second(scene.character.anims, coney::human::AnimSlots::player(), coney::test::identityBind(), 1.0F,
                 &scene.character.ranges);
    {
        coney::ai::Brains gone;
        gone.add(first, BrainType::Gang, {}, 3);
        gone.add(second, BrainType::Gang, {}, 4);
        // A second brain for the first human, which takes no slot of its own on him.
        gone.add(first, BrainType::Gang, {}, 5);
    }
    CHECK_FALSE(first.brainSlot().has_value());
    CHECK_FALSE(second.brainSlot().has_value());
    // A new table, its slots in the other order, finds both and keeps finding them as its slots close up.
    coney::ai::Brains next;
    Brain& secondBrain = next.add(second, BrainType::Gang, {}, 6);
    Brain& firstBrain = next.add(first, BrainType::Gang, {}, 7);
    CHECK(next.find(first) == &firstBrain);
    CHECK(next.find(second) == &secondBrain);
    next.remove(second);
    CHECK(next.find(first) == &firstBrain);
    CHECK(firstBrain.slot() == 0);
}

TEST_CASE("HuCreate's flag makes a new human a gang member, unless his class makes Warriors", "[ai]") {
    // Expected: human-init.md#brain-type, confirmed (code)
    using coney::ai::BrainType;
    using coney::ai::createdBrainType;
    CHECK(createdBrainType(BrainType::Civilian, true) == BrainType::Gang);
    CHECK(createdBrainType(BrainType::Cop, true) == BrainType::Gang);
    CHECK(createdBrainType(BrainType::Player, true) == BrainType::Gang);
    CHECK(createdBrainType(BrainType::Warrior, true) == BrainType::Warrior);
    CHECK(createdBrainType(BrainType::Civilian, false) == BrainType::Civilian);
}

TEST_CASE("an enemy added is listed by the adder only; the enemy's own list is left alone", "[ai]") {
    // Expected: ai-gangs.md#tactic-base, confirmed (code)
    // Brain_AddEnemy (0x0028d538) lists the enemy on its own brain and only counts itself on the enemy's (its hostile
    // count, Brain_CountHostile 0x0028ef20, from 0x0028d5f8): docs/research/ai-gangs.md#gangs.
    coney::test::AiScene scene;
    coney::ai::Brain& guard = scene.add(coney::anim::Vec3{70.0F, 40.0F, 0.0F}, 0.0F);
    coney::ai::Brain& player = scene.player();

    player.addEnemy(guard);
    CHECK(player.enemies() == std::vector<coney::ai::Brain*>{&guard});
    CHECK(guard.enemies().empty());

    // An AI's own listing is one way too.
    coney::ai::Brain& other = scene.add(coney::anim::Vec3{75.0F, 40.0F, 0.0F}, 0.0F);
    guard.addEnemy(other);
    CHECK(guard.enemies() == std::vector<coney::ai::Brain*>{&other});
    CHECK(other.enemies().empty());
    // Listed already: nothing changes.
    guard.addEnemy(other);
    CHECK(guard.enemies().size() == 1);
}

namespace {

// A gang tactic (type 0x20: offered new enemies) that counts the new enemies it hears of.
class EnemyCountingTactic final : public coney::ai::Tactic {
  public:
    explicit EnemyCountingTactic(int& heard) : Tactic(0x20, ""), m_heard(&heard) {}
    bool event(coney::ai::Gang& /*gang*/, coney::ai::Brain& /*member*/, const coney::ai::BrainEvent& event) override {
        if (event.id == coney::ai::kEventEnemyAdded) {
            ++*m_heard;
        }
        return false;
    }

  private:
    int* m_heard;
};

} // namespace

TEST_CASE("a human down or dead lists no enemy", "[ai]") {
    // Expected: ai-gangs.md#tactic-base, confirmed (code)
    coney::test::AiScene scene;
    coney::ai::Brain& out = scene.add(coney::anim::Vec3{70.0F, 40.0F, 0.0F}, 0.0F);
    coney::ai::Brain& dead = scene.add(coney::anim::Vec3{72.0F, 40.0F, 0.0F}, 0.0F);
    coney::ai::Brain& enemy = scene.add(coney::anim::Vec3{75.0F, 40.0F, 0.0F}, 0.0F);
    out.human().script().knockedOut = true;
    dead.human().fighter().health().set(0);

    out.addEnemy(enemy);
    dead.addEnemy(enemy);
    CHECK(out.enemies().empty());
    CHECK(dead.enemies().empty());
}

TEST_CASE("a full enemy list stores no more, but the tactic still hears of the new enemy", "[ai]") {
    // Expected: ai-gangs.md#tactic-base, confirmed (code)
    coney::test::AiScene scene;
    coney::ai::Brain& member = scene.add(coney::anim::Vec3{40.0F, 40.0F, 0.0F}, 0.0F);
    const int gang = scene.brains.gangs().create(19, "Punks");
    scene.brains.gangs().addMember(gang, member);
    int heard = 0;
    scene.brains.gangs().setTactic(gang, std::make_unique<EnemyCountingTactic>(heard));
    std::vector<coney::ai::Brain*> enemies;
    for (std::size_t k = 0; k <= coney::ai::kMaxEnemies; ++k) {
        enemies.push_back(&scene.add(coney::anim::Vec3{50.0F + static_cast<float>(k), 60.0F, 0.0F}, 0.0F));
    }
    for (std::size_t k = 0; k < coney::ai::kMaxEnemies; ++k) {
        member.addEnemy(*enemies[k]);
    }
    REQUIRE(member.enemies().size() == coney::ai::kMaxEnemies);
    REQUIRE(heard == static_cast<int>(coney::ai::kMaxEnemies));

    // The seventeenth: nothing stored, the tactic told.
    member.addEnemy(*enemies.back());
    CHECK(member.enemies().size() == coney::ai::kMaxEnemies);
    CHECK(std::ranges::find(member.enemies(), enemies.back()) == member.enemies().end());
    CHECK(heard == static_cast<int>(coney::ai::kMaxEnemies) + 1);
}

TEST_CASE("the brains give their engine limits to the gangs and to every brain, made before or after", "[ai]") {
    // Expected: unverified, #1591 (Coney's own wiring of the engine limits preset:
    // docs/guides/running-options.md#engine-limits)
    Scene scene;
    coney::ai::Brains& brains = scene.brains;
    // Coney's own rule until told otherwise.
    const Brain& before = brains.at(0);
    CHECK(brains.engineLimits() == coney::EngineLimits::Coney);
    CHECK(brains.gangs().engineLimits() == coney::EngineLimits::Coney);
    CHECK(before.engineLimits() == coney::EngineLimits::Coney);
    brains.setEngineLimits(coney::EngineLimits::Original);
    CHECK(brains.engineLimits() == coney::EngineLimits::Original);
    CHECK(brains.gangs().engineLimits() == coney::EngineLimits::Original);
    CHECK(before.engineLimits() == coney::EngineLimits::Original);
    const Brain& after = scene.add(coney::anim::Vec3{42.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    CHECK(after.engineLimits() == coney::EngineLimits::Original);
}

namespace {

// A goal aimed at the human with script handle 12, so the run log can say whom it is at.
class AimedGoal final : public coney::ai::Goal {
  public:
    AimedGoal() : Goal(coney::ai::GoalType::MoveToHuman) {}
    coney::ai::GoalStatus process(Brain& /*brain*/) override { return coney::ai::GoalStatus::Stop; }
    std::optional<double> targetHandle() const override { return 12.0; }
};

// Puts the run log back as it was at start-up when a test ends.
struct FreshLog {
    FreshLog() { coney::logging::reset(); }
    ~FreshLog() { coney::logging::reset(); }
    FreshLog(const FreshLog&) = delete;
    FreshLog& operator=(const FreshLog&) = delete;
    FreshLog(FreshLog&&) = delete;
    FreshLog& operator=(FreshLog&&) = delete;
};

} // namespace

TEST_CASE("the run log notes each goal pushed and popped, with its target and the depth of the stack", "[ai][log]") {
    // Expected: Coney's own debug tooling (docs/guides/run-log.md#events).
    const FreshLog fresh;
    std::vector<std::string> lines;
    coney::logging::setSink([&lines](const coney::logging::Record& record, std::string_view /*line*/) {
        lines.push_back(std::string(record.text));
    });
    coney::logging::LogFilter filter;
    filter.setVerbose(coney::logging::Category::Ai);
    coney::logging::setFilter(filter);

    Scene scene;
    Brain& brain = scene.add({45.0F, 40.0F, 0.0F}, 0.0F, BrainType::Gang);
    brain.human().setLogName("human 7 warr_cl");
    std::vector<std::string> log;
    REQUIRE(brain.pushGoal(std::make_unique<LoggingGoal>("g", log)));
    REQUIRE(brain.pushGoal(std::make_unique<AimedGoal>()));
    brain.popGoal();
    brain.popGoal();
    CHECK(lines == std::vector<std::string>{"goal: human 7 warr_cl: push Fight (1 on the stack)",
                                            "goal: human 7 warr_cl: push MoveToHuman at human 12 (2 on the stack)",
                                            "goal: human 7 warr_cl: pop MoveToHuman at human 12 (1 on the stack)",
                                            "goal: human 7 warr_cl: pop Fight (0 on the stack)"});
    // The lines are `detail` in the ai category: the log file leaves them out unless `--log-verbose ai` asks.
    coney::logging::setFilter({});
    lines.clear();
    REQUIRE(brain.pushGoal(std::make_unique<LoggingGoal>("h", log)));
    CHECK(lines.empty());
}
