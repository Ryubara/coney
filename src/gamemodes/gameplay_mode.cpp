// SPDX-License-Identifier: GPL-3.0-or-later
#include "gamemodes/gameplay_mode.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "ai/ai_config.h"
#include "ai/brain.h"
#include "ai/brains.h"
#include "ai/gangs.h"
#include "ai/player_brain.h"
#include "ai/route_planner.h"
#include "ai/scripted_brains.h"
#include "ai/scripted_hub.h"
#include "ai/scripted_humans.h"
#include "ai/scripted_story.h"
#include "ai/spawners.h"
#include "animation/anim_math.h"
#include "camera/camera_view.h"
#include "camera/cameras.h"
#include "characters/character_class.h"
#include "characters/character_types.h"
#include "core/game_random.h"
#include "core/game_timer.h"
#include "core/log.h"
#include "effects/ground_fog.h"
#include "effects/level_effects.h"
#include "gamemodes/game_mode_stack.h"
#include "gamemodes/pause_mode.h"
#include "gamemodes/player_frame.h"
#include "gamemodes/system_music.h"
#include "gui/global_strings.h"
#include "hud/game_hints.h"
#include "hud/hud.h"
#include "human/human.h"
#include "raycast/collision_mesh.h"
#include "scripting/anim_callbacks.h"
#include "scripting/lua_value.h"
#include "scripting/lua_vm.h"
#include "scripting/object_bindings.h"
#include "scripting/sound_bindings.h"
#include "scripting/story_bindings.h"
#include "warriors/crime_reports.h"
#include "world_objects/object_breaks.h"
#include "world_objects/spawn_records.h"
#include "world_objects/volume_boxes.h"

namespace coney {

namespace {

// A car's message: a hit's damaged part, its fire or its explosion (docs/research/cars.md).
constexpr int kCarMessage = 0x19;
// The materials a camera sees through: 30 `LOW_FENCE`, 2 `GLASS`, 122 `RAILING` and 107 `CHAINLINK_NOCLIMB`
// (docs/research/ai-gangs.md#spawner-unseen).
constexpr std::array<std::uint8_t, 4> kSeeThroughMaterials{30, 2, 122, 107};
// The largest float below 1, so a draw stays in [0, 1).
constexpr float kBelowOne = 0.99999994F;
// The tag spot's state that makes it blank, to be painted in (message 0x19), and the event a tagger gets at a tag's
// end (docs/research/crimes.md#tagging).
constexpr int kTagBlankState = 4;
constexpr int kTagEndEventId = 0xe;

// The level as the gangs' spawners see it: player 1 and the bound humans from the scripts' hold, the route graph and
// player 1's camera for the spots out of sight, the gangs' turf boxes, and a new human made by the scripts' own
// `HuCreate`, so it is kept, numbered and made in the world as a script's would be.
class ScriptSpawnerWorld final : public ai::SpawnerWorld {
  public:
    ScriptSpawnerWorld(ai::ScriptedBrains& scripted, script::ScriptSystem& scripts, const camera::Cameras* cameras,
                       const world_objects::VolumeBoxes* boxes, const raycast::CollisionMesh* collision,
                       GameRandom& random)
        : m_scripted(&scripted), m_scripts(&scripts), m_cameras(cameras), m_boxes(boxes), m_collision(collision),
          m_random(&random) {}

    // Spawner_PlaceOutOfView's camera, random draw and turf steps around the search (ai::outOfSightNode())
    // (docs/research/ai-gangs.md#spawner-placement).
    // @orig 0x001673b8 Spawner_PlaceOutOfView (unknown)
    [[nodiscard]] std::optional<anim::Vec3> outOfSight(float value, int gang) override {
        const std::optional<anim::Vec3> player = playerPosition();
        const ai::RoutePlanner* planner = m_scripted->owner().planner();
        if (!player || planner == nullptr) {
            return std::nullopt;
        }
        // Coney's choice: player 1's camera always. With two players the original takes, for states 6 and 10, the
        // camera nearer the dispatch entry and refuses a node the other camera sees; Coney has one player (co-op is
        // not built). With no camera the player's own position is the eye, looking along +y.
        ai::PlacementCamera camera;
        camera.eye = *player;
        if (m_cameras != nullptr) {
            const camera::CameraView& view = m_cameras->view();
            camera =
                ai::PlacementCamera{.eye = view.position,
                                    .forward = anim::normalise(anim::subtract(view.lookAt, view.position)),
                                    .halfFovRadians = view.fieldOfView * 0.5F * std::numbers::pi_v<float> / 180.0F};
        }
        // `Random_Float`: the next number of the tactics stream (0x006eb8a0) over 2^32.
        const ai::PlacementRandom random = [this] {
            constexpr double kRange = 4294967296.0;
            return std::min(static_cast<float>(static_cast<double>(m_random->next(RandomStream::Tactics)) / kRange),
                            kBelowOne);
        };
        const std::optional<anim::Vec3> spot = ai::outOfSightNode(*planner, *player, camera, value, random);
        if (!spot || !inTurf(gang, *spot)) {
            return std::nullopt;
        }
        return spot;
    }

    // @coney-only Coney's spawner world: what the spawners ask of the scripted brains
    [[nodiscard]] std::optional<anim::Vec3> playerPosition() const override {
        const ai::Brain* player = m_scripted->player();
        return player != nullptr ? std::optional(player->human().position()) : std::nullopt;
    }

    // `Camera_AnyPlayerCanSeePoint` with player 1's camera (Coney has one): the sphere is seen when it lies within the
    // view distance, reaches into the view and no wall of the collision mesh stands between the eye and its centre
    // (low fences, glass, railings and unclimbable chain-link do not hide it). Coney stand-in for the six-plane
    // frustum test: a cone of half the field of view, widened by the sphere. No camera sees nothing.
    // @orig 0x001202e8 Camera_AnyPlayerCanSeePoint (unknown)
    // @orig 0x00122548 Camera_CanSeePoint (unknown)
    [[nodiscard]] bool seen(anim::Vec3 centre, float radius) const override {
        if (m_cameras == nullptr) {
            return false;
        }
        const camera::CameraView& view = m_cameras->view();
        const anim::Vec3 toCentre = anim::subtract(centre, view.position);
        const float distance = anim::length(toCentre);
        if (distance - radius > view.farClip) {
            return false;
        }
        if (distance > radius) {
            const anim::Vec3 forward = anim::normalise(anim::subtract(view.lookAt, view.position));
            const float angle = std::acos(std::clamp(anim::dot(toCentre, forward) / distance, -1.0F, 1.0F));
            const float halfFov = view.fieldOfView * 0.5F * std::numbers::pi_v<float> / 180.0F;
            if (angle > halfFov + std::asin(radius / distance)) {
                return false;
            }
        }
        // The occlusion ray to the centre, as long as the distance less the radius.
        constexpr float kRayShort = 1e-5F;
        const float length = distance - radius - kRayShort;
        if (m_collision == nullptr || length <= 0.0F) {
            return true;
        }
        const anim::Vec3 direction = anim::scale(toCentre, 1.0F / distance);
        const raycast::Ray ray{.origin = {view.position.x, view.position.y, view.position.z},
                               .direction = {direction.x, direction.y, direction.z},
                               .length = length};
        return !m_collision->rayCast(ray, kSeeThroughMaterials, 0).has_value();
    }

    // @coney-only Coney's spawner world: what the spawners ask of the scripted brains
    [[nodiscard]] bool alive(double handle) const override {
        const auto found = m_scripted->bound().find(handle);
        return found != m_scripted->bound().end() && found->second->human().alive();
    }

    // @coney-only Coney's spawner world: what the spawners ask of the scripted brains
    [[nodiscard]] bool policeGang(int gang) const override {
        const ai::Gang* found = m_scripted->owner().gangs().find(gang);
        return found != nullptr && found->kind() == ai::kPoliceKind;
    }

    // Spawner_MakeHuman's human, made through the scripts' own `HuCreate` so it is kept and numbered as a script's
    // (docs/research/ai-gangs.md#spawners).
    // @orig 0x0016d860 Spawner_MakeHuman (unknown)
    double spawn(const ai::SpawnRequest& request) override {
        auto position = std::make_shared<script::Table>();
        for (std::size_t i = 0; i < request.position.size(); ++i) {
            if (!position->set(script::Value(static_cast<double>(i + 1)), script::Value(request.position.at(i)))) {
                return 0.0;
            }
        }
        const std::array<script::Value, 7> args{script::Value(request.name),
                                                script::Value(static_cast<double>(request.type)),
                                                script::Value(std::move(position)),
                                                script::Value(static_cast<double>(request.heading)),
                                                script::Value(request.model),
                                                script::Value(0.0),
                                                script::Value(static_cast<double>(request.gang))};
        script::LuaVm& vm = m_scripts->vm();
        const auto made = vm.call(vm.global("HuCreate"), args);
        if (!made || made->empty()) {
            return 0.0;
        }
        return made->front().number().value_or(0.0);
    }

    // Spawner_MakeHuman's last step: the spawner's callback with (human, gang, spawner name).
    // @orig 0x0016d860 Spawner_MakeHuman (unknown)
    void spawned(std::string_view callback, double handle, int gang, std::string_view spawner) override {
        // A name that is not a function calls nothing, without a message (0x0016d860 checks before it calls).
        if (!m_scripts->hasFunction(callback)) {
            return;
        }
        const std::array<script::Value, 3> args{script::Value(handle), script::Value(static_cast<double>(gang)),
                                                script::Value(std::string(spawner))};
        m_scripts->call(callback, args);
    }

  private:
    // Whether `point` lies in one of the gang's turf boxes; a gang with no turf (or no boxes kept) takes any point.
    [[nodiscard]] bool inTurf(int gang, anim::Vec3 point) const {
        return ai::pointInTurf(m_scripted->owner().gangs().find(gang), m_boxes, point);
    }

    ai::ScriptedBrains* m_scripted;
    script::ScriptSystem* m_scripts;
    const camera::Cameras* m_cameras;
    const world_objects::VolumeBoxes* m_boxes;
    const raycast::CollisionMesh* m_collision;
    GameRandom* m_random;
};

} // namespace

// @coney-only Coney's wiring of the mode's services
GameplayMode::GameplayMode(graphics::RenderDevice& device, script::ScriptSystem& scripts,
                           script::BindingContext& context, GameState& state, CreatedHumans& humans,
                           world_objects::WorldFlags& flags, const script::RecordedCalls& recorded, LevelLoader loader,
                           std::function<void(std::string_view)> log)
    : m_device(device), m_scripts(scripts), m_context(context), m_state(state), m_humans(humans), m_flags(flags),
      m_recorded(recorded), m_loader(std::move(loader)), m_log(std::move(log)),
      m_objectServices(scripts, flags, nullptr) {
    m_objectServices.setPlayers(&state, &humans);
    // Network play: the objects' sounds are raised on the binding context's events, which the session sets later.
    m_objectServices.setEvents(&context.events);
    // A broken prop's piece becomes a spawn record of the level.
    m_objectServices.setSpawnRecords(context.spawnRecords);
    // Damage a human does reaches the volume boxes he stands in as their message 6, (human, box, object).
    m_objectServices.setDamageReceiver([this](double human, double object) { sendDamageMessage(human, object); });
    // A human's car hit reaches the car's own handler and the cars' general one as message 0x19.
    m_objectServices.setCarHitReceiver([this](double car, double human, int part, bool broke) {
        if (m_context.messages != nullptr) {
            static_cast<void>(m_context.messages->deliverFromCar(m_scripts, car, kCarMessage, human,
                                                                 static_cast<double>(part), broke));
        }
    });
}

// @coney-only Coney's wiring of the mode's services
GameplayMode::~GameplayMode() {
    endLevel();
    if (m_context.objects == &m_objects) {
        m_context.objects = nullptr;
    }
    if (m_context.crimes == &m_objectServices.crimeServices()) {
        m_context.crimes = nullptr;
    }
}

// @orig 0x001607b8 UnloadLevel (unknown)
void GameplayMode::endLevel() {
    // The level first: its humans are what the brains refer to, its player what the cameras follow. Then the cameras,
    // whose locator reads the scripts' hold, then the hold, then the brains it holds. Coney's choice: the level file
    // goes every time (UnloadLevel's keep), as each start loads its level whole.
    m_level.reset();
    // UnloadLevel clears the level-end request (`+0x14c`, at `0x00160cc0`), so the next level plays.
    m_state.levelChangeAsked = false;
    // UnloadLevel's HUD shut-down: the level's hints, objectives, bars, timers and blips go with it (the radar stops
    // locating its objects), so every start of the next level, however it comes, finds the HUD clean.
    if (m_context.hud != nullptr) {
        m_context.hud->levelShutDown();
    }
    if (m_context.cameras == m_cameras.get()) {
        m_context.cameras = nullptr;
    }
    m_cameras.reset();
    // The level's objects go with it, and with them the level's collision mesh and path data they pointed at.
    m_objects.clear();
    m_objects.world =
        world_objects::ObjectWorld{.services = &m_objectServices, .random = &m_state.random, .knock = nullptr};
    if (m_context.effects == m_effects.get()) {
        m_context.effects = nullptr;
    }
    m_objectServices.setParticles(nullptr, {});
    m_objectServices.setCars(nullptr);
    if (m_context.cars == m_cars.get()) {
        m_context.cars = nullptr;
    }
    m_cars.reset();
    m_effects.reset();
    // The trigger spheres and the flag network go with the level's objects.
    if (m_context.spheres == &m_spheres) {
        m_context.spheres = nullptr;
    }
    if (m_context.tagSpots == &m_tagSpots) {
        m_context.tagSpots = nullptr;
    }
    m_tagSession.reset();
    m_tagSpots.clear();
    if (m_context.radios == &m_radios) {
        m_context.radios = nullptr;
    }
    // A radio's sound stops with the level.
    if (m_context.sound != nullptr) {
        for (const world_objects::Radio& radio : m_radios.all()) {
            m_context.sound->stopSound(radio.sound);
        }
    }
    m_radios.clear();
    if (m_context.flagNet == &m_flagNet) {
        m_context.flagNet = nullptr;
    }
    m_spheres.clear();
    m_flagNet.clear();
    if (m_context.ai == m_scripted.get()) {
        m_context.ai = nullptr;
    }
    m_objectServices.setBrains(nullptr);
    m_objectServices.setCrimeHud({});
    m_scripted.reset();
    m_brains.reset();
    if (m_scenes && m_context.scenes == m_scenes.get()) {
        m_context.scenes = m_scenesBefore; // the front end's, say, again
    }
    m_scenes.reset();
    if (m_context.lighting == m_lighting.get()) {
        m_context.lighting = nullptr;
    }
    m_lighting.reset();
    m_systemLights.clear();
    m_systemEmitters.clear();
}

void GameplayMode::setEngineLimits(EngineLimits limits) {
    m_limits = limits;
    m_spheres.setEngineLimits(limits);
    if (m_context.boxes != nullptr) {
        m_context.boxes->setEngineLimits(limits);
    }
    if (m_brains) {
        m_brains->setEngineLimits(limits);
    }
}

void GameplayMode::enter() {
    // Not ported (#548): entering an Armies of the Night level from another level keeps whether player 2 is in.
    // The level's brains and gangs (InitLevel's AI reset), which its script's bindings drive. The calls on the humans
    // the script creates wait until the level has loaded its characters and made them.
    endLevel();
    // Mode 1's audio set-up (docs/research/level-loading.md#mode-1, step 1).
    if (m_context.sound != nullptr) {
        m_context.sound->gameplayEntered();
    }
    m_brains = std::make_unique<ai::Brains>(m_aiVariation);
    // The run's engine limits preset, for the level's brains and gangs (docs/guides/running-options.md#engine-limits).
    m_brains->setEngineLimits(m_limits);
    // What the scripts' handles name: a human, else a live world object (IsInsideBox on a thrown bottle, a flag on an
    // object), at its spawn record's place and heading.
    m_scripted = std::make_unique<ai::ScriptedBrains>(
        *m_brains, m_flags, [this](double handle) -> std::optional<world_objects::Placement> {
            if (std::optional<world_objects::Placement> human = m_humans.placement(handle)) {
                return human;
            }
            const world_objects::SpawnRecord* record =
                m_context.spawnRecords != nullptr ? m_context.spawnRecords->find(handle) : nullptr;
            if (record == nullptr || record->removed) {
                return std::nullopt;
            }
            // The heading its rotation turns +y to (0 along +y, counter-clockwise from above).
            const auto& q = record->rotation;
            const anim::Vec3 ahead = anim::transformDirection(anim::matrixFromQuat(anim::Quat{q[0], q[1], q[2], q[3]}),
                                                              anim::Vec3{0.0F, 1.0F, 0.0F});
            return world_objects::Placement{.position = record->position,
                                            .headingDegrees =
                                                std::atan2(-ahead.x, ahead.y) * 180.0F / std::numbers::pi_v<float>};
        });
    m_scripted->setScripts(&m_scripts);
    m_scripted->setMessages(m_context.messages);
    if (m_context.animCallbacks != nullptr) {
        m_context.animCallbacks->clear();
    }
    m_scripted->setAnimCallbacks(m_context.animCallbacks);
    // Human_MakePlayer's follow for player 1's crew, in the scripts' order: what they give the gang next replaces it.
    m_scripted->setPlayerMade([this](double handle) {
        m_crewChief = handle;
        script::issueWarriorCommand(m_scripts, m_context, handle, ai::kCrewFollow, true);
    });
    m_scripted->hold();
    // The level's scenes, which the script preloads and plays; their end functions and preload callbacks call it.
    if (m_sceneMaker) {
        m_scenes = m_sceneMaker();
    }
    if (m_scenes) {
        m_scenes->setScriptCall([this](std::string_view function, std::span<const double> args) {
            std::vector<script::Value> values(args.begin(), args.end());
            m_scripts.call(function, values);
        });
        m_scenesBefore = m_context.scenes;
        m_context.scenes = m_scenes.get();
    }
    // The characters' rules the configuration set (the rage handlers, the formations' default slots).
    if (m_context.state != nullptr) {
        m_scripted->humanHost().applyRules(m_context.state->characters);
    }
    // The last level's objects are gone, and their handlers and boxes with them.
    if (m_context.messages != nullptr) {
        m_context.messages->clear();
    }
    if (m_context.boxes != nullptr) {
        m_context.boxes->clear();
        // A human the scripts made still resolves after `HuDelete` (Coney keeps every one for the level).
        m_context.boxes->setResolves([this](double handle) { return m_humans.find(handle) != nullptr; });
    }
    m_context.ai = m_scripted.get();
    // What the hub's bindings read beyond the brains: the configuration's categories and flee percentages, the
    // workout's tuning, the store boxes and their flags, and the crimes.
    wireHub();
    // The crimes the scripts report reach the level's gangs and police; the story's per-level switches start clear.
    m_context.crimes = &m_objectServices.crimeServices();
    m_objectServices.setBrains(m_scripted.get());
    // Player 1's crime messages: the HUD shows the crime message of his last crime type (`CfgCrimeMessage`).
    m_objectServices.setCrimeHud([this](int message) {
        if (m_context.hud == nullptr) {
            return;
        }
        const int type = m_state.player.crimes.lastCrime();
        const std::string_view text =
            m_context.strings != nullptr && type >= 0
                ? m_context.strings->get(gui::StringTable::Crime, static_cast<std::uint32_t>(type))
                : std::string_view{};
        m_context.hud->setWanted(message, text);
    });
    if (m_context.state != nullptr) {
        m_context.state->story.resetForLevel();
        // The same reset sets the power-up switch on (CfgPowerupPickup).
        m_context.state->hub.powerupPickup = true;
    }
    // The level's trigger spheres, round the objects the scripts name, and its flag network for the pedestrians.
    m_spheres.setLocate([this](double handle) { return objectPosition(handle); });
    m_spheres.setClearLine([this](const std::array<float, 3>& from, const std::array<float, 3>& to) {
        const raycast::CollisionMesh* mesh = m_objects.world.collision;
        if (mesh == nullptr) {
            return true;
        }
        const raycast::Vec3 d{to[0] - from[0], to[1] - from[1], to[2] - from[2]};
        const float length = std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z));
        if (length < 1e-4F) {
            return true;
        }
        const raycast::Ray ray{.origin = {from[0], from[1], from[2]},
                               .direction = {d.x / length, d.y / length, d.z / length},
                               .length = length};
        return !mesh->rayCast(ray, {}, 0).has_value();
    });
    // Mode 1's test: the walkable line of the level's path data, its start's area found under the sphere's centre
    // (docs/research/trigger-updates.md#accepts). With no path data or no collision, every line passes.
    m_spheres.setConnected([this](const std::array<float, 3>& from, const std::array<float, 3>& to) {
        const raycast::CollisionMesh* mesh = m_objects.world.collision;
        const ai::RoutePlanner* planner = m_brains ? m_brains->planner() : nullptr;
        if (mesh == nullptr || planner == nullptr) {
            return true;
        }
        const world::GroundProbe probe = ai::groundProbe(*mesh);
        return planner->map().connected({from[0], from[1], from[2]}, {to[0], to[1], to[2]}, &probe);
    });
    m_context.spheres = &m_spheres;
    m_radios.clear();
    m_context.radios = &m_radios;
    m_tagSpots.clear();
    m_tagSession.reset();
    m_tagTicks = 0.0;
    m_context.tagSpots = &m_tagSpots;
    m_scripted->storyHost().setTagHandler(
        [this](double human, double tag, double flag) { startTag(human, tag, flag); });
    // HuIsTagging: player 1 in his stick game, or a spot's tagger while the spot paints in.
    m_scripted->humanHost().setTaggingQuery([this](double human) {
        if (m_tagSession && !m_tagSession->ended() && m_tagSession->human() == human) {
            return true;
        }
        return std::ranges::any_of(m_tagSpots.all(), [human](const world_objects::TagSpot& spot) {
            return spot.tagger == human && spot.fadeMode == world_objects::TagSpot::kFadingIn;
        });
    });
    // GoalTag's spray starts as HuTag's does; its other tag is made blank with message 0x19 state 4.
    m_scripted->humanHost().setTagStart([this](double human, double tag, double flag) { startTag(human, tag, flag); },
                                        [this](double tag) { m_tagSpots.setState(tag, kTagBlankState); });
    // A spot telling an AI tagger he is done (message 0x13) ends his spray as Tag_End does: he gets event 14 with
    // the tag and whether it was finished. **Coney's reading**: the human's handling of 0x13 is not traced.
    m_tagSpots.setTaggerMessage([this](double human, int message, double tag) {
        const HumanCreation* player = m_humans.player(1);
        if (message != world_objects::TagSpots::kTaggerDone || (player != nullptr && player->handle == human) ||
            m_context.messages == nullptr) {
            return;
        }
        const world_objects::TagSpot* spot = m_tagSpots.find(tag);
        const bool finished = spot != nullptr && spot->fraction >= 1.0F;
        m_log(std::format("tag: human {:.0f} {} tag {:.0f}\n", human, finished ? "finished" : "stopped", tag));
        m_context.messages->deliver(m_scripts, human, kTagEndEventId, 0.0, tag, finished ? 1.0 : 0.0);
    });
    m_uncuff.reset();
    m_uncuffHooked = nullptr;
    m_scripted->humanHost().setArrestHook([this](ai::Brain& brain, bool arrested) { onArrest(brain, arrested); });
    m_context.flagNet = &m_flagNet;
    m_scripted->setFlagNet(&m_flagNet);
    m_scripted->storyHost().setBoxes(m_context.boxes);
    wireScoutServices();
    // Player 1's cameras, which the script sets up before the level makes him; CamSetSecondary finds its human live.
    m_cameras = std::make_unique<camera::Cameras>();
    m_cameras->setLocator([scripted = m_scripted.get()](double handle) -> std::optional<anim::Vec3> {
        const std::optional<world_objects::Placement> placement = scripted->humanPlacement(handle);
        if (!placement) {
            return std::nullopt;
        }
        return anim::Vec3{placement->position[0], placement->position[1], placement->position[2]};
    });
    // CamCanSee's objects: a spawned object, else a pane or door.
    m_cameras->setObjectLocator([this](double handle) -> std::optional<anim::Vec3> {
        if (m_context.spawnRecords != nullptr) {
            if (const world_objects::SpawnRecord* record = m_context.spawnRecords->find(handle)) {
                return anim::Vec3{record->position[0], record->position[1], record->position[2]};
            }
        }
        return m_objects.positionOf(handle);
    });
    // The win camera starts on its target where he stands and faces; player 1 where a teleport the level has not
    // applied yet puts him (the scripts move the winner and start the camera in one frame).
    m_cameras->setPlacer(
        [this, scripted = m_scripted.get()](double handle) -> std::optional<std::pair<anim::Vec3, float>> {
            std::optional<world_objects::Placement> placement = scripted->humanPlacement(handle);
            if (const HumanCreation* player = m_humans.player(1); player != nullptr && player->handle == handle &&
                                                                  player->teleported &&
                                                                  player->teleports != m_playerTeleports) {
                placement = player->teleported;
            }
            if (!placement) {
                return std::nullopt;
            }
            const std::array<float, 3>& p = placement->position;
            return std::pair{anim::Vec3{p[0], p[1], p[2]}, placement->headingDegrees};
        });
    // The rail's mode 3 reads its target's locomotion velocity.
    m_cameras->setVelocityLocator([scripted = m_scripted.get()](double handle) -> std::optional<anim::Vec3> {
        if (const ai::Brain* brain = scripted->brain(handle); brain != nullptr) {
            return brain->human().velocity();
        }
        return std::nullopt;
    });
    // A locked camera's kept-in-view push moves a human the scripts made, keeping his heading.
    m_cameras->setMover([scripted = m_scripted.get()](double handle, anim::Vec3 feet) {
        if (ai::Brain* brain = scripted->brain(handle); brain != nullptr) {
            brain->human().place(feet, brain->human().heading());
        }
    });
    m_context.cameras = m_cameras.get();
    // The level script spawns the level's panes and doors into gameplay's objects, typed by what the boot scripts'
    // `CfgSetGlassProperties` calls recorded.
    script::applyRecordedGlassTypes(m_recorded, m_objects.glass);
    // The player's turning as the preloads configured it (`CfgSetTurnRates`, `CfgTurnRate`), whichever way the game
    // reached the level.
    applyTurnConfig(m_recorded);
    m_context.objects = &m_objects;
    // A fresh light manager and fog for the level, which its scripts' SetLight and SetFogColor fill.
    m_lighting = std::make_unique<graphics::LevelLighting>();
    m_context.lighting = m_lighting.get();
    // The level's particles and motion blur; an attached particle system follows a human the scripts made.
    m_effects = std::make_unique<effects::LevelEffects>();
    // The litter's rays meet the level's collision, once the level has given the objects theirs.
    m_effects->litterRay = [this](anim::Vec3 from, anim::Vec3 to) -> std::optional<effects::LitterHit> {
        const raycast::CollisionMesh* mesh = m_objects.world.collision;
        const anim::Vec3 d = anim::subtract(to, from);
        const float length = std::sqrt(anim::dot(d, d));
        if (mesh == nullptr || length < 1e-4F) {
            return std::nullopt;
        }
        const raycast::Ray ray{.origin = {from.x, from.y, from.z},
                               .direction = {d.x / length, d.y / length, d.z / length},
                               .length = length};
        const std::optional<raycast::RayHit> hit = mesh->rayCast(ray, {}, 0);
        if (!hit) {
            return std::nullopt;
        }
        return effects::LitterHit{.point = anim::add(from, anim::scale(d, hit->t / length)),
                                  .normal = anim::Vec3{hit->normal.x, hit->normal.y, hit->normal.z}};
    };
    // The rain's ground is the level's collision, once the level has given the objects theirs.
    m_effects->rainGround = [this] { return m_objects.world.collision; };
    m_effects->particles.setLocator([scripted = m_scripted.get()](double handle) -> std::optional<anim::Vec3> {
        const std::optional<world_objects::Placement> placement = scripted->humanPlacement(handle);
        if (!placement) {
            return std::nullopt;
        }
        return anim::Vec3{placement->position[0], placement->position[1], placement->position[2]};
    });
    m_context.effects = m_effects.get();
    // The level's parked cars; the police car's lights are particles.
    m_cars = std::make_unique<world_objects::Cars>();
    m_cars->setParticles(&m_effects->particles);
    m_context.cars = m_cars.get();
    m_objectServices.setCars(m_cars.get());
    // The panes' shards and the objects' dust go to the level's particles, culled by player 1's view (the scene
    // camera's while a scene plays).
    m_objectServices.setParticles(&m_effects->particles, [this]() -> std::optional<camera::CameraView> {
        if (!m_cameras || m_cameras->current().kind == camera::CameraKind::None) {
            return std::nullopt;
        }
        return m_cameras->view();
    });

    // With a loading screen the level loads once it has faded in (updateLoadingScreen()); begun by the first update,
    // which knows the time.
    m_screenStartMs.reset();
    if (m_loadingScreen != nullptr) {
        m_phase = Phase::FadeIn;
        return;
    }
    // Without one, the load screen's sounds (InitLevel steps 3 and 11) go straight to the sound around the load.
    m_phase = Phase::Playing;
    if (m_context.sound != nullptr) {
        const LevelRecord* record = m_state.levels.at(m_state.currentLevel);
        m_context.sound->levelLoadStarted(record != nullptr ? static_cast<int>(record->number) : 0);
    }
    loadLevel();
    if (m_context.sound != nullptr) {
        m_context.sound->levelLoaded();
    }
    startPlay();
}

// InitLevel's steps 4-10 behind the loading screen: the HUD set-up with the radar's map (Radar_Setup's sheet and
// floats from the level record), the level script, the pick-ups, then the level entered.
// @orig 0x0015fe90 InitLevel (InitLevel.cpp)
// @orig 0x001c3de0 Radar_Setup (RadarHUD.cpp)
void GameplayMode::loadLevel() {
    startPlayerLevel(m_state);
    // InitLevel's HUD set-up, before the script: the level starts with the HUD hidden until something shows it.
    if (m_context.hud != nullptr) {
        m_context.hud->levelSetUp();
        // GameState_ResetForLevel (0x00418c68) turns the game's hints back on at every level's start, before the
        // script; the game state's hint word and unlock test go to the HUD, whose hints read and write them
        // (docs/research/hud-messages.md#hint-flags).
        m_context.hud->setGameTutorialText(true);
        m_context.hud->setGameHints(hud::GameHintHost{
            .load = [this] { return m_state.hintFlags(); },
            .store = [this](std::uint64_t word) { m_state.setHintFlags(word); },
            .unlocked =
                [this](std::uint32_t id) {
                    return m_state.player.unlocks.isDataUnlocked(m_state.saved, hud::kHintUnlockType, id);
                },
        });
        m_knockDownsSeen.reset();
        // `Radar_Setup`: the map named after the level's world and the record's three map floats (radarMapOf(), which
        // a network guest's HUD is given too); the blips find their objects as the trigger spheres do.
        const LevelRecord* record = m_state.levels.at(m_state.currentLevel);
        hud::RadarMap map = radarMapOf(record);
        if (record != nullptr) {
            m_log(std::format("gameplay: radar map {} offset ({:.2f}, {:.2f}) scale {:.2f}\n", map.sheet, map.offsetX,
                              map.offsetY, map.scale));
        }
        m_context.hud->setRadarMap(std::move(map));
        // A dealer's greeting puts him on the radar in white, then his icon tinted green, unless he has a blip.
        if (m_scripted) {
            m_scripted->setRadarIcon([hud = m_context.hud](double handle, int type, int icon, float factor) {
                hud->radar().blips.try_emplace(handle, hud::RadarBlip{.type = type,
                                                                      .icon = icon,
                                                                      .scale = hud::kRadarDotSize * factor,
                                                                      .colour = hud::kRadarDealerColour});
            });
        }
        m_context.hud->setRadarLocator([this](double handle) -> std::optional<anim::Vec3> {
            const std::optional<std::array<float, 3>> at = objectPosition(handle);
            return at ? std::optional(anim::Vec3{(*at)[0], (*at)[1], (*at)[2]}) : std::nullopt;
        });
    }
    // InitLevel's script step: the level script creates player 1 at the checkpoint's start, before anything streams.
    const LevelStart& start =
        m_start.emplace(runLevelScript(m_scripts, m_state, m_humans, m_flags, m_levelName, m_context.spawnRecords,
                                       m_effects ? &m_effects->particles : nullptr));
    // The run log's level load: its lines carry the checkpoint the level started at from here on.
    logging::setCheckpoint(start.checkpoint);
    logging::info(logging::Category::World, std::format("level load: {} checkpoint {}", start.level, start.checkpoint));
    const HumanCreation* player = start.player ? &*start.player : nullptr;
    m_playerTeleports = player != nullptr ? player->teleports : 0;
    if (player != nullptr) {
        const std::array<float, 3> p =
            player->teleported ? player->teleported->position : player->position.value_or(std::array<float, 3>{});
        const float heading = player->teleported ? player->teleported->headingDegrees : player->headingDegrees;
        m_log(std::format("gameplay: {} checkpoint {}: player 1 {} (type {}, model {}) at ({:.2f}, {:.2f}, {:.2f}) "
                          "heading {:.0f}, {} the level script; {} humans, {} flags\n",
                          start.level, start.checkpoint, player->name, player->type,
                          player->model.empty() ? "unknown" : player->model, p[0], p[1], p[2], heading,
                          player->teleported ? "teleported to a flag by" : "created by", m_humans.all().size(),
                          m_flags.all().size()));
    } else {
        m_log(std::format("gameplay: {} checkpoint {}: the level script made no player 1 with a position\n",
                          start.level, start.checkpoint));
    }
    // The parked cars the script made, one line each.
    for (const world_objects::Car& car : m_cars->all()) {
        m_log(std::format("gameplay: car {} at ({:.2f}, {:.2f}, {:.2f})\n",
                          car.type ? world_objects::kCarTypeNames.at(*car.type) : std::string_view("of no type"),
                          car.position.x, car.position.y, car.position.z));
    }

    // The loose objects a player may pick up: the spawn records the scripts and the placed objects filled. The AI's
    // view of them goes first, as it holds the pick-ups.
    if (m_scripted) {
        m_scripted->setItems(nullptr);
    }
    m_items.reset();
    m_pickups.reset();
    if (m_context.spawnRecords != nullptr && m_context.objectTypes != nullptr) {
        m_pickups.emplace(m_scripts, m_state, *m_context.spawnRecords, *m_context.objectTypes, m_context.messages);
        m_pickups->setLocator([this](double object) { return promptObjectPosition(object); });
        // The items' pick-up sounds play 2D through the game's sound, when there is one.
        m_pickups->setSound([this](std::uint32_t hash) {
            if (m_context.sound != nullptr) {
                static_cast<void>(m_context.sound->play2D(hash));
            }
        });
        // A theft (an owned object taken) reaches the volume boxes round it as message 7.
        m_pickups->setOwnedTaken(
            [this](double taker, double object, anim::Vec3 at) { sendTheftMessage(taker, object, at); });
        // The steal command's tactic fetches from the same objects, at the store fronts among the flags.
        m_items.emplace(m_flags, *m_pickups, *m_context.spawnRecords, *m_context.objectTypes);
        m_items->setObjects(m_context.objects);
        if (m_scripted) {
            m_scripted->setItems(&*m_items);
        }
    }
    m_shownPrompt.clear();
    m_promptHintObject.reset();
    m_promptHint.clear();

    // The level's start turns the game-over check on and clears a failure (`0x00418c68`); an Armies level's hand-off
    // is shorter and ends in the Armies game over (`GameState_IsArmiesLevel` in `Gm_Level_Update`).
    m_state.gameOver.reset();
    const LevelRecord* startRecord = m_state.levels.at(m_state.currentLevel);
    m_state.gameOver.setArmiesLevel(startRecord != nullptr &&
                                    characters::isArmiesLevel(static_cast<int>(startRecord->number)));
    // The level itself, with the player at that start; entering it preloads the world around him.
    std::expected<std::unique_ptr<GameMode>, Error> level = fail(ErrorCode::NotFound, "no level loader");
    if (m_loader) {
        level = m_loader(start, ScriptedCast{.humans = &m_humans,
                                             .recorded = &m_recorded,
                                             .brains = m_brains.get(),
                                             .scripted = m_scripted.get(),
                                             .cameras = m_cameras.get(),
                                             .scenes = m_scenes.get(),
                                             .objects = &m_objects,
                                             .lighting = m_lighting.get(),
                                             .effects = m_effects.get(),
                                             .cars = m_cars.get(),
                                             .pickups = m_pickups ? &*m_pickups : nullptr,
                                             .records = m_context.spawnRecords,
                                             .types = m_context.objectTypes,
                                             .forceReticules = &m_state.forceReticules,
                                             .sound = m_context.sound,
                                             .objectHandles = [this] { return m_scripts.nextObjectHandle(); },
                                             .gameOver = &m_state.gameOver,
                                             .padOptions = &m_state.saved.pads,
                                             .difficulty = &m_state.difficulty,
                                             .missionFailed =
                                                 [this](std::string_view title) {
                                                     if (m_context.host == nullptr) {
                                                         return;
                                                     }
                                                     if (m_state.gameOver.armiesLevel()) {
                                                         m_context.host->launchArmiesGameOver();
                                                     } else {
                                                         m_context.host->launchMissionFailed(title);
                                                     }
                                                 }});
    }
    if (!level) {
        m_log(std::format("gameplay: {}: {}\n", start.level, level.error().message));
        return;
    }
    m_level = std::move(*level);
    m_level->enter();
}

// @orig 0x0015fe90 InitLevel (InitLevel.cpp)
void GameplayMode::startPlay() {
    // A level that failed to load asks for no movie.
    if (!m_level) {
        return;
    }
    // InitLevel step 12, after the preload: the intro movie (`L99_IN` for level99 at checkpoint 1).
    if (const LevelRecord* record = m_state.levels.at(m_state.currentLevel);
        record != nullptr && m_moviePlayer != nullptr) {
        if (const std::optional<std::string> movie = levelIntroMovie(*record, m_state.checkPoint)) {
            m_moviePlayer->playMovie(*movie);
        }
    }
}

// InitLevel's loading-screen steps (LoadScreen_Begin, the sounds, LoadScreen_End) spread over the mode's steps.
// @orig 0x0015fe90 InitLevel (InitLevel.cpp)
bool GameplayMode::updateLoadingScreen(const FrameTime& frame) {
    LoadingScreen& screen = *m_loadingScreen;
    const std::uint64_t msPerTick = GameTimer::kTicksPerSecond / 1000;
    const std::uint64_t nowMs = frame.gameTicks / msPerTick;
    if (!m_screenStartMs) {
        // LoadScreen_Begin (InitLevel step 2), at the moment the mode was entered: just before this first step.
        m_screenStartMs = (frame.gameTicks - frame.stepTicks) / msPerTick;
        const LevelRecord* record = m_state.levels.at(m_state.currentLevel);
        const int number = record != nullptr ? static_cast<int>(record->number) : 0;
        const int gameType = m_state.rumble.values.at(RumbleSetup::kGameType);
        screen.begin(m_levelName, number, gameType, *m_screenStartMs);
    }
    if (m_phase == Phase::FadeIn && nowMs >= *m_screenStartMs + LoadScreenTimeline::kFadeMilliseconds) {
        // Faded in: the load-screen sounds (step 3), then the whole load in this one step (steps 4-10).
        screen.startSounds();
        loadLevel();
        m_phase = Phase::Loading;
    }
    if (m_phase == Phase::Loading && nowMs >= *m_screenStartMs + kLoadScreenHoldMilliseconds) {
        // Step 11: the sounds stop, then LoadScreen_End's finish fades the screen out.
        screen.stopSounds();
        screen.finish(nowMs);
        m_phase = Phase::FadeOut;
    }
    if (m_phase == Phase::FadeOut && screen.finished(nowMs)) {
        // The fade out is over: the next frame cuts to the movie and then play.
        screen.end();
        m_phase = Phase::Playing;
        startPlay();
        return true;
    }
    return false;
}

ModeResult GameplayMode::update(GameModeStack& stack, const FrameTime& frame) {
    // Behind the loading screen nothing plays and the pads are not read.
    if (m_phase != Phase::Playing && m_loadingScreen != nullptr && !updateLoadingScreen(frame)) {
        return ModeResult::Stay;
    }
    // The intro movie the load's end just asked for plays before the level's first frame, as InitLevel blocks in
    // Movie_Play: had the world stepped now, the scripts' first scene would load and prepare its soundtrack, and the
    // movie's stop of every sound would throw it away (docs/research/sound.md#scene-sound).
    if (stack.top() != this) {
        return ModeResult::Stay;
    }
    const ModeResult result = updateWorld(stack, frame);
    // START pauses the game (PauseMenu_Toggle), last in the frame of play; a frame that leaves play has none.
    if (m_pause != nullptr && result == ModeResult::Stay) {
        m_pause->playFrame(stack, stack.pads());
    }
    return result;
}

// Player 1's new knock-downs since the last step, each handed to the HUD's hint step (Hud::playerKnockedDown()). A
// player first seen brings his count with him. **Coney's stand-in**: a knock-down that cuts the rise 199 counts here,
// where the original's human is still down and Human_KnockDown raises no hint.
// @coney-only Coney's place for Human_KnockDown's hint step: after the characters' step, from player 1's count of
// knock-downs, where the original raises it inside the fall
void GameplayMode::noticeKnockDowns() {
    ai::Brain* player = m_scripted ? m_scripted->player() : nullptr;
    if (player == nullptr || m_context.hud == nullptr) {
        return;
    }
    const int count = player->human().fighter().victim().knockdowns();
    if (!m_knockDownsSeen || m_knockDownsSeen->handle != player->handle()) {
        m_knockDownsSeen = KnockDownsSeen{.handle = player->handle(), .count = count};
        return;
    }
    for (; m_knockDownsSeen->count < count; ++m_knockDownsSeen->count) {
        m_context.hud->playerKnockedDown();
    }
}

// Mode 1's frame of play in the original's order (docs/research/level-loading.md#a-frame-of-play).
// @orig 0x00158728 Gm_Level_Update (unknown)
ModeResult GameplayMode::updateWorld(GameModeStack& stack, const FrameTime& frame) {
    // Not ported: a failure outside an Armies level's death camera, music fade, tint and blur and their end (#1695);
    // state 2's mission-complete mode (#670); a second player joining and his view's HUD (#549); the flip time limit
    // during a fade, the call at 0x0048d420, the frame-rate statistics, a held player's ear, the debug heal, the file
    // manager's service and the script system's and device's calls (#1008).
    // A level change asked for (`+0x14c` = 3, MenuLoadLevel) leaves play before anything steps: the stack pops this
    // mode and the level flow beneath starts the chosen level (docs/research/level-loading.md#a-frame-of-play).
    if (m_state.levelChangeAsked) {
        return ModeResult::Leave;
    }
    // The level's step (the characters, the cameras, the streaming), then the scripts' frame, as a frame of play
    // orders them.
    ModeResult result = ModeResult::Stay;
    const std::uint64_t nowMs = frame.gameTicks / (GameTimer::kTicksPerSecond / 1000);
    updateWarCommandMenu(stack.pads(), nowMs);
    if (m_level) {
        result = m_level->update(stack, frame);
    }
    // The AI humans' pick-ups that reached their take in the step.
    if (m_items && m_brains) {
        m_items->collectTakes(*m_brains);
    }
    // A frozen world: after its first step only the level's own step runs.
    if (m_worldFrozen && m_level) {
        if (m_frozenStepDone) {
            return result;
        }
        m_frozenStepDone = true;
    }
    noticeKnockDowns();
    updateUncuff();
    updateRevive();
    updateHiding();
    m_scripts.setTimeTicks(frame.gameTicks);
    callPadHandler();
    // The end credits' last widget gone: the overlay pass's call of the Lua `CreditEnd` (Credits_Update,
    // docs/research/frontend.md#fn-credits), one step after the HUD's update that ended them.
    if (m_context.hud != nullptr && m_context.hud->credits().takeEnded()) {
        m_scripts.call("CreditEnd");
    }
    // The path camera's functions reached in the step.
    if (m_cameras) {
        for (const std::string& function : m_cameras->takeFired()) {
            m_scripts.call(function, std::vector<script::Value>{});
        }
    }
    if (m_scripted) {
        reportHumanSounds();
        m_scripted->runAnimCallbacks();
        // The tutorial callback after the animation callbacks: the original calls it when the victim applies the
        // damage, with the id the attacker has already started (so that start's animation callback ran first), and a
        // lesson that moves on (level99's lesson 5 into 6 on the grapple's hold 82) sets its next text for the state
        // that callback recorded. The other order queued two texts in one step and left the hint box one text
        // behind (docs/research/hud-messages.md#tutorial-callback,
        // docs/research/characters-animation.md#anim-callbacks).
        callTutorialCallback();
        m_scripted->humanHost().runRageHandlers();
        m_scripted->storyHost().update();
        stepCrew(nowMs);
        ScriptSpawnerWorld spawnerWorld(*m_scripted, m_scripts, m_cameras.get(), m_context.boxes,
                                        m_objects.world.collision, m_state.random);
        m_scripted->humanHost().spawners().update(
            nowMs, spawnerWorld,
            ai::SpawnCaps{.spawnMax = m_state.story.spawnMax, .copSpawnMax = m_state.story.copSpawnMax});
        m_scripted->hubHost().update(nowMs);
        stepSystemMusic(m_state.story, m_context.sound, m_state.random, m_scripted->storyHost().musicMood());
    }
    updateBoxes(nowMs);
    if (m_scripted && m_context.messages != nullptr) {
        const std::vector<world_objects::BoxSubject> subjects = m_scripted->boxSubjects();
        m_spheres.update(subjects, nowMs, [this](double object, int message, double human) {
            m_context.messages->deliver(m_scripts, object, message, human, 0.0, 0.0);
        });
    }
    updateRadios();
    updateTagging(stack.pads(), frame.seconds);
    updateTagPanel();
    updateActionPrompt();
    runPlayerFrame(m_state, m_scripts, stack.pads(), frame.gameTicks, &m_objectServices.crimeServices());
    // The hint box's one step, where the original's HUD update stands in its frame: after this step's callbacks and
    // before the scheduled calls (a text set on a free box has already shown, in the call that set it).
    if (m_context.hud != nullptr) {
        m_context.hud->updateHints(nowMs);
    }
    m_scripts.update(nowMs, frame.seconds);
    if (m_effects) {
        // The objects that break themselves this step (a molotov set off by BreakObjectsInRadius) make their flash.
        if (m_context.spawnRecords != nullptr) {
            for (const anim::Vec3& at :
                 world_objects::stepSelfBreaks(*m_context.spawnRecords, static_cast<float>(frame.seconds))) {
                static_cast<void>(m_effects->particles.spawn("sub_explode", at));
            }
        }
        // The camera's view this frame, for the effects that follow it (the steam vents' near test, the fog).
        std::optional<effects::EffectsViewer> viewer;
        if (m_cameras && m_cameras->current().kind != camera::CameraKind::None) {
            const camera::CameraView& view = m_cameras->view();
            // Its view window: the 4:3 picture of its horizontal field of view.
            const anim::Vec3 forward = camera::viewForward(view);
            const anim::Vec3 up = camera::viewUp(view);
            const float tanHalfWidth = std::tan(view.fieldOfView * 0.5F * std::numbers::pi_v<float> / 180.0F);
            viewer = effects::EffectsViewer{.position = view.position,
                                            .target = view.lookAt,
                                            .window = effects::ViewWindow{.forward = forward,
                                                                          .right = anim::cross(forward, up),
                                                                          .up = up,
                                                                          .tanHalfWidth = tanHalfWidth,
                                                                          .tanHalfHeight = tanHalfWidth * 0.75F,
                                                                          .nearClip = view.nearClip,
                                                                          .farClip = view.farClip}};
        }
        m_effects->step(static_cast<float>(frame.seconds), viewer);
        syncSystemLights();
        syncSystemSounds();
    }

    // A script that teleported player 1 during the frame (the hub's door walk) moves him in the level.
    if (const HumanCreation* player = m_humans.player(1);
        player != nullptr && player->teleported && player->teleports != m_playerTeleports) {
        m_playerTeleports = player->teleports;
        const world_objects::Placement& to = *player->teleported;
        m_log(std::format("gameplay: player 1 teleported to ({:.2f}, {:.2f}, {:.2f}) heading {:.0f}\n", to.position[0],
                          to.position[1], to.position[2], to.headingDegrees));
        if (auto* scripted = dynamic_cast<ScriptedPlayer*>(m_level.get())) {
            scripted->teleportPlayer(to, player->teleportMotion);
        }
    }
    // The screens over play (the Rumble intro) after the scripts' frame.
    for (PlayOverlay* overlay : m_overlays) {
        overlay->playFrame(frame, stack.pads());
    }
    return result;
}

// @coney-only a forwarder to the level (ScriptedPlayer::releasePlayerToAi())
bool GameplayMode::releasePlayerToAi() {
    auto* scripted = dynamic_cast<ScriptedPlayer*>(m_level.get());
    return scripted != nullptr && scripted->releasePlayerToAi();
}

bool GameplayMode::playerStanding(int player) const {
    const HumanCreation* created = m_humans.player(player + 1);
    if (created == nullptr || !m_scripted) {
        return false;
    }
    const ai::Brain* brain = m_scripted->brain(created->handle);
    return brain != nullptr && !brain->knockedOut();
}

bool GameplayMode::playerIn(int player) const { return m_humans.player(player + 1) != nullptr; }

void GameplayMode::healPlayer(int player) {
    if (const HumanCreation* created = m_humans.player(player + 1); created != nullptr && m_scripted) {
        m_scripted->humanHost().revive(created->handle);
    }
}

// @coney-only Coney's hand-off of the humans' sounds and speech to the sound; the original's humans play their own
void GameplayMode::reportHumanSounds() {
    if (!m_scripted) {
        return;
    }
    const ai::Brain* player = m_scripted->player();
    // Player 1's ground decides the ambient emitters he hears; the camera framing his fight, the angry breathing.
    const auto* level = dynamic_cast<const ScriptedPlayer*>(m_level.get());
    const bool framing = player != nullptr && level != nullptr && level->combatFraming();
    if (player != nullptr && m_context.sound != nullptr) {
        m_context.sound->setPlayerCovered(player->human().onCoveredGround());
    }
    if (m_context.sound != nullptr) {
        m_context.sound->setCombatFraming(framing);
    }
    // The humans gone since the last step: the sound each held stops with him (the spray loop).
    std::vector<double> present;
    present.reserve(m_scripted->bound().size());
    for (const auto& [handle, brain] : m_scripted->bound()) {
        present.push_back(handle);
    }
    if (m_context.sound != nullptr) {
        for (const double gone : m_soundHumans) {
            if (!std::ranges::binary_search(present, gone)) {
                m_context.sound->humanRemoved(gone);
            }
        }
    }
    m_soundHumans = std::move(present);
    for (const auto& [handle, brain] : m_scripted->bound()) {
        human::Human& body = brain->human();
        // A line he says that is playing turns his face to its speaking clips, its end back
        // (Human_BeginTalkPose / Human_EndTalkPose, docs/research/face.md).
        body.setSpeaking(m_context.sound != nullptr && m_context.sound->humanSpeaking(handle));
        const std::vector<human::HumanSound> sounds = body.takeSounds();
        if (sounds.empty() || m_context.sound == nullptr) {
            continue;
        }
        const anim::Vec3 feet = body.position();
        script::HumanSoundCall call = humanSoundCallOf(handle, *brain, player, framing);
        for (const human::HumanSound& sound : sounds) {
            call.sound = sound;
            // A scene's role clip sounds where the scene holds him, on the ground there.
            call.position = sound.sceneFeet
                                ? std::array<float, 3>{sound.sceneFeet->x, sound.sceneFeet->y, sound.sceneFeet->z}
                                : std::array<float, 3>{feet.x, feet.y, feet.z};
            call.ground = sound.sceneFeet ? sound.sceneGround : body.groundMaterial();
            m_context.sound->humanSound(call);
        }
    }
}

script::HumanSoundCall humanSoundCallOf(double handle, const ai::Brain& brain, const ai::Brain* player, bool framing) {
    const human::Human& body = brain.human();
    const anim::Vec3 feet = body.position();
    const ai::Brain* target = brain.target();
    // **Coney's stand-ins** for what Coney's humans do not have yet: no sneaking in shadow, no burning, no world object
    // in hand, no throw.
    return script::HumanSoundCall{.human = handle,
                                  .characterType = brain.characterClass(),
                                  .position = {feet.x, feet.y, feet.z},
                                  .headingDegrees = body.heading() * 180.0F / std::numbers::pi_v<float>,
                                  .player = &brain == player,
                                  .ground = body.groundMaterial(),
                                  .hiddenInShadow = false,
                                  .combatFraming = &brain == player && framing,
                                  .burning = false,
                                  .targetIsPlayer = target != nullptr && target == player,
                                  .hasThrowTarget = false,
                                  .heldMaterial = std::nullopt,
                                  .heldModel = 0,
                                  .heldType = 0,
                                  .sound = {},
                                  .gestureKind = ai::reactionKind(brain),
                                  .gestureSlots = ai::helpLevel(brain)};
}

// @orig 0x00390480 LightTask_SetParams (unknown)
void GameplayMode::syncSystemLights() {
    if (!m_effects || !m_lighting) {
        return;
    }
    graphics::LightManager& lights = m_lighting->lights;
    std::map<std::uint32_t, graphics::LightHandle> lit;
    for (const effects::ParticleSystem& system : m_effects->particles.systems()) {
        const std::optional<effects::SystemLight> light = effects::systemLight(system);
        if (!light) {
            continue;
        }
        // A point light at the system (no corona) in its colour now, lighting objects and humans, and the world too
        // when the type's flag 0x08 is set (`LightTask_SetParams`).
        graphics::LightDescriptor desc;
        desc.type = graphics::LightType::Point;
        desc.position = graphics::gameToRenderWare(light->position.x, light->position.y, light->position.z);
        desc.colour = graphics::LightColour{light->colour.r, light->colour.g, light->colour.b, 1.0F};
        desc.radius = light->radius;
        desc.lights =
            light->lightsWorld ? (graphics::kLightsObjects | graphics::kLightsWorld) : graphics::kLightsObjects;
        const auto found = m_systemLights.find(system.serial);
        const graphics::LightHandle handle = found != m_systemLights.end() ? found->second : lights.addLight(desc);
        if (found != m_systemLights.end()) {
            lights.setLight(handle, desc);
        }
        if (handle != 0) {
            lit.emplace(system.serial, handle);
        }
    }
    // The lights whose task ended, or whose system is gone, are given back.
    for (const auto& [serial, handle] : m_systemLights) {
        if (!lit.contains(serial)) {
            lights.removeLight(handle);
        }
    }
    m_systemLights = std::move(lit);
}

// @orig 0x003e85b8 PartStrobeRed_Init (unknown)
// @orig 0x003e8678 PartStrobeRed_OnMessage (unknown)
// @orig 0x003d7e30 PartGarbageFlies_Init (unknown)
void GameplayMode::syncSystemSounds() {
    if (!m_effects || m_context.sound == nullptr) {
        return;
    }
    constexpr std::uint8_t kLoopMode = 3;
    constexpr std::uint8_t kEveryPlayer = 2;
    constexpr std::uint8_t kOffCoveredGround = 0;
    constexpr std::uint32_t kFliesLoop = 0x49d14d16U;
    std::map<std::uint32_t, SystemEmitter> kept;
    for (const effects::ParticleSystem& system : m_effects->particles.systems()) {
        const bool strobe = system.type->behaviour == effects::ParticleBehaviour::Strobe;
        // Only the garbage flies themselves have a sound (their `_ns` spawner's and the light bugs' have none). Coney
        // stand-in: every pile has it, where the original gives it only to one made with no parent handle.
        const bool flies = system.type->name == "part_garbage_flies";
        if (!strobe && !flies) {
            continue;
        }
        // The system's script emitter, made with it as an ambient loop (mode 3) heard within its class's far
        // distance + 10 (range -1): a strobe's `alarm_emitter` plays alarmbell_loop to every player and starts off; a
        // pile's plays its flies' loop to a player off covered ground, always on.
        auto found = m_systemEmitters.find(system.serial);
        if (found == m_systemEmitters.end()) {
            script::AmbientEmitterCall call;
            call.name = strobe ? "alarm_emitter" : "script_emitter";
            call.from = {system.position.x, system.position.y, system.position.z};
            call.to = call.from;
            if (strobe) {
                call.sound = "vags/ambient/alarms/alarmbell_loop";
            } else {
                call.soundHash = kFliesLoop;
            }
            call.mode = kLoopMode;
            call.filter = strobe ? kEveryPlayer : kOffCoveredGround;
            const auto id = static_cast<int>(m_context.sound->addAmbientEmitter(call));
            const bool on = !strobe;
            m_context.sound->enableAmbientEmitter(id, on);
            found = m_systemEmitters.emplace(system.serial, SystemEmitter{id, on}).first;
        }
        // Messages 0x12 and 0x13 switch a strobe's emitter with it.
        if (strobe && found->second.on != system.emitting) {
            m_context.sound->enableAmbientEmitter(found->second.id, system.emitting);
            found->second.on = system.emitting;
        }
        kept.emplace(*found);
    }
    // A system that is gone silences its emitter.
    for (const auto& [serial, emitter] : m_systemEmitters) {
        if (!kept.contains(serial) && emitter.on) {
            m_context.sound->enableAmbientEmitter(emitter.id, false);
        }
    }
    m_systemEmitters = std::move(kept);
}

// @orig 0x003ad440 Radio_Update (unknown)
void GameplayMode::updateRadios() {
    if (m_radios.all().empty()) {
        return;
    }
    // The radios' sounds go to the game's sound (none: nothing plays, and every track ends at once).
    class HostSound final : public world_objects::RadioSound {
      public:
        explicit HostSound(script::SoundHost* host) : m_host(host) {}
        double play(std::uint32_t hash, const std::array<float, 3>& position) override {
            return m_host != nullptr && hash != 0 ? m_host->play3D(hash, position) : 0.0;
        }
        [[nodiscard]] bool playing(double handle) const override {
            return m_host != nullptr && m_host->soundPlaying(handle);
        }
        void stop(double handle) override {
            if (m_host != nullptr) {
                m_host->stopSound(handle);
            }
        }
        void follow(double handle, const std::array<float, 3>& position, float volume) override {
            if (m_host != nullptr) {
                m_host->moveSound(handle, position, volume);
            }
        }

      private:
        script::SoundHost* m_host;
    };
    HostSound sound(m_context.sound);
    world_objects::RadioWorld world;
    if (const HumanCreation* player = m_humans.player(1); player != nullptr && m_scripted) {
        world.playerHandle = player->handle;
        if (const std::optional<world_objects::Placement> placement = m_scripted->humanPlacement(player->handle)) {
            world.player = placement->position;
        }
    }
    world.scene = m_scenes && m_scenes->playing();
    world.levelComplete = [this](int level) {
        return m_state.player.unlocks.isLevelComplete(m_state.saved, static_cast<std::uint8_t>(level));
    };
    m_radios.update([this](double object) { return objectPosition(object); }, world, sound, m_state.random,
                    [this](const std::string& function) { m_scripts.call(function, std::vector<script::Value>{}); });
}

// @orig 0x00415378 VolumeBox_Update (unknown)
void GameplayMode::updateBoxes(std::uint64_t nowMs) {
    if (m_context.boxes == nullptr || m_context.messages == nullptr || !m_scripted) {
        return;
    }
    // A box's message-5 period is its handler component's, which only `TriggerSphereCfg` sets; Coney keeps that value
    // on the object's sphere record (docs/research/trigger-updates.md#stay-timer).
    m_context.boxes->setStayPeriod([this](double box) -> std::uint64_t {
        const world_objects::TriggerSphere* sphere = m_spheres.find(box);
        return sphere != nullptr ? sphere->handlerPeriodMs : world_objects::VolumeBoxes::kStayPeriodMs;
    });
    const std::vector<world_objects::BoxSubject> subjects = m_scripted->boxSubjects();
    m_context.boxes->update(subjects, nowMs, [this](double box, int message, double human) {
        m_context.messages->deliver(m_scripts, box, message, human, 0.0, 0.0);
    });
}

// @orig 0x00413018 VolumeBoxes_SendDamageMessage (unknown)
void GameplayMode::sendDamageMessage(double human, double object) {
    if (m_context.boxes == nullptr || m_context.messages == nullptr || !m_scripted) {
        return;
    }
    for (const world_objects::BoxSubject& subject : m_scripted->boxSubjects()) {
        if (subject.handle != human) {
            continue;
        }
        m_context.boxes->sendDamage(subject.position, [this, human, object](double box) {
            m_context.messages->deliver(m_scripts, box, world_objects::VolumeBoxes::kDamaged, human, object, box);
        });
        return;
    }
}

// @orig 0x00412dc8 Item_TakeOwned (unknown)
void GameplayMode::sendTheftMessage(double taker, double object, anim::Vec3 at) {
    if (m_context.boxes == nullptr || m_context.messages == nullptr) {
        return;
    }
    m_context.boxes->sendTheft({at.x, at.y, at.z}, [this, taker, object](double box) {
        m_context.messages->deliver(m_scripts, box, world_objects::VolumeBoxes::kStolen, taker, object, 0.0);
    });
}

void GameplayMode::callTutorialCallback() {
    if (m_context.hud == nullptr || m_context.hud->tutorialCallback().empty() || !m_scripted ||
        m_scripted->player() == nullptr) {
        return;
    }
    // Copied: the callback may set another (or none) while it runs.
    const std::string callback = m_context.hud->tutorialCallback();
    const std::vector<int> strikes = m_scripted->player()->human().fighter().strikes();
    for (const int animId : strikes) {
        const std::array<script::Value, 1> args{script::Value(static_cast<double>(animId))};
        m_scripts.call(callback, args);
    }
}

void GameplayMode::callPadHandler() {
    if (m_context.state == nullptr || m_context.state->player.pads.targetHandler().empty() || !m_scripted) {
        return;
    }
    // Copied: the handler may set another (or none) while it runs.
    const std::string handler = m_context.state->player.pads.targetHandler();
    for (const auto& [handle, brain] : m_scripted->bound()) {
        const combat::CommandId command = brain->human().record().padCommand;
        if (command == combat::command::kNone) {
            continue;
        }
        const std::array<script::Value, 3> args{script::Value(handle), script::Value(static_cast<double>(command)),
                                                script::Value(1.0)};
        m_scripts.call(handler, args);
    }
}

// @coney-only Coney's wiring of the mode's services
void GameplayMode::wireHub() {
    // The categories (`CfgChar` `+0x11b`) and the gang kinds' flee percentages (`CfgGang`'s ninth argument).
    auto types = std::make_shared<characters::CharacterTypes>(characters::CharacterTypes::fromRecorded(m_recorded));
    std::map<int, int> flee;
    for (const std::vector<script::Value>& call : m_recorded.calls("CfgGang")) {
        constexpr std::size_t kFleeArgument = 8;
        if (call.size() <= kFleeArgument) {
            continue;
        }
        const std::optional<double> gang = call[0].number();
        const std::optional<double> percent = call[kFleeArgument].number();
        if (gang && percent) {
            flee[static_cast<int>(*gang)] = static_cast<int>(*percent);
        }
    }
    ai::HubLookups lookups;
    lookups.category = [types](int type) -> std::optional<int> {
        const characters::CharacterType* found = types->find(type);
        return found != nullptr ? found->category : std::nullopt;
    };
    // NOLINTNEXTLINE(bugprone-exception-escape): moving the map in can only fail on allocation
    lookups.fleePercent = [flee = std::move(flee)](int kind) {
        const auto found = flee.find(kind);
        return found != flee.end() ? found->second : 0;
    };
    lookups.workout = &m_state.hub.workout;
    lookups.inBox = [this](double box, anim::Vec3 point) {
        const world_objects::VolumeBox* found = m_context.boxes != nullptr ? m_context.boxes->find(box) : nullptr;
        return found != nullptr && world_objects::VolumeBoxes::inside(*found, {point.x, point.y, point.z});
    };
    lookups.flagsInBox = [this](double box) {
        std::vector<anim::Vec3> inside;
        const world_objects::VolumeBox* found = m_context.boxes != nullptr ? m_context.boxes->find(box) : nullptr;
        if (found == nullptr) {
            return inside;
        }
        for (const world_objects::WorldFlag& flag : m_flags.all()) {
            if (world_objects::VolumeBoxes::inside(*found, flag.position)) {
                inside.push_back(anim::Vec3{flag.position[0], flag.position[1], flag.position[2]});
            }
        }
        return inside;
    };
    lookups.crimeCount = [this] { return m_state.player.crimes.reports(); };
    lookups.lastCrime = [this]() -> std::optional<anim::Vec3> {
        const std::optional<CrimePosition>& at = m_state.player.crimes.lastPosition();
        return at ? std::optional<anim::Vec3>(anim::Vec3{(*at)[0], (*at)[1], (*at)[2]}) : std::nullopt;
    };
    lookups.reportBreakIn = [this](anim::Vec3 at) {
        m_state.player.crimes.report(m_objectServices.crimeServices(), crime::kBreakAndEnter, {at.x, at.y, at.z}, 0.0,
                                     0.0, true, 0, m_scripts.now());
    };
    lookups.crimeScene = [this]() -> std::optional<anim::Vec3> {
        const std::optional<double> scene = m_flags.findByName("CrimeScene");
        const std::optional<std::array<float, 3>> at = scene ? objectPosition(*scene) : std::nullopt;
        return at ? std::optional<anim::Vec3>(anim::Vec3{(*at)[0], (*at)[1], (*at)[2]}) : std::nullopt;
    };
    lookups.gangWanted = [this](int gang) { return m_state.player.crimes.wanted(gang); };
    lookups.crimeLevelForced = [this] { return m_state.player.crimes.forced(); };
    m_scripted->hubHost().setLookups(std::move(lookups));
    // The gangs' team-ups draw from the game's random numbers, by the gang kinds' `CfgGang` strategies.
    m_brains->gangs().setGameRandom(&m_state.random);
    m_brains->gangs().setStrategies(ai::gangStrategiesFrom(m_recorded));
    // An arrest counts its harmony event in the player's statistics (docs/research/crimes.md#arrest).
    m_scripted->humanHost().setStats(&m_state.player.stats);
    // Its walk of the players' list reads each player's human from the created humans (player index 1 or 2).
    m_scripted->humanHost().setPlayerHuman([this](int slot) -> std::optional<double> {
        const HumanCreation* player = m_humans.player(slot + 1);
        return player != nullptr ? std::optional<double>(player->handle) : std::nullopt;
    });
    // A defeat Human_Destroy credits (ai::Brains::destroy()): the statistics read the class's category and the game
    // mode; first his line is stopped, forced (Human_StopSpeech(h, 1)), then his interrogation and the statistics.
    m_scripted->humanHost().setDefeatLookups({.category = [types](int type) -> std::optional<int> {
                                                  const characters::CharacterType* found = types->find(type);
                                                  return found != nullptr ? found->category : std::nullopt;
                                              },
                                              .gameMode = [this] { return m_state.gameMode.mode; }});
    m_scripted->humanHost().setSpeechStop([this](double human) {
        if (m_context.sound != nullptr) {
            m_context.sound->shutUp(human, true);
        }
    });
    m_brains->setDefeatHook(
        [this](ai::Brain& beaten, const ai::Brain* foe) { m_scripted->humanHost().creditDefeat(beaten, foe); });
}

// @coney-only Coney's handle lookup (a human, a flag or a spawn record)
std::optional<std::array<float, 3>> GameplayMode::objectPosition(double handle) const {
    if (m_scripted) {
        if (const std::optional<world_objects::Placement> human = m_scripted->humanPlacement(handle)) {
            return human->position;
        }
    }
    if (const world_objects::WorldFlag* flag = m_flags.find(handle); flag != nullptr) {
        return world_objects::WorldFlags::position(
            *flag, [this](double parent) { return m_scripted ? m_scripted->humanPlacement(parent) : std::nullopt; });
    }
    if (m_context.spawnRecords != nullptr) {
        if (const world_objects::SpawnRecord* record = m_context.spawnRecords->find(handle);
            record != nullptr && !record->removed) {
            return record->position;
        }
    }
    return std::nullopt;
}

// @coney-only Coney's handle lookup (a tag spot or a flag)
std::optional<anim::Vec3> GameplayMode::promptObjectPosition(double handle) const {
    // A tag spot is a particle system (`part_spray_tag`).
    if (m_effects) {
        if (const effects::ParticleSystem* system = m_effects->particles.find(handle)) {
            return system->position;
        }
    }
    if (const world_objects::WorldFlag* flag = m_flags.find(handle); flag != nullptr) {
        const std::array<float, 3> p = world_objects::WorldFlags::position(
            *flag, [this](double parent) { return m_scripted ? m_scripted->humanPlacement(parent) : std::nullopt; });
        return anim::Vec3{p[0], p[1], p[2]};
    }
    return std::nullopt;
}

// @coney-only Coney's lookup of player 1's placement
std::optional<anim::Vec3> GameplayMode::playerFeet() const {
    const HumanCreation* player = m_humans.player(1);
    if (player == nullptr || !m_scripted) {
        return std::nullopt;
    }
    const std::optional<world_objects::Placement> placement = m_scripted->humanPlacement(player->handle);
    if (!placement) {
        return std::nullopt;
    }
    return anim::Vec3{placement->position[0], placement->position[1], placement->position[2]};
}

void GameplayMode::updateActionPrompt() {
    if (m_context.hud == nullptr || !m_pickups) {
        return;
    }
    // Nothing while he sprays, plays a part in a scene or a mini-game holds him; else, in HUD_Update's order, a held
    // human to mug, then the context records by kind: the action object's own text (1), a pickable door (2), a car
    // stereo (3), a dealer's offer (4) (docs/research/crimes.md#triangle).
    const auto* level = dynamic_cast<const ScriptedPlayer*>(m_level.get());
    const PromptOffer offer = level != nullptr ? level->promptOffer() : PromptOffer{};
    const auto hudString = [this](std::uint32_t id) {
        const auto& service = m_context.hud->services().hudString;
        return service ? service(id) : std::string{};
    };
    std::string text;
    std::optional<double> hintObject; // the action object whose hint goes in the hint box
    std::string hint;
    if (const std::optional<anim::Vec3> feet = playerFeet();
        feet && !m_tagSession && !m_uncuff && !playerInScene() && !offer.blocked) {
        if (offer.held) {
            text = hudString(*offer.held);
        } else if (std::string revive = revivePrompt(); !revive.empty()) {
            // A downed partner to revive with a flash comes before the context records.
            text = std::move(revive);
        } else if (std::string uncuff = uncuffPrompt(); !uncuff.empty()) {
            // A cuffed human (kind 0) comes before the other kinds.
            text = std::move(uncuff);
        } else if (const std::optional<ActionObject> object = m_pickups->actionObject(*feet)) {
            text = object->prompt;
            hintObject = object->handle;
            hint = object->hint;
        } else if (const std::optional<std::uint32_t> id = offer.lock     ? offer.lock
                                                           : offer.stereo ? offer.stereo
                                                                          : offer.dealer) {
            text = hudString(*id);
        } else {
            // Last, a talkable human beside him (step 4): a Warrior's swap-weapons prompt.
            text = talkPrompt();
        }
    }
    // The action object's hint, queued once at priority 0 while it is in reach and withdrawn when the object or its
    // hint changes or none is in reach (HUD +0x177bc).
    if (hintObject != m_promptHintObject || hint != m_promptHint) {
        if (!m_promptHint.empty()) {
            m_context.hud->hints().withdraw(m_promptHint);
        }
        m_promptHintObject = hintObject;
        m_promptHint = hint;
        if (!hint.empty()) {
            m_context.hud->hints().queue(hint, hud::kActionHintPriority);
        }
    }
    // Only a change is written, so a prompt set some other way (the debug menu) stays until the choice changes.
    if (text != m_shownPrompt) {
        m_shownPrompt = text;
        m_context.hud->setActionPrompt(0, std::move(text));
    }
}

// @coney-only Coney's wiring of the mode's services
void GameplayMode::wireScoutServices() {
    ai::ScoutServices& scout = m_scripted->storyHost().scoutServices();
    scout.callerActive = false;
    // A responder spawner: one in state 9 or 10 on any gang.
    scout.responderReady = [this] {
        const ai::Spawners& spawners = m_scripted->humanHost().spawners();
        for (int gang = 0; gang < static_cast<int>(ai::kGangSlots); ++gang) {
            for (const ai::Spawner& spawner : spawners.of(gang)) {
                const auto state = static_cast<ai::SpawnerState>(spawner.state);
                if (spawner.inUse &&
                    (state == ai::SpawnerState::GangDispatch || state == ai::SpawnerState::DispatchingGang)) {
                    return true;
                }
            }
        }
        return false;
    };
    // The farthest enabled phone flag (activity 6) within the radius.
    scout.phone = [this](anim::Vec3 from, float radius) -> std::optional<anim::Vec3> {
        std::optional<anim::Vec3> best;
        float bestDistance = -1.0F;
        for (const world_objects::WorldFlag& flag : m_flags.all()) {
            const anim::Vec3 at{flag.position[0], flag.position[1], flag.position[2]};
            const float distance = anim::distance(from, at);
            if (flag.enabled && flag.kind == ai::kPhoneActivity && distance <= radius && distance > bestDistance) {
                best = at;
                bestDistance = distance;
            }
        }
        return best;
    };
    // **Coney stand-in**: the dispatch queue of the responder spawners is not built, so the call is logged only.
    scout.queueGangCall = [this](int count, int delaySeconds, anim::Vec3 point) {
        m_log(std::format("scout: gang called, {} responders in {} s to ({:.1f}, {:.1f})\n", count, delaySeconds,
                          point.x, point.y));
    };
    scout.secondWanted = [this](int gang) { return m_state.player.crimes.secondWanted(gang); };
    scout.setSecondWanted = [this](int gang) { m_state.player.crimes.setSecondWanted(gang, m_scripts.now()); };
}

// Human_SnapToGround's hide rule after the ground snap, with its HUD_RadarSetTintBlue call.
// @orig 0x0023eab8 Human_SnapToGround (unknown)
void GameplayMode::updateHiding() {
    ai::Brain* player = m_scripted ? m_scripted->player() : nullptr;
    if (player == nullptr || !m_brains) {
        m_hideMemory = ai::HideMemory{};
        return;
    }
    // **Coney stand-in**: Coney's held objects have no molotov test yet, so a carried molotov does not stop hiding.
    const ai::HideResult result = ai::updateHiding(*m_brains, *player, m_hideMemory, false);
    if (m_context.hud != nullptr) {
        m_context.hud->setRadarTint(0, result.mayHide ? hud::RadarTint::Blue : hud::RadarTint::Grey);
    }
}

// @coney-only Coney's frame drawing
void GameplayMode::render(const RenderTime& time) {
    // The loading screen's tick, on game time.
    if (m_phase != Phase::Playing && m_loadingScreen != nullptr) {
        m_loadingScreen->render(time.gameTicks / (GameTimer::kTicksPerSecond / 1000));
        return;
    }
    // A screen over play is drawn over the level's frame.
    if (std::ranges::any_of(m_overlays, [](const PlayOverlay* overlay) { return overlay->showing(); })) {
        renderWithOverlay(time, [this](graphics::RenderDevice& device) {
            for (PlayOverlay* overlay : m_overlays) {
                if (overlay->showing()) {
                    overlay->draw(device);
                }
            }
        });
        return;
    }
    if (m_level) {
        m_level->render(time);
        return;
    }
    m_device.beginFrame(graphics::kBlack);
    m_device.present();
}

// @coney-only Coney's frame drawing
void GameplayMode::renderWithOverlay(const RenderTime& time,
                                     const std::function<void(graphics::RenderDevice&)>& overlay) {
    if (auto* overlaid = dynamic_cast<OverlaidLevel*>(m_level.get())) {
        overlaid->renderWithOverlay(time, overlay);
        return;
    }
    if (m_level) {
        m_level->render(time);
        return;
    }
    m_device.beginFrame(graphics::kBlack);
    overlay(m_device);
    m_device.present();
}

void GameplayMode::renderWorldWithOverlay(const RenderTime& time,
                                          const std::function<void(graphics::RenderDevice&)>& overlay) {
    if (auto* overlaid = dynamic_cast<OverlaidLevel*>(m_level.get())) {
        overlaid->renderWorldWithOverlay(time, overlay);
        return;
    }
    renderWithOverlay(time, overlay);
}

// Mode 1's Exit, then UnloadLevel's level and script steps (docs/research/level-loading.md#unload).
// @orig 0x00158488 Gm_Level_Exit (unknown)
// @orig 0x001607b8 UnloadLevel (unknown)
void GameplayMode::exit() {
    // Left behind the loading screen: its sounds stop and it ends.
    if (m_loadingScreen != nullptr && m_phase != Phase::Playing) {
        m_loadingScreen->stopSounds();
        m_loadingScreen->end();
    }
    m_phase = Phase::Playing;
    if (m_level) {
        m_level->exit();
    }
    // Mode 1's exit stops the sounds and music; the level's emitters and lines go with it.
    if (m_context.sound != nullptr) {
        m_context.sound->gameplayLeft();
    }
    endLevel();
    // The screens over play end with the level.
    for (PlayOverlay* overlay : m_overlays) {
        overlay->levelEnded();
    }
    m_humans.clear();
    m_flags.clear();
    if (m_context.messages != nullptr) {
        m_context.messages->clear();
    }
    if (m_context.boxes != nullptr) {
        m_context.boxes->clear();
    }
    // UnloadLevel destroys the script system and makes it again: the next level starts from the bindings alone.
    if (m_scripts.exists()) {
        m_scripts.create();
    }
}

void GameplayMode::suspend() {
    // A mode pushed over play (the pause menu) hides the HUD under it (docs/research/hud.md#who-shows-the-hud-again).
    // The flag 0x005e5580 that skips this is not traced, and there is no Armies of the Night level in Coney yet.
    if (m_context.hud != nullptr) {
        m_context.hud->hideAll();
    }
    if (m_level) {
        m_level->suspend();
    }
}

void GameplayMode::resume() {
    // An open Warrior command menu gives its order when the pause menu over play closes (`PauseMenu_Close`).
    issueOpenWarCommand();
    // Play resuming shows the HUD, even one a script hid, unless player 1 is in a scene. The original also needs
    // game state +0x14c at 0 (no level change asked for); Coney leaves play at once instead of setting it.
    if (m_context.hud != nullptr && !m_context.hud->visible() && !playerInScene()) {
        m_context.hud->showAll();
    }
    if (m_level) {
        m_level->resume();
    }
}

void GameplayMode::stepCrew(std::uint64_t nowMs) {
    const HumanCreation* player = m_humans.player(1);
    ai::Brain* chief = player != nullptr && m_scripted ? m_scripted->brain(player->handle) : nullptr;
    if (chief == nullptr) {
        return;
    }
    CharacterRules& rules = m_state.characters;
    // A switch of player 1 gives his crew the follow forced at once, with no unlock, then runs his gang's update so
    // the new tactic starts in this call, as Human_MakePlayer does (the spawner part of its update with 1 is
    // Spawners::update()'s; the level's start gives the follow as he is made, above, without the update yet, #1520).
    // The dispatcher refuses the follow while a scene camera is current or his menu is locked; only a cinematic's end
    // gives one after it (SceneTask::end()).
    if (player->handle != m_crewChief) {
        const bool switched = m_crewChief != 0.0;
        m_crewChief = player->handle;
        if (switched) {
            script::issueWarriorCommand(m_scripts, m_context, player->handle, ai::kCrewFollow, true);
            if (ai::Gang* crew = chief->gang(); crew != nullptr) {
                crew->update();
            }
        }
    }
    // PlayerBrain_Update's crew steps: every 40 updates the crew range check, quiet and forced, which keeps his
    // out-of-range flag (game state `+0x414` + player); then the automatic commands, his menu unlocked every 10
    // updates, while they are on (game state `+0x431`, `WCEnableAutomaticSwitching`; the Rumble arenas turn them off).
    // The steps on the brains alone are ai::updatePlayerBrain()'s.
    // **Coney stand-in**: only player 1's crew is checked, where the original's update checks each player's into his
    // own slot of the flag; Coney makes no second player yet (#548, and #565 for the rule with several players). The
    // check runs here each frame, keyed on his brain's update count, not inside his brain's update: in a frame whose
    // brain update is skipped (out of the world, which ends the mission first) it would repeat on the same count.
    ai::refreshCrewRange(*chief, m_state.characters.crewOutOfRange.at(0));
    if (!m_state.autoSwitch) {
        return;
    }
    if (++m_crewUpdates % 10 == 0) {
        m_state.story.menuLocked.at(0) = false;
    }
    if (const std::optional<int> command = m_crewOrders.update(*chief, rules.lastWarriorCommand.at(0), nowMs)) {
        script::issueWarriorCommand(m_scripts, m_context, player->handle, *command, true);
    }
}

bool GameplayMode::playerInScene() const {
    const HumanCreation* player = m_humans.player(1);
    return player != nullptr && m_scenes && m_scenes->inScene(player->handle);
}

} // namespace coney
