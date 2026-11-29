// SPDX-License-Identifier: GPL-3.0-or-later

// Checks against the player's own disc that `level5`'s two fights play to their ends as `--play-level level5
// --checkpoint N` plays them, headless, driven by the pad alone: after the chapter's scene the player walks up to the
// nearest foe still standing (the left stick at 50 %) until one is within 2.5 m and attacks (square, pressed only
// while one is that near), the stick still held toward that foe so the attack's target search aims at him.
// - Checkpoint 2, the bar: once every Hurricane of both bar gangs is down their gangs' message 18 runs `BarCleared`,
//   the scene `l5_c5` plays and its end sets checkpoint 3; on the way a Hurricane's own enemy scan lists the player.
// - Checkpoint 4, the boss fight: `TacticBossScenarioA` takes Diego and Vargas through three stages and its last
//   callback ends the mission (`HUDLaunchMissionComplete`).
// See docs/research/scripting.md#level5. They run only when the environment variable CONEY_DISC names the disc and
// skip otherwise; they print counts and positions only (LEGAL.md).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL_stdinc.h>
#include <catch2/catch_test_macros.hpp>

#include "ai/ai_config.h"
#include "ai/ai_humans.h"
#include "ai/brains.h"
#include "characters/character_types.h"
#include "core/error.h"
#include "core/game_random.h"
#include "core/game_timer.h"
#include "core/input_script.h"
#include "core/pad.h"
#include "core/pads.h"
#include "fileio/disc.h"
#include "fileio/executable.h"
#include "fileio/wad.h"
#include "gamemodes/game_mode_stack.h"
#include "gamemodes/gameplay_mode.h"
#include "gamemodes/level_start.h"
#include "human/human.h"
#include "human/player.h"
#include "platform/play_level_mode.h"
#include "platform/render_engine.h"
#include "scenes/scene_disc.h"
#include "scenes/scene_list.h"
#include "scenes/scene_player.h"
#include "scripting/config_strings.h"
#include "scripting/script_system.h"
#include "world/sector_budget.h"

namespace {

// The frame the fight starts on (the chapter's scene is over by then).
constexpr std::uint64_t kFightFrom = 600;
// The stick's reach while walking up to a foe, and how often the walk is aimed again and square tapped.
constexpr int kWalkPercent = 50;
constexpr std::uint64_t kAimEvery = 40;
constexpr std::uint64_t kTapEvery = 10;
// Within this distance (metres) of the nearest foe the player presses square, the stick still toward that foe.
constexpr float kFightRange = 2.5F;
// A preferred foe standing within this distance (metres) of the player is fought before a nearer one.
constexpr float kPreferRange = 6.0F;
// With blocking on, R1 is held on every frame square is not pressed while a standing foe holding an attacker's place on
// player 1 is within this distance (metres).
constexpr float kBlockRange = 3.0F;

// The disc named by CONEY_DISC, opened; nothing when it is not set.
std::optional<coney::io::Wad> openDisc() {
    const char* discPath = SDL_getenv("CONEY_DISC");
    if (discPath == nullptr || *discPath == '\0') {
        return std::nullopt;
    }
    auto disc = coney::io::Disc::open(discPath);
    REQUIRE(disc.has_value());
    auto wad = coney::io::Wad::open(std::move(*disc));
    REQUIRE(wad.has_value());
    return wad ? std::optional<coney::io::Wad>(std::move(*wad)) : std::nullopt;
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

// Player 1's brain in `play`, or null.
const coney::ai::Brain* playerBrainOf(const coney::platform::PlayLevelMode& play) {
    const coney::ai::Brains& brains = play.fighters().brains();
    for (std::size_t i = 0; i < brains.size(); ++i) {
        if (brains.at(i).type() == coney::ai::BrainType::Player) {
            return &brains.at(i);
        }
    }
    return nullptr;
}

// The pad until `lastFrame`: from kFightFrom on, every kAimEvery frames a `steer` line toward the point (0, 0), which
// the fight's steer source places on the nearest foe standing, and square tapped every kTapEvery frames.
std::string fightScript(std::uint64_t lastFrame) {
    std::string script = "0 stick left 0 0\n";
    for (std::uint64_t frame = kFightFrom; frame < lastFrame; frame += kTapEvery) {
        if ((frame - kFightFrom) % kAimEvery == 0) {
            script += std::to_string(frame) + " steer " + std::to_string(kWalkPercent) + " 0,0\n";
        }
        script += std::to_string(frame) + " tap square\n";
    }
    return script;
}

// The script's pad with square let through only while `allowed` says so, and R1 (block) held on the frames without
// square while `block` (none: never) says so.
class FightPad final : public coney::InputSource {
  public:
    FightPad(coney::ScriptedInput& script, std::function<bool()> allowed, std::function<bool()> block)
        : m_script(script), m_allowed(std::move(allowed)), m_block(std::move(block)) {}

    // The script's samples, port 1's square taken out when it is not allowed and R1 held when `block` says so.
    [[nodiscard]] coney::PortSamples sample(std::uint64_t frame) override {
        coney::PortSamples samples = m_script.sample(frame);
        if (!m_allowed()) {
            samples[0].buttons = static_cast<std::uint16_t>(samples[0].buttons & ~coney::pad::kSquare);
            samples[0].pressure[static_cast<std::size_t>(coney::pad::Pressure::Square)] = 0;
        }
        if (m_block && (samples[0].buttons & coney::pad::kSquare) == 0 && m_block()) {
            samples[0].buttons = static_cast<std::uint16_t>(samples[0].buttons | coney::pad::kR1);
            samples[0].pressure[static_cast<std::size_t>(coney::pad::Pressure::R1)] = 0xff;
        }
        return samples;
    }

  private:
    coney::ScriptedInput& m_script;
    std::function<bool()> m_allowed;
    std::function<bool()> m_block;
};

// What a fight's run found.
struct FightRun {
    std::uint64_t frame = 0;     // the frame the run stopped on
    std::size_t foes = 0;        // the most humans the run counted as foes at once
    int standing = 0;            // of those, the ones with health left at the end
    int health = 0;              // player 1's health at the end
    std::uint64_t errors = 0;    // the scripts' errors
    std::uint64_t firstSeen = 0; // the first frame a foe listed player 1 as an enemy (his scan, unit 1); 0 for never
};

// Plays `level5` at `checkpoint` as --play-level does, the pad fighting every human whose name starts with one of
// `foes`, those starting with `prefer` (none when empty) first while one stands within kPreferRange, until `done` holds
// or `lastFrame`. With `block`, player 1 blocks between his strikes while a foe swinging at him is near (kBlockRange).
// The log is shown when `done` never held.
FightRun playFight(const coney::io::Wad& wad, int checkpoint, std::vector<std::string_view> foes,
                   std::string_view prefer, std::uint64_t lastFrame,
                   const std::function<bool(coney::LevelScripts&)>& done, bool block = false) {
    FightRun run;
    auto engine = coney::platform::RenderEngine::start(coney::platform::RenderBackend::Null, {});
    REQUIRE(engine.has_value());
    coney::platform::RenderEngine& renderer = **engine;
    coney::world::SectorBudget budget(coney::world::kSectorPoolSize);
    std::vector<std::string> log;
    const auto print = [&log](std::string_view line) { log.emplace_back(line); };

    // The scripts as --play-level runs them, with the game's random table.
    coney::LevelScriptOptions options;
    std::vector<std::uint32_t> table;
    if (auto words = coney::io::readExecutableWords(wad.disc(), coney::GameRandom::kExecutableName,
                                                    coney::GameRandom::kTableAddress, coney::GameRandom::kTableSize)) {
        table = std::move(*words);
        options.randomTable = table;
    }
    coney::LevelScripts scripts(coney::script::wadScriptSource(wad), "level5", checkpoint, print, options);
    coney::GameplayMode::LevelLoader loader =
        [&renderer, &wad, &budget, &scripts,
         &print](const coney::LevelStart& start,
                 const coney::ScriptedCast& cast) -> std::expected<std::unique_ptr<coney::GameMode>, coney::Error> {
        std::optional<coney::human::PlayerStart> playerStart;
        coney::platform::PlayerSetup setup;
        setup.ai = coney::ai::aiConfigFrom(scripts.recorded());
        setup.types = coney::characters::CharacterTypes::fromRecorded(scripts.recorded());
        if (start.player) {
            const coney::HumanCreation& player = *start.player;
            const std::array<float, 3> p =
                player.teleported ? player.teleported->position : player.position.value_or(std::array<float, 3>{});
            playerStart = coney::human::PlayerStart{
                .position = coney::anim::Vec3{p[0], p[1], p[2]},
                .headingDegrees = player.teleported ? player.teleported->headingDegrees : player.headingDegrees};
            setup.model = player.model.empty() ? std::string(coney::human::kPlayerModel) : player.model;
            setup.type = player.type;
            setup.snapToGround = !player.teleported;
        }
        auto mode = coney::platform::PlayLevelMode::create(renderer, wad, start.level, budget, print, playerStart,
                                                           setup, &cast);
        if (!mode) {
            return std::unexpected(std::move(mode.error()));
        }
        (*mode)->useHud(scripts.hud());
        return std::unique_ptr<coney::GameMode>(std::move(*mode));
    };
    auto sceneList = coney::scenes::loadSceneList(wad);
    REQUIRE(sceneList.has_value());
    coney::GameplayMode gameplay(renderer, scripts.scripts(), scripts.context(), scripts.state(), scripts.humans(),
                                 scripts.flags(), scripts.recorded(), std::move(loader), print);
    gameplay.setLevel("level5");
    gameplay.setSceneMaker([&wad, &sceneList] {
        return std::make_unique<coney::scenes::SceneSystem>(*sceneList, coney::scenes::wadSceneSource(wad),
                                                            coney::scenes::SceneSystem::ScriptCall{});
    });

    auto events = coney::parseInputScript(fightScript(lastFrame));
    REQUIRE(events.has_value());
    coney::ScriptedInput pad(std::move(*events));
    const auto play = [&gameplay] { return dynamic_cast<const coney::platform::PlayLevelMode*>(gameplay.level()); };
    // The foes made so far (a stage may make more), looked up afresh on each use.
    // With `preferred`, only the foes whose name starts with `prefer`.
    const auto foeBrains = [&scripts, &foes, prefer](const coney::platform::PlayLevelMode& level,
                                                     bool preferred = false) {
        std::vector<const coney::ai::Brain*> found;
        for (const coney::HumanCreation& human : scripts.humans().all()) {
            if (preferred && (prefer.empty() || !std::string_view(human.name).starts_with(prefer))) {
                continue;
            }
            for (const std::string_view prefix : foes) {
                if (std::string_view(human.name).starts_with(prefix)) {
                    if (const coney::ai::Brain* brain = brainNamed(level, human.handle); brain != nullptr) {
                        found.push_back(brain);
                    }
                    break;
                }
            }
        }
        return found;
    };
    // The foe to fight, where player 1's feet are: one holding an active-attacker place on him first (the man swinging
    // at him, as a player fights; waiting ones keep their band 4-4.75 m off,
    // docs/research/ai-fights.md#fight-reposition), else the nearest foe still standing, a preferred one within
    // kPreferRange before any other.
    const auto nearestFoe = [&play, &foeBrains]() -> std::optional<coney::anim::Vec3> {
        const coney::platform::PlayLevelMode* level = play();
        if (level == nullptr) {
            return std::nullopt;
        }
        const coney::anim::Vec3 feet = level->playerFeet();
        const coney::ai::Brain* self = playerBrainOf(*level);
        const auto nearestOf = [&feet, self](const std::vector<const coney::ai::Brain*>& brains,
                                             bool attackersOnly = false) {
            std::optional<coney::anim::Vec3> nearest;
            for (const coney::ai::Brain* brain : brains) {
                if (brain->human().health().depleted()) {
                    continue;
                }
                if (attackersOnly && (self == nullptr || !self->fightBook().places.holds(brain))) {
                    continue;
                }
                const coney::anim::Vec3 at = brain->human().position();
                if (!nearest ||
                    std::hypot(at.x - feet.x, at.y - feet.y) < std::hypot(nearest->x - feet.x, nearest->y - feet.y)) {
                    nearest = at;
                }
            }
            return nearest;
        };
        if (const std::optional<coney::anim::Vec3> attacker = nearestOf(foeBrains(*level), true)) {
            return attacker;
        }
        if (const std::optional<coney::anim::Vec3> preferred = nearestOf(foeBrains(*level, true));
            preferred && std::hypot(preferred->x - feet.x, preferred->y - feet.y) < kPreferRange) {
            return preferred;
        }
        return nearestOf(foeBrains(*level));
    };
    // Whether the foe to fight is within kFightRange of player 1.
    const auto inReach = [&play, &nearestFoe] {
        const std::optional<coney::anim::Vec3> nearest = nearestFoe();
        if (!nearest || play() == nullptr) {
            return false;
        }
        const coney::anim::Vec3 feet = play()->playerFeet();
        return std::hypot(nearest->x - feet.x, nearest->y - feet.y) < kFightRange;
    };
    // The steer source puts the route's point (0, 0) on the nearest foe still standing: the view is player 1's feet
    // less that foe's. With none standing the stick rests. Within kFightRange it stays on that foe, as a player holds
    // it while he strikes: a player's square searches for its human along the stick's heading, and along his facing
    // only when the stick is at rest (Player_PickTarget, docs/research/combat-targets.md#targeting). With the stick at
    // rest he struck whoever he happened to face, and once every gang's brains scan for enemies
    // (docs/research/ai-reimpl.md#unit-1) the crew no longer took Vargas off him: Vargas never tired a second time
    // and the player went down with both bosses standing.
    pad.setSteerSource([&play, &nearestFoe](std::size_t port) -> std::optional<coney::SteerView> {
        const coney::platform::PlayLevelMode* level = play();
        const std::optional<coney::anim::Vec3> nearest = nearestFoe();
        if (port != 0 || level == nullptr || !nearest) {
            return std::nullopt;
        }
        const coney::anim::Vec3 feet = level->playerFeet();
        const coney::anim::Vec3 eye = level->cameraEye();
        const coney::anim::Vec3 target = level->cameraTarget();
        constexpr float kDegrees = 57.29578F;
        return coney::SteerView{.x = feet.x - nearest->x,
                                .y = feet.y - nearest->y,
                                .cameraHeading = std::atan2(-(target.x - eye.x), target.y - eye.y) * kDegrees};
    });
    // Square only with a standing foe in reach: pressed near a downed one it would start ground strikes on him
    // (combat-moves.md, 661 and 194) and hold the player there.
    // R1 between the square taps while a standing foe holding an attacker's place on player 1 is within kBlockRange.
    const auto blocks = [&play, &foeBrains]() {
        const coney::platform::PlayLevelMode* level = play();
        const coney::ai::Brain* self = level != nullptr ? playerBrainOf(*level) : nullptr;
        if (self == nullptr) {
            return false;
        }
        const coney::anim::Vec3 feet = level->playerFeet();
        return std::ranges::any_of(foeBrains(*level), [self, &feet](const coney::ai::Brain* foe) {
            const coney::anim::Vec3 at = foe->human().position();
            return !foe->human().health().depleted() && self->fightBook().places.holds(foe) &&
                   std::hypot(at.x - feet.x, at.y - feet.y) < kBlockRange;
        });
    };
    FightPad fightPad(pad, inReach, block ? std::function<bool()>(blocks) : std::function<bool()>{});
    coney::GameModeStack stack;
    stack.setInput(&fightPad);
    stack.push(gameplay);
    coney::GameTimer timer;
    timer.setFixedStep(true);

    // The chapter's set-up and scene, then the fight until `done`.
    stack.runUntilEmpty(timer, {}, static_cast<int>(kFightFrom));
    REQUIRE(play() != nullptr);
    run.frame = kFightFrom;
    while (run.frame < lastFrame && !done(scripts)) {
        stack.runUntilEmpty(timer, {}, 1);
        ++run.frame;
        // The most foes present at once: a knocked-out foe no camera sees is made dead and taken away 14 s on, and
        // leaves the world (docs/research/characters-ground.md#taken-away), so the count at the end is not all of them.
        if (const coney::platform::PlayLevelMode* level = play(); level != nullptr) {
            run.foes = std::max(run.foes, foeBrains(*level).size());
        }
        if (const coney::platform::PlayLevelMode* level = play(); run.firstSeen == 0 && level != nullptr) {
            for (const coney::ai::Brain* foe : foeBrains(*level)) {
                if (std::ranges::any_of(foe->enemies(), [](const coney::ai::Brain* enemy) {
                        return enemy->type() == coney::ai::BrainType::Player;
                    })) {
                    run.firstSeen = run.frame;
                    break;
                }
            }
        }
    }
    if (const coney::platform::PlayLevelMode* level = play(); level != nullptr) {
        const std::vector<const coney::ai::Brain*> found = foeBrains(*level);
        run.foes = std::max(run.foes, found.size());
        for (const coney::ai::Brain* brain : found) {
            run.standing += brain->human().health().depleted() ? 0 : 1;
        }
        run.health = level->player().human().health().value();
    }
    run.errors = scripts.scripts().errors();
    if (!done(scripts)) {
        for (const std::string& line : log) {
            UNSCOPED_INFO(line);
        }
    }
    return run;
}

} // namespace

TEST_CASE("the disc's level5: the bar fight, won with the pad, moves the mission to the chase",
          "[disc][story][scenes]") {
    // Expected: scripting.md#level5, inferred (level5_chapter1a: every Hurricane of both bar gangs down, then the
    // scene l5_c5 and NextMission, SetCheckPoint(3))
    std::optional<coney::io::Wad> wad = openDisc();
    if (!wad) {
        SKIP("CONEY_DISC is not set: no disc to check");
    }
    // The Hurricanes of both bar gangs: the humans the chapter names `HurrB...`. The pad blocks between its strikes:
    // striking alone it won on main (2c1d9c2cf) with 14 of player 1's 1530 health left, so any faithful change to the
    // fight after its first knock-outs flipped it; once knocked-out Hurricanes no camera sees are taken away
    // (characters-ground.md#taken-away) the fight goes otherwise from frame 2250 and player 1 went down at 2850.
    // Blocking, it wins with 1391 health left, on main and with the take-away alike.
    double checkPoint = 0.0;
    const FightRun run = playFight(
        *wad, 2, {"HurrB"}, {}, 15000,
        [&checkPoint](coney::LevelScripts& scripts) {
            checkPoint = scripts.state().checkPoint;
            return checkPoint >= 3;
        },
        true);
    std::printf("  level5 bar fight: checkpoint %g at frame %llu, %zu Hurricanes, %d standing, player 1 health %d, "
                "first seen at frame "
                "%llu\n",
                checkPoint, static_cast<unsigned long long>(run.frame), run.foes, run.standing, run.health,
                static_cast<unsigned long long>(run.firstSeen));
    CHECK(run.foes == 8);
    // The Hurricanes' own scans list him (every AI brain scans from its update, docs/research/ai-reimpl.md#unit-1).
    CHECK(run.firstSeen != 0);
    CHECK(checkPoint == 3);
    CHECK(run.errors == 0);
}

TEST_CASE("the disc's level5: the boss fight, won with the pad, ends the mission", "[disc][story][scenes]") {
    std::optional<coney::io::Wad> wad = openDisc();
    if (!wad) {
        SKIP("CONEY_DISC is not set: no disc to check");
    }
    bool complete = false;
    // Vargas first when he is near: stage 3 holds him at 67 % and 34 % until he tires, which only the hits he takes
    // bring, and ends once neither boss stands (docs/research/ai-gangs.md#boss-diego-vargas). Fighting whoever was
    // nearest, the pad could beat on Diego, in front now that humans meet, while Vargas waited at his cap until the
    // player went down.
    const FightRun run =
        playFight(*wad, 4, {"Diego", "Vargas"}, "Vargas", 15000, [&complete](coney::LevelScripts& scripts) {
            complete = scripts.host().missionCompleteRequested();
            return complete;
        });
    std::printf("  level5 boss fight: mission complete %d at frame %llu, %zu bosses, %d standing, player 1 health %d\n",
                complete ? 1 : 0, static_cast<unsigned long long>(run.frame), run.foes, run.standing, run.health);
    CHECK(complete);
    CHECK(run.errors == 0);
}
