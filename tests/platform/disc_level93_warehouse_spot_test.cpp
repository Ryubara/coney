// SPDX-License-Identifier: GPL-3.0-or-later

// Checks against the player's own disc that the AI's spot test (docs/research/ai-brain-types.md#spotting) spots the
// player in play: `level93` (mission 10) checkpoint 2, the warehouse's second Destroyer group (`WarehouseDestroyers2`,
// hanging out east of the warehouse and facing south), with player 1 put about 8 m south of it once the level has
// faded in, as the `level93-warehouse-spot` clips scenario puts him (tools/clips/level93-warehouse-spot.toml). A member
// sees him, the gang's first spot is noted (`+0xd1`), and the event 10 the spotter is sent runs the chapter's
// message-10 handler, which confronts him and clears itself (`GangSetMsgHandler(gang, 10, nil)`). The level plays in
// the game session as `--play-level level93` plays it (support/disc_session.h), its opening scene skipped with the pad.
// It runs only when the environment variable CONEY_DISC names the disc and skips otherwise; it prints counts only
// (LEGAL.md).

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "ai/brain.h"
#include "ai/brains.h"
#include "ai/gangs.h"
#include "fileio/wad.h"
#include "human/place.h"
#include "platform/game_session.h"
#include "platform/play_level_mode.h"
#include "support/disc_play_fixtures.h"
#include "support/disc_session.h"

namespace {

// The pad: cross every second skips the opening scene, then nothing (the clips scenario's input).
constexpr std::string_view kPad = "30 tap cross\n60 tap cross\n90 tap cross\n120 tap cross\n150 tap cross\n"
                                  "180 tap cross\n";
// The frame of play player 1 is put near the group: the level has faded in.
constexpr std::uint64_t kTeleportAt = 620;
// The frame of play the group is looked at: 10 s later, past the spot (frame 743 in the clips scenario's event log)
// and past the confront the group's own range starts without it (frame 758).
constexpr std::uint64_t kLookAt = 920;
// Where player 1 is put: about 8 m south of the group's hang-out flag `fHangWarehouseDestroyers2` (398.7, 152.5).
constexpr coney::anim::Vec3 kNearGroup{393.0F, 144.0F, 0.3F};
// The group the chapter's message-10 handler is set on, and the message.
constexpr std::string_view kGroup = "WarehouseDestroyers2";
constexpr int kSpotMessage = 10;

// The gang named `name`, or null.
const coney::ai::Gang* gangNamed(const coney::ai::Gangs& gangs, std::string_view name) {
    for (std::size_t id = 0; id < coney::ai::kGangSlots; ++id) {
        const coney::ai::Gang* gang = gangs.find(static_cast<int>(id));
        if (gang != nullptr && gang->name() == name) {
            return gang;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("the disc's level93 checkpoint 2: the warehouse Destroyers spot player 1 and their handler runs",
          "[disc][story][spot]") {
    // Expected: ai-brain-types.md#spotting, Brain_SpotPlayers 0x0028ac80 confirmed (code); the handler's answer
    // inferred from the chapter's script
    std::optional<coney::io::Wad> wad = coney::test::openDisc();
    if (!wad) {
        SKIP("CONEY_DISC is not set: no disc to check");
    }
    coney::test::DiscSession run(*wad, kPad);
    run.session().startAtLevel("level93", 2);
    REQUIRE(run.runUntilPlay());
    REQUIRE(run.runToPlayFrame(kTeleportAt));
    coney::platform::PlayLevelMode* play = run.session().play();
    REQUIRE(play != nullptr);
    const coney::ai::Gang* before = gangNamed(play->fighters().brains().gangs(), kGroup);
    REQUIRE(before != nullptr);
    // Before he comes near, the group has spotted nobody and its handler waits.
    CHECK_FALSE(before->spottedPlayer());
    CHECK(before->handler(kSpotMessage) == "WarehouseDestroyerTalk1");

    play->teleport(coney::human::Place{.name = "near the group", .feet = kNearGroup, .headingDegrees = 0.0F});
    REQUIRE(run.runToPlayFrame(kLookAt));
    const coney::ai::Gang* group = gangNamed(play->fighters().brains().gangs(), kGroup);
    REQUIRE(group != nullptr);
    std::size_t seen = 0;
    for (const coney::ai::Brain* member : group->members()) {
        if (member != nullptr && member->hasSeenPlayer(0)) {
            ++seen;
        }
    }
    std::printf("  level93 warehouse: %zu of %zu members have seen player 1, gang spotted %d, handler 10 %s\n", seen,
                group->members().size(), group->spottedPlayer() ? 1 : 0,
                group->handler(kSpotMessage).empty() ? "cleared" : "still set");
    CHECK(seen > 0);
    CHECK(group->spottedPlayer());
    // The handler ran on the spot's event 10 and cleared itself.
    CHECK(group->handler(kSpotMessage).empty());
}
