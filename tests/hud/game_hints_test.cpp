// SPDX-License-Identifier: GPL-3.0-or-later
// The game's hints that keep from repeating through the game-hint flag word (docs/research/hud-messages.md#hint-flags):
// hint 16 at a spray in level 87 and its count of finished tags, hint 22 for an objective above or below the player,
// hints 24 and 25 at a knock-down, and the word itself (the game state's through the host, or the HUD's own), on
// synthetic strings and positions.
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "animation/anim_math.h"
#include "hud/game_hints.h"
#include "hud/hud.h"
#include "hud/radar.h"
#include "support/optional_value.h"

using coney::anim::Vec3;
using coney::hud::Hud;

namespace {

// The game state's side for a test: the word and the unlocked hint ids.
struct FakeGameState {
    std::uint64_t word = 0;
    std::set<std::uint32_t> unlocked{coney::hud::kRadarPoliceHint,    coney::hud::kTagHint,
                                     coney::hud::kFirstObjectiveHint, coney::hud::kHeightHint,
                                     coney::hud::kKnockDownHint,      coney::hud::kKnockDownLastHint};

    // The host over this state (it must outlive the HUD's use of it).
    coney::hud::GameHintHost host() {
        return coney::hud::GameHintHost{
            .load = [this] { return word; },
            .store = [this](std::uint64_t value) { word = value; },
            .unlocked = [this](std::uint32_t id) { return unlocked.contains(id); },
        };
    }
};

// A HUD whose tutorial strings name themselves ("T16"), with the game's hints on and `state`'s word and unlocks.
Hud hintedHud(FakeGameState& state) {
    coney::hud::HudServices services;
    services.tutorialString = [](std::uint32_t id) { return "T" + std::to_string(id); };
    Hud hud(std::move(services));
    hud.setGameTutorialText(true);
    hud.setGameHints(state.host());
    return hud;
}

// One HUD step at `nowMs` in level `level`, the player at `player` with radar 0 on.
void stepHud(Hud& hud, std::uint64_t nowMs, int level, Vec3 player = Vec3{0.0F, 0.0F, 0.0F}) {
    coney::hud::HudFrame frame;
    frame.nowMs = nowMs;
    frame.levelNumber = level;
    frame.radar.known = true;
    frame.radar.position = player;
    hud.update(frame);
}

// The text showing in the hint box, or empty.
std::string showing(const Hud& hud) {
    return hud.hints().showing().has_value() ? coney::test::got(hud.hints().showing()).text : std::string{};
}

// The two-bit counter at `shift` of `word`.
unsigned count(std::uint64_t word, unsigned shift) {
    return static_cast<unsigned>((word >> shift) & coney::hud::kHintCountMask);
}

} // namespace

TEST_CASE("a spray in level 87 queues hint 16 until two finished tags are counted; its end withdraws it",
          "[hud][hints]") {
    // Expected: scripting.md#level87-hints, confirmed (code)
    FakeGameState state;
    Hud hud = hintedHud(state);
    stepHud(hud, 0, coney::hud::kTagHintLevel);
    // The first spray: hint 16 shows; an unfinished end withdraws it and counts nothing.
    hud.tagSprayStarted();
    CHECK(showing(hud) == "T16");
    hud.tagEnded(false);
    CHECK(showing(hud).empty());
    CHECK(count(state.word, coney::hud::kTagHintCountShift) == 0);
    // Two finished tags: hint 16 at each spray, the count 1 then 2.
    for (unsigned finished = 1; finished <= 2; ++finished) {
        hud.tagSprayStarted();
        CHECK(showing(hud) == "T16");
        hud.tagEnded(true);
        CHECK(showing(hud).empty());
        CHECK(count(state.word, coney::hud::kTagHintCountShift) == finished);
    }
    // Then no more: neither the hint nor the count moves.
    hud.tagSprayStarted();
    CHECK(showing(hud).empty());
    hud.tagEnded(true);
    CHECK(count(state.word, coney::hud::kTagHintCountShift) == 2);
}

TEST_CASE("hint 16 needs level 87, the game's hints on, no Armies level and its unlock; the end counts only behind "
          "the same gate",
          "[hud][hints]") {
    // Expected: scripting.md#level87-hints, confirmed (code)
    const auto spray = [](int level, bool hintsOn, bool unlocked) {
        FakeGameState state;
        if (!unlocked) {
            state.unlocked.erase(coney::hud::kTagHint);
        }
        Hud hud = hintedHud(state);
        hud.setGameTutorialText(hintsOn);
        stepHud(hud, 0, level);
        hud.tagSprayStarted();
        const bool shown = !showing(hud).empty();
        hud.tagEnded(true);
        return std::pair{shown, count(state.word, coney::hud::kTagHintCountShift)};
    };
    CHECK(spray(87, true, true) == std::pair{true, 1U});
    CHECK(spray(86, true, true) == std::pair{false, 0U});
    CHECK(spray(87, false, true) == std::pair{false, 0U});
    CHECK(spray(87, true, false) == std::pair{false, 0U});
}

TEST_CASE("an objective more than 1 m above or below the player within 20 m queues hint 22 once and sets bit 28",
          "[hud][hints][radar]") {
    // Expected: scripting.md#level87-hints, confirmed (code)
    FakeGameState state;
    Hud hud = hintedHud(state);
    Vec3 objective{5.0F, 5.0F, 1.0F};
    hud.setRadarLocator([&objective](double) -> std::optional<Vec3> { return objective; });
    hud.radar().blips[1.0] = coney::hud::RadarBlip{.type = 10};
    // Exactly 1 m up is level: nothing.
    stepHud(hud, 0, 87);
    CHECK(showing(hud).empty());
    CHECK((state.word & coney::hud::kHeightHintFlag) == 0);
    // 20 m away on the ground (|dx| + |dy|) is far: nothing.
    objective = Vec3{12.0F, 8.0F, 3.0F};
    stepHud(hud, 33, 87);
    CHECK(showing(hud).empty());
    // 2 m up and near: hint 22, and the flag.
    objective = Vec3{5.0F, 5.0F, 2.0F};
    stepHud(hud, 66, 87);
    CHECK(showing(hud) == "T22");
    CHECK((state.word & coney::hud::kHeightHintFlag) != 0);
    // Below, later: never again.
    hud.hints().clearShowing();
    objective = Vec3{5.0F, 5.0F, -3.0F};
    stepHud(hud, 99, 87);
    CHECK(showing(hud).empty());
    CHECK(hud.hints().queued().empty());
}

TEST_CASE("hint 22 is only for a mission objective, and a locked hint or hints off leave its flag clear",
          "[hud][hints][radar]") {
    // Expected: scripting.md#level87-hints, confirmed (code)
    const auto run = [](int type, bool hintsOn, bool unlocked, int level) {
        FakeGameState state;
        if (!unlocked) {
            state.unlocked.erase(coney::hud::kHeightHint);
        }
        Hud hud = hintedHud(state);
        hud.setGameTutorialText(hintsOn);
        hud.setRadarLocator([](double) -> std::optional<Vec3> { return Vec3{0.0F, 3.0F, 4.0F}; });
        hud.radar().blips[1.0] = coney::hud::RadarBlip{.type = type};
        stepHud(hud, 0, level);
        return std::pair{showing(hud) == "T22", (state.word & coney::hud::kHeightHintFlag) != 0};
    };
    CHECK(run(10, true, true, 87) == std::pair{true, true});
    CHECK(run(1, true, true, 87) == std::pair{false, false});
    CHECK(run(10, false, true, 87) == std::pair{false, false});
    CHECK(run(10, true, false, 87) == std::pair{false, false});
    // An Armies of the Night level.
    CHECK(run(10, true, true, 61) == std::pair{false, false});
}

TEST_CASE("knock-downs with the hint box empty give hint 24, 24, then 25, then nothing", "[hud][hints]") {
    // Expected: scripting.md#level87-hints, confirmed (code)
    FakeGameState state;
    Hud hud = hintedHud(state);
    stepHud(hud, 0, 80);
    for (const char* expected : {"T24", "T24", "T25"}) {
        hud.playerKnockedDown();
        CHECK(showing(hud) == expected);
        hud.hints().clearShowing();
    }
    CHECK(count(state.word, coney::hud::kKnockDownCountShift) == 3);
    hud.playerKnockedDown();
    CHECK(showing(hud).empty());
    CHECK(count(state.word, coney::hud::kKnockDownCountShift) == 3);
}

TEST_CASE("no knock-down hint while the hint box shows a text, and a locked hint neither shows nor counts",
          "[hud][hints]") {
    // Expected: scripting.md#level87-hints, confirmed (code)
    FakeGameState state;
    Hud hud = hintedHud(state);
    stepHud(hud, 0, 80);
    // A script's text showing: nothing, the counter unmoved.
    hud.hints().queue("lesson", 1);
    hud.playerKnockedDown();
    CHECK(showing(hud) == "lesson");
    CHECK(hud.hints().queued().empty());
    CHECK(count(state.word, coney::hud::kKnockDownCountShift) == 0);
    hud.hints().clearShowing();
    // Hint 25 locked: 24, 24, then nothing, the counter left at 2.
    state.unlocked.erase(coney::hud::kKnockDownLastHint);
    for (int i = 0; i < 2; ++i) {
        hud.playerKnockedDown();
        CHECK(showing(hud) == "T24");
        hud.hints().clearShowing();
    }
    hud.playerKnockedDown();
    CHECK(showing(hud).empty());
    CHECK(count(state.word, coney::hud::kKnockDownCountShift) == 2);
    // Hint 24 locked on a fresh word: nothing at all.
    FakeGameState locked;
    locked.unlocked.erase(coney::hud::kKnockDownHint);
    Hud other = hintedHud(locked);
    stepHud(other, 0, 80);
    other.playerKnockedDown();
    CHECK(showing(other).empty());
    CHECK(locked.word == 0);
}

TEST_CASE("the first bonus objective's hint 0x15 and the police hint keep their once-flags in the game's word",
          "[hud][hints]") {
    // Expected: hud-messages.md#hint-flags, confirmed (code)
    // Hint 0x15 locked: a bonus objective gives nothing and leaves the bit clear.
    FakeGameState lockedBonus;
    lockedBonus.unlocked.erase(coney::hud::kFirstObjectiveHint);
    Hud locked = hintedHud(lockedBonus);
    stepHud(locked, 0, 98);
    locked.setObjective(1, "bonus", 0, false, 8000);
    CHECK(showing(locked).empty());
    CHECK(lockedBonus.word == 0);
    FakeGameState state;
    Hud hud = hintedHud(state);
    stepHud(hud, 0, 98);
    // A silent set gives no hint (HUD_SetObjective returns before it).
    hud.setObjective(1, "quiet", 0, true, 8000);
    CHECK(showing(hud).empty());
    CHECK(state.word == 0);
    hud.setObjective(1, "bonus", 0, false, 8000);
    CHECK(showing(hud) == "T21");
    CHECK(state.word == coney::hud::kFirstObjectiveHintFlag);
    // A word that already has the police flag: no police hint, whatever the radar sees.
    hud.hints().clearShowing();
    state.word |= coney::hud::kPoliceHintFlag;
    hud.setRadarLocator([](double) -> std::optional<Vec3> { return Vec3{0.0F, 10.0F, 0.0F}; });
    hud.setRadarBrainLookup([](double) -> std::optional<int> { return 1; });
    hud.radar().blips[1.0] = coney::hud::RadarBlip{.type = 8};
    stepHud(hud, 33, 98);
    CHECK(showing(hud).empty());
    // A HUD with no game state keeps a word of its own: the police hint once, its flag there.
    coney::hud::HudServices services;
    services.tutorialString = [](std::uint32_t id) { return "T" + std::to_string(id); };
    Hud guest(std::move(services));
    guest.setGameTutorialText(true);
    guest.setRadarLocator([](double) -> std::optional<Vec3> { return Vec3{0.0F, 10.0F, 0.0F}; });
    guest.setRadarBrainLookup([](double) -> std::optional<int> { return 1; });
    guest.radar().blips[1.0] = coney::hud::RadarBlip{.type = 8};
    stepHud(guest, 0, 98);
    CHECK(showing(guest) == "T8");
    CHECK(guest.gameHintFlags() == coney::hud::kPoliceHintFlag);
    // The level's end keeps it (the game state outlives the level).
    guest.levelShutDown();
    CHECK(guest.gameHintFlags() == coney::hud::kPoliceHintFlag);
}
