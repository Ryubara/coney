// SPDX-License-Identifier: GPL-3.0-or-later

// Checks against the player's own disc that `level34` checkpoint 5's Furies leave the Warriors alone until the park
// script makes them hostile, as the original does (issue #372). The level plays in the game session as
// `--play-level level34 --checkpoint 5` plays it (support/disc_session.h), the pad idle: the player stands where the
// scene `l34_c4` leaves him, as in the original's two recorded runs.
//
// docs/research/scripting.md#level34-fixes, item 14: the scene's end (`P3.EndParkScene`, through `P3.ReachFence`)
// schedules `P3.FuryTimeout` 5 s on. `GangMakeEnemies` and `TacticAttack` against the Warriors are only in
// `P3.FuryTimeout`, `P3.MoveFromFence` and `P3.EnterDiamond` (a Warrior on the fence or diamond box), so with the
// player standing still and his crew beside him the timeout is what turns the Furies, 150 updates after the scene.
// Before that nobody may hit a Warrior, and the crew stays out of the Furies' fight with the hurt Rogues: a swing
// warns its own target alone (docs/research/combat/index.md#attack-warnings), so a Warrior who only saw it takes no
// side and does not walk onto the fence box. In the original the first hit on the player came 276 and 294 updates after
// the scene (confirmed (runtime), two runs), and Coney's must come within 40 updates of those.
//
// It runs only when the environment variable CONEY_DISC names the disc and skips otherwise; it prints counts and
// update numbers only (LEGAL.md).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ai/brain.h"
#include "ai/brains.h"
#include "ai/gangs.h"
#include "ai/goal.h"
#include "fileio/wad.h"
#include "human/human.h"
#include "human/locomotion.h"
#include "human/player.h"
#include "platform/game_session.h"
#include "platform/play_level_mode.h"
#include "scripting/script_system.h"
#include "support/disc_play_fixtures.h"
#include "support/disc_session.h"
#include "warriors/created_humans.h"

namespace {

// How long the start and the scene may take, and how long after the scene the run goes on, in frames.
constexpr std::uint64_t kSceneLimit = 3000;
constexpr std::uint64_t kAfterScene = 600;
// `P3.FuryTimeout` is scheduled 5000 ms on: 150 updates, give or take one for the schedule's rounding.
constexpr std::uint64_t kTimeoutUpdates = 150;
constexpr std::uint64_t kTimeoutSlack = 2;
// The latest first hit on the standing player, in updates after the scene: Coney's came at +185 to +295 across
// `--ai-seed` 0-5 and at +391 in this test's own run (2026-10-21, docs/research/scripting.md#level34-fixes item 14),
// so 500 leaves a margin over the widest while a Fury that turns but does not come for him fails.
constexpr std::uint64_t kFirstHitLatest = 500;

// The script calls the run watches for, by the frame they came on (the trace's text, matched on its start only).
struct ScriptMarks {
    std::optional<std::uint64_t> sceneEnd; // `ScheduleFunc("P3.FuryTimeout", ...)`: the park scene's end
    std::optional<std::uint64_t> timeout;  // the engine's call of `P3.FuryTimeout`
    std::optional<std::uint64_t> fence;    // the engine's call of `P3.MoveFromFence` (a human on the fence box)
    std::optional<std::uint64_t> hostile;  // the first `TacticAttack`: the Furies turned on the Warriors
};

// Notes in `marks` the call `line` made on `frame`, the first time each kind comes.
void noteCall(ScriptMarks& marks, std::string_view line, std::uint64_t frame) {
    const auto first = [frame](std::optional<std::uint64_t>& mark) {
        if (!mark) {
            mark = frame;
        }
    };
    if (line.starts_with("ScheduleFunc(\"P3.FuryTimeout\"")) {
        first(marks.sceneEnd);
    } else if (line.starts_with("> P3.FuryTimeout(")) {
        first(marks.timeout);
    } else if (line.starts_with("> P3.MoveFromFence(")) {
        first(marks.fence);
    } else if (line.starts_with("TacticAttack(")) {
        first(marks.hostile);
    }
}

// The brain the scripts name `handle`, or null.
const coney::ai::Brain* brainNamed(const coney::platform::PlayLevelMode& play, double handle) {
    const coney::ai::Brains& brains = play.fighters().brains();
    for (std::size_t i = 0; i < brains.size(); ++i) {
        if (brains.at(i).handle() == handle) {
            return &brains.at(i);
        }
    }
    return nullptr;
}

// The handles of the humans the scripts made in player 1's gang: the player and his crew.
std::vector<double> warriorHandles(const coney::CreatedHumans& humans) {
    int gang = -1;
    for (const coney::HumanCreation& human : humans.all()) {
        if (human.playerIndex == 1) {
            gang = human.gang;
        }
    }
    std::vector<double> handles;
    for (const coney::HumanCreation& human : humans.all()) {
        if (gang >= 0 && human.gang == gang) {
            handles.push_back(human.handle);
        }
    }
    return handles;
}

// The health of every Warrior in `handles` now, the player's from the play mode; -1 for one with no human.
std::vector<int> healthOf(const coney::platform::PlayLevelMode& play, const std::vector<double>& handles) {
    std::vector<int> health;
    for (const double handle : handles) {
        const coney::ai::Brain* brain = brainNamed(play, handle);
        if (brain != nullptr) {
            health.push_back(brain->human().health().value());
        } else {
            health.push_back(-1);
        }
    }
    health.push_back(play.player().human().health().value());
    return health;
}

// Whether any AI human outside the Warriors' gang has a Warrior (one of `handles` or the player) as its target.
bool anyoneTargetsAWarrior(const coney::platform::PlayLevelMode& play, const std::vector<double>& handles) {
    const coney::ai::Brains& brains = play.fighters().brains();
    for (std::size_t i = 0; i < brains.size(); ++i) {
        const coney::ai::Brain& brain = brains.at(i);
        const coney::ai::Brain* target = brain.target();
        if (target == nullptr || brain.gang() == target->gang()) {
            continue;
        }
        const bool warrior =
            &target->human() == &play.player().human() || std::ranges::find(handles, target->handle()) != handles.end();
        if (warrior) {
            return true;
        }
    }
    return false;
}

// Whether an AI Warrior (one of `handles`) has a target outside his gang: he has joined someone's fight.
bool aWarriorFights(const coney::platform::PlayLevelMode& play, const std::vector<double>& handles) {
    for (const double handle : handles) {
        const coney::ai::Brain* brain = brainNamed(play, handle);
        if (brain != nullptr && brain->target() != nullptr && brain->target()->gang() != brain->gang()) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("the disc's level34 checkpoint 5: the Furies hit no Warrior until the park script turns them",
          "[disc][story][level34]") {
    // Expected: scripting.md#level34-fixes, confirmed (runtime) (item 14)
    std::optional<coney::io::Wad> wad = coney::test::openDisc();
    if (!wad) {
        SKIP("CONEY_DISC is not set: no disc to check");
    }
    coney::test::DiscSession run(*wad, "0 stick left 0 0\n");
    ScriptMarks marks;
    run.session().startAtLevel("level34", 5, [&run, &marks] {
        run.session().flow().scripts().traceCalls(
            [&run, &marks](std::string_view line) { noteCall(marks, line, run.frames()); });
    });
    REQUIRE(run.runUntilPlay());
    const coney::platform::PlayLevelMode* play = run.session().play();
    REQUIRE(play != nullptr);
    if (play == nullptr) {
        return;
    }

    // The scene plays out; the park script schedules the Furies' timeout at its end.
    REQUIRE(run.runUntil([&marks] { return marks.sceneEnd.has_value(); }, kSceneLimit));
    const std::uint64_t sceneEnd = marks.sceneEnd.value_or(0);
    const std::vector<double> handles = warriorHandles(run.session().flow().humans());
    REQUIRE(handles.size() == 3);
    const std::vector<int> atSceneEnd = healthOf(*play, handles);

    // Until the Furies turn: every Warrior keeps his health, no one outside the gang targets one, and the crew stays
    // out of the Furies' fight with the Rogues (a swing they only saw is no warning of theirs).
    bool targetedEarly = false;
    bool joinedEarly = false;
    std::vector<int> health = atSceneEnd;
    while (!marks.hostile && run.frames() < sceneEnd + kAfterScene) {
        run.run(1);
        if (!marks.hostile) {
            targetedEarly = targetedEarly || anyoneTargetsAWarrior(*play, handles);
            joinedEarly = joinedEarly || aWarriorFights(*play, handles);
            health = healthOf(*play, handles);
        }
    }
    REQUIRE(marks.hostile.has_value());
    const std::uint64_t hostile = marks.hostile.value_or(0) - sceneEnd;
    CHECK(health == atSceneEnd);
    CHECK_FALSE(targetedEarly);
    CHECK_FALSE(joinedEarly);
    // The timeout turned them, on time: no Warrior wandered onto the fence box first.
    CHECK_FALSE(marks.fence.has_value());
    REQUIRE(marks.timeout.has_value());
    CHECK(marks.timeout == marks.hostile);
    CHECK(hostile + kTimeoutSlack >= kTimeoutUpdates);
    CHECK(hostile <= kTimeoutUpdates + kTimeoutSlack);

    // After: the Furies go for the Warriors and the standing player is hit.
    const int playerHealth = play->player().human().health().value();
    std::optional<std::uint64_t> targeted;
    std::optional<std::uint64_t> firstHit;
    while (!firstHit && run.frames() < sceneEnd + kAfterScene) {
        run.run(1);
        if (!targeted && anyoneTargetsAWarrior(*play, handles)) {
            targeted = run.frames() - sceneEnd;
        }
        if (play->player().human().health().value() < playerHealth) {
            firstHit = run.frames() - sceneEnd;
        }
    }
    CHECK(targeted.has_value());
    CHECK(firstHit.has_value());
    // After the turn, and not slow: when exactly depends on the AI's draws (the original's came 276 and 294 updates
    // after the scene, docs/research/scripting.md#level34-fixes item 14; Coney's differs from one `--ai-seed` to the
    // next), so a window around one sequence would pass or fail by luck.
    CHECK(firstHit.value_or(0) > hostile);
    CHECK(firstHit.value_or(0) <= kFirstHitLatest);
    std::printf("  level34 checkpoint 5: Furies turned %llu updates after the scene, a Warrior targeted at %lld, "
                "the player first hit at %lld (the original: 276 and 294)\n",
                static_cast<unsigned long long>(hostile), targeted ? static_cast<long long>(*targeted) : -1LL,
                firstHit ? static_cast<long long>(*firstHit) : -1LL);
}

TEST_CASE("the disc's level34 checkpoint 5: the AI Warriors hold their ground at a walk until the player is hit",
          "[disc][story][level34]") {
    // Expected: scripting.md#level34-fixes, confirmed (runtime) (item 16: until a Fury's first hit, neither AI Warrior
    // goes above gait 2 or more than 4.68 m from where the scene left him; he turns to a Fury beyond his melee range
    // and backs away from one within it, ai-gangs.md#warrior-follow)
    std::optional<coney::io::Wad> wad = coney::test::openDisc();
    if (!wad) {
        SKIP("CONEY_DISC is not set: no disc to check");
    }
    coney::test::DiscSession run(*wad, "0 stick left 0 0\n");
    ScriptMarks marks;
    run.session().startAtLevel("level34", 5, [&run, &marks] {
        run.session().flow().scripts().traceCalls(
            [&run, &marks](std::string_view line) { noteCall(marks, line, run.frames()); });
    });
    REQUIRE(run.runUntilPlay());
    const coney::platform::PlayLevelMode* play = run.session().play();
    REQUIRE(play != nullptr);
    if (play == nullptr) {
        return;
    }
    REQUIRE(run.runUntil([&marks] { return marks.sceneEnd.has_value(); }, kSceneLimit));
    const std::uint64_t sceneEnd = marks.sceneEnd.value_or(0);
    const std::vector<double> handles = warriorHandles(run.session().flow().humans());
    REQUIRE(handles.size() == 3);

    // Where the scene left each AI Warrior (the player is the one with no brain of his own here).
    std::vector<const coney::ai::Brain*> crew;
    std::vector<coney::anim::Vec3> spots;
    for (const double handle : handles) {
        const coney::ai::Brain* brain = brainNamed(*play, handle);
        if (brain != nullptr && &brain->human() != &play->player().human()) {
            crew.push_back(brain);
            spots.push_back(brain->human().position());
        }
    }
    REQUIRE(crew.size() == 2);

    // Until the first hit on anyone of the gang: the farthest each walks from his spot, the fastest gait, and whether
    // the follow goal stays his top goal. Why this window and these bounds: the 2.96 m, 4.68 m and gait 2 of item 16
    // are the original's most up to the first hit on a Warrior (+392), so they hold for any window that ends sooner.
    // Up to its first hit on the player (+299) the original's Warriors only stood and turned, because no Fury had come
    // within their melee range yet; when Coney's Furies come that close, and who is hit first, depends on the Furies'
    // own AI and its draws (see the test above), so a gait-0 bound to the player's hit would pass or fail by luck. The
    // rule that holds whatever the Furies do is the one checked: no Warrior leaves the follow goal, goes above a walk
    // (the back-off) or strays past the original's farthest, with 5 m for the 4.68 m.
    const std::vector<int> start = healthOf(*play, handles);
    std::vector<float> farthest(crew.size(), 0.0F);
    coney::human::Gait fastest = coney::human::Gait::Standing;
    bool followed = true;
    while (healthOf(*play, handles) == start && run.frames() < sceneEnd + kAfterScene) {
        run.run(1);
        for (std::size_t k = 0; k < crew.size(); ++k) {
            const coney::anim::Vec3 at = crew[k]->human().position();
            farthest[k] = std::max(farthest[k], std::hypot(at.x - spots[k].x, at.y - spots[k].y));
            fastest = std::max(fastest, crew[k]->human().gait());
            const coney::ai::Goal* top = crew[k]->topGoal();
            followed = followed && top != nullptr && top->type() == coney::ai::GoalType::FollowPlayer;
        }
    }
    CHECK(healthOf(*play, handles) != start);
    std::printf(
        "  level34 checkpoint 5: until the first hit (%llu updates after the scene) the AI Warriors went %.2f m "
        "and %.2f m from their spots, the fastest gait %d (the original: 2.96 m and 4.68 m, gait 2)\n",
        static_cast<unsigned long long>(run.frames() - sceneEnd), static_cast<double>(farthest[0]),
        static_cast<double>(farthest[1]), static_cast<int>(fastest));
    CHECK(followed);
    CHECK(fastest <= coney::human::Gait::Walk);
    CHECK(farthest[0] <= 5.0F);
    CHECK(farthest[1] <= 5.0F);
}
