// SPDX-License-Identifier: GPL-3.0-or-later
// The character, AI and gang bindings of the first mission from Lua to the level's humans (scripting/human_bindings.h,
// ai/scripted_humans.h): each binding called by name in a script state whose AI host is the scripted brains over a
// synthetic scene, then the humans, brains, gangs and the game state's rules checked. Handles: 1 the player, 2 and up
// the AI humans the tests add.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "ai/brain.h"
#include "ai/defeat.h"
#include "ai/formations.h"
#include "ai/gangs.h"
#include "ai/goal.h"
#include "ai/scripted_brains.h"
#include "ai/scripted_humans.h"
#include "ai/scripted_story.h"
#include "animation/anim_clip.h"
#include "combat/combat_tuning.h"
#include "combat/meters.h"
#include "core/engine_limits.h"
#include "core/error.h"
#include "gui/global_strings.h"
#include "human/human.h"
#include "human/human_flags.h"
#include "human/move_styles.h"
#include "scripting/anim_callbacks.h"
#include "scripting/binding_args.h"
#include "scripting/lua_value.h"
#include "scripting/lua_vm.h"
#include "scripting/message_handlers.h"
#include "scripting/script_bindings.h"
#include "scripting/script_system.h"
#include "support/ai_fixtures.h"
#include "warriors/created_humans.h"
#include "warriors/game_state.h"
#include "warriors/player_stats.h"
#include "world_objects/flags.h"

using coney::ai::Brain;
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

// A synthetic scene whose brains a script state's bindings drive through the scripted brains.
struct Level {
    coney::test::AiScene scene;
    coney::world_objects::WorldFlags flags;
    std::unique_ptr<coney::ai::ScriptedBrains> scripted;
    coney::GameState state;
    coney::gui::GlobalStrings strings;
    QuietHost host;
    coney::script::BindingContext context;
    std::unique_ptr<ScriptSystem> scripts;
    std::vector<std::vector<double>> rageCalls; // the rage handler's arguments

    Level() {
        flags.createPool(4);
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
                vm.registerFunction("RageFull", [this](std::span<const Value> args) {
                    rageCalls.emplace_back();
                    for (const Value& arg : args) {
                        rageCalls.back().push_back(arg.number().value_or(-1.0));
                    }
                    return coney::script::binding::none();
                });
            },
            ScriptSystem::Log{});
        scripts->create();
        scripted->setScripts(scripts.get());
    }

    // An AI human at `feet` facing `headingDegrees`, bound to the next handle.
    Brain& add(coney::anim::Vec3 feet, float headingDegrees = 0.0F) {
        Brain& brain = scene.add(feet, headingDegrees);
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

// Restores the combat tuning a test changes (the demi-god floor, the rage hold).
class TuningScope {
  public:
    TuningScope() = default;
    TuningScope(const TuningScope&) = delete;
    TuningScope& operator=(const TuningScope&) = delete;
    TuningScope(TuningScope&&) = delete;
    TuningScope& operator=(TuningScope&&) = delete;
    ~TuningScope() { coney::combat::combatTuning() = coney::combat::CombatTuning{}; }
};

} // namespace

TEST_CASE("the flag setters set and clear their bits; HuSetPreventRage writes its bit inverted", "[ai][scripted]") {
    const TuningScope scope;
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    const coney::human::Human& human = thug.human();
    level.call("HuSetUnstunnable", {Value(2.0), Value(1.0)});
    level.call("HuSetNoTarget", {Value(2.0), Value(1.0)});
    level.call("HuSetTireless", {Value(2.0), Value(1.0)});
    CHECK(human.hasFlag(flag::kUnstunnable));
    CHECK(human.hasFlag(flag::kNoTarget));
    CHECK(human.hasFlag(flag::kTireless));
    level.call("HuSetNoTarget", {Value(2.0), Value()});
    CHECK_FALSE(human.hasFlag(flag::kNoTarget));
    level.call("HuSetPreventRage", {Value(1.0), Value(1.0)});
    CHECK_FALSE(level.scene.player().human().hasFlag(flag::kRageAllowed));
    level.call("HuSetPreventRage", {Value(1.0), Value()});
    CHECK(level.scene.player().human().hasFlag(flag::kRageAllowed));
    // God mode takes only exactly 1; demi-god mode keeps its fraction in the one global.
    level.call("HuSetGodMode", {Value(2.0), Value(2.0)});
    CHECK_FALSE(human.hasFlag(flag::kGod));
    level.call("HuSetGodMode", {Value(2.0), Value(1.0)});
    CHECK(human.hasFlag(flag::kGod));
    level.call("HuSetDemiGodMode", {Value(2.0), Value(1.0), Value(0.4)});
    CHECK(human.hasFlag(flag::kDemiGod));
    CHECK(coney::combat::combatTuning().healthFloor == 0.4F);
}

TEST_CASE("the getters answer for a human and their defaults for a handle that names none", "[ai][scripted]") {
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    CHECK(level.call("HuIsAlive", {Value(2.0)}).number() == 1.0);
    CHECK(level.call("HuIsAPlayer", {Value(1.0)}).number() == 1.0);
    CHECK(level.call("HuIsAPlayer", {Value(2.0)}).isNil());
    CHECK(level.call("HuGetHealthPercent", {Value(2.0)}).number() == 100.0);
    CHECK(level.call("HuGetGangType", {Value(2.0)}).number() == 65535.0);
    const int gang = level.scene.brains.gangs().create(19, "Thugs");
    level.scene.brains.gangs().addMember(gang, thug);
    CHECK(level.call("HuGetGangType", {Value(2.0)}).number() == 19.0);
    level.call("HuSetArrested", {Value(2.0), Value(1.0)});
    CHECK(level.call("HuIsArrested", {Value(2.0)}).number() == 1.0);
    // Expected: characters-script.md#hu-is-alive, confirmed (code): cuffed (0x20000) is not among the
    // down states, so an arrested human is alive.
    CHECK(level.call("HuIsAlive", {Value(2.0)}).number() == 1.0);
    // Expected: ../references/bindings/character.md#husethealthpercent, confirmed (runtime): a quarter comes out
    // one point under, as the PS2's products round toward zero, and the getter reads back what was set.
    level.call("HuSetHealthPercent", {Value(2.0), Value(25.0)});
    const coney::combat::Health& health = thug.human().fighter().health();
    CHECK(health.value() == health.maximum() / 4 - 1);
    CHECK(level.call("HuGetHealthPercent", {Value(2.0)}).number() == thug.human().healthPercent());
    // No such human.
    CHECK(level.call("HuIsAlive", {Value(99.0)}).isNil());
    CHECK(level.call("HuGetHealthPercent", {Value(99.0)}).number() == 0.0);
    CHECK(level.call("HuGetGangType", {Value(99.0)}).number() == 65535.0);
    CHECK(level.call("HuGetHeldObject", {Value(99.0)}).number() == 0.0);
}

TEST_CASE("HuSetNormalMode on an AI human ends the players' rage and leaves his own", "[ai][scripted]") {
    // Expected: scenes.md#join-reset, confirmed (code): Human_ResetForMode's Humans_EndAllRage ends the rage of each
    // player, and no other step ends the human's own.
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    thug.human().setRageMode(true);
    level.scene.player().human().setRageMode(true);
    level.call("HuSetNormalMode", {Value(2.0), Value(0.0)});
    CHECK_FALSE(level.scene.player().human().fighter().combat().rage().raging());
    CHECK(thug.human().fighter().combat().rage().raging());
}

TEST_CASE("HuSetNormalMode in full puts a human in the air on the ground; without full he stays in the air",
          "[ai][scripted]") {
    // Expected: scenes.md#join-reset, confirmed (code): step 4, run only with `full`, clears the airborne bits
    // 0x3c00000000, marking the human grounded first (Object_SetGrounded with no landing message) when any of
    // 0x1c00000000 is set.
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    REQUIRE(thug.human().launchJump({0.0F, 0.0F, 5.5F}));
    REQUIRE(thug.human().airborne());
    level.call("HuSetNormalMode", {Value(2.0), Value(0.0)});
    CHECK(thug.human().airborne());
    level.call("HuSetNormalMode", {Value(2.0), Value(1.0)});
    CHECK_FALSE(thug.human().airborne());
}

TEST_CASE("HuSetNormalMode in full lets go of the object a human was picking up; without full the pick-up goes on",
          "[ai][scripted]") {
    // Expected: scenes.md#join-reset, confirmed (code): step 4, run only with `full`, lets go of the object of a
    // human with hold flag 0x4000 (Human_SetObjectTarget with none), so HuPlaceItemInHand no longer refuses him
    // (objects.md#held).
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    REQUIRE(thug.human().startPickUp(7.0, {44.0F, 40.8F, 0.0F}, 428));
    level.call("HuSetNormalMode", {Value(2.0), Value(0.0)});
    CHECK(thug.human().pickingUp());
    level.call("HuSetNormalMode", {Value(2.0), Value(1.0)});
    CHECK_FALSE(thug.human().pickingUp());
    CHECK(level.call("HuPlaceItemInHand", {Value(2.0), Value("dyn_bat")}).number() != 0.0);
}

TEST_CASE("HuSetArrested on a Warrior counts a harmony event 0 for the player of his gang, and on no one else",
          "[ai][scripted]") {
    // Expected: crimes.md#arrest, confirmed (code): step 7, for a type-3 brain the player whose gang (+0x20c) is his
    // gets Stats_AddHarmony(player, 0, 1); any other brain type, or a Warrior of another gang, counts nothing.
    constexpr std::size_t kHarmony = static_cast<std::size_t>(coney::StatCategory::Harmony);
    Level level;
    level.scripted->humanHost().setStats(&level.state.player.stats);
    level.scripted->humanHost().setPlayerHuman(
        [](int slot) { return slot == 0 ? std::optional<double>(1.0) : std::nullopt; });
    coney::ai::Gangs& gangs = level.scene.brains.gangs();
    const int warriors = gangs.create(0, "Warriors");
    const int thugs = gangs.create(19, "Thugs");
    gangs.addMember(warriors, level.scene.player());
    Brain& ally = level.add({44.0F, 40.0F, 0.0F});
    ally.setType(coney::ai::BrainType::Warrior);
    gangs.addMember(warriors, ally);
    Brain& thug = level.add({46.0F, 40.0F, 0.0F});
    gangs.addMember(warriors, thug);
    Brain& stranger = level.add({48.0F, 40.0F, 0.0F});
    stranger.setType(coney::ai::BrainType::Warrior);
    gangs.addMember(thugs, stranger);
    level.call("HuSetArrested", {Value(3.0), Value(1.0)});
    level.call("HuSetArrested", {Value(4.0), Value(1.0)});
    CHECK(level.state.player.stats.count(0, kHarmony, 0) == 0);
    level.call("HuSetArrested", {Value(2.0), Value(1.0)});
    CHECK(level.state.player.stats.count(0, kHarmony, 0) == 1);
    // Already cuffed: nothing.
    level.call("HuSetArrested", {Value(2.0), Value(1.0)});
    CHECK(level.state.player.stats.count(0, kHarmony, 0) == 1);
}

TEST_CASE("HuSetArrested on a Warrior of player 2's gang counts the harmony event for player 2, not player 1",
          "[ai][scripted]") {
    // Expected: crimes.md#arrest, confirmed (code): step 7 walks the players' list (0x0022ec18) and credits the first
    // player whose brain's gang (+0x20c) is the cuffed Warrior's, in that player's statistics.
    constexpr std::size_t kHarmony = static_cast<std::size_t>(coney::StatCategory::Harmony);
    Level level;
    level.scripted->humanHost().setStats(&level.state.player.stats);
    coney::ai::Gangs& gangs = level.scene.brains.gangs();
    const int warriors = gangs.create(0, "Warriors");
    const int rogues = gangs.create(1, "Rogues");
    gangs.addMember(warriors, level.scene.player());
    Brain& second = level.add({42.0F, 40.0F, 0.0F});
    second.setType(coney::ai::BrainType::Player);
    gangs.addMember(rogues, second);
    const double secondHandle = second.handle();
    level.scripted->humanHost().setPlayerHuman([secondHandle](int slot) {
        if (slot == 0) {
            return std::optional<double>(1.0);
        }
        return slot == 1 ? std::optional<double>(secondHandle) : std::nullopt;
    });
    Brain& ally = level.add({44.0F, 40.0F, 0.0F});
    ally.setType(coney::ai::BrainType::Warrior);
    gangs.addMember(rogues, ally);
    level.call("HuSetArrested", {Value(ally.handle()), Value(1.0)});
    CHECK(level.state.player.stats.count(0, kHarmony, 0) == 0);
    CHECK(level.state.player.stats.count(1, kHarmony, 0) == 1);
}

// A goal of a chosen type that does nothing: a marker on a brain's goal stack.
class MarkerGoal final : public coney::ai::Goal {
  public:
    explicit MarkerGoal(coney::ai::GoalType type) : Goal(type) {}
    coney::ai::GoalStatus process(Brain& /*brain*/) override { return coney::ai::GoalStatus::Again; }
};

TEST_CASE("HuSetArrested pops the goals down to and with the topmost FindEnemy goal, and none without one",
          "[ai][scripted]") {
    // Expected: ai-code.md#brain-record, confirmed (code): Brain_OnArrested (0x0028c5d8) finds the topmost goal 0x41
    // (Brain_FindGoal 0x0028d960) and pops until that goal is gone; with no such goal it pops nothing.
    using coney::ai::GoalType;
    Level level;
    Brain& hunter = level.add({44.0F, 40.0F, 0.0F});
    const std::size_t base = hunter.goalCount();
    REQUIRE(hunter.pushGoal(std::make_unique<MarkerGoal>(GoalType::Idle)));
    REQUIRE(hunter.pushGoal(std::make_unique<MarkerGoal>(GoalType::FindEnemy)));
    REQUIRE(hunter.pushGoal(std::make_unique<MarkerGoal>(GoalType::FindEnemy)));
    REQUIRE(hunter.pushGoal(std::make_unique<MarkerGoal>(GoalType::Fight)));
    level.call("HuSetArrested", {Value(hunter.handle()), Value(1.0)});
    CHECK(hunter.goalCount() == base + 2);
    REQUIRE(hunter.topGoal() != nullptr);
    CHECK(hunter.topGoal()->type() == GoalType::FindEnemy);

    Brain& idler = level.add({46.0F, 40.0F, 0.0F});
    REQUIRE(idler.pushGoal(std::make_unique<MarkerGoal>(GoalType::Idle)));
    REQUIRE(idler.pushGoal(std::make_unique<MarkerGoal>(GoalType::Fight)));
    const std::size_t before = idler.goalCount();
    level.call("HuSetArrested", {Value(idler.handle()), Value(1.0)});
    CHECK(idler.goalCount() == before);
}

TEST_CASE("a call on a human the level has not made yet waits for it", "[ai][scripted]") {
    // Expected: ../references/bindings/character.md#husetmoney, confirmed (code): the money is clamped to 999
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    level.scripted->hold();
    level.call("HuSetUngrabbable", {Value(2.0), Value(1.0)});
    level.call("HuSetMoney", {Value(2.0), Value(1500.0)});
    const double item = level.call("HuPlaceItemInHand", {Value(2.0), Value("dyn_bat")}).number().value_or(0.0);
    CHECK(item != 0.0);
    CHECK_FALSE(thug.human().hasFlag(flag::kUngrabbable));
    CHECK(level.scripted->held() == 3);
    level.scripted->release({});
    CHECK(thug.human().hasFlag(flag::kUngrabbable));
    CHECK(thug.human().script().money == 999);
    CHECK(level.call("HuGetHeldObject", {Value(2.0)}).number() == item);
    // A full hand takes nothing more until the weapon is dropped.
    CHECK(level.call("HuPlaceItemInHand", {Value(2.0), Value("dyn_pipe_a")}).number() == 0.0);
    level.call("HuDropWeapon", {Value(2.0)});
    CHECK(level.call("HuGetHeldObject", {Value(2.0)}).number() == 0.0);
}

namespace {

// Puts a two-handed object (handle `object`, anim set 4) in `brain`'s hand as a take does: the hand, the anim set and
// the take's carry style.
void carryTwoHanded(Brain& brain, double object) {
    coney::human::Human& human = brain.human();
    human.script().heldObject = object;
    human.script().heldObjectName = "dyn_cashreg";
    human.takeHeldStyle(coney::human::kStyleCarry);
    human.fighter().setAnimSet(coney::human::kStyleCarry);
    human.fighter().setHoldingObject(true);
}

} // namespace

TEST_CASE("HuDropWeapon leaves an AI's held style to the play mode's drop, which takes it off once",
          "[ai][scripted][move_styles]") {
    // Expected: objects.md#two-handed, confirmed (code): Human_DropWeapon (0x002994b8) drops through Human_DropHeld
    // (0x00257f38), which removes the held set's style once; the play mode's drop is Coney's Human_DropHeld
    Level level;
    Brain& dropper = level.add({44.0F, 40.0F, 0.0F});
    carryTwoHanded(dropper, 50.0);
    int styleAtDrop = -1;
    level.scripted->humanHost().setHeldDrop([&](Brain& brain, double /*held*/) {
        styleAtDrop = brain.human().animator().moveStyle();
        brain.human().releaseHeldStyle(brain.human().fighter().animSet(), false);
    });
    level.call("HuDropWeapon", {Value(dropper.handle())});
    // Still on at the drop, so nothing took it off before; off after the drop's one removal.
    CHECK(styleAtDrop == coney::human::kStyleCarry);
    CHECK(dropper.human().animator().moveStyle() == coney::human::kStyleNone);
    CHECK(dropper.human().fighter().animSet() == 0);
}

TEST_CASE("an AI human who lets go of a two-handed object by script goes back to the plain move style",
          "[ai][scripted][move_styles]") {
    // Expected: objects.md#two-handed, confirmed (code): HuDropWeapon (0x002994b8) drops through Human_DropHeld
    // (0x00257f38), which removes the held set's style; the throw goal's throw ends in Human_ReleaseThrow
    // (0x002586d8), which pops it.
    Level level;
    Brain& dropper = level.add({44.0F, 40.0F, 0.0F});
    Brain& destroyed = level.add({44.0F, 44.0F, 0.0F});
    Brain& thrower = level.add({42.0F, 40.0F, 0.0F});
    carryTwoHanded(dropper, 50.0);
    carryTwoHanded(destroyed, 51.0);
    carryTwoHanded(thrower, 52.0);
    REQUIRE(dropper.human().animator().moveStyle() == coney::human::kStyleCarry);
    level.call("HuDropWeapon", {Value(2.0)});
    CHECK(dropper.human().animator().moveStyle() == coney::human::kStyleNone);
    CHECK(dropper.human().fighter().animSet() == 0);
    // ObjDestroy on a held object: its holder lets go as at HuDropWeapon.
    level.call("ObjDestroy", {Value(51.0)});
    CHECK(destroyed.human().script().heldObject == 0.0);
    CHECK(destroyed.human().animator().moveStyle() == coney::human::kStyleNone);
    CHECK(destroyed.human().fighter().animSet() == 0);
    // The throw goal at the player: once the object has left his hands, his style is popped.
    level.call("GoalThrowObject", {Value(4.0), Value(1.0), Value(16.0), Value(2.0), Value("")});
    for (int k = 0; k < 120 && thrower.human().script().heldObject != 0.0; ++k) {
        level.scene.run(1);
    }
    REQUIRE(thrower.human().script().heldObject == 0.0);
    CHECK(thrower.human().animator().moveStyle() == coney::human::kStyleNone);
    CHECK(thrower.human().fighter().animSet() == 0);
}

TEST_CASE("an AI whose bat a script drops fights unarmed again: no held set, no bat style, an empty hand",
          "[ai][scripted][move_styles]") {
    // Expected: objects.md#drop-weapon and #two-handed, confirmed (code): HuDropWeapon (0x002994b8) drops through
    // Human_DropHeld (0x00257f38), which removes the held object's set (a bat's is 3, CLUB_WEAPON_SET) from the style
    // stack and empties the hand; the attack pick, the counter and the grabs read the human as armed only while his
    // anim set is 1-3 (combat-throws.md#armed-moves), so with set 0 he fights as unarmed. Not message 7: that is a
    // breaking weapon's word to its holder (MeleeWeapon_Break 0x003fd600, #1745).
    Level level;
    Brain& fury = level.add({44.0F, 40.0F, 0.0F});
    coney::human::Human& human = fury.human();
    constexpr int kClubSet = 3;
    human.script().heldObject = 50.0;
    human.script().heldObjectName = "dyn_bat_tuff";
    human.takeHeldStyle(kClubSet);
    human.fighter().setAnimSet(kClubSet);
    human.fighter().setHoldingObject(true);
    REQUIRE(human.animator().moveStyle() == kClubSet);
    level.call("HuDropWeapon", {Value(fury.handle())});
    CHECK(human.script().heldObject == 0.0);
    CHECK(human.script().heldObjectName.empty());
    CHECK(human.fighter().animSet() == 0);
    CHECK(human.animator().moveStyle() == coney::human::kStyleNone);
    CHECK(level.call("HuGetHeldObject", {Value(fury.handle())}).number() == 0.0);
}

TEST_CASE("Virgil's throw goal throws as soon as he faces the target, off the 30-update beat", "[ai][scripted]") {
    // Expected: ai-goals.md#goal-throw-object, confirmed (code): class 0xb2 (Virgil) throws at once, not only on a
    // brain update that is a multiple of 30
    Level level;
    // He faces the player, 4 m to his south.
    Brain& virgil = level.scene.add({40.0F, 44.0F, 0.0F}, 180.0F);
    level.scripted->bind(virgil.handle(), virgil);
    virgil.setCharacterClass(0xb2);
    virgil.human().script().heldObject = 61.0;
    virgil.human().script().heldObjectName = "dyn_molotv";
    level.call("GoalThrowObject", {Value(2.0), Value(1.0), Value(16.0), Value(2.0), Value("")});
    level.scene.run(1);
    CHECK(virgil.human().script().heldObject == 0.0);
    CHECK(virgil.updates() % 30 != 0);
}

TEST_CASE("EnableCommand masks a player's commands; an AI human has no pad", "[ai][scripted]") {
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    level.call("EnableCommand", {Value(1.0), Value(38.0), Value(0.0)});
    level.call("EnableCommand", {Value(1.0), Value(37.0), Value(0.0)});
    level.call("EnableCommand", {Value(1.0), Value(58.0), Value(0.0)}); // out of range: ignored
    const std::uint64_t off = level.scene.player().human().script().disabledCommands;
    CHECK(off == ((std::uint64_t{1} << 37) | (std::uint64_t{1} << 38)));
    level.call("EnableCommand", {Value(1.0), Value(37.0), Value(1.0)});
    CHECK(level.scene.player().human().script().disabledCommands == (std::uint64_t{1} << 38));
    level.call("EnableCommands", {Value(1.0), Value(1.0)});
    CHECK(level.scene.player().human().script().disabledCommands == 0);
    level.call("EnableCommand", {Value(2.0), Value(37.0), Value(0.0)});
    CHECK(thug.human().script().disabledCommands == 0);
    level.call("HuLockPad", {Value(1.0), Value(1.0)});
    CHECK(level.scene.player().human().script().padLocked);
}

TEST_CASE("an invincible gang's members, present and later, are gods; an untargetable gang's are skipped",
          "[ai][scripted]") {
    Level level;
    Brain& first = level.add({44.0F, 40.0F, 0.0F});
    Brain& second = level.add({46.0F, 40.0F, 0.0F});
    coney::ai::Gangs& gangs = level.scene.brains.gangs();
    const int gang = gangs.create(0, "Warriors2");
    gangs.addMember(gang, first);
    level.call("GangInvincible", {Value(static_cast<double>(gang)), Value(1.0)});
    CHECK(first.human().hasFlag(flag::kGod));
    gangs.addMember(gang, second);
    CHECK(second.human().hasFlag(flag::kGod));
    level.call("GangInvincible", {Value(static_cast<double>(gang)), Value()});
    CHECK_FALSE(first.human().hasFlag(flag::kGod));
    level.call("GangSetTargetable", {Value(static_cast<double>(gang)), Value()});
    CHECK_FALSE(first.human().targetable());
    level.call("GangSetTargetable", {Value(static_cast<double>(gang))});
    CHECK(first.human().targetable());
}

TEST_CASE("GoalBackoff walks away from the other human; BrClearBackoff pops it", "[ai][scripted]") {
    Level level;
    Brain& thug = level.add({41.0F, 40.0F, 0.0F});
    level.call("GoalBackoff", {Value(2.0), Value(1.0), Value(4.0)});
    REQUIRE(thug.topGoal() != nullptr);
    CHECK(thug.topGoal()->type() == coney::ai::GoalType::Backoff);
    level.scene.run(60);
    CHECK(thug.distanceTo(level.scene.player()) > 2.0F);
    level.call("BrClearBackoff", {Value(2.0)});
    CHECK(thug.goalCount() == 0);
}

TEST_CASE("GoalMoveToUseFlag reserves the flag until its goal ends; GoalBumLogic keeps a bum in place",
          "[ai][scripted]") {
    Level level;
    Brain& extra = level.add({41.0F, 41.0F, 0.0F});
    const double spot = level.flags.add(100.0, "Chair", {44.0F, 41.0F, 0.0F}, 90.0F).handle;
    level.call("GoalMoveToUseFlag",
               {Value(2.0), Value(spot), Value(2.0), Value(0.0), Value(0.5), Value(0.5), Value(1.0)});
    REQUIRE(extra.topGoal() != nullptr);
    CHECK(extra.topGoal()->type() == coney::ai::GoalType::MoveToUseFlag);
    CHECK(level.scripted->humanHost().reservation(spot) == 2.0);
    extra.flush();
    CHECK(level.scripted->humanHost().reservation(spot) == 0.0);

    level.call("GoalBumLogic", {Value(2.0), Value(2.0), Value(), Value(175.0)});
    REQUIRE(extra.topGoal() != nullptr);
    CHECK(extra.topGoal()->type() == coney::ai::GoalType::BumLogic);
}

TEST_CASE("GoalTag runs to the flag, blanks the other tag, sprays until done and frees the flag", "[ai][scripted]") {
    Level level;
    Brain& painter = level.add({41.0F, 41.0F, 0.0F});
    const double spot = level.flags.add(100.0, "fTag", {47.0F, 41.0F, 0.0F}, 90.0F).handle;
    std::vector<std::string> seen;
    bool spraying = false;
    level.scripted->humanHost().setTagStart(
        [&](double human, double tag, double flag) {
            seen.push_back(std::format("start {:.0f} {:.0f} {:.0f}", human, tag, flag));
            spraying = true;
        },
        [&](double tag) { seen.push_back(std::format("blank {:.0f}", tag)); });
    level.scripted->humanHost().setTaggingQuery([&](double /*human*/) { return spraying; });
    level.call("GoalTag", {Value(2.0), Value(spot), Value(300.0), Value(301.0)});
    REQUIRE(painter.topGoal() != nullptr);
    CHECK(painter.topGoal()->type() == coney::ai::GoalType::Tag);
    CHECK(level.scripted->humanHost().reservation(spot) == 2.0);

    // It runs to the flag, then the other tag is blanked once and the spray starts.
    for (int k = 0; k < 300 && seen.empty(); ++k) {
        level.scene.run(1);
    }
    CHECK(painter.human().position().x > 45.4F);
    CHECK(seen == std::vector<std::string>{"blank 301", std::format("start 2 300 {:.0f}", spot)});
    level.scene.run(10);
    CHECK(painter.goalCount() == 1);
    // The spray over, the goal ends and frees the flag.
    spraying = false;
    level.scene.run(2);
    CHECK(painter.goalCount() == 0);
    CHECK(level.scripted->humanHost().reservation(spot) == 0.0);
}

TEST_CASE("GoalTag gives up when another human holds the flag", "[ai][scripted]") {
    Level level;
    Brain& painter = level.add({41.0F, 41.0F, 0.0F});
    level.add({50.0F, 50.0F, 0.0F});
    const double spot = level.flags.add(100.0, "fTag", {47.0F, 41.0F, 0.0F}, 90.0F).handle;
    level.call("GoalTag", {Value(2.0), Value(spot), Value(300.0), Value(0.0)});
    level.call("GoalMoveToUseFlag",
               {Value(3.0), Value(spot), Value(2.0), Value(0.0), Value(0.5), Value(0.5), Value(1.0)});
    level.scene.run(2);
    CHECK(painter.goalCount() == 0);
}

TEST_CASE("the configuration bindings set the game state's rules, which the level takes", "[ai][scripted]") {
    const TuningScope scope;
    Level level;
    level.call("CfgPlayerMugging", {Value()});
    level.call("CfgSetEnemySpotting", {});
    level.call("CfgSetWarriorSpotting", {Value(1.0)});
    level.call("CfgSetGlobalTimeToLive", {Value(1000.0)});
    const coney::CharacterRules& rules = level.state.characters;
    CHECK_FALSE(rules.playerMugging);
    CHECK(rules.enemySpotting);
    CHECK_FALSE(rules.warriorSpotting); // the original always clears it
    CHECK(rules.timeToLiveMs == 1000);

    level.call("CfgRageHandlers", {Value("SetRageMode"), Value(), Value("RageFull"), Value(20000.0), Value(4000.0)});
    CHECK(rules.rage.onEnter == "SetRageMode");
    CHECK(rules.rage.onExit.empty());
    CHECK(coney::combat::combatTuning().rageHoldMs == 4000);

    // The default follow slots reach the formations, those made later too.
    auto slots = std::make_shared<coney::script::Table>();
    for (int i = 1; i <= 20; ++i) {
        REQUIRE(slots->set(Value(static_cast<double>(i)), Value(static_cast<double>(i))).has_value());
    }
    level.call("CfgSetDefaultFollowSlotSet", {Value(1.0), Value(slots)});
    // A local: clang-tidy cannot follow a check through the array's subscript.
    const auto& slotSet = rules.followSlots[1];
    REQUIRE(slotSet.has_value());
    if (!slotSet) {
        return;
    }
    CHECK((*slotSet)[8].first == 17.0F);
    const coney::ai::Formation* formation = level.scene.brains.formations().of(level.scene.player(), true);
    REQUIRE(formation != nullptr);
    CHECK(formation->slot(1, 0).offset[0] == 16); // 1 m in sixteenths
    CHECK(formation->slot(1, 0).offset[1] == 32);

    level.call("SetInterrogateParam",
               {Value(160.0), Value(75.0), Value(255.0), Value(5000.0), Value(2500.0), Value(20000.0), Value(40.0),
                Value(60.0), Value(20000.0), Value(0.0), Value(4.0)});
    CHECK(rules.interrogate[1].active());
    CHECK(rules.interrogate[1].values[0] == 160);
    CHECK_FALSE(rules.interrogate[0].active());
}

TEST_CASE("a script's follow slots survive later configuration calls; only the defaults' own call rewrites them",
          "[ai][scripted]") {
    const TuningScope scope;
    Level level;
    // A table of numbers 1..n.
    const auto numbers = [](std::initializer_list<double> values) {
        auto table = std::make_shared<coney::script::Table>();
        double key = 1.0;
        for (const double value : values) {
            REQUIRE(table->set(Value(key), Value(value)).has_value());
            key += 1.0;
        }
        return Value(table);
    };
    // The defaults first (a level's configuration), then lesson 7's four slots 1 m around the player, ahead, right,
    // behind and left (docs/research/ai/index.md#level99-snaps).
    level.call("CfgSetDefaultFollowSlotSet",
               {Value(0.0), numbers({-1.25, -1.0, 1.25, -1.0, -2.75, -1.0, 2.75, -1.0, 0.0, -2.0,
                                     0.0,   -3.0, 0.0,  -4.0, 0.0,   -5.0, 0.0,  -6.0, 0.0, 0.0})});
    level.call("BrSetFollowSlotSet", {Value(1.0), Value(0.0)});
    level.call("BrSetNumFollowSlots", {Value(1.0), Value(4.0)});
    const std::array<std::pair<double, double>, 4> around{{{0.0, 1.0}, {1.0, 0.0}, {0.0, -1.0}, {-1.0, 0.0}}};
    for (std::size_t slot = 0; slot < around.size(); ++slot) {
        level.call("BrSetFollowSlot", {Value(1.0), Value(static_cast<double>(slot)),
                                       numbers({around.at(slot).first, around.at(slot).second}), Value(0.0)});
    }
    const coney::ai::Formation* formation = level.scene.brains.formations().of(level.scene.player(), false);
    REQUIRE(formation != nullptr);
    // In sixteenths of a metre.
    const auto offsetOf = [&formation](int slot) {
        return std::pair<int, int>{formation->slot(0, slot).offset[0], formation->slot(0, slot).offset[1]};
    };
    const auto checkAround = [&] {
        CHECK(offsetOf(0) == std::pair<int, int>{0, 16});
        CHECK(offsetOf(1) == std::pair<int, int>{16, 0});
        CHECK(offsetOf(2) == std::pair<int, int>{0, -16});
        CHECK(offsetOf(3) == std::pair<int, int>{-16, 0});
    };
    checkAround();
    // EnableAllButtons reaches a rules binding (WCEnableAllCommands); it and the others leave the slots alone.
    level.call("WCEnableAllCommands", {Value(1.0)});
    level.call("CfgSetEnemySpotting", {});
    level.call("TurnWarriorCommands", {Value(1.0)});
    checkAround();
    // A formation made now still starts from the defaults.
    coney::ai::Brain& other = level.scene.add(coney::anim::Vec3{44.0F, 40.0F, 0.0F}, 0.0F);
    const coney::ai::Formation* fresh = level.scene.brains.formations().of(other, true);
    REQUIRE(fresh != nullptr);
    CHECK(fresh->slot(0, 0).offset[0] == -20);
    CHECK(fresh->slot(0, 0).offset[1] == -16);
    // CfgSetDefaultFollowSlotSet itself writes its set into every formation, the player's too.
    level.call("CfgSetDefaultFollowSlotSet", {Value(0.0), numbers({0.5, 0.5, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
                                                                   0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0})});
    CHECK(offsetOf(0) == std::pair<int, int>{8, 8});
}

TEST_CASE("the rage handler runs when a human's meter fills, with its handle and true", "[ai][scripted]") {
    const TuningScope scope;
    Level level;
    level.call("CfgRageHandlers", {Value(), Value(), Value("RageFull"), Value(20000.0), Value(5000.0)});
    level.scripted->humanHost().runRageHandlers();
    CHECK(level.rageCalls.empty());
    level.call("HuSetFullRage", {Value(1.0)});
    level.scripted->humanHost().runRageHandlers();
    level.scripted->humanHost().runRageHandlers();
    REQUIRE(level.rageCalls.size() == 1);
    // (human, true): Lua 4's true is 1 (docs/research/combat-rage.md#rage-decay).
    CHECK(level.rageCalls[0] == std::vector<double>{1.0, 1.0});
}

TEST_CASE("the rage enter and exit handlers get the human and whether no one else rages", "[ai][scripted]") {
    const TuningScope scope;
    Level level;
    level.add({44.0F, 40.0F, 0.0F});
    level.call("CfgRageHandlers", {Value("RageFull"), Value("RageFull"), Value(), Value(20000.0), Value(5000.0)});
    level.scripted->humanHost().runRageHandlers();
    // Human 1 starts alone: (1, true). Then human 2 while 1 rages: (2), the flag nil.
    level.call("HuSetRageMode", {Value(1.0), Value(1.0)});
    level.scripted->humanHost().runRageHandlers();
    level.call("HuSetRageMode", {Value(2.0), Value(1.0)});
    level.scripted->humanHost().runRageHandlers();
    // Human 1 ends while 2 rages: (1); then 2 ends, the last: (2, true).
    level.call("HuSetRageMode", {Value(1.0), Value()});
    level.scripted->humanHost().runRageHandlers();
    level.call("HuSetRageMode", {Value(2.0), Value()});
    level.scripted->humanHost().runRageHandlers();
    REQUIRE(level.rageCalls.size() == 4);
    CHECK(level.rageCalls[0] == std::vector<double>{1.0, 1.0});
    CHECK(level.rageCalls[1] == std::vector<double>{2.0});
    CHECK(level.rageCalls[2] == std::vector<double>{1.0});
    CHECK(level.rageCalls[3] == std::vector<double>{2.0, 1.0});
}

TEST_CASE("SetDynamicAnimation lists the clips HuUseAnim may use", "[ai][scripted]") {
    Level level;
    Brain& extra = level.add({44.0F, 40.0F, 0.0F});
    CHECK(level.call("HuUseAnim", {Value(2.0), Value(0.0), Value("fidget_crossarms.anm")}).isNil());
    level.call("SetDynamicAnimation", {Value("fidget_crossarms.anm")});
    CHECK(level.call("HuUseAnim", {Value(2.0), Value(0.0), Value("fidget_crossarms.anm")}).number() == 1.0);
    CHECK(extra.human().script().animOverride(0x184) == "fidget_crossarms.anm");
    CHECK_FALSE(extra.human().script().pushable);
    CHECK(level.call("HuUseAnim", {Value(2.0), Value(4.0), Value("fidget_crossarms.anm")}).isNil());
    level.call("SetDynamicAnimation", {Value("fidget_crossarms.anm"), Value(1.0)});
    CHECK(level.state.characters.dynamicAnimations.empty());
}

TEST_CASE("HuUseAnyAnim puts a requested clip in the slot for any anim id, and frees it", "[ai][scripted]") {
    Level level;
    Brain& extra = level.add({44.0F, 40.0F, 0.0F});
    const coney::human::ScriptState& script = extra.human().script();
    // Not requested: refused. Requested: put in for anim 666 (ANIM_SPECIAL_OPEN_DOOR), the pushable flag untouched.
    CHECK(level.call("HuUseAnyAnim", {Value(2.0), Value(666.0), Value("open_door.anm")}).isNil());
    level.call("SetDynamicAnimation", {Value("open_door.anm")});
    level.call("SetDynamicAnimation", {Value("kick_door.anm")});
    CHECK(level.call("HuUseAnyAnim", {Value(2.0), Value(666.0), Value("open_door.anm")}).number() == 1.0);
    CHECK(script.animOverride(666) == "open_door.anm");
    CHECK(script.pushable);
    // The same id reuses its slot.
    CHECK(level.call("HuUseAnyAnim", {Value(2.0), Value(666.0), Value("kick_door.anm")}).number() == 1.0);
    CHECK(script.animOverride(666) == "kick_door.anm");
    CHECK(std::ranges::count_if(script.animOverrides, [](const auto& slot) { return !slot.clip.empty(); }) == 1);
    // Freed by an empty name; freeing again finds nothing.
    CHECK(level.call("HuUseAnyAnim", {Value(2.0), Value(666.0), Value()}).number() == 1.0);
    CHECK(script.animOverride(666).empty());
    CHECK(level.call("HuUseAnyAnim", {Value(2.0), Value(666.0), Value()}).isNil());
    // A human that is not there: refused.
    CHECK(level.call("HuUseAnyAnim", {Value(99.0), Value(666.0), Value("open_door.anm")}).isNil());
}

TEST_CASE("A human's seven dynamic animation slots fill in order and refuse an eighth id", "[ai][scripted]") {
    coney::human::ScriptState script;
    for (std::uint32_t id = 600; id < 607; ++id) {
        CHECK(script.setAnimOverride(id, "clip.anm"));
    }
    CHECK_FALSE(script.setAnimOverride(607, "clip.anm"));
    CHECK(script.animOverride(607).empty());
    // A freed slot is the first one taken next.
    CHECK(script.setAnimOverride(602, {}));
    CHECK(script.setAnimOverride(607, "other.anm"));
    CHECK(script.animOverrides[2].animId == 607);
    CHECK(script.animOverride(607) == "other.anm");
}

TEST_CASE("LoadBumAnims requests the bum animations as one set and releases them", "[ai][scripted]") {
    Level level;
    level.call("SetDynamicAnimation", {Value("point_left.anm")});
    level.call("LoadBumAnims", {Value(1.0)});
    const std::vector<std::string>& list = level.state.characters.dynamicAnimations;
    // Thirteen requests, one of them a name already listed: twelve files beside the script's own.
    CHECK(list.size() == 13);
    CHECK(list[1] == "puke_fidget.anm");
    CHECK(list.back() == "bum_beg_hit.anm");
    level.call("LoadBumAnims", {Value()});
    CHECK(list == std::vector<std::string>{"point_left.anm"});
}

TEST_CASE("WCIssueCommand reaches a player's crew only while the command is enabled", "[ai][scripted]") {
    Level level;
    level.call("WCIssueCommand", {Value(1.0), Value(3.0), Value(1.0)});
    CHECK(level.state.characters.lastWarriorCommand[0] == 3);
    level.call("WCEnableAllCommands", {Value()});
    level.call("WCIssueCommand", {Value(1.0), Value(5.0), Value(1.0)});
    CHECK(level.state.characters.lastWarriorCommand[0] == 3);
    CHECK(level.scripted->storyHost().warriorCommand() == 3);
    CHECK(level.call("HuChangePlayerGang", {Value(4.0), Value(1.0)}).number() == 1.0);
    CHECK(level.scripted->humanHost().playerGang() == 4);
}

// level80 checkpoint 2 switches every command off and follow back on as its first calls, before the level makes the
// player's human: the switch must reach player 1's commands, or the menu greys follow out and labels it "???".
TEST_CASE("WCEnableCommand for a player's human the level has not made yet switches that player's command",
          "[ai][scripted]") {
    Level level;
    coney::CreatedHumans created;
    REQUIRE(created.add(
        coney::HumanCreation{.name = "Cleon", .position = std::nullopt, .playerIndex = 1, .handle = 228.0}));
    REQUIRE(created.add(
        coney::HumanCreation{.name = "Vermin", .position = std::nullopt, .playerIndex = 0, .handle = 229.0}));
    level.context.humans = &created;
    level.call("WCEnableAllCommands", {Value()});
    level.call("WCEnableCommand", {Value(228.0), Value(0.0), Value(1.0)});
    CHECK(level.state.characters.warriorCommands[0][0]);
    CHECK_FALSE(level.state.characters.warriorCommands[0][1]);
    // An AI human's handle switches nothing.
    level.call("WCEnableCommand", {Value(229.0), Value(1.0), Value(1.0)});
    CHECK_FALSE(level.state.characters.warriorCommands[0][1]);
}

TEST_CASE("HuChangePlayerGang hands player 1 to the new gang's lowest priority; GangDelete deletes its members",
          "[ai][scripted]") {
    Level level;
    Brain& player = level.scene.player();
    // The play mode's parts: a created human is an AI human of the scene; the hand-over and the deletions are noted.
    level.scripted->release([&level](const coney::HumanCreation& human) -> Brain* {
        return &level.scene.add({human.position ? (*human.position)[0] : 44.0F, 40.0F, 0.0F}, 0.0F);
    });
    std::vector<double> handedTo;
    level.scripted->setHandOver([&handedTo](const Brain& to) { handedTo.push_back(to.handle()); });
    std::vector<double> removed;
    level.scripted->setRemover([&removed](Brain& brain) { removed.push_back(brain.handle()); });
    // level99's checkpoint 2 set-up: the old gang holds player 1 and his team-mate; the new one Ash (2) and Rembrandt
    // (1), Ash made first.
    const auto create = [&level](std::string_view name, double priority, double gang) {
        const std::array<double, 3> at{50.0, 40.0, 0.0};
        auto position = std::make_shared<coney::script::Table>();
        for (std::size_t i = 0; i < at.size(); ++i) {
            REQUIRE(position->set(Value(static_cast<double>(i + 1)), Value(at.at(i))).has_value());
        }
        return level
            .call("HuCreate", {Value(std::string(name)), Value(30.0), Value(position), Value(0.0), Value("warr_sw"),
                               Value(priority), Value(gang)})
            .number()
            .value_or(0.0);
    };
    const double oldGang = level.call("GangCreate", {Value(0.0), Value("Warriors2")}).number().value_or(-1.0);
    level.call("GangAddMember", {Value(oldGang), Value(1.0)});
    const double oldAsh = create("Ash", 2.0, oldGang);
    const double newGang = level.call("GangCreate", {Value(0.0), Value("Warriors")}).number().value_or(-1.0);
    const double ash = create("Ash", 2.0, newGang);
    const double rembrandt = create("Rembrandt", 1.0, newGang);
    REQUIRE(oldAsh != 0.0);
    REQUIRE(rembrandt != 0.0);
    // The second player 1 stays an AI human while player 1 is listed.
    CHECK(level.scripted->brain(rembrandt) != &player);

    level.call("HuChangePlayerGang", {Value(newGang)});
    CHECK(handedTo == std::vector<double>{rembrandt});
    CHECK(level.scripted->brain(rembrandt) == &player);
    CHECK(level.scripted->brain(1.0) == nullptr);
    CHECK(player.handle() == rembrandt);
    REQUIRE(player.gang() != nullptr);
    CHECK(player.gang()->id() == static_cast<int>(newGang));
    CHECK(level.scripted->brain(ash) != nullptr);
    // Already in the gang: nothing more.
    level.call("HuChangePlayerGang", {Value(newGang)});
    CHECK(handedTo.size() == 1);

    // The old gang goes with the old team-mate in it; the player, in the new gang, stays.
    level.call("GangDelete", {Value(oldGang)});
    CHECK(removed == std::vector<double>{oldAsh});
    CHECK(level.scripted->brain(oldAsh) == nullptr);
    CHECK(level.scripted->brain(rembrandt) == &player);
    // A gang deleted with player 1 in it keeps him: Coney has no other human to give him.
    level.call("GangDelete", {Value(newGang)});
    CHECK(removed == std::vector<double>{oldAsh, ash});
    CHECK(level.scripted->brain(rembrandt) == &player);
    CHECK(player.gang() == nullptr);
}

TEST_CASE("an anim a human starts twice in one step calls its animation callback once", "[ai][scripted]") {
    // Expected: characters-animation.md#anim-callbacks, confirmed (code): the callback runs when the human starts the
    // anim; one call for two starts in one step is Coney's step, which runs the callbacks after the characters' step.
    // Declared before the level: the level's destructor detaches itself from the callbacks, so they must outlive it.
    coney::script::AnimCallbacks callbacks;
    Level level;
    Brain& extra = level.add({44.0F, 40.0F, 0.0F});
    level.scripted->setAnimCallbacks(&callbacks);
    REQUIRE(callbacks.add(extra.handle(), 665, "RageFull"));
    coney::anim::AnimClip clip;
    clip.duration = 1.0F;
    // Two starts of 665 in one step (as two attack chains handing over to the same loop): one call.
    extra.human().playScripted(clip, 665, 1.0F, 0.0F, coney::human::HeldFlags{});
    extra.human().playScripted(clip, 665, 1.0F, 0.0F, coney::human::HeldFlags{});
    level.scripted->runAnimCallbacks();
    REQUIRE(level.rageCalls.size() == 1);
    CHECK(level.rageCalls[0] == std::vector<double>{extra.handle(), 665.0});
    // A start in the next step calls it again.
    extra.human().playScripted(clip, 665, 1.0F, 0.0F, coney::human::HeldFlags{});
    level.scripted->runAnimCallbacks();
    CHECK(level.rageCalls.size() == 2);
}

TEST_CASE("HuEnableController hands a player's human to its pad or its brain; an AI human or a bad handle is untouched",
          "[ai][scripted]") {
    // Expected: characters-script.md#code-script, confirmed (code): lua_HuEnableController (0x0035c120) reads the human
    // as a handle and `enable` as a boolean (nil false); Human_EnableController (0x002384f8) writes the per-player
    // record's
    // `+0x1b` of the human the handle names, nothing for a bad handle.
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    std::vector<bool> pad;
    level.scene.player().setPadControl([&pad](bool on) { pad.push_back(on); });
    level.call("HuEnableController", {Value(1.0), Value()});
    level.call("HuEnableController", {Value(1.0), Value(1.0)});
    level.call("HuEnableController", {Value(1.0), Value(0.0)});
    CHECK(pad == std::vector<bool>{false, true, false});
    // An AI human has no pad to hand over; a handle that names no one does nothing.
    level.call("HuEnableController", {Value(2.0), Value(1.0)});
    level.call("HuEnableController", {Value(99.0), Value(1.0)});
    CHECK(pad.size() == 3);
    CHECK_FALSE(thug.dead());
}

TEST_CASE("an AI human who falls out of the world is knocked out once faded: his message 18 and his gang's run once, "
          "and he is no longer alive",
          "[ai][scripted]") {
    // Expected: characters-ground.md#out-of-world, confirmed (code) at 0x00249108 (the fade), 0x0021c7c8
    // (Human_Destroy), 0x00230328 and 0x0028c3b0 (the knock-out's event 18) and 0x00166220 (the count still standing);
    // confirmed (runtime) run r-20261122-fall-out-of-world (each handler ran once, the gang's with 0 standing)
    Level level;
    coney::script::MessageHandlers messages;
    level.scripted->setMessages(&messages);
    coney::ai::Gangs& gangs = level.scene.brains.gangs();
    const int gang = gangs.create(19, "StandardGang2");
    Brain& faller = level.add({44.0F, 40.0F, 0.0F});
    Brain& mate = level.add({46.0F, 40.0F, 0.0F});
    gangs.addMember(gang, faller);
    gangs.addMember(gang, mate);
    // The Brawl's per-member death handler, and a gang handler beside it (the level's recording native for both).
    messages.set(faller.handle(), coney::ai::kGangMessageDown, "RageFull");
    gangs.setMessageHandler(gang, coney::ai::kGangMessageDown, "RageFull");
    // The play mode's part (ai::AiHumans::destroy()): the knock-out, then the scripts forget him; the owner takes him
    // out of the step after it.
    std::vector<coney::human::Human*> destroyed;
    level.scene.step.setDestroy([&](coney::human::Human& human) {
        level.scene.brains.destroy(human);
        if (Brain* brain = level.scene.brains.find(human); brain != nullptr) {
            level.scripted->humanDestroyed(*brain);
        }
        destroyed.push_back(&human);
    });
    const double handle = faller.handle();
    REQUIRE(level.call("HuIsAlive", {Value(handle)}).number() == 1.0);

    // More than 20 m below the mesh's lowest point (the synthetic header's -50).
    faller.human().place(level.scene.mesh.get(), {44.0F, 40.0F, -100.0F}, 0.0F);
    level.scene.run(25);
    // Fading: alive to the scripts, no message yet.
    CHECK(faller.human().outOfWorld());
    CHECK(destroyed.empty());
    CHECK(level.rageCalls.empty());
    CHECK(level.call("HuIsAlive", {Value(handle)}).number() == 1.0);

    level.scene.run(1);
    REQUIRE(destroyed.size() == 1);
    // His own handler first: message 18 about him; then his gang's: him, no foe, and the one member still standing (he
    // no longer counts).
    REQUIRE(level.rageCalls.size() == 2);
    CHECK(level.rageCalls[0].at(0) == handle);
    CHECK(level.rageCalls[1] == std::vector<double>{handle, 0.0, 1.0});
    // Gone for the scripts.
    CHECK(level.call("HuIsAlive", {Value(handle)}).isNil());
    CHECK(level.scripted->brain(handle) == nullptr);
    CHECK(level.call("HuIsAlive", {Value(mate.handle())}).number() == 1.0);
}

TEST_CASE("a human destroyed on his feet leaves his gang, then his message 2 and his gang's run once about his foe",
          "[ai][scripted][destroy]") {
    // Expected: characters/index.md#credit-defeat, confirmed (code) at 0x00230740 (Human_CreditDefeat), 0x0028c4f8
    // (Brain_TearDown: out of the gang, then event 2 with the foe), 0x001664d8 (Gang_RemoveMember) and 0x00164c20
    // (Gang_OnEvent: event 2 passes the gang's living count, him no longer in it)
    Level level;
    coney::script::MessageHandlers messages;
    level.scripted->setMessages(&messages);
    coney::ai::Gangs& gangs = level.scene.brains.gangs();
    const int gang = gangs.create(19, "StandardGang2");
    Brain& beaten = level.add({44.0F, 40.0F, 0.0F});
    Brain& mate = level.add({46.0F, 40.0F, 0.0F});
    gangs.addMember(gang, beaten);
    gangs.addMember(gang, mate);
    beaten.setTarget(&level.scene.player());
    messages.set(beaten.handle(), coney::ai::kGangMessageHeadcount, "RageFull");
    gangs.setMessageHandler(gang, coney::ai::kGangMessageHeadcount, "RageFull");

    level.scene.brains.destroy(beaten.human());
    // His own handler: him and his foe (player 1, the brain's target standing in for the record's foe), as message 2
    // is marshalled (scripting.md#message-handlers, 0x00384ce0); then his gang's: him, the foe and the one member left.
    REQUIRE(level.rageCalls.size() == 2);
    CHECK(level.rageCalls[0] == std::vector<double>{beaten.handle(), 1.0});
    CHECK(level.rageCalls[1] == std::vector<double>{beaten.handle(), 1.0, 1.0});
    // Out of the gang's list at once; his brain still names it until he leaves the world (+0x20c is not cleared).
    CHECK(gangs.find(gang)->members() == std::vector<Brain*>{&mate});
    CHECK(beaten.gang() == gangs.find(gang));
    CHECK(beaten.enemies().empty());
    CHECK(beaten.target() == nullptr);
}

TEST_CASE("a knocked-out human destroyed hears no second message 18 but is credited: his message 2 runs",
          "[ai][scripted][destroy]") {
    // Expected: characters/index.md#credit-defeat, confirmed (code) at 0x0021c7c8 (the knock-out and the credit for a
    // human not dead) and 0x00230328 (Human_KnockOut does nothing for one knocked out already)
    Level level;
    coney::script::MessageHandlers messages;
    level.scripted->setMessages(&messages);
    Brain& beaten = level.add({44.0F, 40.0F, 0.0F});
    level.call("HuSetConscious", {Value(beaten.handle()), Value(0.0)});
    messages.set(beaten.handle(), coney::ai::kGangMessageDown, "RageFull");
    messages.set(beaten.handle(), coney::ai::kGangMessageHeadcount, "RageFull");

    level.scene.brains.destroy(beaten.human());
    // Him and NilHandle: his knock-out dropped the target that stands in for his foe.
    REQUIRE(level.rageCalls.size() == 1);
    CHECK(level.rageCalls[0] == std::vector<double>{beaten.handle(), 0.0});
}

TEST_CASE("a dead human destroyed is credited nothing, and his overhead icon goes", "[ai][scripted][destroy]") {
    // Expected: characters/index.md#credit-defeat, confirmed (code) at 0x0021c7c8 (no knock-out nor credit for a
    // human dead, state 0x100000000; the overhead icon removed for every human, Human_RemoveOverheadIcon 0x00227388)
    Level level;
    coney::script::MessageHandlers messages;
    level.scripted->setMessages(&messages);
    Brain& beaten = level.add({44.0F, 40.0F, 0.0F});
    beaten.human().setDead(true);
    beaten.human().script().icon = "dyn_spinning_icon";
    beaten.human().script().iconParam = 3;
    messages.set(beaten.handle(), coney::ai::kGangMessageDown, "RageFull");
    messages.set(beaten.handle(), coney::ai::kGangMessageHeadcount, "RageFull");

    level.scene.brains.destroy(beaten.human());
    CHECK(level.rageCalls.empty());
    CHECK(beaten.human().script().icon.empty());
}

TEST_CASE("the defeat of a gang soldier counts combat event 7 for the player who beat him, a boss in the story also "
          "mission event 1; a cop crime event 4, a civilian or a dealer crime event 2",
          "[ai][destroy]") {
    // Expected: characters/index.md#credit-defeat, confirmed (code) at 0x00230740 (brain type 2: Stats_AddCombat 7, and
    // in game mode 0 a class of category 13 Stats_AddMission 1; type 1 Stats_AddCrime 4; types 4 and 5 crime 2)
    using coney::StatCategory;
    using coney::ai::BrainType;
    using coney::ai::DefeatStat;
    using coney::ai::defeatStats;
    CHECK(defeatStats(BrainType::Gang, std::nullopt, 0) == std::vector<DefeatStat>{{StatCategory::Combat, 7}});
    CHECK(defeatStats(BrainType::Gang, 12, 0) == std::vector<DefeatStat>{{StatCategory::Combat, 7}});
    CHECK(defeatStats(BrainType::Gang, 13, 0) ==
          std::vector<DefeatStat>{{StatCategory::Combat, 7}, {StatCategory::Mission, 1}});
    CHECK(defeatStats(BrainType::Gang, 13, 1) == std::vector<DefeatStat>{{StatCategory::Combat, 7}});
    CHECK(defeatStats(BrainType::Cop, 13, 0) == std::vector<DefeatStat>{{StatCategory::Crime, 4}});
    CHECK(defeatStats(BrainType::Civilian, std::nullopt, 0) == std::vector<DefeatStat>{{StatCategory::Crime, 2}});
    CHECK(defeatStats(BrainType::Dealer, std::nullopt, 0) == std::vector<DefeatStat>{{StatCategory::Crime, 2}});
    CHECK(defeatStats(BrainType::Player, std::nullopt, 0).empty());
    CHECK(defeatStats(BrainType::Warrior, 13, 0).empty());
    CHECK(defeatStats(BrainType::CivilianDi, std::nullopt, 0).empty());
}

TEST_CASE("a boss destroyed with player 1 as his foe credits player 1's statistics; with no player foe nothing",
          "[ai][scripted][destroy]") {
    // Expected: characters/index.md#credit-defeat, confirmed (code) at 0x00230740 (the foe must be a human with a
    // player slot, +0x1b0 not -1)
    Level level;
    coney::PlayerStats& stats = level.state.player.stats;
    coney::ai::ScriptedHumans& humans = level.scripted->humanHost();
    humans.setStats(&stats);
    humans.setPlayerHuman([](int slot) { return slot == 0 ? std::optional<double>(1.0) : std::nullopt; });
    humans.setDefeatLookups(
        {.category = [](int /*type*/) { return std::optional<int>(13); }, .gameMode = [] { return std::uint32_t{0}; }});
    level.scene.brains.setDefeatHook([&humans](Brain& beaten, const Brain* foe) { humans.creditDefeat(beaten, foe); });
    Brain& boss = level.add({44.0F, 40.0F, 0.0F});
    boss.setType(coney::ai::BrainType::Gang);
    boss.setCharacterClass(0);
    boss.setTarget(&level.scene.player());
    Brain& other = level.add({46.0F, 40.0F, 0.0F});
    other.setType(coney::ai::BrainType::Gang);
    other.setCharacterClass(0);
    other.setTarget(&boss);

    level.scene.brains.destroy(boss.human());
    constexpr auto kCombat = static_cast<std::size_t>(coney::StatCategory::Combat);
    constexpr auto kMission = static_cast<std::size_t>(coney::StatCategory::Mission);
    CHECK(stats.count(0, kCombat, 7) == 1);
    CHECK(stats.count(0, kMission, 1) == 1);
    // Beaten by another AI human: no player is credited.
    level.scene.brains.destroy(other.human());
    CHECK(stats.count(0, kCombat, 7) == 1);
    CHECK(stats.count(1, kCombat, 7) == 0);
}

TEST_CASE("an interrogable human destroyed calls his interrogation callback with no mugger and a failure, once",
          "[ai][scripted][destroy]") {
    // Expected: crimes.md#interrogation, confirmed (code) at 0x00230740 (Human_CreditDefeat calls
    // Interrogation_Succeed(h, 0, 0) while +0x5a0 is set) and 0x00226168 (the callback gets (victim, NilHandle,
    // false), the icon of the interrogation goes, and the callback and lines are cleared)
    Level level;
    coney::ai::ScriptedHumans& humans = level.scripted->humanHost();
    level.scene.brains.setDefeatHook([&humans](Brain& beaten, const Brain* foe) { humans.creditDefeat(beaten, foe); });
    Brain& victim = level.add({44.0F, 40.0F, 0.0F});
    coney::human::ScriptState& script = victim.human().script();
    script.interrogationCallback = "RageFull";
    script.interrogationLines = {"a", "b", "c", "d"};
    script.interrogationIcon = true;

    level.scene.brains.destroy(victim.human());
    // Lua 4's false is nil: the call carries the victim and the NilHandle mugger.
    REQUIRE(level.rageCalls.size() == 1);
    CHECK(level.rageCalls[0] == std::vector<double>{victim.handle(), 0.0});
    CHECK(script.interrogationCallback.empty());
    CHECK(script.interrogationLines == std::array<std::string, 4>{});
    CHECK_FALSE(script.interrogationIcon);
}

TEST_CASE("a human destroyed on his feet has his line cut, forced, before his interrogation ends",
          "[ai][scripted][destroy]") {
    // Expected: characters/index.md#credit-defeat, confirmed (code) at 0x00230740 (Human_CreditDefeat calls
    // Human_StopSpeech(h, 1) first, then Interrogation_Succeed while +0x5a0 is set)
    Level level;
    coney::ai::ScriptedHumans& humans = level.scripted->humanHost();
    std::vector<double> cut;
    std::size_t callsBeforeCut = 99;
    humans.setSpeechStop([&](double human) {
        cut.push_back(human);
        callsBeforeCut = level.rageCalls.size();
    });
    level.scene.brains.setDefeatHook([&humans](Brain& beaten, const Brain* foe) { humans.creditDefeat(beaten, foe); });
    Brain& victim = level.add({44.0F, 40.0F, 0.0F});
    victim.human().script().interrogationCallback = "RageFull";

    level.scene.brains.destroy(victim.human());
    CHECK(cut == std::vector<double>{victim.handle()});
    CHECK(callsBeforeCut == 0);
    CHECK(level.rageCalls.size() == 1);
}

TEST_CASE("the throw goal throws only on a brain update that is a multiple of 30", "[ai][scripted]") {
    // Expected: ai-goals.md#goal-throw-object, confirmed (code): facing the target within range, the throw waits for
    // a brain update whose counter is a multiple of 30 (Virgil, class 0xb2, at once)
    Level level;
    // He faces the player, 4 m to his south.
    Brain& thrower = level.scene.add({40.0F, 44.0F, 0.0F}, 180.0F);
    level.scripted->bind(thrower.handle(), thrower);
    thrower.human().script().heldObject = 60.0;
    thrower.human().script().heldObjectName = "dyn_bottle";
    level.call("GoalThrowObject", {Value(2.0), Value(1.0), Value(16.0), Value(2.0), Value("")});
    std::uint64_t thrownAt = 0;
    for (int k = 0; k < 90 && thrownAt == 0; ++k) {
        level.scene.run(1);
        if (thrower.human().script().heldObject == 0.0) {
            thrownAt = thrower.updates();
        }
    }
    REQUIRE(thrownAt != 0);
    CHECK(thrownAt % 30 == 0);
}

TEST_CASE("HuSetConscious(false) knocks the brain out without making it dead, through a step; true wakes it",
          "[ai][scripted]") {
    // Expected: characters-script.md#set-conscious, confirmed (code): Human_SetConscious (0x00237778) calls
    // Human_KnockOut (0x00230328), whose brain part is Brain_OnKnockedOut (0x0028c3b0: goals, target and enemies
    // dropped, the brain stopped), not Brain_SetDead; Human_WakeUp (0x00230598) resumes the brain
    // (Brain_EnableAndResume)
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    thug.setTarget(&level.scene.player());
    level.call("HuSetConscious", {Value(thug.handle()), Value(0.0)});
    CHECK(thug.human().script().knockedOut);
    CHECK(thug.knockedOut());
    CHECK_FALSE(thug.dead());
    CHECK(thug.target() == nullptr);
    CHECK_FALSE(thug.human().blocksHumans());
    // His health is untouched, so nothing but the script wakes him: he is still out a step later.
    level.scene.run(1);
    CHECK(thug.knockedOut());
    CHECK(thug.human().script().knockedOut);
    level.call("HuSetConscious", {Value(thug.handle()), Value(1.0)});
    CHECK_FALSE(thug.human().script().knockedOut);
    CHECK_FALSE(thug.knockedOut());
    CHECK_FALSE(thug.dead());
}

TEST_CASE("HuRevive wakes the brain of a human a script knocked out, so it thinks again", "[ai][scripted]") {
    // Expected: characters-script.md#hu-revive, confirmed (code): Human_Heal (0x0022eb40) wakes a knocked-out human
    // through Human_WakeUp(h, 0) (0x00230598), which resumes his brain (Brain_EnableAndResume); a script's knock-out
    // (Human_KnockOut, 0x00230328) stops the brain (Brain_OnKnockedOut), it does not make it dead
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    level.call("HuSetConscious", {Value(thug.handle()), Value(0.0)});
    REQUIRE(thug.knockedOut());
    level.call("HuRevive", {Value(thug.handle())});
    CHECK_FALSE(thug.human().script().knockedOut);
    CHECK_FALSE(thug.knockedOut());
    CHECK_FALSE(thug.dead());
    // A step later he is still up: his health is full, so nothing knocks him out again.
    level.scene.run(1);
    CHECK_FALSE(thug.knockedOut());
}

TEST_CASE("HuSetConscious(false) on a wounded human sets his knocked-out mark but leaves his brain", "[ai][scripted]") {
    // Expected: characters-script.md#set-conscious, confirmed (code): Human_KnockOut (0x00230328) calls the brain only
    // for a human neither dead nor wounded (0x100050000), and sets state 0x40000 at its end whatever the state
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    thug.human().script().wounded = true;
    thug.setTarget(&level.scene.player());
    level.call("HuSetConscious", {Value(thug.handle()), Value(0.0)});
    CHECK(thug.human().script().knockedOut);
    CHECK_FALSE(thug.knockedOut());
    CHECK(thug.target() == &level.scene.player());
}

TEST_CASE("HuSetConscious(false) on a human knocked out by his health does nothing, so his health back wakes him",
          "[ai][scripted]") {
    // Expected: characters-script.md#set-conscious, confirmed (code): Human_KnockOut (0x00230328) does nothing for a
    // human holding state 0x40000 already, which a health-out knock-out sets (Human::knockedOut())
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    thug.human().fighter().health().set(0);
    level.scene.run(1);
    REQUIRE(thug.human().knockedOut());
    level.call("HuSetConscious", {Value(thug.handle()), Value(0.0)});
    CHECK_FALSE(thug.human().script().knockedOut);
    thug.human().fighter().health().set(500);
    level.scene.run(1);
    CHECK_FALSE(thug.human().knockedOut());
    CHECK_FALSE(thug.knockedOut());
}

TEST_CASE("HuSetWounded on a human a script knocked out keeps his brain stopped through a step, until he is woken",
          "[ai][scripted]") {
    // Expected: characters-script.md#hu-wounded, confirmed (code): Human_StartWounded (0x0022fa78) clears state
    // 0x40000 and calls Brain_OnKnockedOut (0x0028c3b0), which, the human no longer knocked out, skips
    // Brain_ClearEnemies, the only step that writes the brain's enabled byte; nothing in the wound enables it again,
    // so the brain the knock-out stopped stays stopped until Human_WakeUp(h, 0) (0x00230598)
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    level.call("HuSetConscious", {Value(thug.handle()), Value(0.0)});
    REQUIRE(thug.knockedOut());
    level.call("HuSetWounded", {Value(thug.handle()), Value(1.0)});
    CHECK_FALSE(thug.human().script().knockedOut);
    CHECK(thug.human().script().wounded);
    level.scene.run(1);
    CHECK(thug.knockedOut());
    level.call("HuSetConscious", {Value(thug.handle()), Value(1.0)});
    CHECK_FALSE(thug.knockedOut());
}

TEST_CASE("HuSetWounded on a human knocked out by his health keeps his brain stopped with his health back",
          "[ai][scripted]") {
    // Expected: characters-script.md#hu-wounded, confirmed (code): the wound leaves the brain's enabled byte as the
    // knock-out left it (Brain_OnKnockedOut 0x0028c3b0 skips Brain_ClearEnemies), and its quarter of the health wakes
    // no one: only Human_WakeUp(h, 0) (0x00230598) enables the brain, and Human_Heal (0x0022eb40) and the rise's end
    // (Human_EndDownState 0x0025e250) call it only for a human holding state 0x40000, which the wound cleared
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    thug.human().fighter().health().set(0);
    level.scene.run(1);
    REQUIRE(thug.knockedOut());
    level.call("HuSetWounded", {Value(thug.handle()), Value(1.0)});
    REQUIRE(thug.human().fighter().health().value() > 0);
    level.scene.run(1);
    CHECK(thug.knockedOut());
}

TEST_CASE("HuSetWounded on a human up drops his target and keeps his enemies and his brain running", "[ai][scripted]") {
    // Expected: characters-script.md#hu-wounded, confirmed (code): Human_StartWounded (0x0022fa78) ends with
    // Brain_OnKnockedOut(brain, 0) (0x0028c3b0): the goals and actions cleared and the target dropped
    // (Human_DropTarget); the enemies are cleared and the brain stopped (Brain_ClearEnemies) only for a human knocked
    // out, which the wound has just ended
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    thug.addEnemy(level.scene.player());
    thug.setTarget(&level.scene.player());
    level.call("HuSetWounded", {Value(thug.handle()), Value(1.0)});
    CHECK(thug.target() == nullptr);
    CHECK(thug.enemies().size() == 1);
    CHECK_FALSE(thug.knockedOut());
}

TEST_CASE("An uncuff's release of a revivable human a script knocked out wakes his brain at once", "[ai][scripted]") {
    // Expected: crimes.md#uncuffing, confirmed (code): Uncuff_MashSuccess (0x002606e8) unarrests the cuffed human and,
    // knocked out and revivable (body flag 0x4), heals him (Human_Heal(h, 0), 0x0022eb40), whose Human_WakeUp(h, 0)
    // (0x00230598) enables his brain there and then (Brain_EnableAndResume)
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    thug.human().setFlag(flag::kRevivable, true);
    level.call("HuSetConscious", {Value(thug.handle()), Value(0.0)});
    level.call("HuSetArrested", {Value(thug.handle()), Value(1.0)});
    REQUIRE(thug.knockedOut());
    level.scripted->humanHost().releaseFromUncuff(thug.handle());
    CHECK_FALSE(thug.human().script().arrested);
    CHECK_FALSE(thug.human().script().knockedOut);
    CHECK_FALSE(thug.knockedOut());
}

TEST_CASE("An uncuff's release of a revivable human knocked out heals him by half his maximum, not in full",
          "[ai][scripted]") {
    // Expected: crimes.md#uncuffing, confirmed (code): Uncuff_MashSuccess (0x002606e8) calls Human_Heal with 0
    // (0x0022eb40), which adds half the maximum to the health, capped, where 1 fills it
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    thug.human().setFlag(flag::kRevivable, true);
    const int maximum = thug.human().fighter().health().maximum();
    thug.human().fighter().health().set(10);
    level.call("HuSetConscious", {Value(thug.handle()), Value(0.0)});
    level.call("HuSetArrested", {Value(thug.handle()), Value(1.0)});
    level.scripted->humanHost().releaseFromUncuff(thug.handle());
    CHECK(thug.human().fighter().health().value() == 10 + (maximum >> 1));
}

TEST_CASE("HuTeleportNearHuman leaves a human already within 3.6 m of the other where he is", "[ai][scripted]") {
    // Expected: characters-script.md#teleport-near, confirmed (code): Human_TeleportNear (0x0023b138) returns when the
    // two humans' squared distance in plan is below 12.96
    Level level;
    Brain& thug = level.add({42.0F, 40.0F, 0.0F});
    level.call("HuTeleportNearHuman", {Value(thug.handle()), Value(1.0)});
    CHECK(thug.human().position().x == 42.0F);
    CHECK(thug.human().position().y == 40.0F);
}

TEST_CASE("HuTeleportNearHuman puts a far human 3.6 m from the other on the heading of the game time, keeping his "
          "facing; a player is moved too",
          "[ai][scripted]") {
    // Expected: characters-script.md#teleport-near, confirmed (code): the first heading tried is (game time & 31) x
    // 11.25 degrees (Vec_FromHeading 0x00335e40: (sin h, cos h)), the point 3.6 m from the other human; the human's
    // own rotation is kept (vtable +0xac then +0x6c); no brain type is left out
    Level level;
    Brain& thug = level.add({50.0F, 40.0F, 0.0F}, 90.0F);
    REQUIRE(level.scene.brains.nowMs() % 32 == 0);
    const float heading = thug.human().heading();
    level.call("HuTeleportNearHuman", {Value(thug.handle()), Value(1.0)});
    CHECK(thug.human().position().x == Catch::Approx(40.0F).margin(1e-4));
    CHECK(thug.human().position().y == Catch::Approx(43.6F).margin(1e-4));
    CHECK(thug.human().heading() == Catch::Approx(heading).margin(1e-5));
    // Player 1 (handle 1) near the thug, now at (40, 43.6): too close, so he stays; from afar he goes beside him.
    level.call("HuTeleportNearHuman", {Value(1.0), Value(thug.handle())});
    CHECK(level.scene.player().human().position().y == Catch::Approx(40.0F).margin(1e-4));
    thug.human().place(nullptr, {40.0F, 50.0F, 0.0F}, 0.0F);
    level.call("HuTeleportNearHuman", {Value(1.0), Value(thug.handle())});
    CHECK(level.scene.player().human().position().x == Catch::Approx(40.0F).margin(1e-4));
    CHECK(level.scene.player().human().position().y == Catch::Approx(53.6F).margin(1e-4));
}

TEST_CASE("HuTeleportNearHuman stops short of a human standing on the point it tries", "[ai][scripted]") {
    // Expected: characters-script.md#teleport-near, confirmed (code): a human of the list (Humans_FindAhead 0x002274a8,
    // squared distance to the other human as its key) whose squared distance in plan to the point is below the two
    // capsule radii (0x00219860) summed, and whose key is not below (the other's radius + twice the mover's + his
    // radius) squared, moves the point to the key's root less his radius and the mover's
    Level level;
    Brain& thug = level.add({50.0F, 40.0F, 0.0F});
    Brain& stander = level.add({40.0F, 43.6F, 0.0F});
    level.call("HuTeleportNearHuman", {Value(thug.handle()), Value(1.0)});
    const float reach = 3.6F - stander.human().capsuleRadius() - thug.human().capsuleRadius();
    CHECK(thug.human().position().x == Catch::Approx(40.0F).margin(1e-4));
    CHECK(thug.human().position().y == Catch::Approx(40.0F + reach).margin(1e-4));
}

namespace {

// A teleport's crowd: `fillers` unbound humans just south of player 1 (handle 1, at (40, 40)), within the list's reach
// but off the north point, then a stander on the north point (40, 43.6), last in the brains' order; a thug far east
// teleports near player 1 and lands where the list lets him. Returns the thug's y.
float teleportPastFillers(Level& level, std::size_t fillers) {
    Brain& thug = level.add({50.0F, 40.0F, 0.0F});
    for (std::size_t k = 0; k < fillers; ++k) {
        static_cast<void>(level.scene.add({40.0F, 39.0F, 0.0F}, 0.0F));
    }
    static_cast<void>(level.add({40.0F, 43.6F, 0.0F}));
    REQUIRE(level.scene.brains.nowMs() % 32 == 0);
    level.call("HuTeleportNearHuman", {Value(thug.handle()), Value(1.0)});
    CHECK(thug.human().position().x == Catch::Approx(40.0F).margin(1e-4));
    return thug.human().position().y;
}

} // namespace

TEST_CASE("past 60 humans HuTeleportNearHuman tests every human near the other, the last one too",
          "[ai][scripted][crowd]") {
    // Expected: unverified, Coney's own rule past the original's 60 humans (docs/engine/crowd-rules.md#lists): the
    // list Humans_FindAhead fills for the teleport is not cut at 32, so the stander last in order shortens the point
    Level level;
    const float y = teleportPastFillers(level, 60);
    CHECK(y < 43.6F - 0.1F);
}

TEST_CASE("under the engine limits preset HuTeleportNearHuman tests the first 32 humans near the other",
          "[ai][scripted][crowd][engine-limits]") {
    // Expected: characters-script.md#teleport-near, confirmed (code): Human_TeleportNear (0x0023b138) gives
    // Humans_FindAhead (0x002274a8) a list of 32 filled in table order, so a stander past them is never tested; the
    // preset pins the lift at it (docs/guides/running-options.md#engine-limits)
    Level level;
    level.scene.brains.setEngineLimits(coney::EngineLimits::Original);
    const float y = teleportPastFillers(level, 60);
    CHECK(y == Catch::Approx(43.6F).margin(1e-4));
}

TEST_CASE("up to 60 humans HuTeleportNearHuman's list is cut at 32 with the lift as under the preset",
          "[ai][scripted][crowd]") {
    // Expected: characters-script.md#teleport-near, confirmed (code): a list of 32 (Human_TeleportNear 0x0023b138);
    // inside the original's 60 humans Coney's rule gives the same (docs/guides/conventions.md#original-limits)
    Level lifted;
    Level pinned;
    pinned.scene.brains.setEngineLimits(coney::EngineLimits::Original);
    // Player 1, the thug, 40 fillers and the stander: 43 humans.
    const float liftedY = teleportPastFillers(lifted, 40);
    const float pinnedY = teleportPastFillers(pinned, 40);
    CHECK(liftedY == pinnedY);
    CHECK(liftedY == Catch::Approx(43.6F).margin(1e-4));
}

TEST_CASE("HuDropWeapon drops only an object whose type has a kind, and an AI's falls into the world",
          "[ai][scripted]") {
    // Expected: objects.md#drop-weapon, confirmed (code): Human_DropWeapon (0x002994b8) calls Human_DropHeld
    // (0x00257f38) only when Human_GetHeldObjectKind (the held type's +0x86) is not 0
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    std::vector<double> dropped;
    level.scripted->humanHost().setHeldKind([](std::string_view type) { return type == "dyn_bat" ? 3 : 0; });
    level.scripted->humanHost().setHeldDrop([&](Brain& /*brain*/, double held) { dropped.push_back(held); });
    thug.human().script().heldObject = 70.0;
    thug.human().script().heldObjectName = "dyn_prop";
    level.call("HuDropWeapon", {Value(thug.handle())});
    CHECK(thug.human().script().heldObject == 70.0);
    CHECK(dropped.empty());
    thug.human().script().heldObjectName = "dyn_bat";
    level.call("HuDropWeapon", {Value(thug.handle())});
    CHECK(thug.human().script().heldObject == 0.0);
    CHECK(dropped == std::vector<double>{70.0});
}

TEST_CASE("HuPlaceItemInHand refuses a human in the middle of a pick-up", "[ai][scripted]") {
    // Expected: objects.md#held, confirmed (code): Human_PlaceItemInHand (0x00238540) returns NilHandle for a human
    // with held flag 0x4000 (Human_HasHeld4000 0x00228408, a pick-up playing)
    Level level;
    Brain& thug = level.add({44.0F, 40.0F, 0.0F});
    REQUIRE(thug.human().startPickUp(7.0, {44.0F, 40.8F, 0.0F}, 428));
    CHECK(level.call("HuPlaceItemInHand", {Value(thug.handle()), Value("dyn_bat")}).number() == 0.0);
    CHECK(thug.human().script().heldObject == 0.0);
}
