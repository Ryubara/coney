// SPDX-License-Identifier: GPL-3.0-or-later
// The story bindings of the second and third missions from Lua to the level's humans, brains and gangs
// (scripting/story_bindings.h, ai/scripted_story.h): each binding called by name in a script state whose AI host is the
// scripted brains over a synthetic scene, then the humans, brains, gangs and the game state checked. Handles: 1 the
// player, 2 and up the AI humans the tests add, 100 and up the flags.
#include <algorithm>
#include <cstddef>
#include <expected>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "ai/brain.h"
#include "ai/chase_goals.h"
#include "ai/crew.h"
#include "ai/gangs.h"
#include "ai/goal.h"
#include "ai/riot_goals.h"
#include "ai/scripted_brains.h"
#include "ai/scripted_story.h"
#include "combat/commands.h"
#include "core/error.h"
#include "gui/global_strings.h"
#include "human/human_flags.h"
#include "scripting/binding_args.h"
#include "scripting/lua_value.h"
#include "scripting/lua_vm.h"
#include "scripting/script_bindings.h"
#include "scripting/script_system.h"
#include "scripting/story_bindings.h"
#include "support/ai_fixtures.h"
#include "warriors/game_state.h"
#include "world_objects/flags.h"

using coney::ai::Brain;
using coney::ai::GoalType;
using coney::script::LuaVm;
using coney::script::ScriptSystem;
using coney::script::Value;
namespace flag = coney::human::flag;

namespace {

// A front-end host that ignores every request: these bindings ask nothing of it.
class QuietHost final : public coney::script::BindingHost {
  public:
    void showProfileManager(std::string_view /*onRumble*/, std::string_view /*onStartGame*/) override {}
    void showRumbleModeInterface(std::string_view /*onCancel*/, std::string_view /*onStart*/,
                                 double /*players*/) override {}
    void menuLoadLevel(std::string_view /*level*/) override {}
    void playMovie(std::string_view /*name*/) override {}
    void playMusic(std::string_view /*track*/) override {}
    void stopMusic() override {}
    void queueScreenEffect(int /*type*/, double /*seconds*/) override {}
};

// A synthetic scene whose brains a script state's story bindings drive, with a Lua function `Note` that keeps the
// arguments of each call.
struct Level {
    coney::test::AiScene scene;
    coney::world_objects::WorldFlags flags;
    std::unique_ptr<coney::ai::ScriptedBrains> scripted;
    coney::GameState state;
    coney::gui::GlobalStrings strings;
    QuietHost host;
    coney::script::BindingContext context;
    std::unique_ptr<ScriptSystem> scripts;
    std::vector<std::vector<double>> notes;

    Level() {
        flags.createPool(8);
        scripted = std::make_unique<coney::ai::ScriptedBrains>(scene.brains, flags);
        scripted->bind(1.0, scene.player());
        scripted->setPlayer(&scene.player());
        context.state = &state;
        context.strings = &strings;
        context.host = &host;
        context.ai = scripted.get();
        scripts = std::make_unique<ScriptSystem>(
            [](std::string_view) -> std::expected<std::vector<std::byte>, coney::Error> {
                return coney::fail(coney::ErrorCode::NotFound, "no scripts in this test");
            },
            [this](ScriptSystem& system, LuaVm& vm) {
                coney::script::installBindings(system, vm, context);
                vm.registerFunction("Note", [this](std::span<const Value> args) {
                    notes.emplace_back();
                    for (const Value& arg : args) {
                        notes.back().push_back(arg.number().value_or(-1.0));
                    }
                    return coney::script::binding::none();
                });
            },
            ScriptSystem::Log{});
        scripts->create();
        scripted->setScripts(scripts.get());
    }

    // An AI human at `feet`, bound to the next handle.
    Brain& add(coney::anim::Vec3 feet) {
        Brain& brain = scene.add(feet, 0.0F);
        scripted->bind(brain.handle(), brain);
        return brain;
    }

    // Calls the binding `name` with `args`; REQUIREs success and returns its first result (nil for none).
    Value call(std::string_view name, const std::vector<Value>& args) {
        auto result = scripts->vm().call(scripts->vm().global(name), args);
        REQUIRE(result.has_value());
        return result->empty() ? Value() : result->front();
    }
};

// A Lua array of numbers.
Value array(const std::vector<double>& items) {
    auto table = std::make_shared<coney::script::Table>();
    for (std::size_t i = 0; i < items.size(); ++i) {
        REQUIRE(table->set(Value(static_cast<double>(i + 1)), Value(items[i])).has_value());
    }
    return Value(table);
}

} // namespace

TEST_CASE("The story's human switches reach the humans", "[ai][story]") {
    Level level;
    Brain& extra = level.add({44.0F, 40.0F, 0.0F});
    level.call("HuBlockLook", {Value(2.0), Value(1.0)});
    level.call("HuForceLook", {Value(2.0), Value(1.0)});
    CHECK(extra.human().hasFlag(flag::kBlockLook));
    CHECK(extra.human().hasFlag(flag::kForceLook));
    level.call("HuLockPadMovement", {Value(1.0), Value(true)});
    CHECK(level.scene.player().human().script().movementLocked);
    level.call("HuShadow", {Value(2.0), Value(0.0)});
    CHECK_FALSE(extra.human().script().shadow);
    level.call("HuSetHealth", {Value(2.0), Value(300.0)});
    CHECK(extra.human().health().value() == 300);
    level.call("HuKill", {Value(2.0)});
    CHECK(extra.human().health().value() == 1);
    CHECK(level.call("HuGetControlName", {Value(2.0)}).string() == "aiControl");
    CHECK(level.call("HuGetControlName", {Value(1.0)}).string() == "screenRelativeControl");
    CHECK(level.call("HuGetControlName", {Value(9.0)}).isNil());
    // In a throw's aim the player's control is throwControl, and HuIsAimingAt follows what the aim last met.
    level.scene.player().human().script().throwAiming = true;
    level.scene.player().human().script().aimedObject = 77.0;
    CHECK(level.call("HuGetControlName", {Value(1.0)}).string() == "throwControl");
    CHECK_FALSE(level.call("HuIsAimingAt", {Value(1.0), Value(77.0)}).isNil());
    CHECK(level.call("HuIsAimingAt", {Value(1.0), Value(78.0)}).isNil());
    level.scene.player().human().script().throwAiming = false;
    level.call("HuSetLOSRange", {Value(2.0), Value(12.0)});
    level.call("BrSetFOV", {Value(2.0), Value(90.0)});
    CHECK(extra.sightRange() == 12.0F);
    CHECK(extra.fieldOfView() == Catch::Approx(1.5708F));
}

TEST_CASE("Distances and paths run through the objects' places", "[ai][story]") {
    Level level;
    level.add({44.0F, 40.0F, 0.0F});
    CHECK(level.call("GetDistanceTweenHumans", {Value(1.0), Value(2.0)}).number().value_or(-1.0) == Catch::Approx(4.0));
    CHECK(level.call("TestDistance", {Value(1.0), Value(2.0), Value(5.0)}).number() == 1.0);
    CHECK(level.call("TestDistance", {Value(1.0), Value(2.0), Value(4.0)}).isNil());
    // With no path data the walking distance is the straight one.
    CHECK(level.call("WalkingDistance", {Value(1.0), Value(2.0)}).number().value_or(-1.0) == Catch::Approx(4.0));

    level.flags.add(100.0, "a", {44.0F, 50.0F, 0.0F}, 0.0F);
    level.flags.add(101.0, "b", {50.0F, 50.0F, 0.0F}, 0.0F);
    const Value path = level.call("AddPath", {Value("walk"), array({100.0, 0.0, 101.0, 999.0})});
    const std::optional<double> pathHandle = path.number();
    REQUIRE(pathHandle.has_value());
    if (!pathHandle) {
        return;
    }
    const coney::ai::WorldPath* kept = level.scripted->storyHost().path(*pathHandle);
    REQUIRE(kept != nullptr);
    CHECK(kept->points == std::vector<double>{100.0, 101.0});
    level.call("GoalTravelPath", {Value(2.0), path, Value(1.0), Value(0.0), Value(2.0), Value(0.5)});
    const Brain* walker = level.scripted->brain(2.0);
    REQUIRE(walker->topGoal() != nullptr);
    CHECK(walker->topGoal()->type() == GoalType::TravelPath);
}

TEST_CASE("Gangs take their turf, leader and exit", "[ai][story]") {
    Level level;
    Brain& first = level.add({44.0F, 40.0F, 0.0F});
    Brain& second = level.add({46.0F, 40.0F, 0.0F});
    const int gang = level.scripted->gangCreate(19, "Riffs");
    level.scripted->gangAddMember(gang, 2.0);
    level.scripted->gangAddMember(gang, 3.0);
    level.call("GangSetLeader", {Value(static_cast<double>(gang)), Value(3.0)});
    CHECK(level.call("GangGetLeader", {Value(static_cast<double>(gang))}).number() == 3.0);
    level.call("GangSetRespondPercentage", {Value(static_cast<double>(gang)), Value(40.0)});
    CHECK(level.scene.brains.gangs().find(gang)->orders().respondPercent == 40);
    level.call("GangSetHearRange", {Value(static_cast<double>(gang)), Value(1.0), Value(30.0)});
    CHECK(first.senses().helpHearRange == 30.0F);

    // Leaving through the nearest exit flag (activity 8), out of the AI's reach.
    level.flags.add(100.0, "exit", {60.0F, 40.0F, 0.0F}, 0.0F, 8);
    level.call("GangExitWorld", {Value(static_cast<double>(gang)), Value(), Value("Note")});
    CHECK(first.dead());
    REQUIRE(second.topGoal() != nullptr);
    CHECK(second.topGoal()->type() == GoalType::MoveToExitFlag);
    CHECK(level.scene.brains.gangs().find(gang)->orders().exiting);

    // Once no member is left alive the callback has the gang's id and the gang goes.
    first.human().fighter().health().set(0);
    second.human().fighter().health().set(0);
    level.scripted->storyHost().update();
    REQUIRE(level.notes.size() == 1);
    CHECK(level.notes[0] == std::vector<double>{static_cast<double>(gang)});
    CHECK(level.scene.brains.gangs().find(gang) == nullptr);
}

TEST_CASE("A Warrior command reaches the chief's crew and the callback", "[ai][story]") {
    Level level;
    Brain& crew = level.add({44.0F, 40.0F, 0.0F});
    const int gang = level.scripted->gangCreate(0, "Warriors");
    level.scripted->gangAddMember(gang, 1.0);
    level.scripted->gangAddMember(gang, 2.0);
    level.call("WCSetCallback", {Value("Note")});
    level.call("IssueWarriorCommand", {Value(0.0), Value(0.0)});
    CHECK(level.scripted->storyHost().warriorCommand() == 0);
    // Follow is the follow tactic, which gives the member its goal when it starts.
    level.scene.brains.gangs().update(0);
    REQUIRE(crew.topGoal() != nullptr);
    CHECK(crew.topGoal()->type() == GoalType::FollowPlayer);
    REQUIRE(level.notes.size() == 1);
    CHECK(level.notes[0] == std::vector<double>{1.0, 0.0});
    // An unforced repeat only repeats the line; a disabled command does nothing.
    level.call("IssueWarriorCommand", {Value(0.0), Value(0.0)});
    CHECK(level.notes.size() == 1);
    level.call("WCEnableCommand", {Value(1.0), Value(1.0), Value(0.0)});
    level.call("IssueWarriorCommand", {Value(1.0), Value(0.0)});
    CHECK(level.scripted->storyHost().warriorCommand() == 0);
}

TEST_CASE("A forced Warrior command the scripts turned off is refused and the crew keeps its goals", "[ai][story]") {
    // The chief's automatic attack is a forced dispatch (docs/research/ai-gangs.md#warrior-auto-commands), and the
    // dispatcher refuses a command turned off for the player, forced or not: level3's chase turns commands 0-5 off so
    // that the crew runs on ahead of a chief the pursuers have caught (docs/research/scripting.md#level3).
    Level level;
    Brain& crew = level.add({44.0F, 40.0F, 0.0F});
    const int gang = level.scripted->gangCreate(0, "Warriors");
    level.scripted->gangAddMember(gang, 1.0);
    level.scripted->gangAddMember(gang, 2.0);
    level.call("IssueWarriorCommand", {Value(0.0), Value(true)});
    level.scene.brains.gangs().update(0);
    REQUIRE(crew.topGoal() != nullptr);
    REQUIRE(crew.topGoal()->type() == GoalType::FollowPlayer);
    level.call("WCEnableCommand", {Value(1.0), Value(1.0), Value(0.0)});
    level.call("IssueWarriorCommand", {Value(1.0), Value(true)});
    level.scene.brains.gangs().update(0);
    CHECK(level.scripted->storyHost().warriorCommand() == 0);
    REQUIRE(crew.topGoal() != nullptr);
    CHECK(crew.topGoal()->type() == GoalType::FollowPlayer);
    // Turned on again, the same forced attack goes through.
    level.call("WCEnableCommand", {Value(1.0), Value(1.0), Value(1.0)});
    level.call("IssueWarriorCommand", {Value(1.0), Value(true)});
    CHECK(level.scripted->storyHost().warriorCommand() == 1);
}

TEST_CASE("Every Warrior command clears the crew's shared target; the menu's attack sets it to the chief's lock-on",
          "[ai][story][threat]") {
    // Expected: gang-fights.md#targets, confirmed (code): WarriorCommand_Dispatch (0x0041c4e0) clears the shared
    // target (0x0041c758) and an unforced attack sets it to the target of a chief Human_IsLocked (0x00227c88) passes.
    Level level;
    Brain& crew = level.add({42.0F, 39.0F, 0.0F});
    Brain& rogue = level.add({40.0F, 41.0F, 0.0F});
    const int gang = level.scripted->gangCreate(0, "Warriors");
    const int rogues = level.scripted->gangCreate(2, "Rogues");
    level.scripted->gangAddMember(gang, 1.0);
    level.scripted->gangAddMember(gang, 2.0);
    level.scripted->gangAddMember(rogues, 3.0);
    rogue.setThreatResponse(0);
    // The chief locks onto the rogue 1 m ahead of him with L1 held (state 0x8 with the lock's 0x4).
    level.scene.player().human().record().command = coney::combat::command::kL1Held;
    level.scene.run(3);
    REQUIRE(level.scene.player().human().fighter().l1Locked());
    REQUIRE(level.scene.player().human().fighter().target() == &rogue.human());
    const coney::ai::Gang* warriors = level.scene.brains.gangs().find(gang);
    REQUIRE(warriors != nullptr);
    // A forced attack never sets it.
    level.call("IssueWarriorCommand", {Value(1.0), Value(true)});
    CHECK(warriors->chosenTarget() == nullptr);
    // The menu's (unforced) attack: the chief's lock-on target, listed by the AI members.
    level.call("IssueWarriorCommand", {Value(0.0), Value(true)});
    level.call("IssueWarriorCommand", {Value(1.0), Value(0.0)});
    CHECK(warriors->chosenTarget() == &rogue);
    CHECK(std::ranges::find(crew.enemies(), &rogue) != crew.enemies().end());
    // Any other command clears it first.
    level.call("IssueWarriorCommand", {Value(2.0), Value(0.0)});
    CHECK(warriors->chosenTarget() == nullptr);
}

TEST_CASE("The menu's attack shares no target while the chief's fight stance locks on without L1",
          "[ai][story][threat]") {
    // Expected: gang-fights.md#targets, confirmed (code): the dispatcher tests Human_IsLocked (0x00227c88, state 0x8
    // and 0x4) at 0x0041c8e0. The stance update's lock (Player_LockOn 0x00280158 from Player_UpdateSprint 0x0027ce90)
    // sets 0x5 and never L1's 0x8, so the chief is not locked on and the command takes its fallback, which holds no
    // one here.
    Level level;
    level.add({42.0F, 39.0F, 0.0F});
    Brain& rogue = level.add({40.0F, 41.0F, 0.0F});
    const int gang = level.scripted->gangCreate(0, "Warriors");
    const int rogues = level.scripted->gangCreate(2, "Rogues");
    level.scripted->gangAddMember(gang, 1.0);
    level.scripted->gangAddMember(gang, 2.0);
    level.scripted->gangAddMember(rogues, 3.0);
    rogue.setThreatResponse(0);
    // Square, then the stance: the rogue 1 m ahead is the target of the chief's lock-on walk, with L1 never held.
    coney::human::Human& chief = level.scene.player().human();
    chief.record().command = coney::combat::command::kSquarePressed;
    level.scene.run(1);
    chief.record().command = coney::combat::command::kNone;
    level.scene.run(30);
    REQUIRE(chief.fighter().lockTarget() == &rogue.human());
    REQUIRE_FALSE(chief.fighter().l1Locked());
    const coney::ai::Gang* warriors = level.scene.brains.gangs().find(gang);
    REQUIRE(warriors != nullptr);
    level.call("IssueWarriorCommand", {Value(0.0), Value(true)});
    level.call("IssueWarriorCommand", {Value(1.0), Value(0.0)});
    // The attack starts, with no shared target (the crew may list the rogue by its own scan all the same).
    CHECK(level.scripted->storyHost().warriorCommand() == 1);
    CHECK(warriors->chosenTarget() == nullptr);
}

TEST_CASE("The menu's attack shares the target of an L1-locked chief a throw put on the free movement",
          "[ai][story][threat]") {
    // Expected: gang-fights.md#targets, confirmed (code): the dispatcher reads the lock's state bits (Human_IsLocked
    // 0x00227c88) and the kept target (Human_GetTarget 0x00226e60, +0xc8), not the movement: a throw leaves the
    // chief on the free movement with the lock and the target kept (combat-targets.md#fight-stance).
    Level level;
    Brain& crew = level.add({42.0F, 39.0F, 0.0F});
    Brain& rogue = level.add({40.0F, 41.0F, 0.0F});
    const int gang = level.scripted->gangCreate(0, "Warriors");
    const int rogues = level.scripted->gangCreate(2, "Rogues");
    level.scripted->gangAddMember(gang, 1.0);
    level.scripted->gangAddMember(gang, 2.0);
    level.scripted->gangAddMember(rogues, 3.0);
    rogue.setThreatResponse(0);
    // L1 held locks the chief onto the rogue 1 m ahead; a circle tap grabs him, and circle with the stick pushed
    // throws him. L1 stays held throughout, as a pad that holds it gives its command on every other update.
    coney::human::Human& chief = level.scene.player().human();
    const auto press = [&](coney::combat::CommandId command, int updates) {
        chief.record().command = command;
        level.scene.run(1);
        chief.record().command = coney::combat::command::kL1Held;
        level.scene.run(updates - 1);
    };
    press(coney::combat::command::kL1Held, 3);
    REQUIRE(chief.fighter().l1Locked());
    press(coney::combat::command::kCircleTapped, 30);
    REQUIRE(chief.fighter().held() != nullptr);
    chief.record().stickY = 0.6F;
    press(coney::combat::command::kCirclePressed, 1);
    chief.record().stickY = 0.0F;
    // The throw's move has begun: still locked by L1 on the rogue, off the lock-on walk.
    const bool thrown = chief.fighter().l1Locked() && chief.fighter().lockTarget() == nullptr;
    REQUIRE(thrown);
    REQUIRE(chief.fighter().target() == &rogue.human());
    const coney::ai::Gang* warriors = level.scene.brains.gangs().find(gang);
    REQUIRE(warriors != nullptr);
    level.call("IssueWarriorCommand", {Value(0.0), Value(true)});
    level.call("IssueWarriorCommand", {Value(1.0), Value(0.0)});
    CHECK(warriors->chosenTarget() == &rogue);
    CHECK(std::ranges::find(crew.enemies(), &rogue) != crew.enemies().end());
}

TEST_CASE("GangIsWanted asks the wanted timer by default and the second timer for a nil or false", "[ai][story]") {
    Level level;
    level.state.player.crimes.setSecondWanted(2, 0);
    CHECK(level.call("GangIsWanted", {Value(2.0)}).isNil());
    CHECK_FALSE(level.call("GangIsWanted", {Value(2.0), Value()}).isNil());
    CHECK_FALSE(level.call("GangIsWanted", {Value(2.0), Value(0.0)}).isNil());
    CHECK(level.call("GangIsWanted", {Value(-1.0), Value()}).isNil());
}

TEST_CASE("The story's configuration reaches the game state", "[ai][story]") {
    Level level;
    level.call("CfgVerticalSightModifier", {Value(2.5)});
    CHECK(level.state.story.spawnMax == 16);
    CHECK(level.state.story.copSpawnMax == 16);
    level.call("SetSpawnMax", {Value(6.0)});
    level.call("SetCopSpawnMax", {Value(4.0)});
    level.call("CfgSetOutdoorMode", {Value(1.0)});
    level.call("CfgCivilianAggression", {Value(30.0), Value(40.0)});
    CHECK(level.state.story.verticalSight == 2.5F);
    CHECK(level.state.story.spawnMax == 6);
    CHECK(level.state.story.copSpawnMax == 4);
    // The level reset puts both caps back to 16.
    level.state.story.resetForLevel();
    CHECK(level.state.story.spawnMax == 16);
    CHECK(level.state.story.copSpawnMax == 16);
    CHECK(level.state.story.outdoor);
    CHECK(level.state.story.civilianAggression[0] == 30);
    CHECK(level.state.story.civilianAggression[1] == 40);
}

TEST_CASE("A group move gives the leader the flag and the others the leader", "[ai][story]") {
    Level level;
    Brain& lead = level.add({44.0F, 40.0F, 0.0F});
    Brain& follower = level.add({46.0F, 40.0F, 0.0F});
    const int gang = level.scripted->gangCreate(19, "Riffs");
    level.scripted->gangAddMember(gang, 2.0);
    level.scripted->gangAddMember(gang, 3.0);
    level.flags.add(100.0, "spot", {60.0F, 40.0F, 0.0F}, 0.0F);
    level.call("GangSetLeader", {Value(static_cast<double>(gang)), Value(2.0)});
    level.call("TacticMoveToFlag",
               {Value(static_cast<double>(gang)), Value(100.0), Value(3.0), Value(), Value("Note")});
    level.scene.brains.gangs().update(0);
    REQUIRE(lead.findGoal(GoalType::MoveToFlag) != nullptr);
    REQUIRE(follower.topGoal() != nullptr);
    CHECK(follower.topGoal()->type() == GoalType::TrackHuman);
    // Once the leader's walk is over the callback hears 8.
    lead.clearGoals();
    level.scene.brains.gangs().update(33);
    REQUIRE(level.notes.size() == 1);
    CHECK(level.notes[0] == std::vector<double>{static_cast<double>(gang), 8.0});
}

TEST_CASE("A group move leaves a cuffed member out", "[ai][story]") {
    // Expected: ai-gangs.md#warrior-follow, confirmed (code): MoveToFlagTactic_GiveGoals (0x003174e8) skips a member
    // Human_IsCuffed (0x00223b70) holds, as TravelPath (0x0031cce0), WalkinTall (0x0031ed40) and Wander (0x0031f410)
    // do.
    Level level;
    Brain& lead = level.add({44.0F, 40.0F, 0.0F});
    Brain& follower = level.add({46.0F, 40.0F, 0.0F});
    Brain& cuffed = level.add({44.0F, 42.0F, 0.0F});
    const int gang = level.scripted->gangCreate(19, "Riffs");
    level.scripted->gangAddMember(gang, 2.0);
    level.scripted->gangAddMember(gang, 3.0);
    level.scripted->gangAddMember(gang, 4.0);
    cuffed.human().script().arrested = true;
    level.flags.add(100.0, "spot", {60.0F, 40.0F, 0.0F}, 0.0F);
    level.call("GangSetLeader", {Value(static_cast<double>(gang)), Value(2.0)});
    level.call("TacticMoveToFlag",
               {Value(static_cast<double>(gang)), Value(100.0), Value(3.0), Value(), Value("Note")});
    level.scene.brains.gangs().update(0);
    REQUIRE(lead.findGoal(GoalType::MoveToFlag) != nullptr);
    CHECK(follower.findGoal(GoalType::TrackHuman) != nullptr);
    CHECK(cuffed.findGoal(GoalType::TrackHuman) == nullptr);
}

TEST_CASE("A defending gang reports the human it defends gone", "[ai][story]") {
    Level level;
    Brain& guard = level.add({44.0F, 40.0F, 0.0F});
    Brain& defended = level.add({46.0F, 40.0F, 0.0F});
    const int gang = level.scripted->gangCreate(19, "Orphans");
    level.scripted->gangAddMember(gang, 2.0);
    level.call("TacticDefend", {Value(static_cast<double>(gang)), Value(3.0), Value(2.0), Value("Note")});
    level.scene.brains.gangs().update(0);
    REQUIRE(guard.topGoal() != nullptr);
    CHECK(guard.topGoal()->type() == GoalType::TrackHuman);
    defended.human().fighter().health().set(0);
    level.scene.brains.gangs().update(2000);
    REQUIRE_FALSE(level.notes.empty());
    CHECK(level.notes.back() == std::vector<double>{static_cast<double>(gang), 11.0});
}

TEST_CASE("HuTag hands the human, the tag and the flag to the tag handler", "[ai][story]") {
    Level level;
    std::vector<double> got;
    level.scripted->storyHost().setTagHandler(
        [&got](double human, double tag, double flag) { got = {human, tag, flag}; });
    level.call("HuTag", {Value(1.0), Value(40.0), Value(100.0)});
    CHECK(got == std::vector<double>{1.0, 40.0, 100.0});
}

TEST_CASE("The fourth mission's brain calls reach the brains: pedestrian type, wound, riot and thrower goals",
          "[ai][story]") {
    Level level;
    Brain& rioter = level.add({44.0F, 40.0F, 0.0F});
    Brain& barman = level.add({30.0F, 40.0F, 0.0F});
    level.call("BrSetPedType", {Value(2.0), Value(3.0)});
    CHECK(rioter.senses().pedType == 3);
    const int maximum = barman.human().fighter().health().maximum();
    level.call("HuSetWounded", {Value(3.0), Value(1.0)});
    CHECK(barman.human().script().wounded);
    CHECK(barman.human().fighter().health().value() == maximum / 4);
    level.call("GoalRiot", {Value(2.0), Value(10.0), Value(100.0), Value(2.0), Value(25.0), Value(65.0)});
    const auto* riot = dynamic_cast<const coney::ai::RiotGoal*>(rioter.findGoal(GoalType::Riot));
    REQUIRE(riot != nullptr);
    CHECK(riot->order().radius == 10.0F);
    CHECK(riot->order().acts == 2);
    CHECK(riot->order().playerFightChance == 65);
    // The shout left out takes its default.
    CHECK(riot->order().shout);
    level.call("GoalStationaryThrower", {Value(3.0), Value(5.0), array({12, 13, 14, 15, 16, 0, 0, 0})});
    const auto* thrower =
        dynamic_cast<const coney::ai::StationaryThrowerGoal*>(barman.findGoal(GoalType::StationaryThrower));
    REQUIRE(thrower != nullptr);
    CHECK(thrower->objects()[4] == 16);
}

TEST_CASE("The fifth and sixth missions' human switches reach the humans", "[ai][story]") {
    Level level;
    Brain& extra = level.add({44.0F, 40.0F, 0.0F});
    level.call("HuBlockJump", {Value(1.0), Value(true)});
    CHECK(level.scene.player().human().hasFlag(flag::kBlockJump));
    level.call("HuSetNoReact", {Value(2.0), Value(1.0)});
    CHECK(extra.human().fighter().hitReactionsOff());
    level.call("HuSetNoReact", {Value(2.0), Value(0.0)});
    CHECK_FALSE(extra.human().fighter().hitReactionsOff());
    level.call("HuSetAutoCombat", {Value(2.0), Value(1.0)});
    CHECK(extra.human().hasFlag(flag::kAutoCombat));
    level.call("HuClearLook", {Value(2.0)});

    // Interrogation: the lines and callback kept, the icon with it; nil lines are empty; a bad handle answers nil.
    CHECK(level
              .call("HuSetInterrogation",
                    {Value(2.0), Value("vags/a"), Value(), Value("vags/c"), Value("vags/d"), Value("P2.GivesUp")})
              .number() == 1.0);
    const coney::human::ScriptState& script = extra.human().script();
    CHECK(script.interrogationLines[0] == "vags/a");
    CHECK(script.interrogationLines[1].empty());
    CHECK(script.interrogationCallback == "P2.GivesUp");
    CHECK(script.interrogationIcon);
    CHECK(level.call("HuSetInterrogation", {Value(99.0), Value("vags/a")}).isNil());
}

TEST_CASE("A gang becomes the enemy of every gang of a kind, and can be always seen", "[ai][story]") {
    Level level;
    const int riffs = level.scripted->gangCreate(19, "Riffs");
    const int police = level.scripted->gangCreate(1, "Police");
    const int morePolice = level.scripted->gangCreate(1, "Police2");
    level.call("GangMakeEnemiesOfType", {Value(static_cast<double>(riffs)), Value(1.0)});
    const coney::ai::Gangs& gangs = level.scene.brains.gangs();
    CHECK(coney::ai::Gangs::enemies(gangs.find(riffs), gangs.find(police)));
    CHECK(coney::ai::Gangs::enemies(gangs.find(morePolice), gangs.find(riffs)));
    CHECK_FALSE(coney::ai::Gangs::enemies(gangs.find(police), gangs.find(morePolice)));
    level.call("GangSetAlwaysSeen", {Value(static_cast<double>(riffs)), Value(1.0)});
    CHECK(gangs.find(riffs)->alwaysSeen());
}

TEST_CASE("The fifth and sixth missions' goals: a turn, a guard, a lead chase, a devil run and a ledge thrower",
          "[ai][story]") {
    // Expected: ai-scripting.md#scripted, confirmed (code)
    Level level;
    Brain& turner = level.add({44.0F, 40.0F, 0.0F});
    level.call("ActTurnToDir", {Value(2.0), Value(90.0), Value(1.0), Value(0.0)});
    CHECK(turner.actionCount() == 1);

    // A guard away from its flag walks back to it; a flag that does not resolve gives nothing.
    Brain& guard = level.add({30.0F, 30.0F, 0.0F});
    level.flags.add(100.0, "post", {34.0F, 30.0F, 0.0F}, 0.0F);
    level.call("GoalGuardFlag", {Value(3.0), Value(999.0), Value(1.0), Value(90.0), Value("Note")});
    CHECK(guard.topGoal() == nullptr);
    level.call("GoalGuardFlag", {Value(3.0), Value(100.0), Value(1.0), Value(90.0), Value("Note")});
    REQUIRE(guard.topGoal() != nullptr);
    CHECK(guard.topGoal()->type() == GoalType::GuardFlag);
    level.scene.run(90);
    CHECK(guard.human().position().x > 31.0F);

    // A runner with the player, its enemy, close behind runs on along the path.
    Brain& runner = level.add({42.0F, 44.0F, 0.0F});
    runner.addEnemy(level.scene.player());
    level.flags.add(101.0, "a", {42.0F, 60.0F, 0.0F}, 0.0F);
    level.flags.add(102.0, "b", {42.0F, 70.0F, 0.0F}, 0.0F);
    const Value path = level.call("AddPath", {Value("chase"), array({101.0, 102.0})});
    level.call("GoalLeadChase", {Value(4.0), path, Value(1.0), Value(30.0), Value(50.0), Value(70.0), Value(90.0)});
    REQUIRE(runner.topGoal() != nullptr);
    CHECK(runner.topGoal()->type() == GoalType::LeadChase);
    level.scene.run(30);
    CHECK(runner.threatResponse() == 0);
    CHECK(runner.human().position().y > 45.0F);

    // A friendly devil runner heads for the path's end, paced against the player's gang; without a gang it ends.
    Brain& devil = level.add({60.0F, 44.0F, 0.0F});
    const int warriors = level.scripted->gangCreate(1, "Warriors");
    level.scripted->gangAddMember(warriors, 1.0);
    level.call("GoalDevilRun", {Value(5.0), path, Value(static_cast<double>(warriors)), Value(4.0), Value(5.0),
                                Value(10.0), Value(12.0), Value(1.0), Value()});
    REQUIRE(devil.topGoal() != nullptr);
    CHECK(devil.topGoal()->type() == GoalType::DevilRun);
    level.scene.run(30);
    CHECK(devil.human().position().y > 45.0F);
    const auto* run = dynamic_cast<const coney::ai::DevilRunGoal*>(devil.topGoal());
    REQUIRE(run != nullptr);
    CHECK(run->chaser() == &level.scene.player());
    CHECK(run->speed() > 0.0F);

    // The ledge thrower keeps its spot and counts its throws.
    Brain& thrower = level.add({20.0F, 20.0F, 0.0F});
    level.call("GoalBigLedgeThrower", {Value(6.0), array({100.0, 0.0, 0.0}), array({-1, -1, -1, -1, -1, -1, -1, -1}),
                                       Value(2.0), Value(100.0), Value(), Value("")});
    REQUIRE(thrower.topGoal() != nullptr);
    CHECK(thrower.topGoal()->type() == GoalType::BigLedgeThrower);
    level.scene.run(60);
    CHECK(coney::anim::distance(thrower.human().position(), coney::anim::Vec3{20.0F, 20.0F, 0.0F}) < 0.6F);
}

TEST_CASE("WCEnableAllCommands switches only the players whose human is there and allows or disallows their menu",
          "[ai][story]") {
    // Expected: ai/index.md#warrior-command-switches, confirmed (runtime)
    Level level;
    // Player 1's human is the scene's player; there is no player 2.
    level.call("WCEnableAllCommands", {Value(false)});
    for (std::size_t command = 0; command < 7; ++command) {
        CHECK_FALSE(level.state.characters.warriorCommands[0][command]);
        CHECK(level.state.characters.warriorCommands[1][command]);
    }
    CHECK_FALSE(level.state.story.commandDisplay[0]);
    CHECK(level.state.story.commandDisplay[1]);
    level.call("WCEnableAllCommands", {Value(true)});
    CHECK(level.state.characters.warriorCommands[0][3]);
    CHECK(level.state.story.commandDisplay[0]);
}

TEST_CASE("WCEnableCommand allows the menu again when it enables a command, and leaves it when it disables one",
          "[ai][story]") {
    // Expected: ai/index.md#warrior-command-switches, confirmed (runtime)
    Level level;
    level.call("HUDShowWarCommand", {Value(false), Value(0.0)});
    REQUIRE_FALSE(level.state.story.commandDisplay[0]);
    level.call("WCEnableCommand", {Value(1.0), Value(2.0), Value(false)});
    CHECK_FALSE(level.state.story.commandDisplay[0]);
    level.call("WCEnableCommand", {Value(1.0), Value(2.0), Value(true)});
    CHECK(level.state.story.commandDisplay[0]);
}

TEST_CASE("An unforced Warrior command the crew has no tactic for starts again", "[ai][story]") {
    // Expected: ai-gangs.md#warrior-commands, confirmed (code)
    Level level;
    level.add({44.0F, 40.0F, 0.0F});
    const int gang = level.scripted->gangCreate(0, "Warriors");
    level.scripted->gangAddMember(gang, 1.0);
    level.scripted->gangAddMember(gang, 2.0);
    level.call("WCSetCallback", {Value("Note")});
    level.call("IssueWarriorCommand", {Value(0.0), Value(true)});
    REQUIRE(level.notes.size() == 1);
    // A script clears the crew's tactic: follow given again from the menu is no repeat and starts the tactic again.
    level.scene.brains.gangs().setTactic(gang, nullptr);
    level.call("IssueWarriorCommand", {Value(0.0), Value(false)});
    CHECK(level.notes.size() == 2);
    const coney::ai::Gang* warriors = level.scene.brains.gangs().find(gang);
    REQUIRE(warriors != nullptr);
    CHECK(warriors->tactic() != nullptr);
}

TEST_CASE("A Warrior command repeats only the command in force, not the last one asked for", "[ai][story]") {
    // Expected: ai-gangs.md#warrior-commands, confirmed (code)
    Level level;
    level.add({44.0F, 40.0F, 0.0F});
    const int gang = level.scripted->gangCreate(0, "Warriors");
    level.scripted->gangAddMember(gang, 1.0);
    level.scripted->gangAddMember(gang, 2.0);
    level.call("IssueWarriorCommand", {Value(0.0), Value(true)});
    REQUIRE(level.scripted->storyHost().warriorCommand() == 0);
    // Hold was the last asked for (the menu writes it before the dispatcher), but follow is in force: hold starts.
    level.state.characters.lastWarriorCommand[0] = 3;
    level.call("IssueWarriorCommand", {Value(3.0), Value(false)});
    CHECK(level.scripted->storyHost().warriorCommand() == 3);
}

TEST_CASE("An attack given again starts again once the crew's attack began on a valid enemy", "[ai][story]") {
    // Expected: ai-gangs.md#warrior-commands, confirmed (code): WarriorAttackTactic_Start (0x003208e8) sets the
    // tactic's +0x18 when the gang's target is a valid enemy of the chief, and the dispatcher repeats only while it
    // is clear.
    Level level;
    level.add({44.0F, 40.0F, 0.0F});
    const int gang = level.scripted->gangCreate(0, "Warriors");
    level.scripted->gangAddMember(gang, 1.0);
    level.scripted->gangAddMember(gang, 2.0);
    level.call("WCSetCallback", {Value("Note")});
    level.call("IssueWarriorCommand", {Value(0.0), Value(true)});
    REQUIRE(level.notes.size() == 1);
    // The crew attacks with no target: attack again is a repeat and starts nothing.
    coney::ai::Gangs& gangs = level.scene.brains.gangs();
    const auto attack = [&level, &gangs, gang] {
        gangs.setTactic(gang, std::make_unique<coney::ai::WarriorAttackTactic>(
                                  level.scene.player().handle(), *level.scripted, level.scene.brains.formations()));
        level.state.characters.currentWarriorCommand[0] = 1;
    };
    attack();
    level.scene.run(1);
    level.call("IssueWarriorCommand", {Value(1.0), Value(false)});
    CHECK(level.notes.size() == 1);
    // The crew's attack began on a valid enemy: attack again starts it again.
    Brain& enemy = level.scene.add({50.0F, 40.0F, 0.0F}, 0.0F);
    attack();
    REQUIRE(gangs.find(gang) != nullptr);
    gangs.find(gang)->setSharedTarget(&enemy);
    level.scene.run(1);
    level.call("IssueWarriorCommand", {Value(1.0), Value(false)});
    CHECK(level.notes.size() == 2);
}

TEST_CASE("An attack given again starts again once the chief locks onto an enemy while the crew attacks",
          "[ai][story]") {
    // Expected: ai-gangs.md#warrior-commands, confirmed (code): WarriorAttackTactic_Process (0x003209d0) sets the
    // tactic's +0x18 on an update when the chief is locked on (Human_IsLocked) and his target is not friendly
    // (Human_IsFriendly) and no player, and the dispatcher repeats only while it is clear.
    Level level;
    level.add({44.0F, 40.0F, 0.0F});
    Brain& rogue = level.add({40.0F, 41.0F, 0.0F});
    const int gang = level.scripted->gangCreate(0, "Warriors");
    const int rogues = level.scripted->gangCreate(2, "Rogues");
    level.scripted->gangAddMember(gang, 1.0);
    level.scripted->gangAddMember(gang, 2.0);
    level.scripted->gangAddMember(rogues, 3.0);
    rogue.setThreatResponse(0);
    level.call("WCSetCallback", {Value("Note")});
    level.call("IssueWarriorCommand", {Value(0.0), Value(true)});
    REQUIRE(level.notes.size() == 1);
    // The crew attacks with no target and the chief is not locked on: attack again is a repeat.
    coney::ai::Gangs& gangs = level.scene.brains.gangs();
    gangs.setTactic(gang, std::make_unique<coney::ai::WarriorAttackTactic>(
                              level.scene.player().handle(), *level.scripted, level.scene.brains.formations()));
    level.state.characters.currentWarriorCommand[0] = 1;
    level.scene.run(1);
    level.call("IssueWarriorCommand", {Value(1.0), Value(false)});
    CHECK(level.notes.size() == 1);
    // L1 held: the chief locks onto the rogue 1 m ahead; the attack's next update marks it, and attack again starts it
    // again.
    level.scene.player().human().record().command = coney::combat::command::kL1Held;
    level.scene.run(3);
    REQUIRE(level.scene.player().human().fighter().l1Locked());
    REQUIRE(level.scene.player().human().fighter().target() == &rogue.human());
    level.call("IssueWarriorCommand", {Value(1.0), Value(false)});
    CHECK(level.notes.size() == 2);
}

TEST_CASE("The menu's order of a disabled command becomes the player's last and starts nothing", "[ai][story]") {
    // Expected: hud.md#warrior-command-menu, confirmed (code)
    Level level;
    level.add({44.0F, 40.0F, 0.0F});
    const int gang = level.scripted->gangCreate(0, "Warriors");
    level.scripted->gangAddMember(gang, 1.0);
    level.scripted->gangAddMember(gang, 2.0);
    level.call("IssueWarriorCommand", {Value(0.0), Value(true)});
    level.call("WCEnableCommand", {Value(1.0), Value(3.0), Value(false)});
    coney::script::giveWarriorCommand(*level.scripts, level.context, 1.0, 3);
    CHECK(level.state.characters.lastWarriorCommand[0] == 3);
    CHECK(level.scripted->storyHost().warriorCommand() == 0);
}
