// SPDX-License-Identifier: GPL-3.0-or-later

// The entry point of a build with the debug tools (docs/guides/building.md#debug-tools): the game as the release
// build runs it (main_release.cpp; the set-up both share is platform/game_run.h), with every developer's option, the
// viewers, the sandbox, the debug menus and the developer overlay. SDL_main.h lets SDL provide the right entry on each
// OS (WinMain on Windows), which is why main lives in src/platform/: it is the one function that is part of the
// operating-system boundary.

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_main.h>

#include "ai/ai_config.h"
#include "ai/ai_humans.h"
#include "ai/brain.h"
#include "audio/object_sounds.h"
#include "characters/character_types.h"
#include "console/command_spec.h"
#include "console/console_pad.h"
#include "core/chunk_system.h"
#include "core/clip_recording.h"
#include "core/deferred_input.h"
#include "core/display_preset.h"
#include "core/engine_limits.h"
#include "core/error.h"
#include "core/event_log.h"
#include "core/frame_clock.h"
#include "core/game_random.h"
#include "core/game_timer.h"
#include "core/input_script.h"
#include "core/language.h"
#include "core/options.h"
#include "debug/combat_tunables.h"
#include "debug/console_lua.h"
#include "debug/debug_session.h"
#include "debug/fighter_drop.h"
#include "debug/game_tunables.h"
#include "debug/light_trace.h"
#include "debug/tunables.h"
#include "fileio/executable.h"
#include "fileio/wad.h"
#include "gamemodes/game_mode_stack.h"
#include "gamemodes/gameplay_mode.h"
#include "gamemodes/idle_mode.h"
#include "gamemodes/level_start.h"
#include "gamemodes/load_entry_mode.h"
#include "gamemodes/rumble_menu_mode.h"
#include "gamemodes/sheet_viewer_mode.h"
#include "gamemodes/start_up_flow.h"
#include "gamemodes/text_viewer_mode.h"
#include "graphics/font.h"
#include "gui/global_strings.h"
#include "gui/text_layout.h"
#include "human/locomotion.h"
#include "human/player.h"
#include "install/known_discs.h"
#include "platform/audio_output.h"
#include "platform/audio_output_controls.h"
#include "platform/character_skin.h"
#include "platform/character_viewer_mode.h"
#include "platform/client_game.h"
#include "platform/client_level_scene.h"
#include "platform/clip_recorder.h"
#include "platform/console_ui.h"
#include "platform/debug_menus.h"
#include "platform/error_dialogs.h"
#include "platform/frame_pacer.h"
#include "platform/game_console.h"
#include "platform/game_console_links.h"
#include "platform/game_run.h"
#include "platform/game_session.h"
#include "platform/game_session_debug.h"
#include "platform/humans_trace.h"
#include "platform/imgui_overlay.h"
#include "platform/import_command.h"
#include "platform/input_recording_file.h"
#include "platform/install_command.h"
#include "platform/log_output.h"
#include "platform/mesh_views.h"
#include "platform/net_game.h"
#include "platform/net_play.h"
#include "platform/net_play_controls.h"
#include "platform/pad_pipe.h"
#include "platform/perf_bench.h"
#include "platform/perf_probes.h"
#include "platform/play_level_controls.h"
#include "platform/play_level_mode.h"
#include "platform/reference_renderer.h"
#include "platform/render_engine.h"
#include "platform/sandbox_play_scenery.h"
#include "platform/sandbox_viewer_mode.h"
#include "platform/scene_assets.h"
#include "platform/script_patch_command.h"
#include "platform/sdl_input.h"
#include "platform/sprite_sheets.h"
#include "platform/test_card_mode.h"
#include "platform/texture_dictionary.h"
#include "platform/texture_viewer_mode.h"
#include "platform/window.h"
#include "platform/world_edit.h"
#include "platform/world_set.h"
#include "platform/world_viewer_mode.h"
#include "sandbox/sandbox_world.h"
#include "scripting/config_strings.h"
#include "scripting/lua_value.h"
#include "scripting/script_bindings.h"
#include "scripting/story_save.h"
#include "world/sector_budget.h"

namespace {

using coney::platform::logError;
using coney::platform::logText;
using coney::platform::logWarning;
using coney::platform::printText;

// Loads the texture dictionaries of the WAD entry `request` names for the viewer, converts them for drawing when the
// renderer draws, and prints how many there are: counts only, never the data.
std::expected<std::vector<coney::platform::TextureDictionary>, coney::Error>
loadForViewer(const coney::io::Wad& wad, const coney::chunk::ChunkHandlerTable& table, const std::string& request,
              const coney::platform::RenderEngine& engine) {
    auto entry = wad.lookup(request);
    if (!entry) {
        return std::unexpected(std::move(entry.error()));
    }
    const coney::io::WadEntry& found = **entry;
    auto dictionaries = coney::platform::loadTextureDictionaries(wad, found, table);
    if (!dictionaries) {
        return std::unexpected(std::move(dictionaries.error()));
    }
    std::string text = std::format("{}: entry {}, hash {:#010x}, {} texture dictionar{}\n", request, found.index,
                                   found.nameHash, dictionaries->size(), dictionaries->size() == 1 ? "y" : "ies");
    for (std::size_t i = 0; i < dictionaries->size(); ++i) {
        coney::platform::TextureDictionary& dictionary = (*dictionaries)[i];
        text += std::format("  dictionary {}: {} textures\n", i, dictionary.info().textures.size());
        for (const coney::graphics::Ps2TextureInfo& texture : dictionary.info().textures) {
            text += std::format("    {}x{}, {} bits, raster format {:#06x}, layout version {}\n", texture.width,
                                texture.height, texture.depth, texture.rasterFormat, texture.version);
        }
        if (engine.drawsPixels()) {
            if (auto converted = dictionary.convertForDrawing(); !converted) {
                return std::unexpected(std::move(converted.error()));
            }
        }
    }
    logText(text);
    return dictionaries;
}

// Loads the sprite sheet `request` names for the sheet viewer: a resource name first (`menu_system`, found by the
// decimal CRC-32 of the name), then a WAD entry name or hash. Prints its shape: counts only, never the data.
std::expected<coney::graphics::SpriteSheet, coney::Error>
loadSheetForViewer(const coney::io::Wad& wad, const coney::chunk::ChunkHandlerTable& table, const std::string& request,
                   const coney::platform::RenderEngine& engine) {
    auto sheet = coney::platform::loadSpriteSheetResource(wad, table, request, engine.drawsPixels());
    if (!sheet && sheet.error().code == coney::ErrorCode::NotFound) {
        auto entry = wad.lookup(request);
        if (!entry) {
            return std::unexpected(std::move(sheet.error()));
        }
        sheet = coney::platform::loadSpriteSheet(wad, **entry, table, engine.drawsPixels());
    }
    if (!sheet) {
        return sheet;
    }
    const coney::graphics::Texture* texture = sheet->texture.get();
    logText(std::format("{}: {} rectangles, first glyph {}, texture {}x{}\n", request, sheet->page.rects.size(),
                        sheet->page.firstGlyph, texture != nullptr ? texture->width() : 0,
                        texture != nullptr ? texture->height() : 0));
    return sheet;
}

// The text `--view-text` shows: the argument itself, or for `@ID` (decimal or 0x hex) that UI string of the language,
// loaded by running the game's string scripts. Prints counts only, never the text.
std::expected<std::string, coney::Error> resolveViewText(const coney::io::Wad& wad, const std::string& argument,
                                                         coney::Language language) {
    if (!argument.starts_with('@')) {
        return argument;
    }
    std::string_view digits = std::string_view(argument).substr(1);
    int base = 10;
    if (digits.starts_with("0x") || digits.starts_with("0X")) {
        digits.remove_prefix(2);
        base = 16;
    }
    std::uint32_t id = 0;
    const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), id, base);
    if (digits.empty() || parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size()) {
        return coney::fail(coney::ErrorCode::InvalidArgument,
                           std::format("\"{}\" is not a UI string id (@ and a number)", argument));
    }
    coney::gui::GlobalStrings strings;
    auto loaded = coney::script::loadGlobalStrings(coney::script::wadScriptSource(wad), language, strings);
    if (!loaded) {
        return std::unexpected(std::move(loaded.error()));
    }
    const std::string_view text = strings.get(id);
    logText(std::format("UI strings ({}): {} HUD strings; string {:#x} has {} bytes\n", coney::languageCode(language),
                        strings.size(coney::gui::StringTable::Hud), id, text.size()));
    if (text.empty()) {
        return coney::fail(coney::ErrorCode::NotFound, std::format("no UI string has the id {:#x}", id));
    }
    return std::string(text);
}

// The folder of sandbox layouts: `sandbox` in the folder --assets names, or in the `assets` folder the build copies
// beside the executable.
std::filesystem::path sandboxFolder(const coney::Options& options) {
    if (const std::optional<std::string> assets = options.assetsDir; assets) {
        return std::filesystem::path(*assets) / "sandbox";
    }
    const char* base = SDL_GetBasePath(); // owned by SDL; null when the platform cannot tell
    const std::filesystem::path executableFolder =
        base != nullptr ? std::filesystem::path(base) : std::filesystem::path(".");
    return executableFolder / "assets" / "sandbox";
}

// Loads sandbox layout `name` from the sandbox folder and prints its size: counts only.
std::expected<coney::sandbox::SandboxWorld, coney::Error> loadSandbox(const coney::Options& options,
                                                                      std::string_view name) {
    auto world = coney::sandbox::SandboxWorld::load(sandboxFolder(options), name);
    if (!world) {
        return world;
    }
    const coney::sandbox::BakeStats& bake = world->bakeStats();
    logText(std::format("sandbox {}: {} primitives, {} spawn points, {} viewpoints; {} vertices, {} triangles; {} "
                        "collision triangles; light baked with {} occlusion and {} shadow rays\n",
                        name, world->layout().primitives.size(), world->layout().spawns.size(),
                        world->layout().views.size(), world->mesh().vertices.size(), world->mesh().triangles.size(),
                        world->collision() != nullptr ? world->collision()->triangles().size() : 0, bake.occlusionRays,
                        bake.shadowRays));
    return world;
}

// What a level run alone starts with: the game's random table from the disc's executable when it has the NTSC-U one
// (counted, never printed), and for a Rumble arena the Rumble menu's default set-up.
coney::LevelScriptOptions levelScriptOptions(const coney::io::Wad& wad, std::string_view name,
                                             std::vector<std::uint32_t>& table) {
    coney::LevelScriptOptions options;
    if (auto words = coney::io::readExecutableWords(wad.disc(), coney::GameRandom::kExecutableName,
                                                    coney::GameRandom::kTableAddress, coney::GameRandom::kTableSize)) {
        table = std::move(*words);
        options.randomTable = table;
    }
    options.rumbleArena = coney::rumbleArenaOf(name);
    return options;
}

// The setup of a sandbox's player: **Coney's choice**, level99's configuration (the combat training level whose
// fighters the sandbox's stand in for, docs/research/ai/index.md#level99) for the AI fighters and the character types,
// from its scripts run alone and quietly; the player is Rembrandt. Its fighters play under the run's engine limits
// preset `limits` (docs/guides/running-options.md#engine-limits).
coney::platform::PlayerSetup sandboxSetup(const coney::io::Wad& wad, coney::EngineLimits limits) {
    std::vector<std::uint32_t> table;
    const coney::LevelScriptRun run = coney::runLevelScriptAlone(
        coney::script::wadScriptSource(wad), "level99", 1, [](std::string_view /*line*/) {},
        levelScriptOptions(wad, "level99", table));
    coney::platform::PlayerSetup setup;
    setup.ai = coney::ai::aiConfigFrom(run.recorded);
    setup.types = coney::characters::CharacterTypes::fromRecorded(run.recorded);
    setup.engineLimits = limits;
    logText(std::format("fighters: level99's configuration ({} calls read); {} character types\n", setup.ai.callsRead,
                        setup.types.all().size()));
    return setup;
}

} // namespace

// Coney throws no exceptions; what could escape is a failed allocation inside the standard library or librw, which
// ends the program either way.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char** argv) {
    // A failure must end the run on stderr, not wait on a dialog: scripted and headless runs have nobody to click.
    coney::platform::reportErrorsToConsole();
    // The profiler's clock and allocation counter, for `--bench` and the debug menus' Performance page; it measures
    // nothing until one of them turns it on (docs/guides/performance.md).
    coney::platform::installPerfClock();
    coney::platform::addAllocationCounters();

    // Parse the command line; exit 2 on a usage error, as command-line tools do.
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    // `--script-patch make|apply`: a script patch on files, for a modder who edits in another editor
    // (docs/guides/script-patches.md#command-line); it needs no disc, window or device, so it runs before anything
    // else.
    if (!args.empty() && args.front() == "--script-patch") {
        return coney::platform::runScriptPatchCommand(std::span(args).subspan(1), stdout, stderr);
    }
    // With neither --disc nor --data, the install this executable sits in (if any) is the game to play.
    const std::optional<std::string> besideExecutable = coney::platform::installBesideExecutable();
    auto options =
        coney::parseOptions(args, coney::OptionSet::All,
                            besideExecutable ? std::optional<std::string_view>(*besideExecutable) : std::nullopt);
    if (!options) {
        const std::string_view usage = coney::usageText();
        std::fprintf(stderr, "coney: %s\n\n%.*s", options.error().message.c_str(), static_cast<int>(usage.size()),
                     usage.data());
        return 2;
    }
    if (options->showHelp) {
        printText(coney::usageText());
        return 0;
    }
    // `--install`: copy the disc into the install folder and exit, before anything opens a window or a device.
    if (options->installFrom.has_value()) {
        return coney::platform::runInstallCommand(
            *options, coney::install::knownDiscs(),
            coney::platform::installProgramFiles(options->dataPath.value_or(""), argc > 0 ? argv[0] : nullptr), stderr);
    }
    // `--import-save` (docs/guides/running.md#import-save): import a PS2 save's profiles and exit, before anything
    // opens a window or a device.
    if (options->importSave.has_value()) {
        return coney::platform::runImportCommand(*options, stderr);
    }
    // `--data`: play only from a finished install; an unfinished one says how to finish it.
    if (const std::optional<std::string> data = options->dataPath; data) {
        if (auto finished = coney::platform::checkInstallFolder(*data); !finished) {
            std::fprintf(stderr, "coney: %s\n", finished.error().message.c_str());
            return 1;
        }
    }

    // The run log (docs/guides/run-log.md): the console and the log file, as the release build starts it.
    auto logOutput = coney::platform::startRunLog(*options);
    if (!logOutput) {
        std::fprintf(stderr, "coney: %s\n", logOutput.error().message.c_str());
        return 1;
    }
    const std::unique_ptr<coney::platform::LogOutput> runLog = std::move(*logOutput);
    // `--cpu-skinning`: the humans skinned by CharacterMesh's CPU path, to compare it with the GPU's
    // (docs/guides/performance.md#gpu-skinning).
    coney::platform::allowCharacterSkin(!options->cpuSkinning);

    // `--event-log` and `--pad-pipe`: the events go to the file, and to the driver as `@ev` lines (a hint's line
    // breaks become spaces there, one event a line). Opened before anything runs, so the first event is in it; the
    // guard closes the log before the file goes. With `--play-level` the log starts with the level's fresh Lua state
    // (the session's `ready`, below) at step 0, so the loading screen's events stay out of it, as they are out of a
    // playthrough of the original started from a save state.
    std::shared_ptr<std::ofstream> eventFile;
    const auto eventsRecording = std::make_shared<bool>(!options->playLevel);
    if (const std::optional<std::string> eventPath = options->eventLogFile; eventPath) {
        eventFile = std::make_shared<std::ofstream>(*eventPath, std::ios::binary | std::ios::trunc);
        if (!*eventFile) {
            logError(std::format("--event-log: cannot write {}", *eventPath));
            return 1;
        }
        *eventFile << coney::events::kCsvHeader;
    }
    if (eventFile || options->padPipe) {
        coney::events::setSink(
            [eventFile, piped = options->padPipe, eventsRecording](std::uint64_t step, std::string_view kind,
                                                                   std::string_view name, std::string_view detail) {
                if (!*eventsRecording) {
                    return;
                }
                std::string line = coney::events::csvLine(step, kind, name, detail);
                if (eventFile) {
                    *eventFile << line;
                }
                if (piped) {
                    line.pop_back();
                    std::ranges::replace(line, '\n', ' ');
                    std::ranges::replace(line, '\r', ' ');
                    std::cout << "@ev " << line << '\n';
                }
            });
    }
    struct EventLogGuard {
        EventLogGuard() = default;
        EventLogGuard(const EventLogGuard&) = delete;
        EventLogGuard& operator=(const EventLogGuard&) = delete;
        EventLogGuard(EventLogGuard&&) = delete;
        EventLogGuard& operator=(EventLogGuard&&) = delete;
        ~EventLogGuard() { coney::events::setSink({}); }
    } const eventLogGuard;

    // The order follows the original's start-up where Coney has the subsystem (docs/research/boot.md): the WAD is
    // opened, then the chunk handlers are registered, then the game-mode stack runs.
    auto disc = coney::platform::openGameDisc(*options);
    if (!disc) {
        std::fprintf(stderr, "coney: %s\n", disc.error().message.c_str());
        return 1;
    }
    std::optional<coney::io::Wad> wad = std::move(*disc);
    coney::chunk::ChunkHandlerTable chunkHandlers = coney::chunk::ChunkHandlerTable::withDefaults();
    coney::platform::addTextureDictionaryHandlers(chunkHandlers);
    coney::platform::addSpriteSheetHandlers(chunkHandlers);

    // Game time runs on the fixed 1/30 s step and never reads a real clock, which keeps the engine's test mode
    // (docs/guides/conventions.md#platform-code) possible; only the frame pacer below does, outside test mode.
    coney::GameTimer timer;
    timer.setFixedStep(true);
    coney::GameModeStack modes;
    std::optional<std::uint64_t> frameLimit;
    if (const std::optional<int> limit = options->frameLimit; limit) {
        frameLimit = static_cast<std::uint64_t>(*limit);
    }

    // The renderer: OpenGL in a window, or the headless NULL renderer for --headless and for --load, a console job.
    // librw runs either way, because the texture dictionary handlers read through it.
    // --render-references draws offscreen with OpenGL, so its window stays hidden. `--renderer gpu`, or the overrides
    // file's saved Display/Renderer outside test mode, starts the GPU renderer instead of OpenGL
    // (docs/engine/renderer.md#migration); the file is the one loaded in full further down, read here for that one
    // setting because the renderer starts first (docs/engine/gpu-renderer.md#way-back).
    const bool headless = options->headless || !options->loads.empty();
    const std::string savedSettings =
        options->tunablesFile.value_or(headless ? std::string{} : coney::platform::defaultTunablesPath());
    const coney::RendererKind rendererKind = coney::chooseRenderer(
        options->renderer,
        savedSettings.empty() ? coney::RendererKind::Gl3 : coney::debug::savedRenderer(savedSettings),
        !coney::takesSavedRenderer(*options));
    coney::platform::WindowDesc windowDesc = coney::platform::gameWindow(*options);
    windowDesc.hidden = options->renderReferences.has_value();
    // `--render-size`: frames of that size holding exactly the logical screen, as the original's frame buffer does.
    if (const std::optional<coney::RenderSize> size = options->renderSize; size) {
        windowDesc.width = size->width;
        windowDesc.height = size->height;
        windowDesc.logicalFrame = true;
    }
    auto engine = coney::platform::startRenderer(rendererKind, headless, windowDesc);
    if (!engine) {
        logError(engine.error().message);
        return 1;
    }
    coney::platform::RenderEngine& renderer = **engine;
    renderer.setVsync(options->vsync);
    // Reference renders are model sheets, not the game's picture: drawn as they are.
    renderer.setLineBlend(options->lineBlend && !options->renderReferences.has_value());

    if (!options->loads.empty()) {
        if (!wad) {
            return 2; // parseOptions refuses --load without --disc, so this is never reached
        }
        coney::LoadEntryMode loader(*wad, chunkHandlers, options->loads, logText);
        modes.push(loader);
        modes.runUntilEmpty(timer, {}, frameLimit);
        return loader.failures() == 0 ? 0 : 1;
    }

    // --render-references: one image per character, object, car, radar icon and traced particle effect, then exit
    // (docs/guides/running-viewers.md#reference-images).
    if (const std::optional<std::string> outDir = options->renderReferences; outDir) {
        if (!wad) {
            return 2; // parseOptions refuses --render-references without --disc, so this is never reached
        }
        const coney::ReferenceKind kind = options->referenceKind.value_or(coney::ReferenceKind::All);
        coney::platform::ReferenceRenderSettings settings;
        settings.outDir = *outDir;
        const auto renders = [kind](coney::ReferenceKind list) {
            return kind == coney::ReferenceKind::All || kind == list;
        };
        settings.characters = renders(coney::ReferenceKind::Characters);
        settings.objects = renders(coney::ReferenceKind::Objects);
        settings.cars = renders(coney::ReferenceKind::Cars);
        settings.radar = renders(coney::ReferenceKind::Radar);
        settings.particles = renders(coney::ReferenceKind::Particles);
        settings.only = options->only;
        settings.namesFile = options->namesFile.value_or(std::string{});
        auto report = coney::platform::renderReferences(renderer, *wad, settings, logText);
        if (!report) {
            logError(report.error().message);
            return 1;
        }
        std::printf("reference images: %zu characters, %zu objects, %zu cars, %zu radar icons and %zu particle "
                    "effects written, %zu objects without a model Coney can load as one, %zu failed\n",
                    report->characters, report->objects, report->cars, report->radar, report->particles,
                    report->noModel, report->failed);
        return report->failed == 0 ? 0 : 1;
    }

    // The modes. Declared after the renderer, so they are destroyed before it: their textures are librw's.
    coney::IdleMode idle(&renderer);
    const auto loadSheet = [&wad, &chunkHandlers, &renderer](
                               std::string_view name) -> std::expected<coney::graphics::SpriteSheet, coney::Error> {
        if (!wad) {
            return coney::fail(coney::ErrorCode::NotFound, "no disc to load from");
        }
        auto sheet = coney::platform::loadSpriteSheetResource(*wad, chunkHandlers, name, renderer.drawsPixels());
        // A sheet whose resource name is not known is asked for by its WAD file name (the Rumble menu's background).
        if (!sheet && sheet.error().code == coney::ErrorCode::NotFound) {
            if (auto entry = wad->lookup(name); entry) {
                return coney::platform::loadSpriteSheet(*wad, **entry, chunkHandlers, renderer.drawsPixels());
            }
        }
        return sheet;
    };
    coney::gui::GlobalStrings strings;
    std::optional<coney::platform::TextureViewerMode> viewer;
    std::optional<coney::SheetViewerMode> sheetViewer;
    std::optional<coney::TextViewerMode> textViewer;
    // The world viewer's memory budget: the original's Sector Pool, at its retail size.
    coney::world::SectorBudget sectorBudget(coney::world::kSectorPoolSize);
    // `--world-edit`: the debug tools' world edits for the world viewer or the command line's level.
    std::shared_ptr<coney::platform::WorldEditor> worldEdits;
    if (const std::optional<std::string>& editFile = options->worldEditFile; editFile) {
        auto loaded = coney::platform::loadWorldEditor(*editFile, logText);
        if (!loaded) {
            logError(loaded.error().message);
            return 2;
        }
        worldEdits = std::move(*loaded);
    }
    // Network play's view of the game, and the files that prove it (`--digest`, `--digest-net`, `--net-record`,
    // `--net-replay`; docs/guides/multiplayer.md#digest), opened before the first level loads, and before
    // the play modes and the session that share its humans, so that it outlives them.
    auto netGameOpened = coney::platform::NetGame::open(*options);
    if (!netGameOpened) {
        logError(netGameOpened.error().message);
        return 1;
    }
    coney::platform::NetGame& netGame = **netGameOpened;
    std::unique_ptr<coney::platform::WorldViewerMode> worldViewer;
    std::unique_ptr<coney::platform::CharacterViewerMode> characterViewer;
    std::unique_ptr<coney::platform::PlayLevelMode> playLevel;
    std::unique_ptr<coney::platform::SandboxViewerMode> sandboxViewer;
    std::unique_ptr<coney::platform::TestCardMode> testCard;
    // The glass panes' and doors' sounds, for every level: silent until the sound output starts (below).
    coney::audio::ObjectSounds objectSounds;
    // The game over the disc (platform/game_session.h): the story from boot, the level `--play-level` names and the
    // levels the debug menus jump to all run in it, set up one way
    // (docs/guides/testing.md#test-through-the-players-path). Made below when the run plays the game, or by the debug
    // menus' first level jump.
    std::optional<coney::platform::GameSession> session;
    // `--join ADDR --net-view`: the client game, the guest's one mode in place of a game session; made once network
    // play exists (docs/guides/client-world.md#client-game).
    std::optional<coney::platform::ClientGame> clientGame;
    coney::platform::GameSessionSettings sessionSettings = coney::platform::gameSessionSettings(*options);
    sessionSettings.rumble = options->rumble;
    // The AI's seed: `--ai-seed`, else the one an input recording's header names
    // (docs/guides/run-log.md#input-recording), so a recording plays the run it was made from without the seed being
    // passed again.
    // (A local copy of the path: clang-tidy cannot prove that an optional inside `options` stays set between the check
    // and the use.)
    const std::optional<std::string> seedScript = options->inputScript;
    const std::optional<std::uint32_t> recordedSeed =
        seedScript ? coney::loadInputScriptSeed(*seedScript) : std::nullopt;
    sessionSettings.aiSeed = options->aiSeed.value_or(recordedSeed.value_or(0));
    if (!options->aiSeed && recordedSeed) {
        logText(std::format("input script: ai-seed {} from the recording's header\n", *recordedSeed));
    }
    // `--trace-humans`: the file every human of the run is traced to, opened before the first level loads.
    std::shared_ptr<coney::platform::HumansTrace> humansTrace;
    if (const std::optional<std::string> humansTracePath = options->humansTraceFile; humansTracePath) {
        auto opened = coney::platform::HumansTrace::open(*humansTracePath);
        if (!opened) {
            logError(opened.error().message);
            return 1;
        }
        humansTrace = std::move(*opened);
    }
    const auto makeSession = [&]() -> coney::platform::GameSession& {
        return session.emplace(renderer, modes, *wad, chunkHandlers, sectorBudget, strings, objectSounds,
                               sessionSettings, logText);
    };
    // The level `--play-level` names: the session starts there directly once the sound exists, so the preloads
    // configure the sound.
    std::optional<std::string> commandLineLevel;
    // The play mode of the session's level; null when none is loaded.
    const auto sessionPlayMode = [&session]() -> coney::platform::PlayLevelMode* {
        return session ? session->play() : nullptr;
    };
    if (const std::optional<std::string> viewTxd = options->viewTxd; viewTxd) {
        if (!wad) {
            return 2; // parseOptions refuses --view-txd without --disc, so this is never reached
        }
        auto dictionaries = loadForViewer(*wad, chunkHandlers, *viewTxd, renderer);
        if (!dictionaries) {
            logError(std::format("{}: {}", *viewTxd, dictionaries.error().message));
            return 1;
        }
        modes.push(viewer.emplace(renderer, std::move(*dictionaries)));
    } else if (const std::optional<std::string> viewSheet = options->viewSheet; viewSheet) {
        if (!wad) {
            return 2; // parseOptions refuses --view-sheet without --disc, so this is never reached
        }
        auto sheet = loadSheetForViewer(*wad, chunkHandlers, *viewSheet, renderer);
        if (!sheet) {
            logError(std::format("{}: {}", *viewSheet, sheet.error().message));
            return 1;
        }
        modes.push(sheetViewer.emplace(renderer, *sheet));
    } else if (const std::optional<coney::TextView> viewText = options->viewText; viewText) {
        if (!wad) {
            return 2; // parseOptions refuses --view-text without --disc, so this is never reached
        }
        auto sheet = loadSheetForViewer(*wad, chunkHandlers, viewText->font, renderer);
        auto font = sheet ? coney::graphics::Font::fromSheet(std::move(*sheet))
                          : std::expected<coney::graphics::Font, coney::Error>(std::unexpected(sheet.error()));
        auto text = font ? resolveViewText(*wad, viewText->text, options->language)
                         : std::expected<std::string, coney::Error>(std::unexpected(font.error()));
        if (!text) {
            logError(std::format("{}: {}", viewText->font, text.error().message));
            return 1;
        }
        // <BIGFONT> needs big_font beside the chosen font.
        std::optional<coney::graphics::Font> bigFont;
        if (viewText->font != coney::gui::kBigFontSheet) {
            auto bigSheet = coney::platform::loadSpriteSheetResource(*wad, chunkHandlers, coney::gui::kBigFontSheet,
                                                                     renderer.drawsPixels());
            if (bigSheet) {
                if (auto big = coney::graphics::Font::fromSheet(std::move(*bigSheet))) {
                    bigFont = std::move(*big);
                }
            }
        }
        modes.push(textViewer.emplace(renderer, std::move(*font), std::move(bigFont), std::move(*text)));
    } else if (const std::optional<std::string> viewWorld = options->viewWorld; viewWorld) {
        if (!wad) {
            return 2; // parseOptions refuses --view-world without --disc, so this is never reached
        }
        auto viewerMode = coney::platform::WorldViewerMode::create(renderer, *wad, *viewWorld, sectorBudget, logText);
        if (!viewerMode) {
            logError(std::format("{}: {}", *viewWorld, viewerMode.error().message));
            return 1;
        }
        worldViewer = std::move(*viewerMode);
        if (worldEdits) {
            if (const std::optional<coney::world::DebugCamera> camera = worldEdits->viewerCamera(); camera) {
                worldViewer->placeCamera(*camera);
            }
            worldViewer->setEditHook(worldEdits);
        }
        modes.push(*worldViewer);
    } else if (const std::optional<std::string> viewCharacter = options->viewCharacter; viewCharacter) {
        if (!wad) {
            return 2; // parseOptions refuses --view-character without --disc, so this is never reached
        }
        auto viewerMode = coney::platform::CharacterViewerMode::create(
            renderer, *wad, *viewCharacter, options->animClip.value_or(std::string{}), logText);
        if (!viewerMode) {
            logError(std::format("{}: {}", *viewCharacter, viewerMode.error().message));
            return 1;
        }
        characterViewer = std::move(*viewerMode);
        modes.push(*characterViewer);
    } else if (const std::optional<std::string> playName = options->playLevel; playName) {
        if (!wad) {
            return 2; // parseOptions refuses --play-level without --disc, so this is never reached
        }
        // A level, or a sandbox layout (`sandbox:NAME`) with the same player and camera on its collision mesh.
        if (const std::optional<std::string> layout = coney::sandboxOfPlayLevel(*playName); layout) {
            auto world = loadSandbox(*options, *layout);
            auto playMode =
                world ? coney::platform::createPlayInSandbox(renderer, *wad, std::move(*world), options->spawn, logText,
                                                             sandboxSetup(*wad, coney::engineLimitsFor(*options)))
                      : std::unexpected(std::move(world.error()));
            if (!playMode) {
                logError(std::format("{}: {}", *playName, playMode.error().message));
                return 1;
            }
            playLevel = std::move(*playMode);
            // `--start`: the player (and the camera) somewhere else from the first step, a trace scenario's start.
            if (const std::optional<coney::StartPlace> start = options->start; start) {
                playLevel->startAt(*start);
            }
            if (const std::optional<coney::CameraPin> pin = options->cameraPin; pin) {
                playLevel->pinCamera(*pin);
            }
            if (options->freezeWorld) {
                playLevel->freezeWorld();
            }
            if (options->sceneOnly) {
                playLevel->sceneOnly();
            }
            playLevel->giveAtStart(options->gives);
            if (const std::optional<std::string> tracePath = options->traceFile; tracePath) {
                if (auto traced = playLevel->traceTo(*tracePath); !traced) {
                    logError(traced.error().message);
                    return 1;
                }
            }
            if (humansTrace) {
                playLevel->traceHumansTo(humansTrace);
            }
            playLevel->shareHumansWith(&netGame.humans());
            modes.push(*playLevel);
        } else {
            // The level as the story reaches it, started directly in the game session (GameSession::startAtLevel(),
            // once the sound exists) so that it is set up as the story sets it up. A level with no world fails here.
            if (auto worlds = coney::platform::worldNamesFor(*wad, *playName); !worlds) {
                logError(std::format("{}: {}", *playName, worlds.error().message));
                return 1;
            }
            commandLineLevel = *playName;
            makeSession();
        }
    } else if (const std::optional<std::string> sandboxName = options->sandbox; sandboxName) {
        // The sandbox with the free camera: no disc needed.
        auto world = loadSandbox(*options, *sandboxName);
        auto viewerMode = world ? coney::platform::SandboxViewerMode::create(renderer, std::move(*world), logText)
                                : std::unexpected(std::move(world.error()));
        if (!viewerMode) {
            logError(std::format("{}: {}", *sandboxName, viewerMode.error().message));
            return 1;
        }
        sandboxViewer = std::move(*viewerMode);
        modes.push(*sandboxViewer);
    } else if (const std::optional<std::string> cardName = options->testCard; cardName) {
        // One of Coney's own test cards: no disc needed (docs/guides/running-viewers.md#test-cards).
        auto card = coney::platform::TestCardMode::create(renderer, *cardName);
        if (!card) {
            logError(card.error().message);
            return 1;
        }
        testCard = std::move(*card);
        modes.push(*testCard);
    } else if (options->netView) {
        // `--join ADDR --net-view`: the client game, pushed below once network play exists; no game session.
        if (!wad) {
            logError("--net-view needs the disc: it draws the host's level from it");
            return 1;
        }
    } else if (wad) {
        // The game from boot (GameSession::startStory(), once the sound exists): the start-up flow as the original's
        // main pushes it (docs/research/boot.md#main).
        makeSession();
    } else {
        // No disc: no game to run, only the idle screen.
        modes.push(idle);
    }

    // Whether the run's level is in play: its game session's, or with `--net-view` the client game's (the host's level
    // loaded and drawn). A script and a clip that start at "the level's first frame of play" wait for it, whether the
    // level is the run's own (`--play-level`) or the host's (`--net-view`).
    const bool waitsForLevel = commandLineLevel.has_value() || options->netView;
    const auto levelInPlay = [&session, &clientGame]() {
        return (session && session->playStarted()) || (clientGame && clientGame->inPlay());
    };
    // Pad input (docs/research/frontend.md#input): a script in test mode, otherwise SDL's gamepads and keyboard when
    // there is a window; a headless run without a script has no pads. Declared after the renderer, so it is destroyed
    // before SDL stops. With `--play-level` a script starts at the level's first frame of play (DeferredInput), so its
    // frames keep their meaning however long the loading screen and an intro movie take.
    std::unique_ptr<coney::ScriptedInput> levelScript;   // the script under the deferred start; before `input`
    std::unique_ptr<coney::platform::PadPipe> levelPipe; // the pad pipe under the deferred start; before `input`
    std::unique_ptr<coney::InputSource> input;
    // The SDL input, when it is the source: the developer overlay mutes its keyboard.
    coney::platform::SdlInput* devices = nullptr;
    coney::ScriptedInput* script = nullptr; // the input script, whose `console` lines the console takes
    if (const std::optional<std::string> scriptPath = options->inputScript; scriptPath) {
        auto events = coney::loadInputScript(*scriptPath);
        if (!events) {
            logError(events.error().message);
            return 1;
        }
        auto scripted = std::make_unique<coney::ScriptedInput>(std::move(*events));
        script = scripted.get();
        // `steer` lines read player 1 and his camera from the level in play (a sandbox's or a story level's).
        scripted->setSteerSource([&playLevel, &sessionPlayMode](std::size_t port) -> std::optional<coney::SteerView> {
            const coney::platform::PlayLevelMode* mode = playLevel ? playLevel.get() : sessionPlayMode();
            if (port != 0 || mode == nullptr) {
                return std::nullopt;
            }
            const coney::anim::Vec3 feet = mode->playerFeet();
            const coney::anim::Vec3 eye = mode->cameraEye();
            const coney::anim::Vec3 target = mode->cameraTarget();
            constexpr float kDegrees = 180.0F / std::numbers::pi_v<float>;
            return coney::SteerView{.x = feet.x,
                                    .y = feet.y,
                                    .cameraHeading = std::atan2(-(target.x - eye.x), target.y - eye.y) * kDegrees};
        });
        // `drop-ai` lines: this entry point is the debug tools' build, so it drops the AI human below the world in the
        // level in play (debug/fighter_drop.h); the release build's sets no sink.
        scripted->setDropSink([&playLevel, &sessionPlayMode](std::optional<double> handle) {
            coney::platform::PlayLevelMode* mode = playLevel ? playLevel.get() : sessionPlayMode();
            if (mode == nullptr) {
                return;
            }
            coney::ai::AiHumans& fighters = mode->fighters();
            if (coney::ai::Brain* brain = coney::debug::dropTarget(fighters.brains(), fighters.playerBrain(), handle);
                brain != nullptr) {
                coney::debug::dropBelowWorld(*brain);
            }
        });
        if (waitsForLevel) {
            levelScript = std::move(scripted);
            auto deferred = std::make_unique<coney::DeferredInput>(*levelScript, levelInPlay);
            input = std::move(deferred);
        } else {
            input = std::move(scripted);
        }
    } else if (options->padPipe) {
        // `--pad-pipe`: a driver program plays player 1 by what it sees of the level in play. With `--play-level` the
        // pipe starts at the level's first frame of play (DeferredInput), as a script does, so the driver's first view
        // is of the level and not of its loading screen.
        auto pipe = std::make_unique<coney::platform::PadPipe>(
            std::cin, std::cout,
            [&playLevel, &sessionPlayMode, &session]() {
                coney::platform::PipeView view;
                view.mode = playLevel ? playLevel.get() : sessionPlayMode();
                view.cars = view.mode != nullptr ? view.mode->cars() : nullptr;
                if (session) {
                    view.records = &session->flow().spawnRecords();
                    view.pickups = session->gameplay().pickups();
                }
                return view;
            },
            // `call NAME`: the level script's function, for a test run that puts the level at a given step.
            [&session](std::string_view name) { return session && session->flow().scripts().call(name); });
        if (commandLineLevel) {
            levelPipe = std::move(pipe);
            auto deferred = std::make_unique<coney::DeferredInput>(
                *levelPipe, [&session] { return session && session->playStarted(); });
            input = std::move(deferred);
        } else {
            input = std::move(pipe);
        }
    } else if (renderer.window()) {
        auto started = coney::platform::SdlInput::start();
        if (started) {
            devices = started->get();
            devices->setLog(logText);
            input = std::move(*started);
        } else {
            logWarning(std::format("{}; running without pads", started.error().message));
        }
    }

    // The debug menus (docs/guides/debug-menu.md), Coney's own tools: a session over the game's services whose input
    // gate sits between the pads and the game, drawn over every frame by the pad menu overlay.
    coney::platform::AudioOutputControls audioControls; // the Audio page's view of the sound output
    coney::debug::DebugServices debugServices;
    // Network play (docs/guides/multiplayer.md): hosted or joined from the Network page, or from the start with
    // `--host` or `--join`; a port that cannot be opened ends the run, as any bad argument does.
    // Its log goes to the session record too (`--net-record`).
    coney::platform::NetPlay netPlay(coney::platform::makeEnetTransport, [&netGame](std::string_view line) {
        printText(line);
        netGame.note(line);
    });
    netGame.attach(netPlay);
    // The session's levels in the game: the host's level loads told to the guests and held for, the guest's game sent
    // to the host's level (docs/guides/multiplayer.md#levels); it follows whichever game session runs.
    coney::platform::SessionLevelGame netLevelGame([&session] { return session ? &*session : nullptr; });
    coney::platform::NetLevels netLevels(netPlay);
    netLevels.setGame(&netLevelGame);
    coney::platform::NetPlayControls netControls(netPlay); // the Network page's view of network play
    debugServices.net = [&netControls]() -> coney::debug::NetControls* { return &netControls; };
    if (!coney::platform::startNetPlay(netPlay, *options)) {
        return 1;
    }
    // The console (docs/guides/console.md), taking the developer set as well; its lines come from the F8 bar below and
    // from the input script.
    coney::platform::GameConsole gameConsole(*options, netPlay, coney::console::Access::Developer);
    if (script != nullptr) {
        gameConsole.listenTo(*script);
    }
    // The Time page's bug report: the run log's ring into the log file.
    if (runLog) {
        debugServices.writeBugReport = [&runLog] { return runLog->writeBugReport(); };
        // The Lighting page's Dump this frame writes beside the log file.
        const auto& logFile = runLog->file();
        if (logFile.has_value()) {
            debugServices.runLogFolder = logFile->parent_path();
        }
    }
    // `--light-trace`: the original's light selections for the Lighting page; a trace that cannot be read ends the
    // run, as a bad input script does.
    if (const std::optional<std::string> tracePath = options->lightTrace; tracePath) {
        auto trace = coney::debug::readLightTrace(*tracePath);
        if (!trace) {
            logError(trace.error().message);
            return 1;
        }
        debugServices.lightTrace = std::move(*trace);
        debugServices.lightTraceName = std::filesystem::path(*tracePath).filename().string();
    }
    // The main loop's pacing (docs/guides/conventions.md#update-and-render). Test mode runs in lockstep with no clock:
    // one step and one render per frame. Otherwise the frame pacer measures real time and the frame clock turns it
    // into fixed steps, rendering blended between them; a cap of 30 is the original's rhythm, one step per frame,
    // unblended.
    const bool testMode = coney::isTestMode(*options);
    constexpr std::uint32_t kStepsPerSecond = 30;
    const auto pacingFor = [](std::uint32_t cap) {
        return cap == kStepsPerSecond ? coney::FramePacing::Lockstep : coney::FramePacing::Interpolated;
    };
    // `--fps-cap N` and `--vsync`, or the VRR mode's cap under the display's refresh rate with vsync off.
    const std::uint32_t fpsCap =
        coney::platform::startPacing(*options, !savedSettings.empty() && coney::debug::savedVrr(savedSettings),
                                     renderer, logText)
            .fpsCap;
    // `--bench-real-time` paces a bench as a player's run, though `--frames` makes it test mode otherwise.
    const bool lockstep = testMode && !options->benchRealTime;
    coney::FrameClock clock(lockstep ? coney::FramePacing::Lockstep : pacingFor(fpsCap));
    renderer.setFpsCap(fpsCap);
    std::optional<coney::platform::FramePacer> pacer;
    if (!lockstep) {
        pacer.emplace(fpsCap, options->showFps ? std::function<void(std::string_view)>(logText)
                                               : std::function<void(std::string_view)>());
    }
    // The real time of each frame and the rates, for the Time and Display pages, and the cap and vsync, changed live
    // there: the frame pacer measures and paces, so only outside test mode, which keeps no real clock.
    const bool windowed = renderer.window().has_value();
    double frameMilliseconds = 0.0;
    if (pacer) {
        debugServices.frameMilliseconds = [&frameMilliseconds] { return frameMilliseconds; };
        debugServices.frameRate = [&pacer] { return pacer->meter().reading(); };
        debugServices.fpsCap = [&pacer] { return pacer->cap(); };
        debugServices.setFpsCap = [&pacer, &clock, pacingFor, &renderer](std::uint32_t cap) {
            pacer->setCap(cap);
            renderer.setFpsCap(cap); // the GPU renderer's present mode follows it
            clock.setPacing(pacingFor(cap));
        };
    }
    if (windowed) {
        debugServices.vsync = [&renderer] { return renderer.vsync(); };
        debugServices.setVsync = [&renderer](bool on) { renderer.setVsync(on); };
    }
    // The sound output (docs/research/sound.md#coneys-implementation): SDL's playback device, or in test mode the
    // offline one, which opens no device and mixes a fixed step of frames per frame. A device that cannot open leaves
    // the run silent, never stopped. Declared after the renderer, so it is destroyed before SDL stops.
    std::unique_ptr<coney::platform::AudioOutput> audio =
        coney::platform::startGameSound(*options, wad ? &*wad : nullptr);
    if (audio) {
        if (options->audioTest) {
            audio->setTestTone(true);
        }
        debugServices.audio = [&audio, &audioControls] { return audioControls.controlsOf(audio.get()); };
    }
    // The client game follows the host's levels in place of a game session, draws each level, its humans and the HUD
    // of this guest's own player slot, and plays the host's sounds and music on this machine's sound
    // (docs/guides/client-world.md#client-game). Made once the sound exists.
    if (options->netView && wad) {
        coney::platform::ClientPresentation presentation;
        if (audio) {
            presentation.sound = &audio->game();
        }
        // The HUD's strings from the disc, as the scripts' bindings give them, and its sound through the game-facing
        // player. The interface cues the level's scripts name (`SoundCfgInterfaceSound`) are not known here, so a
        // cue plays nothing yet (a stand-in: docs/guides/client-world.md#client-game).
        if (auto loaded =
                coney::script::loadGlobalStrings(coney::script::wadScriptSource(*wad), options->language, strings);
            !loaded) {
            logText(std::format("client game: the HUD's strings did not load: {}\n", loaded.error().message));
        }
        presentation.hud.hudString = [&strings](std::uint32_t id) { return std::string(strings.get(id)); };
        presentation.hud.tutorialString = [&strings](std::uint32_t id) {
            return std::string(strings.get(coney::gui::StringTable::Tutorial, id));
        };
        presentation.hud.announceString = [&strings](std::uint32_t id) {
            return std::string(strings.get(coney::gui::StringTable::Announce, id));
        };
        presentation.hud.commandString = [&strings](std::size_t entry) {
            return std::string(strings.get(coney::gui::StringTable::Command, static_cast<std::uint32_t>(entry)));
        };
        presentation.hud.language = [language = options->language] { return language; };
        presentation.hud.sound.play = [&audio](std::string_view name) -> coney::hud::HudSoundHandle {
            return audio ? audio->sounds().play(name).id : 0;
        };
        presentation.hud.sound.stop = [&audio](coney::hud::HudSoundHandle sound) {
            if (audio) {
                audio->sounds().stop(coney::audio::VoiceHandle{sound});
            }
        };
        presentation.hud.sound.playing = [&audio](coney::hud::HudSoundHandle sound) {
            return audio && audio->sounds().isPlaying(coney::audio::VoiceHandle{sound});
        };
        // The level table from the disc's preloads, whose records give each level's radar map
        // (docs/guides/client-world.md#client-hud); without it the guest's radar draws no map.
        if (auto levels = coney::loadLevelTable(coney::script::wadScriptSource(*wad), logText); levels) {
            presentation.levels = std::move(*levels);
        } else {
            logText(std::format("client game: the level table did not load: {}\n", levels.error().message));
        }
        clientGame.emplace(
            netPlay,
            [&renderer, &wad, &sectorBudget](const coney::platform::LevelAt& level, coney::hud::HudOwner& hud) {
                auto scene = coney::platform::ClientLevelScene::load(renderer, *wad, level, sectorBudget, hud, logText);
                return scene ? std::expected<std::unique_ptr<coney::platform::ClientScene>, coney::Error>(
                                   std::move(*scene))
                             : std::unexpected(std::move(scene.error()));
            },
            [&wad](std::string_view level) { return wad->lookup(std::format("{}.lev", level)).has_value(); }, logText,
            &renderer, std::move(presentation));
        netLevels.setGame(&*clientGame);
        modes.push(*clientGame);
    }
    // The game session gets the sound before its first frame, then starts: from boot, or directly at the command
    // line's level, where the run's own options (`--start`, `--camera`, `--freeze-world`, `--trace`, `--scene`,
    // `--script-trace`) apply to the first level it loads.
    if (session) {
        session->attachAudio(audio.get());
        session->setGameEvents(&netPlay.gameEvents());
        session->movies().setSync(netLevels.movieSync());
        session->setHumansTrace(humansTrace);
        session->setNetHumans(&netGame.humans());
        if (commandLineLevel) {
            session->setFirstLevelSetup(
                [&options, &worldEdits](coney::platform::PlayLevelMode& mode) -> std::expected<void, coney::Error> {
                    // `--world-edit`: the level's worlds and collision through the debug tools' world edits.
                    if (worldEdits) {
                        mode.setWorldEdits(worldEdits);
                    }
                    // `--start`: the player (and the camera) somewhere else from the first step, a trace scenario's
                    // start; with `--wait-for-control`, from the first step he has control.
                    if (options->waitForControl) {
                        mode.waitForControl(options->start);
                    } else if (const std::optional<coney::StartPlace> place = options->start; place) {
                        mode.startAt(*place);
                    }
                    // `--camera` and `--freeze-world`: a stable, matched view for comparing with the original's frames.
                    if (const std::optional<coney::CameraPin> pin = options->cameraPin; pin) {
                        mode.pinCamera(*pin);
                    }
                    if (options->freezeWorld) {
                        mode.freezeWorld();
                    }
                    if (options->sceneOnly) {
                        mode.sceneOnly();
                    }
                    // `--give`: player 1's inventory counts from the first step, for a capture that needs an item.
                    mode.giveAtStart(options->gives);
                    if (const std::optional<std::string> tracePath = options->traceFile; tracePath) {
                        if (auto traced = mode.traceTo(*tracePath); !traced) {
                            return std::unexpected(std::move(traced.error()));
                        }
                    }
                    // `--scene`: a scene plays at once, a test aid.
                    if (const std::optional<std::string> scene = options->scene; scene) {
                        if (auto played = mode.playScene(*scene); !played) {
                            return std::unexpected(std::move(played.error()));
                        }
                    }
                    return {};
                });
            session->gameplay().setWorldFrozen(options->freezeWorld);
            // `--script-trace`: every binding call and call into the scripts from the level's Lua state on, to a file
            // the trace keeps open.
            // `--event-log` and `--pad-pipe`: the events from here on, counted from step 0.
            std::shared_ptr<std::ofstream> scriptTraceFile;
            if (const std::optional<std::string> scriptTrace = options->scriptTraceFile; scriptTrace) {
                scriptTraceFile = std::make_shared<std::ofstream>(*scriptTrace, std::ios::binary | std::ios::trunc);
                if (!*scriptTraceFile) {
                    logError(std::format("--script-trace: cannot write {}", *scriptTrace));
                    return 1;
                }
            }
            // `--complete-levels`: the story save the level starts from, made as its Lua state is fresh.
            std::function<void()> ready = [&session, scriptTraceFile, eventsRecording,
                                           completeLevels = options->completeLevels] {
                if (scriptTraceFile) {
                    session->flow().scripts().traceCalls(
                        [file = scriptTraceFile](std::string_view line) { *file << line; });
                }
                if (!completeLevels.empty()) {
                    coney::script::completeLevels(session->flow().scripts(), completeLevels);
                }
                coney::events::setStep(0);
                *eventsRecording = true;
            };
            session->startAtLevel(*commandLineLevel, options->checkpoint.value_or(1), std::move(ready));
        } else {
            session->startStory();
        }
    }
    // What the console's commands reach in the running game: the session (which a jump may start later), the pacing,
    // the sound and the log's bug report.
    gameConsole.setLinks(coney::platform::makeGameConsoleLinks(coney::platform::GameConsoleSources{
        .debugTools = true,
        .rendererKind = rendererKind,
        .renderer = &renderer,
        .session = [&session] { return coney::platform::sessionFacts(session ? &*session : nullptr); },
        .pacer = pacer ? &*pacer : nullptr,
        .clock = &clock,
        .audio = audio.get(),
        .writeBugReport = runLog ? std::function<std::string()>([&runLog] { return runLog->writeBugReport(); })
                                 : std::function<std::string()>(),
    }));
    // The debug menus' level jumps (the Levels and Missions pages), carried out at the start of the next frame, outside
    // any step: by the game session (the level flow's jump, from the front end or a level in play), or, before a
    // session runs (a viewer or a sandbox), by a new session started directly at that level.
    std::optional<std::pair<std::string, int>> pendingStart;
    const auto jumpTo = [&session, &pendingStart, &wad](std::string_view name, int checkpoint) {
        if (session) {
            return session->jumpToLevel(name, checkpoint);
        }
        if (!wad || !coney::platform::worldNamesFor(*wad, name)) {
            return false;
        }
        pendingStart.emplace(std::string(name), checkpoint);
        return true;
    };
    if (wad) {
        // The game's scripts and state for the Lua console and the Cheats page: the session's, however it started.
        coney::platform::connectDebugServices(
            debugServices, [&session]() -> coney::platform::GameSession* { return session ? &*session : nullptr; });
        debugServices.loadLevel = [jumpTo](std::string_view name) { return jumpTo(name, 1); };
        debugServices.loadLevelAt = [jumpTo](std::string_view name, int checkpoint) {
            return jumpTo(name, checkpoint);
        };
    }
    // Before a game session runs, the Levels page lists every level with a world on the disc.
    if (!session && wad) {
        debugServices.playableLevels = [&wad] { return coney::platform::playableLevelNames(*wad); };
    }
    // The play mode, for the Player, Camera and Spawner pages; and the sandbox layouts the Levels page plays, switched
    // to at the start of the next frame (playSandbox below), outside any step.
    // One set of controls, pointed at whichever play mode runs when a page asks.
    coney::platform::PlayLevelControls playControls;
    debugServices.play = [&playLevel, &sessionPlayMode, &playControls]() -> coney::debug::PlayControls* {
        return playControls.controlsOf(playLevel ? playLevel.get() : sessionPlayMode());
    };
    debugServices.sandboxFolder = sandboxFolder(*options);
    std::optional<std::string> pendingSandbox;
    debugServices.loadSandbox = [&pendingSandbox](std::string_view name) {
        pendingSandbox = std::string(name);
        return true;
    };
    // The overrides file: --tunables, or the default in the user's config folder when there is a window (a headless
    // run touches no user folder).
    debugServices.tunablesFile =
        options->tunablesFile.value_or(renderer.window() ? coney::platform::defaultTunablesPath() : std::string{});
    coney::debug::TunableRegistry& tunables = coney::debug::globalTunables();
    coney::debug::registerGameTunables(tunables);
    coney::debug::registerCombatTunables(tunables);
    if (!debugServices.tunablesFile.empty()) {
        auto loaded = tunables.load(debugServices.tunablesFile);
        if (loaded) {
            logText(std::format("tunables: {} overrides from {}\n", *loaded, debugServices.tunablesFile));
        } else if (loaded.error().code != coney::ErrorCode::NotFound) {
            logError(loaded.error().message);
            return 1;
        }
    }
    // The console's own pad gate (docs/guides/console.md#front-end) before the debug tools' gate, so SELECT and R3
    // reach the console first and port 1 is the console's while it is open. Not in test mode, which reads no device.
    coney::console::ConsolePad consolePad(input.get(), gameConsole.console());
    coney::debug::DebugSession debugSession(tunables, debugServices, testMode ? input.get() : &consolePad, logText);
    // The console's developer set (docs/guides/studio/console.md#developer-set): `lua <line>`, in the debug session's
    // script state.
    if (auto lua = coney::debug::registerLuaCommand(gameConsole.console().registry(), debugSession); !lua) {
        std::fprintf(stderr, "console: %s\n", lua.error().message.c_str());
    }
    // The display preset (docs/engine/renderer.md#presets-built): test mode draws PS2, or the preset `--preset` names,
    // whatever the file saved; outside test mode `--preset` is chosen over the file once its values land. The settings
    // settle after each batch of tunable changes, so a preset chosen in the menus writes its values for the next frame.
    coney::DisplaySettings& display = coney::displaySettings();
    display.pin(coney::pinnedDisplayPreset(*options));
    if (const std::optional<coney::DisplayPreset> chosen = options->displayPreset; chosen && !display.pinned()) {
        display.chooseAtNextSettle(*chosen);
    }
    debugSession.gate().addBetweenSteps([&display] { display.settle(); });
    // The game reads its pads through network play, after the gate: a guest sends what their game reads, and a host's
    // pad port 2 is the guest's pad (docs/guides/multiplayer.md#player-two).
    // `--net-replay` plays a recorded session's port 2 over it, and `--net-record` records what port 2 played.
    // The input recording (docs/guides/run-log.md#input-recording): what the game reads from the pads, written beside
    // the log for a person's pads and wherever `--record-input` says. After the gate, so it holds what the game saw
    // (a menu that took the pad is a pad at rest); a `--play-level` run starts at its level's first step of play, as
    // a script does.
    std::unique_ptr<coney::platform::InputRecording> inputRecording;
    {
        const coney::InputRecordingHeader header{.aiSeed = sessionSettings.aiSeed,
                                                 .level = commandLineLevel.value_or(std::string()),
                                                 .checkpoint = commandLineLevel ? options->checkpoint : std::nullopt};
        std::function<bool()> started;
        if (commandLineLevel) {
            started = [&session] { return session && session->inPlay(); };
        }
        std::optional<std::filesystem::path> logPath;
        if (runLog) {
            logPath = runLog->file();
        }
        auto recording = coney::platform::InputRecording::start(*options, logPath, devices != nullptr, header,
                                                                debugSession.gate(), std::move(started));
        if (!recording) {
            logError(recording.error().message);
            return 1;
        }
        inputRecording = std::move(*recording);
        if (inputRecording) {
            // The file's name only: a log never holds a path into a home folder (docs/guides/run-log.md#rules).
            logText(std::format("input recording: writing to {}\n",
                                coney::platform::logPathText(inputRecording->path().filename())));
        }
    }
    coney::platform::NetInput netInput(inputRecording ? &inputRecording->source() : &debugSession.gate(), netPlay);
    netGame.setInner(&netInput);
    modes.setInput(&netGame);
    std::optional<coney::graphics::Font> debugFont;
    if (wad) {
        if (auto sheet = loadSheet(coney::gui::kTextFontSheet); sheet) {
            if (auto font = coney::graphics::Font::fromSheet(std::move(*sheet)); font) {
                debugFont = std::move(*font);
            }
        }
    }
    coney::platform::PadMenuOverlay padMenu(debugSession, std::move(debugFont));
    // A sandbox's play mode plays the HUD's sounds through the game-facing player, when there is sound, by handle (a
    // looping cue is stopped by it).
    const auto sandboxHudSound = [&audio](std::string_view name) -> coney::hud::HudSoundHandle {
        return audio ? audio->sounds().play(name).id : 0;
    };
    // Stops a HUD sound the sandbox started.
    const auto sandboxHudStop = [&audio](coney::hud::HudSoundHandle sound) {
        if (audio) {
            audio->sounds().stop(coney::audio::VoiceHandle{sound});
        }
    };
    // Whether a HUD sound the sandbox started still plays.
    const auto sandboxHudPlaying = [&audio](coney::hud::HudSoundHandle sound) {
        return audio && audio->sounds().isPlaying(coney::audio::VoiceHandle{sound});
    };
    // The Debug draw page's mesh views, which every play mode draws its models through (one for the run: they keep
    // only the options and their own librw light, destroyed with the last mode before the renderer stops).
    const auto meshViews =
        std::make_shared<coney::platform::MeshViews>(debugSession.debugDraw(), &debugSession.lighting());
    if (playLevel) {
        playLevel->setSceneLines(coney::platform::PlayLevelControls::sceneLinesFor(debugSession.debugDraw()));
        playLevel->setMeshViews(meshViews);
        playLevel->setLightingSwitches(&debugSession.lighting());
        playLevel->setSounds(audio ? &audio->sounds() : nullptr);
        playLevel->hud()->setSoundOutput(sandboxHudSound, sandboxHudStop, sandboxHudPlaying);
    }
    if (session) {
        session->setSceneLines(coney::platform::PlayLevelControls::sceneLinesFor(debugSession.debugDraw()));
        session->setMeshViews(meshViews);
        session->setLightingSwitches(&debugSession.lighting());
    }
    // The mode a sandbox or a new game session replaces: the sandbox's play mode or the sandbox viewer; null when
    // neither runs.
    const auto replaceable = [&playLevel, &sandboxViewer]() -> coney::GameMode* {
        if (playLevel) {
            return playLevel.get();
        }
        return sandboxViewer.get();
    };
    // Plays sandbox layout `name` in place of the play mode or sandbox viewer on top (or above whatever runs): with
    // the player when there is a disc for his character, else with the free camera.
    const auto playSandbox = [&](const std::string& name) {
        auto world = loadSandbox(*options, name);
        if (!world) {
            debugSession.print("levels: " + world.error().message);
            return;
        }
        // The mode it replaces must be on top, so no mode above it still runs on it.
        coney::GameMode* replaced = replaceable();
        if (replaced != nullptr && modes.top() != replaced) {
            debugSession.print("levels: finish the mode on top first");
            return;
        }
        if (wad) {
            auto mode = coney::platform::createPlayInSandbox(renderer, *wad, std::move(*world), std::nullopt, logText,
                                                             sandboxSetup(*wad, coney::engineLimitsFor(*options)));
            if (!mode) {
                debugSession.print("levels: " + mode.error().message);
                return;
            }
            if (replaced != nullptr) {
                modes.pop();
            }
            sandboxViewer.reset();
            playLevel = std::move(*mode);
            playLevel->setSceneLines(coney::platform::PlayLevelControls::sceneLinesFor(debugSession.debugDraw()));
            playLevel->setMeshViews(meshViews);
            playLevel->setLightingSwitches(&debugSession.lighting());
            playLevel->setSounds(audio ? &audio->sounds() : nullptr);
            playLevel->hud()->setSoundOutput(sandboxHudSound, sandboxHudStop, sandboxHudPlaying);
            modes.push(*playLevel);
            return;
        }
        auto viewerMode = coney::platform::SandboxViewerMode::create(renderer, std::move(*world), logText);
        if (!viewerMode) {
            debugSession.print("levels: " + viewerMode.error().message);
            return;
        }
        if (replaced != nullptr) {
            modes.pop();
        }
        playLevel.reset();
        sandboxViewer = std::move(*viewerMode);
        modes.push(*sandboxViewer);
    };
    // Starts a game session directly at level `name`, as `--play-level` does, in place of the sandbox's play mode or
    // viewer on top: the debug menus' first level jump when no session runs yet. The mode it replaces goes first, so
    // its sectors leave the budget before the level loads.
    const auto startSessionAt = [&](const std::string& name, int checkpoint) {
        coney::GameMode* replaced = replaceable();
        if (replaced != nullptr && modes.top() != replaced) {
            debugSession.print("levels: finish the mode on top first");
            return;
        }
        if (replaced != nullptr) {
            modes.pop();
        }
        playLevel.reset();
        sandboxViewer.reset();
        coney::platform::GameSession& started = makeSession();
        started.attachAudio(audio.get());
        started.setGameEvents(&netPlay.gameEvents());
        started.movies().setSync(netLevels.movieSync());
        started.setSceneLines(coney::platform::PlayLevelControls::sceneLinesFor(debugSession.debugDraw()));
        started.setMeshViews(meshViews);
        started.setLightingSwitches(&debugSession.lighting());
        started.startAtLevel(name, checkpoint);
        debugSession.print(std::format("levels: playing {} at checkpoint {}", name, checkpoint));
    };
    // The developer overlay (F1), only with a window; without it the pad menu still works.
    std::unique_ptr<coney::platform::ImGuiOverlay> devOverlay;
    if (windowed) {
        auto started =
            coney::platform::ImGuiOverlay::start(renderer, debugSession, coney::platform::defaultOverlayLayoutPath());
        if (started) {
            devOverlay = std::move(*started);
            if (const std::optional<int> shownFor = options->devOverlayFrames; shownFor) {
                devOverlay->showForFrames(static_cast<std::uint64_t>(*shownFor));
            }
        } else {
            logWarning(std::format("{}; running without the developer overlay", started.error().message));
        }
    }
    // The console's F8 bar (docs/guides/console.md#front-end), only with a window, in a Dear ImGui context of its own.
    std::unique_ptr<coney::platform::ConsoleUi> consoleUi;
    if (windowed) {
        auto started = coney::platform::ConsoleUi::start(renderer, gameConsole.console(), consolePad,
                                                         coney::platform::consoleUiSettings(testMode));
        if (started) {
            consoleUi = std::move(*started);
            if (const std::optional<int> openFor = options->consoleOpenFrames; openFor) {
                consoleUi->showForFrames(static_cast<std::uint64_t>(*openFor));
            }
        } else {
            logWarning(std::format("{}; running without the console bar", started.error().message));
        }
    }
    // Both menus and the console's bar draw over every frame, the bar last so it stays on top.
    renderer.setPresentOverlay([&padMenu, &devOverlay, &consoleUi](coney::graphics::RenderDevice& device) {
        padMenu.draw(device);
        if (devOverlay) {
            devOverlay->draw();
        }
        if (consoleUi) {
            consoleUi->draw();
        }
    });
    // `--bench`: the profiler on for the run, its fighters and recording started from the frame hook below
    // (docs/guides/performance.md).
    std::optional<coney::platform::PerfBench> bench;
    if (options->benchFile) {
        bench.emplace(*options);
        // `--bench-fps`: the Display page's FPS counter on from the start, so a capture of the run shows its rate.
        if (options->benchFps) {
            debugSession.display().fpsCounter = true;
        }
    }
    // `--frames` (and so the screenshot of the last frame, which needs it: parseOptions makes sure of it). With
    // `--play-level` they count from the level's first frame of play, like the input script, so a run is as long
    // however long the loading screen and an intro movie take: the loop is stopped by the frame hook below instead.
    const std::optional<std::string> screenshotPath = options->screenshotPath;
    const std::optional<std::uint64_t> playFrameLimit = commandLineLevel ? frameLimit : std::nullopt;
    if (playFrameLimit) {
        frameLimit.reset();
    }
    if (screenshotPath && frameLimit) {
        renderer.requestCapture(*frameLimit - 1, *screenshotPath);
    }
    // `--draw-hash`: the same last frame's draw stream (docs/engine/renderer.md#comparing).
    const bool drawHash = options->drawHash;
    if (drawHash && frameLimit) {
        renderer.requestDrawStream(*frameLimit - 1);
    } else if (drawHash) {
        renderer.prepareDrawStreams(); // the frame is chosen once the level plays
    }
    // How long a `--play-level` run may wait for its level to play before it gives up: 10 minutes of frames, longer
    // than any loading screen and intro movie.
    constexpr std::uint64_t kPlayStartFrames = 18000;
    // A real-time bench draws its loading screen as fast as it goes, far more than 30 frames a second, so it waits
    // for more of them.
    constexpr std::uint64_t kRealTimeStartFrames = kPlayStartFrames * 100;
    const std::uint64_t playStartFrames = lockstep ? kPlayStartFrames : kRealTimeStartFrames;
    std::uint64_t frameIndex = 0;
    std::optional<std::uint64_t> playOrigin;
    std::optional<std::uint64_t> heldAtOrigin; // the loading barrier's held steps at the first frame of play
    const auto playFramesDone = [&]() {
        const std::uint64_t frame = frameIndex++;
        if (!playFrameLimit) {
            return false;
        }
        if (!playOrigin && session && session->playStarted()) {
            playOrigin = frame;
            if (screenshotPath) {
                renderer.requestCapture(frame + *playFrameLimit - 1, *screenshotPath);
            }
            if (drawHash) {
                renderer.requestDrawStream(frame + *playFrameLimit - 1);
            }
        }
        if (!playOrigin && frame >= playStartFrames) {
            logError(std::format("{} never {}", *commandLineLevel,
                                 options->waitForControl ? "gave player 1 control" : "started playing"));
            return true;
        }
        // `--bench-measure` ends the run once its frames are measured, before `--frames` when they come first. The
        // frames a network session's loading barrier held are left out: a host plays as many frames of its level
        // however long a guest's load takes, and its replay, which holds the same steps, as many again.
        if (playOrigin && !heldAtOrigin) {
            heldAtOrigin = netGame.heldSteps();
        }
        const std::uint64_t held = playOrigin ? netGame.heldSteps() - *heldAtOrigin : 0;
        const bool done = playOrigin && (frame - *playOrigin - held >= *playFrameLimit || (bench && bench->measured()));
        // `--bench`: the fighters on the first frame of play (or at `--bench-spawn-step`), the recording from the end
        // of the warm-up.
        if (bench && playOrigin && !done) {
            bench->playFrame(frame - *playOrigin, debugSession.play());
            // `--bench-measure` ends the run after this frame: the screenshot is of it, the run's last.
            if (screenshotPath && bench->measured()) {
                renderer.requestCapture(frame, *screenshotPath);
            }
        }
        return done;
    };

    // The main loop, paced as set up above.
    std::optional<coney::platform::Window> window = renderer.window();
    // The window's events go past the console's bar first, then the developer overlay; while either has the keyboard,
    // the keyboard pad is off.
    coney::FrameHooks hooks;
    coney::platform::HumanWatch humanWatch; // the humans' events for the event log
    hooks.beginFrame = [&window, &devOverlay, &consoleUi, devices, &pendingSandbox, &playSandbox, &pendingStart,
                        &startSessionAt, &session, &playFramesDone, &humanWatch, &playLevel, &sessionPlayMode,
                        &eventFile] {
        // The event log: what the last frame's step did to the humans, then the step the next frame runs.
        if (coney::events::enabled()) {
            humanWatch.update(playLevel ? playLevel.get() : sessionPlayMode());
            coney::events::setStep(coney::events::step() + 1);
            // Flushed every frame: a driver may end the run by killing Coney, and the log must hold every frame.
            if (eventFile) {
                eventFile->flush();
            }
        }
        // A sandbox or level the Levels page asked for, between two frames.
        if (pendingSandbox) {
            const std::string name = *pendingSandbox;
            pendingSandbox.reset();
            playSandbox(name);
        }
        if (pendingStart) {
            const std::pair<std::string, int> start = *pendingStart;
            pendingStart.reset();
            startSessionAt(start.first, start.second);
        }
        if (session) {
            session->beginFrame();
        }
        if (playFramesDone()) {
            return false;
        }
        if (!window) {
            return true;
        }
        const bool running = window->pumpEvents([&devOverlay, &consoleUi](const void* event) {
            return (consoleUi && consoleUi->handleEvent(event)) || (devOverlay && devOverlay->handleEvent(event));
        });
        if (devices != nullptr) {
            devices->setKeyboardEnabled(!(devOverlay && devOverlay->wantsKeyboard()) &&
                                        !(consoleUi && consoleUi->wantsKeyboard()));
        }
        return running;
    };
    if (pacer) {
        coney::platform::FramePacer& paced = *pacer;
        // The pacer's measure of each frame is also the debug menus' frame time.
        hooks.waitForFrame = [&paced, &frameMilliseconds, &clock, &debugSession, &netPlay] {
            // The Time page's scale above 1x makes more fixed steps due per real second (below 1x the time controls
            // hold steps instead), times network play's nudge while joined to a host (a step in 50 or so faster or
            // slower, so this game's input reaches the host in time). Only a real clock is sped up: test mode stays
            // one step a frame.
            clock.setSpeed(debugSession.time().dueSpeedPercent() * netPlay.clockSpeedPercent() / 100);
            const std::uint64_t nanoseconds = paced.waitForFrame();
            frameMilliseconds = static_cast<double>(nanoseconds) / 1'000'000.0;
            netPlay.advance(nanoseconds);
            return nanoseconds;
        };
        hooks.endFrame = [&paced, &audio](std::uint32_t steps) {
            paced.endFrame(steps);
            if (audio) {
                audio->endFrame(steps);
            }
        };
    } else if (audio) {
        hooks.endFrame = [&audio](std::uint32_t steps) { audio->endFrame(steps); };
    }
    // `--mesh-view`: the mesh views from the first frame of play, switched off again after its frames.
    std::optional<coney::platform::MeshViewRun> meshViewRun;
    if (const std::optional<std::string>& spec = options->meshView; spec) {
        auto parsed = coney::debug::parseMeshViewSpec(*spec);
        if (!parsed) {
            std::fprintf(stderr, "coney: %s\n", parsed.error().message.c_str());
            return 2;
        }
        meshViewRun.emplace(*parsed);
        hooks.beginFrame = [inner = std::move(hooks.beginFrame), &meshViewRun, &debugSession] {
            meshViewRun->frame(debugSession);
            return inner();
        };
    }
    // `--world-edit`'s `debugdraw collision`: the Debug draw page's collision wireframe on every frame, reaching as far
    // as the file says; a clip keeps it only with `--record-debug-draw`.
    if (const std::optional<float> wire = worldEdits ? worldEdits->collisionWire() : std::nullopt; wire) {
        const bool shown = !options->recordPath.has_value() || options->recordDebugDraw;
        hooks.beginFrame = [inner = std::move(hooks.beginFrame), &debugSession, radius = *wire, shown] {
            if (shown) {
                debugSession.debugDraw().collision = true;
                debugSession.debugDraw().collisionRadius = radius;
            }
            return inner ? inner() : true;
        };
    }
    // Network play receives before each step and sends after it.
    coney::platform::addNetPlayHooks(hooks, netPlay, netGame, pacer.has_value(), options->netHost || options->netJoin,
                                     options->netStallMs);
    // The time controls hold steps (pause, a scale below 1x), and so does the loading barrier; a held step still reads
    // the pads for the menus, and the frame still renders the game's last step.
    coney::platform::addNetLevelHooks(hooks, modes, netLevels, netGame,
                                      [&debugSession] { return debugSession.time().shouldStep(); });
    // The console's queued commands run before each step, after network play's receive.
    gameConsole.addHooks(hooks);
    // `--bench-spawn-step` counts the steps of play.
    if (bench) {
        hooks.afterStep = [inner = std::move(hooks.afterStep), &bench, &playOrigin] {
            if (inner) {
                inner();
            }
            if (playOrigin) {
                bench->noteStep();
            }
        };
    }
    // `--record`: a clip of the frames as the game draws them (read back before the menus above are drawn) and of
    // the steps' sound (docs/guides/testing.md#clips). It starts at once, or with `--play-level` at the level's first
    // frame of play, as `--frames` counts; without `--frames` the run ends when the clip is done.
    std::unique_ptr<coney::platform::ClipRecorder> clip;
    bool clipDone = false;
    bool clipFailed = false;
    const auto finishClip = [&clip, &clipDone, &clipFailed] {
        clipDone = true;
        auto summary = clip->finish();
        if (!summary) {
            std::fprintf(stderr, "coney: %s\n", summary.error().message.c_str());
            clipFailed = true;
            return;
        }
        const double megabytes = static_cast<double>(summary->bytes) / 1'000'000.0;
        printText(std::format("clip {}: {} frames ({:.2f} s) of {}x{} as {}x{}, {} sound, {:.2f} MB, frames hash "
                              "{:#018x}\n",
                              summary->path, summary->frames,
                              static_cast<double>(summary->frames) / coney::clips::kClipFps, summary->source.width,
                              summary->source.height, summary->size.width, summary->size.height,
                              summary->sound ? "with" : "no", megabytes, summary->framesHash));
        if (summary->bytes > coney::clips::kClipWarnBytes) {
            printText("warning: the clip is over 10 MB; record fewer seconds\n");
        }
    };
    if (const std::optional<std::string>& recordPath = options->recordPath; recordPath) {
        if (!renderer.drawsFrames()) {
            std::fprintf(stderr, "coney: --record needs a window that draws\n");
            return 1;
        }
        auto made = coney::platform::ClipRecorder::create(
            *recordPath, options->recordSeconds.value_or(coney::clips::kMaxClipSeconds), audio != nullptr);
        if (!made) {
            std::fprintf(stderr, "coney: %s\n", made.error().message.c_str());
            return 1;
        }
        clip = std::move(*made);
        renderer.setFrameTap([&clip](std::span<const std::uint8_t> rgba, coney::graphics::Extent size) {
            clip->addFrame(rgba, coney::clips::ClipSize{size.width, size.height});
        });
        if (audio) {
            audio->setStepTap([&clip](std::span<const std::int16_t> samples) { clip->addSound(samples); });
        }
        // `--record-from-frame` without a level counts the run's own frames, from boot.
        const std::uint64_t fromFrame = options->recordFromFrame.value_or(0);
        if (!waitsForLevel && fromFrame == 0) {
            clip->start();
        }
        const bool endsWithClip = !frameLimit && !playFrameLimit;
        hooks.beginFrame = [inner = std::move(hooks.beginFrame), &clip, &clipDone, &debugSession, levelInPlay,
                            endsWithClip, waitsForLevel, armed = !waitsForLevel && fromFrame == 0,
                            keepLines = options->recordDebugDraw, fromFrame, playFrames = std::uint64_t{0}]() mutable {
            // The debug menus' lines in the 3D scene stay off while recording: a clip shows the game only, unless
            // `--record-debug-draw` keeps the lines the run itself switched on (the world edits' wireframe).
            debugSession.debugDraw() = coney::debug::recordedDebugDraw(debugSession.debugDraw(), keepLines);
            // With `--play-level` (or a guest's `--net-view`) the clip starts at the `--record-from-frame` frame of
            // play (0 unless given), counted from the first frame the level plays as an input script is, so a long
            // scripted run is recorded at its end; without a level, at that frame of the run.
            if (!armed && (!waitsForLevel || levelInPlay())) {
                if (playFrames++ >= fromFrame) {
                    armed = true;
                    clip->start();
                }
            }
            if (endsWithClip && clipDone) {
                return false;
            }
            return inner();
        };
        hooks.endFrame = [inner = std::move(hooks.endFrame), &clip, &clipDone, &finishClip](std::uint32_t steps) {
            if (inner) {
                inner(steps); // the sound output: the step's mix reaches the clip here
            }
            if (!clipDone && clip->full()) {
                finishClip();
            }
        };
    }
    modes.runUntilEmpty(timer, clock, hooks, frameLimit);
    if (clip && !clipDone) {
        finishClip(); // the run ended first: a shorter clip
    }
    renderer.setFrameTap({});
    if (audio) {
        audio->setStepTap({});
    }
    if (pacer && options->showFps) {
        logText(pacer->summary());
    }
    if (bench) {
        // `--render-size`'s value or "none", copied to a local so the optional is checked where it is read.
        const std::optional<coney::RenderSize> renderSizeAsked = options->renderSize;
        const std::string renderSizeText = renderSizeAsked
                                               ? std::format("{}x{}", renderSizeAsked->width, renderSizeAsked->height)
                                               : std::string("none");
        const coney::platform::SceneAssets::Totals sceneTotals = renderer.sceneAssets().totals();
        const double sceneMilliseconds = static_cast<double>(sceneTotals.nanoseconds) / 1.0e6;
        auto line =
            bench->finish({{"level", commandLineLevel.value_or(std::string{})},
                           {"checkpoint", std::to_string(options->checkpoint.value_or(1))},
                           {"frames", std::to_string(options->frameLimit.value_or(0))},
                           {"headless", options->headless ? "yes" : "no"},
                           {"vsync", options->vsync ? "on" : "off"},
                           // What `--render-size` asked for and the window the run drew in (docs/engine/
                           // renderer-performance.md#benchmark); a headless run has no window.
                           {"render_size", renderSizeText},
                           {"window", options->headless ? std::string("none")
                                                        : std::format("{}x{}", windowDesc.width, windowDesc.height)},
                           {"build", CONEY_BUILD_TYPE},
                           {"renderer", coney::platform::glRendererName()},
                           // "gpu" when the humans are skinned on the GPU: by GL3's librw pipeline, or by the GPU
                           // renderer's own shader, which skins whatever `--cpu-skinning` says.
                           {"skinning", (coney::platform::characterSkinOn() ||
                                         coney::platform::RenderEngine::skinsInShaders(renderer.backend()))
                                            ? "gpu"
                                            : "cpu"},
                           // What converting the world's textures and meshes into Coney's formats cost this run
                           // (docs/engine/renderer.md#frame-description): none of it under GL3.
                           {"scene_assets", renderer.sceneAssets().converting() ? "converting" : "not converting"},
                           {"scene_assets_textures", std::to_string(sceneTotals.textures)},
                           {"scene_assets_meshes", std::to_string(sceneTotals.meshes)},
                           {"scene_assets_texture_bytes", std::to_string(sceneTotals.textureBytes)},
                           {"scene_assets_mesh_bytes", std::to_string(sceneTotals.meshBytes)},
                           {"scene_assets_peak_bytes", std::to_string(sceneTotals.peakBytes)},
                           {"scene_assets_convert_ms", std::format("{:.2f}", sceneMilliseconds)}});
        if (!line) {
            std::fprintf(stderr, "coney: %s\n", line.error().message.c_str());
            return 1;
        }
        printText(*line);
    }

    if (worldEdits) {
        logText(worldEdits->summary());
    }
    if (worldViewer) {
        logText(worldViewer->summary());
    }
    if (characterViewer) {
        logText(characterViewer->summary());
    }
    if (playLevel) {
        logText(playLevel->summary());
    }
    if (const coney::platform::PlayLevelMode* level = sessionPlayMode(); level != nullptr) {
        logText(level->summary());
    }
    if (sandboxViewer) {
        logText(sandboxViewer->summary());
    }
    if (audio && options->audioTest) {
        logText(audio->summary());
    }
    // Leaving network play: the other games get this one's Bye before its connections close.
    coney::platform::finishNetPlay(netPlay, *options);
    coney::platform::printRendererSummary(renderer);
    if (session) {
        coney::platform::printGameSummary(*session, audio.get(), objectSounds, testMode);
    }

    // The game session goes before the sound output (declared further down, so destroyed first), whose game sound its
    // scripts' binding context and play modes still point at: tearing those down afterwards read freed sound state and
    // crashed `--play-level level95` at exit.
    session.reset();

    // Report the screenshot: where it went and a summary that says whether anything was drawn.
    if (const auto& capture = renderer.capture(); capture) {
        if (!capture->has_value()) {
            logError(capture->error().message);
            return 1;
        }
        const coney::platform::CapturedFrame& frame = capture->value();
        logText(std::format("screenshot {} ({}x{}): {} of {} pixels differ from the background, hash {:#018x}\n",
                            frame.path, frame.size.width, frame.size.height, frame.stats.notBackground,
                            frame.stats.pixels, frame.stats.hash));
    }
    // `--draw-hash`: counts and the hash only, never what was drawn (LEGAL.md).
    if (drawHash) {
        const auto& stream = renderer.drawStream();
        if (!stream) {
            logError("--draw-hash: the last frame was never drawn");
            return 1;
        }
        const coney::platform::DrawCounts& counts = stream->counts();
        logText(std::format("draw stream: {} records: {} Im2D, {} Im3D and {} atomic draws of {} vertices, {} camera, "
                            "{} raster and {} frame operations, hash {:#018x}\n",
                            counts.records, counts.im2dDraws, counts.im3dDraws, counts.atomicDraws, counts.vertices,
                            counts.cameraOps, counts.rasterOps, counts.frameOps, stream->hash()));
    }
    return clipFailed ? 1 : 0;
}
