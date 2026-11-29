// SPDX-License-Identifier: GPL-3.0-or-later

// Checks against the player's own disc that a thrown object meets the human it flies into and deals
// `ThrownObject_HitHuman`'s hit (issues #1477 and #1572; docs/research/combat-throws.md#object-hits). In `level34`
// checkpoint 1 (as `--play-level level34 --checkpoint 1` plays it, support/disc_session.h) player 1 is given a bottle
// (`HuPlaceItemInHand`, as global.lua gives objects), stood 3 m from Snow of his own gang facing her, and throws it
// with square. Snow is his friend, so the hit is negated with the hurt flag off: she takes no health. It runs only when
// the environment variable CONEY_DISC names the disc and skips otherwise; it prints counts only (LEGAL.md).

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <format>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ai/brain.h"
#include "ai/brains.h"
#include "fileio/wad.h"
#include "gamemodes/gameplay_mode.h"
#include "human/fighter.h"
#include "human/human.h"
#include "human/place.h"
#include "human/script_state.h"
#include "platform/game_session.h"
#include "platform/play_level_mode.h"
#include "scripting/lua_value.h"
#include "scripting/script_system.h"
#include "support/disc_play_fixtures.h"
#include "support/disc_session.h"
#include "support/live_pad.h"
#include "warriors/created_humans.h"

namespace {

// The frame of play the opening scene is skipped at, and the one the throw is set up at.
constexpr std::uint64_t kSkipAt = 100;
constexpr std::uint64_t kSetUpAt = 300;
// How far from Snow player 1 stands, metres, and how long the throw is given, frames.
constexpr float kApart = 3.0F;
constexpr std::uint64_t kThrowFrames = 90;
// A thrown_weapon of anim set 5 the objects file defines (docs/research/objects.md#throws): its CfgObj damage
// (+0x58) is 60, dealt negated to a friend.
constexpr int kBottleDamage = 60;
const std::string kBottle = "dyn_beerbottle";

// The brain of the human the scripts gave `handle`; null for none.
coney::ai::Brain* brainOf(coney::test::DiscSession& run, double handle) {
    const coney::ai::Brains* brains = run.session().gameplay().brains();
    if (brains == nullptr) {
        return nullptr;
    }
    auto& all = const_cast<coney::ai::Brains&>(*brains);
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all.at(i).handle() == handle) {
            return &all.at(i);
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("the disc's level34 checkpoint 1: a bottle player 1 throws at a friend hits her but takes no health",
          "[disc][story][object-hit]") {
    // Expected: combat-throws.md#object-hits, confirmed (code) at ThrownObject_HitHuman 0x00392b88 (a friend's hit is
    // negated with Human_DealDamage's fifth argument 0) and Human_ApplyPendingDamage 0x00265f70 (a negative hit takes
    // no health); confirmed (runtime), run r-20261128-level34-looters-friend-hits, for an AI thrower.
    std::optional<coney::io::Wad> wad = coney::test::openDisc();
    if (!wad) {
        SKIP("CONEY_DISC is not set: no disc to check");
    }
    coney::test::LivePad pad;
    pad.play(std::format("{} tap cross\n", kSkipAt));
    coney::test::DiscSession run(*wad, pad);
    run.session().startAtLevel("level34", 1);
    REQUIRE(run.runUntilPlay());
    while (run.playFrames() < kSetUpAt) {
        run.run(1);
    }
    const coney::CreatedHumans& humans = run.session().flow().humans();
    const coney::HumanCreation* player = humans.player(1);
    REQUIRE(player != nullptr);
    const coney::HumanCreation* snowMade = nullptr;
    for (const coney::HumanCreation& made : humans.all()) {
        snowMade = snowMade == nullptr && made.name == "Snow" && made.gang == player->gang ? &made : snowMade;
    }
    REQUIRE(snowMade != nullptr);
    coney::ai::Brain* snow = brainOf(run, snowMade->handle);
    REQUIRE(snow != nullptr);

    // The bottle in player 1's hand, then player 1 3 m south of Snow facing her, and square.
    coney::script::ScriptSystem& scripts = run.session().flow().scripts();
    const std::array<coney::script::Value, 2> args{coney::script::Value(player->handle), coney::script::Value(kBottle)};
    const std::optional<std::vector<coney::script::Value>> given = scripts.callResults("HuPlaceItemInHand", args);
    REQUIRE(given.has_value());
    run.run(2);
    coney::platform::PlayLevelMode* mode = run.session().play();
    REQUIRE(mode != nullptr);
    const coney::anim::Vec3 at = snow->human().position();
    mode->teleport(coney::human::Place{.name = "throw", .feet = {at.x, at.y - kApart, at.z}, .headingDegrees = 0.0F});
    const int healthBefore = snow->human().fighter().health().value();
    pad.play(std::format("{} tap square\n", run.playFrames() + 2));
    const std::uint64_t thrownAt = run.playFrames();
    std::optional<std::string> hit;
    while (!hit && run.playFrames() < thrownAt + kThrowFrames) {
        run.run(1);
        for (const std::string& line : run.log()) {
            if (line.starts_with("objects: flying object ") && line.find(" hit human ") != std::string::npos) {
                hit = line;
            }
        }
    }
    std::printf("  level34 checkpoint 1: %s; Snow's health %d before, %d after\n",
                hit ? hit->substr(0, hit->size() - 1).c_str() : "no flying object hit a human", healthBefore,
                snow->human().fighter().health().value());
    REQUIRE(hit.has_value());
    // NOLINTBEGIN(bugprone-unchecked-optional-access): the REQUIRE above ends the test when empty, which clang-tidy
    // does not see.
    CHECK(hit->find(std::format(" hit human {:.0f} for -{}", snowMade->handle, kBottleDamage)) != std::string::npos);
    CHECK(hit->find("(a friend: no hurt)") != std::string::npos);
    // NOLINTEND(bugprone-unchecked-optional-access)
    CHECK(snow->human().fighter().health().value() == healthBefore);
}
