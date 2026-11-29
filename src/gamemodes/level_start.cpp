// SPDX-License-Identifier: GPL-3.0-or-later
#include "gamemodes/level_start.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/assert.h"
#include "effects/particles.h"
#include "gamemodes/legal_screen_mode.h"
#include "gui/global_strings.h"
#include "gui/rumble_mode_gui/rumble_data.h"
#include "gui/rumble_mode_gui/rumble_menu.h"
#include "human/locomotion.h"
#include "scripting/hud_bindings.h"
#include "scripting/lua_value.h"
#include "scripting/lua_vm.h"
#include "scripting/natives.h"
#include "scripting/script_bindings.h"
#include "warriors/game_state.h"
#include "warriors/level_table.h"
#include "world_objects/placed_objects_file.h"

namespace coney {

namespace {

// The script frames runLevelScriptAlone() runs after the start: one second of the fixed 1/30 s step.
constexpr std::uint64_t kSettleSteps = 30;

// The preload whose CfgLevels fills the level table (docs/research/frontend.md#the-level-table).
constexpr std::string_view kLevelTableScript = "config_preload3.lua";
// The bindings loadLevelTable() gives the preloads: the level records, and what config_preload2.lua needs to run its
// strings file and reach the tables config_preload3.lua's objects use. Every other call is skipped.
constexpr std::array<std::string_view, 4> kLevelTableBindings{"CfgLevelName", "doFile", "GetLanguage", "GetPlatform"};

// Reads `<level>_objs.txt` through the scripts' source and adds its objects to `records` and its emitters to
// `particles` (when given: a particle system of the line's name at its pose, its fields past the pose unused, and no
// handle, as the loader keeps none), logging the counts, or why there were none. InitLevel's step 7 names the file
// (docs/research/level-loading.md#initlevel); ObjectList_LoadObjsFile reads it and makes each emitter's particle task
// (docs/research/objects.md#objs-file), its lines parsed and added by placed_objects_file.h.
// @orig 0x0015fe90 InitLevel (InitLevel.cpp)
// @orig 0x00398598 ObjectList_LoadObjsFile (unknown)
void loadPlacedObjects(script::ScriptSystem& scripts, world_objects::SpawnRecords& records, std::string_view level,
                       effects::ParticleSystems* particles) {
    const std::string name = std::format("{}_objs.txt", level);
    const auto bytes = scripts.readFile(name);
    if (!bytes) {
        scripts.log(std::format("level: no {}: {}", name, bytes.error().message));
        return;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    // Stand-in (#711): the original reads lines while a line is left and the count lasts, so a short file keeps the
    // records before its end and an unreadable line still adds a record; Coney's parse refuses the whole file. Not
    // ported (#711): the start and end of the file's records in the object list, which the saved removed-records bits
    // count from.
    const auto objects = world_objects::parsePlacedObjects(text);
    if (!objects) {
        scripts.log(std::format("level: {}: {}", name, objects.error().message));
        return;
    }
    std::size_t emitters = 0;
    const std::size_t added = world_objects::addPlacedObjects(
        *objects, records, [&scripts] { return scripts.nextObjectHandle(); },
        [particles, &emitters](const world_objects::PlacedObject& object) {
            if (particles != nullptr &&
                particles->spawn(object.name, anim::Vec3{object.position[0], object.position[1], object.position[2]},
                                 anim::Quat{object.rotation[0], object.rotation[1], object.rotation[2],
                                            object.rotation[3]}) != nullptr) {
                ++emitters;
            }
        });
    scripts.log(
        std::format("level: {} placed {} objects and {} emitters of {} lines", name, added, emitters, objects->size()));
}

} // namespace

// InitLevel's script steps (the header's comment says which).
// @orig 0x0015fe90 InitLevel (InitLevel.cpp)
LevelStart runLevelScript(script::ScriptSystem& scripts, GameState& state, CreatedHumans& humans,
                          world_objects::WorldFlags& flags, std::string_view level,
                          world_objects::SpawnRecords* records, effects::ParticleSystems* particles) {
    // The humans and flags of the level before are gone: the original's unload frees every slot and the flag pool.
    humans.clear();
    flags.clear();
    state.startGameCallback.clear();
    // InitLevel's reset of the Warrior commands (`0x00418c68`): each player's last command is follow, all seven are
    // enabled and the menu is unlocked (docs/research/ai-gangs.md#warrior-follow).
    for (std::size_t player = 0; player < kWarriorPlayers; ++player) {
        state.characters.lastWarriorCommand.at(player) = 0;
        state.characters.warriorCommands.at(player).fill(true);
        state.story.menuLocked.at(player) = false;
    }
    scripts.enterLevel(level);

    // Step 7: the level's placed objects, into the spawn records.
    if (records != nullptr) {
        loadPlacedObjects(scripts, *records, level, particles);
    }

    // InitLevel's own two flags, at the origin facing 0, made through AddFlag so their handles come from the same
    // counter as every other world object's.
    for (const std::string_view name : {kCrimeSceneFlag, kGangCallFlag}) {
        auto origin = std::make_shared<script::Table>();
        for (int axis = 1; axis <= 3; ++axis) {
            // A number key into a fresh table cannot fail.
            const bool stored = origin->set(script::Value(static_cast<double>(axis)), script::Value(0.0)).has_value();
            CONEY_ASSERT(stored);
        }
        const std::array<script::Value, 5> args{script::Value(std::string(name)), script::Value(std::move(origin)),
                                                script::Value(0.0), script::Value(0.0), script::Value(0.0)};
        scripts.call("AddFlag", args);
    }

    // Steps 9-10: the preload services the file manager, so the checkpoint scripts the level asked for with preLoadFile
    // arrive and run here, before the start (inferred); stand-in: the original services it first as the objects load.
    scripts.servicePreloads(true);

    // The start callback the script set (an arena's DoRules, which places the players), called once; Coney's choice:
    // here, before the level loads, where InitLevel calls it at its end (the header's comment says why).
    if (!state.startGameCallback.empty()) {
        const std::string callback = std::exchange(state.startGameCallback, std::string{});
        scripts.call(callback);
    }

    // Player 1 as the scripts made him. A creation without a readable position cannot be placed, so it counts as none.
    LevelStart start;
    start.level = std::string(level);
    start.checkpoint = static_cast<int>(std::trunc(state.checkPoint));
    if (const HumanCreation* player = humans.player(1); player != nullptr && (player->position || player->teleported)) {
        start.player = *player;
    }
    return start;
}

// The player's turning as the preload scripts configure it (`CfgSetTurnRates`, `CfgTurnRate` in config_preload2.lua,
// recorded by their stubs): the values the original plays with
// (docs/research/characters-locomotion.md#movement-constants).
// @coney-only Coney's replay of the recorded configuration calls into the turning's setters
void applyTurnConfig(const script::RecordedCalls& recorded) {
    // A recorded argument as a float; nil and strings count as nothing.
    const auto numberAt = [](const std::vector<script::Value>& args, std::size_t i) -> std::optional<float> {
        if (i >= args.size()) {
            return std::nullopt;
        }
        const std::optional<double> number = args[i].number();
        return number ? std::optional<float>(static_cast<float>(*number)) : std::nullopt;
    };
    for (const std::vector<script::Value>& args : recorded.calls("CfgSetTurnRates")) {
        std::vector<float> degrees;
        degrees.reserve(args.size());
        for (std::size_t i = 0; i < args.size(); ++i) {
            degrees.push_back(numberAt(args, i).value_or(-1.0F)); // -1 is out of range: the old value stays
        }
        human::setPlayerTurnRates(degrees);
    }
    for (const std::vector<script::Value>& args : recorded.calls("CfgTurnRate")) {
        const std::optional<float> ease = numberAt(args, 2);
        const std::optional<float> carry = numberAt(args, 3);
        if (ease && carry) {
            human::setTurnEase(*ease, *carry);
        }
    }
}

// Keeps and logs the kind (the declaration says when it is a new end).
// @coney-only the quiet host of Coney's level runs without the menus
void QuietBindingHost::launchMissionComplete(int kind) {
    m_complete = kind;
    m_missionComplete = m_missionComplete || !m_unlocking;
    if (m_log) {
        m_log(std::format("level: mission complete (kind {})\n", kind));
    }
}

void QuietBindingHost::launchArmiesGameOver() {
    ++m_armiesGameOvers;
    if (m_log) {
        m_log("level: armies game over\n");
    }
}

// Keeps and logs the reason.
// @coney-only the quiet host of Coney's level runs without the menus
void QuietBindingHost::launchMissionFailed(std::string_view reason) {
    m_failed = std::string(reason);
    if (m_log) {
        m_log(std::format("level: mission failed: {}\n", reason));
    }
}

// The binding context over the members, then the preloads, the fresh Lua state and the checkpoint in the original's
// order (the class comment).
// @coney-only Coney's test way into a level without the menus
LevelScripts::LevelScripts(const script::ScriptSource& source, std::string_view level, int checkpoint,
                           const std::function<void(std::string_view)>& log, const LevelScriptOptions& options)
    : m_context{&m_state, &m_strings,  &m_host,  &m_recorded,      &m_humans,      &m_flags,       &m_rumbleData,
                nullptr,  &m_messages, &m_boxes, &m_animCallbacks, &m_objectTypes, &m_spawnRecords},
      m_scripts(
          source,
          [this](script::ScriptSystem& system, script::LuaVm& vm) { script::installBindings(system, vm, m_context); },
          log) {
    m_host.setLog(log);
    m_context.handles = &m_handles;
    // The HUD the scripts' HUD bindings act on and the sound the preloads configure, before the first Lua state.
    m_context.hud = &m_hud;
    m_context.sound = options.sound;
    m_hud.setServices(script::hudServicesOf(m_context));
    if (options.randomTable.size() == GameRandom::kTableSize) {
        m_state.random.setTable(options.randomTable);
    }
    if (options.rumble) {
        m_state.rumble = *options.rumble;
    }

    // The legal screen's preloads, in the first Lua state: they fill the level table.
    m_scripts.create();
    runPreloadScripts(m_scripts);

    // An arena run alone gets the Rumble menu's default set-up: its chunks need the `RM_*` names `global.lua` defines.
    if (!options.rumble && options.rumbleArena) {
        m_scripts.runFile(script::kGlobalScript);
        const gui::RumbleMenuServices services{
            .state = &m_state,
            .data = &m_rumbleData,
            .strings = &m_strings,
            .runChunk = [this](std::string_view chunk) { m_scripts.runFile(chunk); }};
        if (!gui::rumbleMenuDefaults(services, *options.rumbleArena)) {
            m_scripts.log("rumble: the menu's chunks list no mode or gang; the set-up stays empty");
        }
    }

    // The front end's unload makes a fresh state, and runNextMission sets the checkpoint and chooses the level by
    // name. A level the table does not list gets index 0 (Coney's choice: the menus never ask for one).
    m_scripts.create();
    m_state.checkPoint = checkpoint;
    m_state.currentLevel = m_state.levels.find(level).value_or(0);
}

// The mission-complete mode's ending for a level run alone (its port is MissionCompleteMode).
// @coney-only Coney's test way through a mission's end without the modes
bool LevelScripts::completeMission() {
    m_host.clearMissionComplete();
    m_host.setUnlocking(true);
    const bool called = m_scripts.call("UnlockAndLoad");
    m_host.setUnlocking(false);
    // Both players' mission money goes to the bank (mode 0xb, `0x0041e398`).
    for (int player = 0; player < Inventory::kPlayers; ++player) {
        const int money = m_state.player.inventory.count(player, item::kMoney);
        if (money > 0) {
            m_state.saved.addToBank(static_cast<std::uint32_t>(money));
        }
    }
    return called;
}

// The saved progress handed on, as the story keeps it between levels.
// @coney-only Coney's test way from one level to the next without the modes
void LevelScripts::carryProgressTo(LevelScripts& next) const {
    next.m_state.saved = m_state.saved;
    // The game-hint word's unsaved half lasts the session as the game state does.
    next.m_state.hintFlagsHigh = m_state.hintFlagsHigh;
    next.m_state.luaSaveFloats = m_state.luaSaveFloats;
}

// The level's script start run once, then its first second of script frames (the header's comment).
// @coney-only Coney's test way into a level without the menus
LevelScriptRun runLevelScriptAlone(const script::ScriptSource& source, std::string_view level, int checkpoint,
                                   const std::function<void(std::string_view)>& log,
                                   const LevelScriptOptions& options) {
    LevelScripts prepared(source, level, checkpoint, log, options);
    script::ScriptSystem& scripts = prepared.scripts();
    CreatedHumans& humans = prepared.humans();

    LevelScriptRun run;
    run.start = runLevelScript(scripts, prepared.state(), humans, prepared.flags(), level, &prepared.spawnRecords());

    // The first second of play's script frames, as gameplay would run them, so what the start schedules (the hub's
    // walk, 100 ms in) happens; player 1 is then where those calls left him.
    for (std::uint64_t step = 1; step <= kSettleSteps; ++step) {
        const std::uint64_t nowMs = step * 1000 / kSettleSteps;
        scripts.setTime(nowMs);
        scripts.update(nowMs, 1.0 / static_cast<double>(kSettleSteps));
    }
    if (const HumanCreation* player = humans.player(1); player != nullptr && run.start.player) {
        run.start.player = *player;
    }
    run.scriptErrors = scripts.errors();
    run.skippedCalls = scripts.skippedCalls();
    run.humans = humans.all().size();
    run.flags = prepared.flags().all().size();
    run.recorded = std::move(prepared.recorded());
    return run;
}

// The sheet is named after the record's world; the floats are the ones Radar_Render reads from the record each frame,
// which Coney copies once here (the record does not change while a level plays).
// @orig 0x001c3de0 Radar_Setup (RadarHUD.cpp)
hud::RadarMap radarMapOf(const LevelRecord* record) {
    hud::RadarMap map;
    if (record == nullptr) {
        return map;
    }
    map.sheet = record->worldName;
    map.offsetX = static_cast<float>(record->values.at(LevelRecord::kRadarOffsetXValue));
    map.offsetY = static_cast<float>(record->values.at(LevelRecord::kRadarOffsetYValue));
    map.scale = static_cast<float>(record->values.at(LevelRecord::kRadarScaleValue));
    return map;
}

// The legal screen's preloads in a state holding only the bindings the level table needs (the header's comment).
// @coney-only runs the level table's scripts alone, for a network guest
std::expected<LevelTable, Error> loadLevelTable(const script::ScriptSource& source,
                                                const script::ScriptSystem::Log& log) {
    // What the bindings work on: a game state of its own (CfgLevelName fills its table, GetLanguage reads its language,
    // English as a fresh state has). The strings and the host are there only because the bindings are built together
    // (buildNatives() needs them); nothing here calls them.
    GameState state;
    gui::GlobalStrings strings;
    QuietBindingHost host;
    script::BindingContext context;
    context.state = &state;
    context.strings = &strings;
    context.host = &host;
    // The last script error (why a script did not run), without its newline. Only script errors reach the caller's
    // log, tagged with the read: the skipped bindings are left out on purpose, so they are not missing, and what the
    // scripts print is the game's own text, which stays off the log file (docs/guides/run-log.md#categories).
    std::string lastError;
    script::ScriptSystem scripts(
        source,
        [&context](script::ScriptSystem& system, script::LuaVm& vm) {
            for (script::Native& native : script::buildNatives(system, context)) {
                if (std::ranges::find(kLevelTableBindings, native.name) != kLevelTableBindings.end()) {
                    vm.registerFunction(native.name, std::move(native.call));
                }
            }
        },
        [&lastError, &log](std::string_view line) {
            constexpr std::string_view kError = "script error: ";
            if (!line.starts_with(kError)) {
                return;
            }
            std::string_view what = line.substr(kError.size());
            while (what.ends_with('\n')) {
                what.remove_suffix(1);
            }
            lastError = std::string(what);
            if (log) {
                log(std::format("{}level table: {}\n", kError, what));
            }
        });
    scripts.create();
    // Every preload in the legal screen's order: config_preload3.lua's objects read the tables config_preload2.lua
    // builds (after running its strings file by name), and its CfgLevels reads the enumerations. Only the last must
    // run; an earlier one that fails is in the log, and shows as the last one's failure when the last needed it.
    scripts.runFiles(script::kEnumPreloadScripts);
    for (const std::string_view name : script::kConfigPreloadScripts) {
        if (!scripts.runFile(name) && name == kLevelTableScript) {
            // A missing script says so as the source does; one that is there and failed is bad data.
            if (auto read = source(name); !read) {
                return std::unexpected(std::move(read.error()));
            }
            return fail(ErrorCode::Invalid, std::format("the level table: {} did not run: {}", name, lastError));
        }
    }
    return state.levels;
}

} // namespace coney
