// SPDX-License-Identifier: GPL-3.0-or-later
// The scripted goals' Lua callbacks, GoalPlayDynAnimation, GoalAddressPerson, and the brain switches BrFlush and BrDead
// (docs/research/ai-scripting.md#scripted). Synthetic humans; the script services keep what they are asked.
#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ai/action.h"
#include "ai/address_person_goal.h"
#include "ai/brain.h"
#include "ai/engage_goals.h"
#include "ai/fight_goal.h"
#include "ai/gangs.h"
#include "ai/goal.h"
#include "ai/idle_goals.h"
#include "ai/melee_goal.h"
#include "ai/move_action.h"
#include "ai/play_anim_action.h"
#include "ai/play_dyn_animation_goal.h"
#include "ai/script_services.h"
#include "ai/sectors.h"
#include "ai/story_goals.h"
#include "ai/tactic_crowd.h"
#include "human/human.h"
#include "support/ai_fixtures.h"

using coney::ai::Brain;
using coney::ai::GoalType;
using coney::test::AiScene;

namespace {

// Steps `scene` until `brain` has no goal, at most `limit` steps; returns whether it ran out of goals.
bool runOutOfGoals(AiScene& scene, const Brain& brain, int limit) {
    for (int k = 0; k < limit && brain.goalCount() > 0; ++k) {
        scene.run(1);
    }
    return brain.goalCount() == 0;
}

} // namespace

TEST_CASE("GoalPlayDynAnimation plays slot 668 and calls back 33 ms after its end with the handle and 1",
          "[ai][scripted]") {
    AiScene scene;
    Brain& brain = scene.add({44.0F, 40.0F, 0.0F}, 0.0F);
    REQUIRE(coney::ai::goalPlayDynAnimation(brain, scene.services, "bow", "P1.Bowed", true));
    CHECK(brain.topGoal()->type() == GoalType::PlayDynAnimation);
    CHECK(scene.services.loaded == std::vector<std::string>{"bow"});
    REQUIRE(runOutOfGoals(scene, brain, 60));

    CHECK(scene.services.clips == std::vector<int>{coney::ai::kDynamicAnimId});
    CHECK(scene.services.freed == 1);
    REQUIRE(scene.services.calls.size() == 1);
    const coney::test::ScriptCall& call = scene.services.calls[0];
    CHECK(call.function == "P1.Bowed");
    CHECK(call.scheduled);
    CHECK(call.delayMs == coney::ai::kGoalCallbackDelayMs);
    CHECK(call.args == std::vector<double>{brain.handle(), 1.0});
}

TEST_CASE("GoalPlayDynAnimation without a clip name is not pushed; a clip that cannot start still completes",
          "[ai][scripted]") {
    AiScene scene;
    Brain& brain = scene.add({44.0F, 40.0F, 0.0F}, 0.0F);
    CHECK_FALSE(coney::ai::goalPlayDynAnimation(brain, scene.services, "", "P1.Bowed", true));
    CHECK(brain.goalCount() == 0);

    scene.services.clipsPlay = false;
    REQUIRE(coney::ai::goalPlayDynAnimation(brain, scene.services, "bow", "", true));
    REQUIRE(runOutOfGoals(scene, brain, 60));
    CHECK(scene.services.calls.empty()); // no callback asked for
    CHECK(scene.services.freed == 1);
}

TEST_CASE("an interrupted GoalPlayDynAnimation ends when taken up again and calls back with 0", "[ai][scripted]") {
    AiScene scene;
    Brain& brain = scene.add({44.0F, 40.0F, 0.0F}, 0.0F);
    REQUIRE(coney::ai::goalPlayDynAnimation(brain, scene.services, "bow", "P1.Bowed", true));
    scene.run(1);
    brain.pushGoal(std::make_unique<coney::ai::IdleGoal>());
    scene.run(2);
    brain.popGoal();
    REQUIRE(runOutOfGoals(scene, brain, 10));
    REQUIRE(scene.services.calls.size() == 1);
    CHECK(scene.services.calls[0].args == std::vector<double>{brain.handle(), 0.0});
}

TEST_CASE("BrFlush ends the goals, firing their callbacks, then clears the actions", "[ai][scripted]") {
    AiScene scene;
    Brain& brain = scene.add({44.0F, 40.0F, 0.0F}, 0.0F);
    REQUIRE(coney::ai::goalPlayDynAnimation(brain, scene.services, "bow", "P1.Bowed", true));
    scene.run(2);
    brain.flush();
    CHECK(brain.goalCount() == 0);
    CHECK(brain.actionCount() == 0);
    REQUIRE(scene.services.calls.size() == 1);
    CHECK(scene.services.calls[0].function == "P1.Bowed");
    CHECK(scene.services.calls[0].args == std::vector<double>{brain.handle(), 0.0});
}

TEST_CASE("BrDead clears the actions only, stops the warnings counting, and takes a player's pad", "[ai][scripted]") {
    AiScene scene;
    Brain& brain = scene.add({44.0F, 40.0F, 0.0F}, 0.0F);
    brain.pushGoal(std::make_unique<coney::ai::IdleGoal>());
    scene.run(2);
    brain.queueAction(std::make_unique<coney::ai::PlayAnimAction>(scene.services, 5, true, 500));
    REQUIRE(brain.actionCount() == 1);

    brain.setDead(true);
    CHECK(brain.dead());
    CHECK(brain.actionCount() == 0);
    CHECK(brain.goalCount() == 1);
    CHECK_FALSE(coney::ai::deliverEvent(brain, coney::ai::BrainEvent{.id = coney::ai::kEventAttackWarning}));
    CHECK(brain.attackWarnings() == 0);
    brain.setDead(false);
    CHECK(coney::ai::deliverEvent(brain, coney::ai::BrainEvent{.id = coney::ai::kEventAttackWarning}));
    CHECK(brain.attackWarnings() == 1);

    // Only a player's brain hands the pad over.
    std::vector<bool> pad;
    brain.setPadControl([&pad](bool on) { pad.push_back(on); });
    brain.setDead(true);
    CHECK(pad.empty());
    scene.player().setPadControl([&pad](bool on) { pad.push_back(on); });
    scene.player().setDead(true);
    scene.player().setDead(false);
    CHECK(pad == std::vector<bool>{false, true});
}

TEST_CASE("a dead player brain runs its goals like an AI brain", "[ai][scripted]") {
    AiScene scene;
    Brain& player = scene.player();
    player.pushGoal(std::make_unique<coney::ai::IdleGoal>());
    scene.run(2);
    CHECK_FALSE(player.topGoal()->started());
    player.setDead(true);
    scene.run(2);
    CHECK(player.topGoal()->started());
}

TEST_CASE("GoalAddressPerson turns to the target, plays its scene once close, and ends after it", "[ai][scripted]") {
    AiScene scene;
    // 1.5 m east of the player, facing +y: the player is 90 degrees off.
    Brain& speaker = scene.add({41.5F, 40.0F, 0.0F}, 0.0F);
    REQUIRE(coney::ai::goalAddressPerson(
        speaker, scene.services,
        coney::ai::AddressOrder{
            .target = scene.player().handle(), .approach = 2.0F, .range = 4.0F, .scene = 7, .callback = "P1.Said"}));
    scene.run(1);
    CHECK(speaker.actionCount() == 1); // the turn, queued at the start

    // Turned, it pushes the scene's goal, which waits for the scene.
    for (int k = 0; k < 120 && scene.services.scenes.empty(); ++k) {
        scene.run(1);
    }
    REQUIRE(scene.services.scenes.size() == 1);
    CHECK(scene.services.scenes[0] == std::pair<int, std::string>{7, "P1.Said"});
    CHECK(speaker.topGoal()->type() == GoalType::PlayAnimation);
    scene.run(10);
    CHECK(speaker.goalCount() == 2);

    // The scene over: its goal stops it; the address ends on its next update, calling nothing back itself.
    scene.services.sceneOver = true;
    REQUIRE(runOutOfGoals(scene, speaker, 20));
    CHECK(scene.services.stopped == std::vector<int>{7});
    CHECK(scene.services.calls.empty());
}

TEST_CASE("GoalAddressPerson without a scene never ends; a missing target ends it", "[ai][scripted]") {
    AiScene scene;
    Brain& speaker = scene.add({41.0F, 40.0F, 0.0F}, 90.0F);
    REQUIRE(coney::ai::goalAddressPerson(
        speaker, scene.services,
        coney::ai::AddressOrder{
            .target = scene.player().handle(), .approach = 2.0F, .range = 0.0F, .scene = -1, .callback = ""}));
    scene.run(90);
    CHECK(speaker.topGoal() != nullptr);
    CHECK(speaker.topGoal()->type() == GoalType::AddressPerson);

    speaker.flush();
    REQUIRE(coney::ai::goalAddressPerson(
        speaker, scene.services,
        coney::ai::AddressOrder{.target = 99.0, .approach = 2.0F, .range = 0.0F, .scene = -1, .callback = ""}));
    CHECK(runOutOfGoals(scene, speaker, 5));
}

TEST_CASE("GoalFight pushes no fight goal for a member of a gang under a tactic", "[ai][scripted]") {
    AiScene scene;
    Brain& brain = scene.add({42.0F, 40.0F, 0.0F}, 0.0F);
    CHECK(brain.fight(scene.player()));
    CHECK(brain.findGoal(GoalType::Fight) != nullptr);

    brain.flush();
    const int gang = scene.brains.gangs().create(19, "Crowd");
    scene.brains.gangs().addMember(gang, brain);
    scene.brains.gangs().setTactic(gang, std::make_unique<coney::ai::TacticCrowd>("", true, 0));
    CHECK(brain.fight(scene.player()));
    CHECK(brain.findGoal(GoalType::Fight) == nullptr);
}

TEST_CASE("GoalFight pushes FindEnemy, Melee and the fight goal, replacing the last fight's and what is above it",
          "[ai][scripted]") {
    // Brain_PushFightGoal (docs/research/ai-fights.md#targets): the old Melee and FindEnemy go with everything above
    // them.
    AiScene scene;
    Brain& brain = scene.add({40.0F, 42.0F, 0.0F}, 180.0F);
    brain.pushGoal(std::make_unique<coney::ai::IdleGoal>());
    brain.startFight(scene.player());
    REQUIRE(brain.goalCount() == 4);
    CHECK(brain.topGoal()->type() == GoalType::Fight);
    CHECK(brain.findGoal(GoalType::Melee) != nullptr);
    CHECK(brain.findGoal(GoalType::FindEnemy) != nullptr);

    brain.pushGoal(std::make_unique<coney::ai::IdleGoal>());
    brain.startFight(scene.player());
    CHECK(brain.goalCount() == 4);
    CHECK(brain.topGoal()->type() == GoalType::Fight);
}

TEST_CASE("GoalFight starts nothing at threat response 0 and pushes no goal under a tactic", "[ai][scripted]") {
    AiScene scene;
    Brain& brain = scene.add({40.0F, 49.0F, 0.0F}, 180.0F);
    brain.setThreatResponse(0);
    brain.startFight(scene.player());
    CHECK(brain.goalCount() == 0);
    CHECK(brain.target() == nullptr);

    brain.setThreatResponse(2);
    const int gang = scene.brains.gangs().create(19, "Crowd");
    scene.brains.gangs().addMember(gang, brain);
    scene.brains.gangs().setTactic(gang, std::make_unique<coney::ai::TacticCrowd>("", true, 0));
    brain.startFight(scene.player());
    CHECK(brain.goalCount() == 0);
    CHECK(brain.target() == &scene.player());
}

TEST_CASE("GoalFight from beyond the fight goal's range runs in with EngageEnemy and charges out of the run",
          "[ai][scripted]") {
    // level99's sparring Warriors are sent from about 9 m (docs/research/ai-fights.md#fight-approach): the fight goal
    // ends at once, the Melee goal pushes EngageEnemy, which runs at the standing target with the charge armed and
    // attacks within 1.6 m.
    AiScene scene;
    Brain& brain = scene.add({40.0F, 49.0F, 0.0F}, 180.0F);
    REQUIRE(brain.distanceTo(scene.player()) > brain.meleeFar() * coney::ai::kFightRangeScale);
    brain.startFight(scene.player());
    scene.run(1);
    REQUIRE(brain.topGoal() != nullptr);
    CHECK(brain.topGoal()->type() == GoalType::EngageEnemy);
    CHECK(static_cast<const coney::ai::EngageEnemyGoal*>(brain.topGoal())->chargeArmed());

    float nearest = brain.distanceTo(scene.player());
    bool charged = false;
    for (int k = 0; k < 300 && !charged; ++k) {
        scene.run(1);
        nearest = std::min(nearest, brain.distanceTo(scene.player()));
        const coney::ai::Goal* top = brain.topGoal();
        charged = brain.nextAttackMs() > 0 && top != nullptr && top->type() == GoalType::EngageEnemy;
    }
    CHECK(charged);
    CHECK(nearest <= coney::ai::kChargeRange);
    CHECK(brain.findGoal(GoalType::Melee) != nullptr);
}

TEST_CASE("a charger who has arrived as the near one in his approach sector attacks or stops, never waits for good",
          "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48), the charge's sector test at 0x002b0088-0x002b0098: the near one in the
    // sector of the target's record (Brain_GetSectors 0x0028fe90, 1000 ms) is compared with the runner; another man
    // disarms the charge, while the runner himself, like nobody, goes on to the kind and the start test
    // (docs/research/ai-fights.md#engage-charge). Issue #606: the run-in waited there for good.
    // Expected: ai-fights.md#engage-charge, confirmed (code)
    AiScene scene;
    Brain& brain = scene.add({40.0F, 49.0F, 0.0F}, 180.0F);
    brain.startFight(scene.player());
    scene.run(1);
    REQUIRE(brain.topGoal() != nullptr);
    REQUIRE(brain.topGoal()->type() == GoalType::EngageEnemy);
    REQUIRE(static_cast<const coney::ai::EngageEnemyGoal*>(brain.topGoal())->chargeArmed());

    // He arrives 1 m from the standing player, inside the 1.6 m run-in and the record's 1.5 m, alone on that side.
    scene.humans.back()->place(scene.mesh.get(), {40.0F, 41.0F, 0.0F}, 180.0F);
    brain.clearActions();
    const int sector = coney::ai::sectorOf(scene.player().human(), brain.human().position());
    REQUIRE(scene.player().sectors(0)[sector].nearest == &brain);
    REQUIRE(brain.distanceTo(scene.player()) <= coney::ai::kChargeRange);

    // Within a few updates: the charge's attack, or the run-in ends and Melee pushes the fight goal.
    bool wentOn = false;
    for (int k = 0; k < 15 && !wentOn; ++k) {
        scene.run(1);
        const coney::ai::Goal* top = brain.topGoal();
        wentOn = brain.nextAttackMs() > 0 || (top != nullptr && top->type() == GoalType::Fight);
    }
    CHECK(wentOn);
}

TEST_CASE("the run-in stops within 0.75 of the far range of a standing target when the charge is not armed",
          "[ai][scripted]") {
    // Expected: ai-fights.md#engage-enemy and #engage-charge, confirmed (code)
    AiScene scene;
    Brain& brain = scene.add({40.0F, 44.5F, 0.0F}, 180.0F);
    brain.addEnemy(scene.player());
    // Threat response 0, so his think starts no fight of its own on the enemy listed (ai-brain-types.md#think-gang).
    brain.setThreatResponse(0);
    brain.setTarget(&scene.player());
    brain.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>());
    scene.run(1);
    REQUIRE(brain.topGoal() != nullptr);
    CHECK_FALSE(static_cast<const coney::ai::EngageEnemyGoal*>(brain.topGoal())->chargeArmed());
    CHECK(runOutOfGoals(scene, brain, 200));
    const float distance = brain.distanceTo(scene.player());
    CHECK(distance <= coney::ai::kEngageStopShare * brain.meleeFar());
    CHECK(distance > coney::ai::kChargeRange);
    CHECK(brain.nextAttackMs() == 0);
}

// A stand-in mover: writes one heading and speed into its brain's move each update and never ends, so a test can ask an
// AI human for a run and then a walk, which he reaches at the AI's rates.
class HeldMoveAction final : public coney::ai::Action {
  public:
    HeldMoveAction(const float& heading, const float& speed) : m_heading(&heading), m_speed(&speed) {}

    // Writes the move this update.
    [[nodiscard]] coney::ai::ActionStatus update(Brain& brain) override {
        brain.setMoveHeading(*m_heading, *m_speed);
        return coney::ai::ActionStatus::Running;
    }

  private:
    const float* m_heading;
    const float* m_speed;
};

TEST_CASE("a target easing from a run through a jog does not re-plan the run-in early", "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48) step 6: "slowed from a run" is a gait above 3 at the last update and below 3
    // at this one (+0x24 kept every update, 0x002afe04). An AI target easing from a run to a walk passes a jog for an
    // update or more, so neither step re-plans and the run waits for its 250 ms plan.
    // Expected: ai-fights.md#engage-enemy, confirmed (code)
    AiScene scene;
    Brain& target = scene.add({40.0F, 30.0F, 0.0F}, 0.0F);
    target.setThreatResponse(0);
    const float heading = 0.0F;
    float speed = target.human().speeds().run;
    REQUIRE(target.queueAction(std::make_unique<HeldMoveAction>(heading, speed)));
    scene.run(40);
    REQUIRE(target.human().gait() == coney::human::Gait::Run);
    const coney::anim::Vec3 at = target.human().position();
    Brain& runner = scene.add({at.x, at.y - 10.0F, 0.0F}, 0.0F);
    runner.addEnemy(target);
    runner.setThreatResponse(0);
    runner.setTarget(&target);
    runner.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>());
    // The point of the runner's queued move (a new move can reuse the old one's memory, so its point tells the plans
    // apart, not its address).
    const auto planned = [&runner]() -> std::optional<coney::anim::Vec3> {
        const auto* move = dynamic_cast<const coney::ai::MoveAction*>(runner.frontAction());
        return move == nullptr ? std::nullopt : std::optional<coney::anim::Vec3>(move->request().point);
    };
    scene.run(1);
    // Wait for a timed plan.
    std::optional<coney::anim::Vec3> last = planned();
    REQUIRE(last.has_value());
    for (int k = 0; k < 20 && planned() == last; ++k) {
        scene.run(1);
    }
    REQUIRE(planned() != last);
    last = planned();
    const std::uint64_t plannedMs = runner.nowMs();
    // He eases to a walk, through a jog, within the next 200 ms: no plan comes before the timed one. The mover reads
    // the speed through its pointer, which the analyzer does not follow.
    speed = target.human().speeds().walk; // NOLINT(clang-analyzer-deadcode.DeadStores)
    bool jogged = false;
    for (int k = 0; k < 6; ++k) {
        scene.run(1);
        jogged = jogged || target.human().gait() == coney::human::Gait::Jog;
        REQUIRE(runner.nowMs() - plannedMs < coney::ai::kEngageReplanMs);
        CHECK(planned() == last);
    }
    CHECK(jogged);
}

TEST_CASE("a jogging target arms the run-in's charge within 0.75 of the far range, and the run-in charges him",
          "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48) step 9: close by, with the charge not armed, a target at gait 3 and up arms
    // it (0x002aff38), where gait below 3 stops; step 11 takes the charge on gait 3 and up too (0x002b0048). Issue
    // #1659: a jogging target (gait 3) was taken as walking and stopped the run-in.
    // Expected: ai-fights.md#engage-enemy and #engage-charge, confirmed (code)
    AiScene scene;
    Brain& player = scene.player();
    // The player jogs along +y from (40, 15) until his gait reads a jog.
    player.human().place(scene.mesh.get(), {40.0F, 15.0F, 0.0F}, 0.0F);
    player.setMoveHeading(0.0F, player.human().speeds().jog);
    scene.run(30);
    REQUIRE(player.human().gait() == coney::human::Gait::Jog);

    // A runner 4.5 m behind him, inside the far range, so the run-in starts with the charge not armed.
    const coney::anim::Vec3 at = player.human().position();
    Brain& brain = scene.add({at.x, at.y - 4.5F, 0.0F}, 0.0F);
    brain.addEnemy(player);
    brain.setThreatResponse(0);
    brain.setTarget(&player);
    brain.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>());
    scene.run(1);
    REQUIRE(brain.topGoal() != nullptr);
    REQUIRE(brain.topGoal()->type() == GoalType::EngageEnemy);
    REQUIRE_FALSE(static_cast<const coney::ai::EngageEnemyGoal*>(brain.topGoal())->chargeArmed());

    // He closes in on the jogger: the charge is armed, and he attacks out of the run before the goal ends.
    bool armed = false;
    bool charged = false;
    for (int k = 0; k < 150 && !charged && brain.goalCount() > 0; ++k) {
        REQUIRE(player.human().gait() == coney::human::Gait::Jog);
        scene.run(1);
        const coney::ai::Goal* top = brain.topGoal();
        if (top != nullptr && top->type() == GoalType::EngageEnemy) {
            armed = armed || static_cast<const coney::ai::EngageEnemyGoal*>(top)->chargeArmed();
            charged = brain.nextAttackMs() > 0;
        }
    }
    CHECK(armed);
    CHECK(charged);
}

TEST_CASE("the run-in's close-by stop waits for the line of sight to the target", "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48) step 9: both stop reasons, the target not attackable and the close-by one,
    // end in one Human_HasLineOfSight test (0x002aff48-0x002aff68), so a runner who cannot see the target runs on.
    // Issue #1659: the close-by stop did not wait for it.
    // Expected: ai-fights.md#engage-enemy, confirmed (code)
    AiScene scene;
    // 3 m from the standing player, within 0.75 x 5 m and beyond the 1.6 m run-in, so the charge is not armed.
    Brain& brain = scene.add({40.0F, 43.0F, 0.0F}, 180.0F);
    // His sight meets a wall 1.5 m ahead (only his line of sight reads this mesh; he walks on the scene's floor).
    const auto walled =
        coney::test::makeMesh(coney::test::join(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F),
                                                coney::test::wallFacingPlusY(41.5F, 30.0F, 50.0F, 0.0F, 4.0F)));
    brain.setCollision(walled.get());
    REQUIRE_FALSE(brain.hasLineOfSight(scene.player()));
    brain.addEnemy(scene.player());
    brain.setThreatResponse(0);
    brain.setTarget(&scene.player());
    brain.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>());

    // Out of sight he keeps running in: the goal neither stops nor ends.
    for (int k = 0; k < 4; ++k) {
        scene.run(1);
        REQUIRE(brain.topGoal() != nullptr);
        CHECK(brain.topGoal()->type() == GoalType::EngageEnemy);
    }
    REQUIRE(brain.human().position().y > 41.5F);
    CHECK_FALSE(static_cast<const coney::ai::EngageEnemyGoal*>(brain.topGoal())->chargeArmed());

    // Once he sees the standing player close by, he stops and the goal ends.
    brain.setCollision(scene.mesh.get());
    CHECK(runOutOfGoals(scene, brain, 200));
    CHECK(brain.nextAttackMs() == 0);
}

// The point of the brain's queued move, or nullopt when its front action is no move.
std::optional<coney::anim::Vec3> movePoint(const Brain& brain) {
    const auto* move = dynamic_cast<const coney::ai::MoveAction*>(brain.frontAction());
    if (move == nullptr) {
        return std::nullopt;
    }
    return move->request().point;
}

TEST_CASE("the run-in's re-target to a new target re-plans the run at once", "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48) step 4: a switch to the nearest enemy sets the re-plan flag +0x37
    // (0x002afcd4), so the move heads for the new target that update, not up to 250 ms later.
    // Expected: ai-fights.md#engage-enemy, confirmed (code)
    AiScene scene;
    Brain& runner = scene.add({40.0F, 20.0F, 0.0F}, 0.0F);
    Brain& near = scene.add({45.0F, 26.0F, 0.0F}, 0.0F);
    runner.addEnemy(scene.player());
    runner.setThreatResponse(0);
    runner.setTarget(&scene.player());
    runner.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>());
    // The goal starts at 1000 ms (its re-target first due at 3000 ms) and plans at once; a plan at 2990 ms puts the
    // next timed one at 3240 ms. Both head for the player, 20 m off.
    runner.update(1000);
    runner.update(2990);
    const std::optional<coney::anim::Vec3> before = movePoint(runner);
    REQUIRE(before.has_value());
    CHECK(coney::anim::distance(before.value_or(coney::anim::Vec3{}), scene.player().human().position()) < 0.01F);
    // A nearer enemy in sight at the re-target (due at 3000 ms, taken once past it): he becomes the target, and the
    // move heads for him now.
    runner.addEnemy(near);
    runner.update(3010);
    REQUIRE(runner.target() == &near);
    const std::optional<coney::anim::Vec3> after = movePoint(runner);
    REQUIRE(after.has_value());
    CHECK(coney::anim::distance(after.value_or(coney::anim::Vec3{}), near.human().position()) < 0.01F);
}

TEST_CASE("the run-in's re-target looks only at the nearest enemy and keeps the target when it cannot see him",
          "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48) step 4: the enemies are sorted by distance and only the first is looked at
    // (0x002afbd4); unseen, he is not taken and the target stays, even with a farther enemy in sight.
    // Expected: ai-fights.md#engage-enemy, confirmed (code)
    AiScene scene;
    Brain& runner = scene.add({40.0F, 20.0F, 0.0F}, 0.0F);
    Brain& behind = scene.add({40.0F, 17.0F, 0.0F}, 0.0F); // 3 m off, behind a wall
    Brain& seen = scene.add({42.0F, 26.0F, 0.0F}, 0.0F);   // 6.3 m off, in sight
    const auto walled =
        coney::test::makeMesh(coney::test::join(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F),
                                                coney::test::wallFacingPlusY(18.5F, 30.0F, 50.0F, 0.0F, 4.0F)));
    runner.setCollision(walled.get());
    REQUIRE_FALSE(runner.canSee(behind, coney::ai::kEngageSeeRange));
    REQUIRE(runner.canSee(seen, coney::ai::kEngageSeeRange));
    runner.addEnemy(scene.player());
    runner.addEnemy(behind);
    runner.addEnemy(seen);
    runner.setThreatResponse(0);
    runner.setTarget(&scene.player());
    runner.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>());
    runner.update(1000);
    // The re-target at 3000 ms: the nearest enemy is the unseen one, so the player, 20 m off, stays the target.
    runner.update(3100);
    CHECK(runner.target() == &scene.player());
}

TEST_CASE("a target who stops hard from a run re-plans the run-in at once", "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48) step 6: "slowed from a run" is a gait above 3 at the last update and below 3
    // at this one (+0x24 kept every update, 0x002afe04), and re-plans that update, before the 250 ms plan. The player
    // asked for a walk from a run skids and walks on: from gait 4 to 2 in one update.
    // Expected: ai-fights.md#engage-enemy, confirmed (code)
    AiScene scene;
    Brain& player = scene.player();
    player.human().place(scene.mesh.get(), {40.0F, 15.0F, 0.0F}, 0.0F);
    player.setMoveHeading(0.0F, player.human().speeds().run);
    scene.run(40);
    REQUIRE(player.human().gait() == coney::human::Gait::Run);
    const coney::anim::Vec3 at = player.human().position();
    Brain& runner = scene.add({at.x, at.y - 10.0F, 0.0F}, 0.0F);
    runner.addEnemy(player);
    runner.setThreatResponse(0);
    runner.setTarget(&player);
    runner.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>());
    scene.run(1);
    // Wait for a timed plan: a move to where he is now (a new move can reuse the old one's memory, so its point tells
    // the plans apart, not its address).
    std::optional<coney::anim::Vec3> planned = movePoint(runner);
    REQUIRE(planned.has_value());
    for (int k = 0; k < 20 && movePoint(runner) == planned; ++k) {
        scene.run(1);
    }
    REQUIRE(movePoint(runner) != planned);
    planned = movePoint(runner);
    const std::uint64_t plannedMs = runner.nowMs();
    // Two updates on, still running, nothing new; then he stops hard, and the run heads for him at once.
    scene.run(2);
    REQUIRE(player.human().gait() == coney::human::Gait::Run);
    CHECK(movePoint(runner) == planned);
    // The brains think before the humans move, so the runner reads the walk on the update after the one it began.
    player.setMoveHeading(0.0F, player.human().speeds().walk);
    scene.run(1);
    REQUIRE(player.human().gait() < coney::human::Gait::Jog);
    scene.run(1);
    REQUIRE(runner.nowMs() - plannedMs < coney::ai::kEngageReplanMs);
    CHECK(movePoint(runner) != planned);
}

TEST_CASE("the run-in's timed plan and re-target wait until their due time is past", "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48): the re-target runs only once its due time is below now (0x002afb94), and
    // the timed plan likewise (0x002afe30); at the due time itself neither fires.
    // Expected: ai-fights.md#engage-enemy, confirmed (code)
    AiScene scene;
    Brain& runner = scene.add({40.0F, 20.0F, 0.0F}, 0.0F);
    Brain& near = scene.add({45.0F, 26.0F, 0.0F}, 0.0F);
    Brain& player = scene.player();
    runner.addEnemy(player);
    runner.setThreatResponse(0);
    runner.setTarget(&player);
    runner.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>());
    // Started and planned at 1000 ms: the next timed plan is due at 1250 ms, the re-target at 3000 ms.
    runner.update(1000);
    const coney::anim::Vec3 first = player.human().position();
    player.human().place(scene.mesh.get(), {42.0F, 40.0F, 0.0F}, 0.0F);
    runner.update(1250);
    CHECK(coney::anim::distance(movePoint(runner).value_or(coney::anim::Vec3{}), first) < 0.01F);
    runner.update(1260);
    CHECK(coney::anim::distance(movePoint(runner).value_or(coney::anim::Vec3{}), player.human().position()) < 0.01F);
    // A nearer enemy in sight: not taken at 3000 ms, taken at 3010 ms.
    runner.addEnemy(near);
    runner.update(3000);
    CHECK(runner.target() == &player);
    runner.update(3010);
    CHECK(runner.target() == &near);
}

TEST_CASE("the run-in renews its plan's due time only when it re-plans", "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48) step 6: the 250 ms due time +0x14 is set only on a re-plan
    // (0x002afe4c-0x002afe54). With no action queued the run plans a move without re-planning, and the due time stays.
    // Expected: ai-fights.md#engage-enemy, confirmed (code)
    AiScene scene;
    Brain& runner = scene.add({40.0F, 20.0F, 0.0F}, 0.0F);
    Brain& player = scene.player();
    runner.addEnemy(player);
    runner.setThreatResponse(0);
    runner.setTarget(&player);
    runner.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>());
    // Planned at 1000 ms: the next timed plan is due at 1250 ms.
    runner.update(1000);
    // At 1100 ms the queue is empty and nothing forces a re-plan: a move is queued, the due time kept.
    runner.clearActions();
    runner.update(1100);
    REQUIRE(movePoint(runner).has_value());
    // He moves; at 1260 ms the timed plan from 1000 ms heads for where he is now.
    player.human().place(scene.mesh.get(), {42.0F, 40.0F, 0.0F}, 0.0F);
    runner.update(1260);
    CHECK(coney::anim::distance(movePoint(runner).value_or(coney::anim::Vec3{}), player.human().position()) < 0.01F);
}

TEST_CASE("the run-in's cop takes the X1 at 80 percent when he is a class-10 cop himself, else 50", "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48): the odds read the runner's own class role (CharClass +0x11b, 0x002b00f0),
    // not the target's.
    // Expected: ai-fights.md#engage-enemy, confirmed (code)
    CHECK(coney::ai::copX1Percent(10) == 80);
    CHECK(coney::ai::copX1Percent(9) == 50);
    CHECK(coney::ai::copX1Percent(std::nullopt) == 50);
}

TEST_CASE("the run-in's cop draws his charge kind from 0 to 100 inclusive", "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48) calls Random_Int(100) at 0x002b0114, which returns 0 to 100 inclusive
    // (0x003353b8).
    // Expected: ai-fights.md#engage-enemy, confirmed (code)
    AiScene scene;
    Brain& cop = scene.add({40.0F, 20.0F, 0.0F}, 0.0F, coney::ai::BrainType::Cop);
    int low = 100;
    int high = 0;
    for (int k = 0; k < 3000; ++k) {
        const int draw = coney::ai::copChargeDraw(cop);
        low = std::min(low, draw);
        high = std::max(high, draw);
    }
    CHECK(low == 0);
    CHECK(high == 100);
}

TEST_CASE("the run-in's close-by stop is strictly within 0.75 of the far range", "[ai][scripted]") {
    // EngageEnemyGoal_Process (0x002afa48) step 9: the close-by test is a strict < (0x002aff0c), so a standing target
    // exactly 3.75 m off does not stop an unarmed runner, who plans a move.
    // Expected: ai-fights.md#engage-enemy, confirmed (code)
    AiScene scene;
    Brain& player = scene.player();
    const coney::anim::Vec3 at = player.human().position();
    Brain& runner = scene.add({at.x, at.y - (0.75F * 5.0F), at.z}, 0.0F);
    REQUIRE(runner.meleeFar() == 5.0F);
    REQUIRE(runner.distanceTo(player) == 0.75F * runner.meleeFar());
    runner.addEnemy(player);
    runner.setThreatResponse(0);
    runner.setTarget(&player);
    runner.pushGoal(std::make_unique<coney::ai::EngageEnemyGoal>());
    runner.update(1000);
    CHECK(movePoint(runner).has_value());
}

TEST_CASE("the FindEnemy goal starts the fight again while the target can be fought, and ends without one",
          "[ai][scripted]") {
    AiScene scene;
    Brain& brain = scene.add({40.0F, 42.0F, 0.0F}, 180.0F);
    brain.addEnemy(scene.player());
    brain.setTarget(&scene.player());
    brain.pushGoal(std::make_unique<coney::ai::FindEnemyGoal>(coney::ai::kNoFightLimit, 0));
    scene.run(1);
    CHECK(brain.findGoal(GoalType::Melee) != nullptr);
    CHECK(brain.goalCount() == 3);

    brain.flush();
    brain.setTarget(nullptr);
    brain.pushGoal(std::make_unique<coney::ai::FindEnemyGoal>(coney::ai::kNoFightLimit, 0));
    scene.player().human().fighter().health().set(0);
    CHECK(runOutOfGoals(scene, brain, 2));
}

TEST_CASE("a fight's goals all end when its target is out of health", "[ai][scripted]") {
    AiScene scene;
    Brain& brain = scene.add({40.0F, 49.0F, 0.0F}, 180.0F);
    brain.startFight(scene.player());
    scene.run(1);
    REQUIRE(brain.findGoal(GoalType::Melee) != nullptr);
    scene.player().human().fighter().health().set(0);
    CHECK(runOutOfGoals(scene, brain, 30));
}

TEST_CASE("a Melee goal past its time limit ends without running", "[ai][scripted]") {
    AiScene scene;
    Brain& brain = scene.add({40.0F, 49.0F, 0.0F}, 180.0F);
    brain.addEnemy(scene.player());
    brain.setTarget(&scene.player());
    brain.pushGoal(std::make_unique<coney::ai::MeleeGoal>(0));
    scene.run(1);
    CHECK(brain.goalCount() == 0);
    CHECK(brain.actionCount() == 0);
}
