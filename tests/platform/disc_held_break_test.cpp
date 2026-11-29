// SPDX-License-Identifier: GPL-3.0-or-later

// Checks against the player's own disc that a bat in the player's hand wears out on his hits and breaks there
// (issue #1745, docs/research/objects.md#held-break), in a level as `coney --play-level level99` plays it
// (support/disc_session.h): the combat tutorial's sparring set-up sends the three sparring Warriors at the player, who
// is given a `dyn_bat` (`HuPlaceItemInHand`; its first counter 6) and taps square every 12 updates. In the original
// each of the bat's hits on a human takes one from that counter (`OverheadWeapon_ContactDamage` `0x003932c8`), and the
// hit that leaves it at 0 drops the bat and breaks it (`WorldObject_Break` `0x00393e20`, `MeleeWeapon_Break`
// `0x003fd600`): at runtime six hits on a civilian broke a `dyn_bat`, the hand empty from the sixth (run
// r-20261129-held-bat-wear). So the hand holds the bat through five landed hits and is empty, the bat's anim set gone,
// from the sixth; the bat's object is gone the step after. The break reads the bat's place after the drop
// (`MeleeWeapon_Break` reads it when `WorldObject_Break`'s message 1 arrives, after `Human_DropHeld`, which may pull it
// in to his capsule radius less 0.01 m), so it breaks where the drop left it. It runs only when the environment
// variable CONEY_DISC names the disc and skips otherwise; it prints counts only (LEGAL.md).

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "animation/anim_math.h"
#include "fileio/wad.h"
#include "gamemodes/gameplay_mode.h"
#include "human/fighter.h"
#include "human/human.h"
#include "human/player.h"
#include "human/script_state.h"
#include "platform/game_session.h"
#include "platform/play_level_mode.h"
#include "scripting/lua_value.h"
#include "scripting/script_system.h"
#include "support/disc_play_fixtures.h"
#include "support/disc_session.h"
#include "warriors/created_humans.h"
#include "world_objects/object_services.h"
#include "world_objects/spawn_records.h"

namespace {

// The play frames: the intro skipped with cross at 100, the sparring set-up called at kSetUpAt, the bat given at
// kArmAt, square tapped every kTapEvery from kFirstTap, and the run watched until kEnd.
constexpr std::uint64_t kSetUpAt = 300;
constexpr std::uint64_t kArmAt = 320;
constexpr std::uint64_t kFirstTap = 400;
constexpr std::uint64_t kTapEvery = 12;
constexpr std::uint64_t kEnd = 3000;
// The AI's seed (`--ai-seed`), as the `level99-bat-break` clips scenario plays it: the sparring Warriors stand to his
// swings often enough for six hits before the checkpoint changes (at about frame 2650, which drops what he holds).
constexpr std::uint32_t kAiSeed = 4;
// The bat: its type, its anim set, and the hits on humans its first counter allows (`CfgObj`'s 4th argument).
constexpr const char* kBat = "dyn_bat";
constexpr int kBatSet = 3;
constexpr int kBatHits = 6;
// Coney's drop pulls a dropped object back across the ground to within this of his feet, on his scale
// (play_level_objects.cpp's kDropReach less kDropReachLess; the original's pull-back to his capsule radius less 0.01
// m).
constexpr float kDropReach = 0.35F;
constexpr float kDropReachLess = 0.01F;

// The pad script: cross skips the intro, then square every kTapEvery frames to the end.
std::string padScript() {
    std::string text = "100 tap cross\n";
    for (std::uint64_t frame = kFirstTap; frame < kEnd; frame += kTapEvery) {
        text += std::to_string(frame) + " tap square\n";
    }
    return text;
}

// What the run saw.
struct BreakRun {
    int hitsHeld = 0;              // hits the player landed with the bat in hand
    std::optional<int> brokeOnHit; // the landed hit whose step emptied the hand
    bool setAfter = true;          // the fighter still had the bat's anim set after
    bool objectAfter = true;       // the bat's spawn record still stood after
    float brokeFromFeet = -1.0F;   // how far across the ground from his feet the bat broke
    float reach = 0.0F;            // how far across the ground the drop leaves an object, on his scale
};

} // namespace

TEST_CASE("the disc's level99: a dyn_bat in the player's hand breaks on his sixth hit on a human",
          "[disc][story][combat]") {
    // Expected: objects.md#held-break, confirmed (runtime), run r-20261129-held-bat-wear
    std::optional<coney::io::Wad> wad = coney::test::openDisc();
    if (!wad) {
        SKIP("CONEY_DISC is not set: no disc to check");
    }
    coney::test::DiscSession run(*wad, padScript());
    run.session().flow().setAiSeed(kAiSeed);
    run.session().startAtLevel("level99", 1);
    REQUIRE(run.runUntilPlay());
    REQUIRE(run.runToPlayFrame(kSetUpAt));
    coney::platform::PlayLevelMode* play = run.session().play();
    REQUIRE(play != nullptr);

    // The sparring lesson's set-up, as its disc test calls it: the fence Warriors, then the scene that sends the three
    // sparring Warriors at the player.
    coney::script::ScriptSystem& scripts = run.session().flow().scripts();
    REQUIRE(scripts.call("AddFenceWarriors1"));
    REQUIRE(scripts.call("P1.SetupWarriors"));
    REQUIRE(run.runToPlayFrame(kArmAt));

    // The bat given as the scripts give objects (`HuPlaceItemInHand`, as global.lua does); the next steps make it in
    // his hand and give the fighter its anim set.
    const coney::HumanCreation* cast = run.session().flow().humans().player(1);
    REQUIRE(cast != nullptr);
    const std::array<coney::script::Value, 2> args{coney::script::Value(cast->handle), coney::script::Value(kBat)};
    REQUIRE(scripts.callResults("HuPlaceItemInHand", args).has_value());
    run.run(2);
    auto& player = const_cast<coney::human::Player&>(play->player());
    const double bat = player.human().script().heldObject;
    REQUIRE(bat != coney::world_objects::kNoObject);
    REQUIRE(player.human().fighter().animSet() == kBatSet);

    BreakRun result;
    int landed = player.human().fighter().hitsLanded();
    while (run.playFrames() < kEnd && !result.brokeOnHit) {
        run.run(1);
        const int now = player.human().fighter().hitsLanded();
        result.hitsHeld += now - landed;
        landed = now;
        if (player.human().script().heldObject == coney::world_objects::kNoObject) {
            result.brokeOnHit = result.hitsHeld;
            // Where it broke: its record's place, written by the break, against his feet.
            if (const coney::world_objects::SpawnRecord* broke = run.session().flow().spawnRecords().find(bat)) {
                const coney::anim::Vec3 feet = player.human().position();
                result.brokeFromFeet = std::hypot(broke->position[0] - feet.x, broke->position[1] - feet.y);
            }
            result.reach = (kDropReach * player.human().scale()) - kDropReachLess;
        }
    }
    run.run(2);
    result.setAfter = player.human().fighter().animSet() == kBatSet;
    const coney::world_objects::SpawnRecord* left = run.session().flow().spawnRecords().find(bat);
    result.objectAfter = left != nullptr && !left->removed;
    std::printf("held bat: %d hits landed in hand, broke on hit %d, anim set kept %d, object kept %d\n",
                result.hitsHeld, result.brokeOnHit.value_or(-1), static_cast<int>(result.setAfter),
                static_cast<int>(result.objectAfter));
    REQUIRE(result.brokeOnHit.has_value());
    CHECK(result.brokeOnHit == kBatHits);
    CHECK_FALSE(result.setAfter);
    CHECK_FALSE(result.objectAfter);
    CHECK(result.brokeFromFeet >= 0.0F);
    CHECK(result.brokeFromFeet <= result.reach + 0.001F);
}
