// SPDX-License-Identifier: GPL-3.0-or-later
#include "scripting/story_effects_bindings.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "animation/anim_math.h"
#include "camera/cameras.h"
#include "camera/path_camera.h"
#include "core/name_hash.h"
#include "effects/ground_fog.h"
#include "effects/level_effects.h"
#include "effects/particles.h"
#include "effects/raindrops.h"
#include "gamemodes/system_music.h"
#include "scripting/binding_args.h"
#include "scripting/level_bindings.h"
#include "scripting/lua_value.h"
#include "scripting/sound_bindings.h"
#include "warriors/game_state.h"
#include "world_objects/flags.h"
#include "world_objects/level_objects.h"
#include "world_objects/radios.h"
#include "world_objects/spawn_records.h"
#include "world_objects/tag_spots.h"

namespace coney::script {

namespace {

// ProcessTag's states (message 0x19): fully painted, and blank with paint-in next.
constexpr int kTagPainted = 6;
constexpr int kTagBlank = 4;

// SoundSetSystemMusicState's states that hand the mood back to the game and turn the music off.
constexpr std::int64_t kMoodToGame = 3;
constexpr std::int64_t kMoodMusicOff = 4;

// `NilHandle`'s value.
constexpr double kNilHandle = 0.0;

// Argument `i` truncated to a whole number, as tolua reads an integer.
// @coney-only argument glue: the original reads its arguments through tolua
std::int64_t wholeArg(std::span<const Value> args, std::size_t i) {
    return static_cast<std::int64_t>(std::trunc(binding::number(args, i)));
}

// Argument `i` as a handle: truncated to an unsigned 32-bit integer.
// @coney-only argument glue: the original reads its arguments through tolua
double handleArg(std::span<const Value> args, std::size_t i) {
    return static_cast<double>(static_cast<std::uint32_t>(wholeArg(args, i)));
}

// Whether argument `i` is missing or nil, so its default applies.
// @coney-only argument glue: the original reads its arguments through tolua
bool absent(std::span<const Value> args, std::size_t i) { return i >= args.size() || args[i].isNil(); }

// Argument `i` as a boolean as tolua reads one: nil and false are false, a number is its value's truth.
// @coney-only argument glue: the original reads its arguments through tolua
bool boolArg(std::span<const Value> args, std::size_t i) { return !absent(args, i) && binding::number(args, i) != 0.0; }

// An M_Vector4 (x, y, z and w 1) as a table.
// @coney-only result glue: the original pushes its vector type through tolua
binding::Results vectorResult(anim::Vec3 p) {
    auto vector = std::make_shared<Table>();
    for (const auto& [field, value] :
         {std::pair{"x", p.x}, std::pair{"y", p.y}, std::pair{"z", p.z}, std::pair{"w", 1.0F}}) {
        if (auto set = vector->set(Value(std::string(field)), Value(static_cast<double>(value))); !set) {
            return std::unexpected(set.error());
        }
    }
    return std::vector<Value>{Value(std::move(vector))};
}

// `CameraSetClipping(camera, near, far)`.
// @orig 0x0011bb98 Camera_SetClipping (unknown)
NativeFunction makeCameraSetClipping(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        if (context->cameras != nullptr) {
            context->cameras->setClipping(handleArg(args, 0), static_cast<float>(binding::number(args, 1)),
                                          static_cast<float>(binding::number(args, 2)));
        }
        return binding::none();
    };
}

// `CameraGetActive(player) -> camera`: player 1's current camera, NilHandle for none. **Coney choice**: Coney has one
// player, so any other index answers NilHandle.
// @orig 0x0011b838 Camera_GetActiveHandle (unknown)
NativeFunction makeCameraGetActive(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        const bool first = absent(args, 0) || wholeArg(args, 0) == 0;
        const std::optional<double> active =
            context->cameras != nullptr && first ? context->cameras->activeHandle() : std::nullopt;
        return binding::number(active.value_or(kNilHandle));
    };
}

// `CamGetPos(camera) -> M_Vector4`: where the camera is; the zero vector for a handle that names no camera.
// @orig 0x0011b920 Camera_GetPositionByHandle (unknown)
NativeFunction makeCamGetPos(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        const std::optional<anim::Vec3> at =
            context->cameras != nullptr ? context->cameras->positionOf(handleArg(args, 0)) : std::nullopt;
        return vectorResult(at.value_or(anim::Vec3{}));
    };
}

// `CamSetFollowPos(pos, player)`: player 1's follow camera put there at once; the table is left as it is.
// @orig 0x0011c638 Camera_SetFollowPosition (unknown)
NativeFunction makeCamSetFollowPos(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        const std::optional<std::array<float, 3>> at = binding::position(args, 0);
        const bool first = absent(args, 1) || wholeArg(args, 1) == 0;
        if (context->cameras != nullptr && at && first) {
            context->cameras->setFollowPosition(anim::Vec3{(*at)[0], (*at)[1], (*at)[2]});
        }
        return binding::none();
    };
}

// Argument `i` as a function name: empty for nil or a missing argument.
// @coney-only argument glue: the original reads its arguments through tolua
std::string nameArg(std::span<const Value> args, std::size_t i) {
    return absent(args, i) ? std::string() : binding::string(args, i);
}

// `CamSetupPoizo(camera, seconds, onEnd, fov, far, human) -> camera`: the path camera started from `camera`'s view;
// NilHandle when `camera` names none. **Coney choice**: Coney has one player, so `human` (another player's camera of
// the same kind) is not read.
// @orig 0x0011c9e0 Camera_SetupPoizo (unknown)
NativeFunction makeCamSetupPoizo(const BindingContext& context, std::function<double()> nextHandle) {
    return [context = &context, nextHandle = std::move(nextHandle)](std::span<const Value> args) {
        if (context->cameras == nullptr) {
            return binding::number(kNilHandle);
        }
        const std::optional<double> path = context->cameras->setupPath(
            context->cameras->path() == nullptr ? nextHandle() : 0.0, handleArg(args, 0),
            static_cast<float>(binding::number(args, 1)), nameArg(args, 2),
            static_cast<float>(binding::number(args, 3)), static_cast<float>(binding::number(args, 4)));
        return binding::number(path.value_or(kNilHandle));
    };
}

// `CamAddPoizoPoint(pos, heading, pitch, roll, seconds, onReach) -> boolean`; the table is left as it is.
// @orig 0x0011cbb0 Camera_AddPoizoPoint (unknown)
NativeFunction makeCamAddPoizoPoint(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        const std::array<float, 3> at = binding::position(args, 0).value_or(std::array<float, 3>{});
        const camera::PathPoint point{.position = anim::Vec3{at[0], at[1], at[2]},
                                      .orientation =
                                          camera::orientationOf(static_cast<float>(binding::number(args, 1)),
                                                                static_cast<float>(binding::number(args, 2)),
                                                                static_cast<float>(binding::number(args, 3))),
                                      .seconds = static_cast<float>(binding::number(args, 4)),
                                      .onReach = nameArg(args, 5)};
        return binding::boolean(context->cameras != nullptr && context->cameras->addPathPoint(point));
    };
}

// `CamReversePoizo(onEnd) -> boolean`: the path camera flown back to where it began.
// @orig 0x00366dd0 lua_CamReversePoizo (unknown)
NativeFunction makeCamReversePoizo(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        return binding::boolean(context->cameras != nullptr && context->cameras->reversePath(nameArg(args, 0)));
    };
}

// `CamCanSee(object, range) -> boolean`: whether player 1's camera sees the human or object.
// @orig 0x00367160 lua_CamCanSee (unknown)
NativeFunction makeCamCanSee(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        return binding::boolean(
            context->cameras != nullptr &&
            context->cameras->canSee(handleArg(args, 0), static_cast<float>(binding::number(args, 1))));
    };
}

// `CamGhostDoor(door)`: the camera passes through the door from now on.
// @orig 0x00379be8 lua_CamGhostDoor (unknown)
NativeFunction makeCamGhostDoor(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        if (context->objects != nullptr) {
            context->objects->ghostForCamera(handleArg(args, 0));
        }
        return binding::none();
    };
}

// `CamAddPoizoPointCam(camera, seconds, onReach) -> boolean`.
// @orig 0x0011cc68 Camera_AddPoizoPointCam (unknown)
NativeFunction makeCamAddPoizoPointCam(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        return binding::boolean(context->cameras != nullptr &&
                                context->cameras->addPathPointFrom(handleArg(args, 0),
                                                                   static_cast<float>(binding::number(args, 1)),
                                                                   nameArg(args, 2)));
    };
}

// `StartParticle(object)` / `EndParticle(object)`: message `0x12` or `0x13` to the object: a particle system starts or
// stops making sprites, a plain object (a spawn record) is shown or hidden.
// @orig 0x003975c0 Particle_Start (unknown)
// @orig 0x00397610 Particle_End (unknown)
NativeFunction makeParticleSwitch(const BindingContext& context, bool on) {
    return [context = &context, on](std::span<const Value> args) {
        const double handle = handleArg(args, 0);
        if (context->effects != nullptr && context->effects->particles.setEmitting(handle, on)) {
            return binding::none();
        }
        if (context->spawnRecords != nullptr) {
            if (world_objects::SpawnRecord* record = context->spawnRecords->resolve(handle); record != nullptr) {
                record->hidden = !on;
            }
        }
        return binding::none();
    };
}

// `SoundEnableSystemMusic(on)`: a change forces a new pick (the next frame's step); off stops the music.
// @orig 0x00113ea8 Sound_EnableSystemMusic (unknown)
NativeFunction makeSoundEnableSystemMusic(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        setSystemMusic(context->state->story, context->sound, boolArg(args, 0));
        return binding::none();
    };
}

// `SoundSetSystemMusicState(state)`: 0-2 hold that mood over the game's own choice; 3 hands the mood back to the game;
// 4 turns the system music off (as SoundEnableSystemMusic(false)). **Coney choice**: another state is held as given
// and plays nothing (the original stores it as the mood).
// @orig 0x00113e60 Sound_SetSystemMusicState (unknown)
// @orig 0x00419fc8 GameState_SetMusicMood (unknown)
NativeFunction makeSoundSetSystemMusicState(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        StoryState& story = context->state->story;
        const std::int64_t state = wholeArg(args, 0);
        story.musicHold = -1;
        if (state == kMoodToGame) {
            return binding::none();
        }
        if (state == kMoodMusicOff) {
            if (story.systemMusic) {
                story.systemMusic = false;
                story.musicMood = -1;
                if (context->sound != nullptr) {
                    context->sound->stopMusic();
                }
            }
            return binding::none();
        }
        story.musicHold = static_cast<std::int16_t>(state);
        return binding::none();
    };
}

// `SoundSetMusicTrack(slot, track1, track2, track3)`: the mood's tracks (the non-empty names' hashes, in order), and
// the system music on; the mood playing is picked again. **Coney choice**: a slot outside 0-2 does nothing (the
// original does not check it).
// @orig 0x00113ed0 Sound_SetMusicTrack (unknown)
NativeFunction makeSoundSetMusicTrack(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        StoryState& story = context->state->story;
        const std::int64_t slot = wholeArg(args, 0);
        if (slot < 0 || slot >= static_cast<std::int64_t>(kMusicMoods)) {
            return binding::none();
        }
        std::vector<std::uint32_t>& tracks = story.moodTracks.at(static_cast<std::size_t>(slot));
        tracks.clear();
        for (std::size_t i = 1; i <= kMoodTracks; ++i) {
            if (const std::string name = absent(args, i) ? std::string() : binding::string(args, i); !name.empty()) {
                tracks.push_back(crc32(name));
            }
        }
        story.systemMusic = true;
        if (story.musicMood == slot) {
            story.musicMood = -1;
        }
        return binding::none();
    };
}

// `SoundSetEffect(effect, depth, delay, feedback)`: the reverb's settings, kept (**Coney stand-in**: no reverb yet).
// @orig 0x00114028 Sound_SetEffect (unknown)
NativeFunction makeSoundSetEffect(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        StoryState& story = context->state->story;
        story.reverbType = static_cast<int>(wholeArg(args, 0));
        story.reverbDepth = static_cast<float>(binding::number(args, 1));
        story.reverbDelay = static_cast<int>(wholeArg(args, 2));
        story.reverbFeedback = static_cast<int>(wholeArg(args, 3));
        return binding::none();
    };
}

// `SoundEnableEffects(on)`: the reverb on (the default, when the argument is left out) or off, kept (**Coney
// stand-in**).
// @orig 0x00114060 Sound_EnableEffects (unknown)
NativeFunction makeSoundEnableEffects(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        context->state->story.reverbOn = args.empty() || boolArg(args, 0);
        return binding::none();
    };
}

// Argument `i` as a colour table `{r, g, b, a}` (t[1]..t[4], each truncated to a byte); zeros for a missing table or
// entry.
// @coney-only argument glue: the original reads its arguments through tolua
std::array<std::uint8_t, 4> colourArg(std::span<const Value> args, std::size_t i) {
    std::array<std::uint8_t, 4> colour{};
    if (i >= args.size() || args[i].table() == nullptr) {
        return colour;
    }
    const Table& table = *args[i].table();
    for (std::size_t c = 0; c < colour.size(); ++c) {
        const double value = table.get(Value(static_cast<double>(c + 1))).number().value_or(0.0);
        colour.at(c) = static_cast<std::uint8_t>(static_cast<std::int64_t>(std::trunc(value)));
    }
    return colour;
}

// `Start3DFog(texture, colour, drift, fadeSpeed, fadeRate)`: the ground fog started over (the colour table is left as
// it is).
// @orig 0x0018e148 Fog3D_Start (unknown)
NativeFunction makeStart3DFog(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        if (context->effects != nullptr) {
            context->effects->fog.start(effects::FogSettings{.sprite = static_cast<std::uint32_t>(wholeArg(args, 0)),
                                                             .colour = colourArg(args, 1),
                                                             .drift = static_cast<float>(binding::number(args, 2)),
                                                             .fadeSpeed = static_cast<float>(binding::number(args, 3)),
                                                             .fadeRate = static_cast<float>(binding::number(args, 4))});
        }
        return binding::none();
    };
}

// `End3DFog()`: the fog's objects destroyed (message `0x15`) and their handles cleared: no emitter, no wisps.
// @orig 0x0018e3c8 Fog3D_End (unknown)
NativeFunction makeEnd3DFog(const BindingContext& context) {
    return [context = &context](std::span<const Value> /*args*/) {
        if (context->effects != nullptr) {
            context->effects->fog.stop();
        }
        return binding::none();
    };
}

// `MaxFogParticles(count)`: message `0x22` to the fog's emitter; nothing with no fog running. **Coney's reading**: the
// emitter's handling (replacing the 20-wisp top-up) is inferred on the page.
// @orig 0x0018e2f0 Fog3D_SetMaxParticles (unknown)
NativeFunction makeMaxFogParticles(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        if (context->effects != nullptr) {
            context->effects->fog.setMaxWisps(static_cast<std::uint32_t>(wholeArg(args, 0)));
        }
        return binding::none();
    };
}

// `StartGarbage(kind)` / `EndGarbage()`: the blowing litter round the camera.
// @orig 0x003977a8 Garbage_Start (unknown)
// @orig 0x003977d0 Garbage_End (unknown)
NativeFunction makeGarbage(const BindingContext& context, bool start) {
    return [context = &context, start](std::span<const Value> args) {
        if (context->effects != nullptr) {
            if (start) {
                context->effects->litter.start(static_cast<std::uint32_t>(wholeArg(args, 0)));
            } else {
                context->effects->litter.end();
            }
        }
        return binding::none();
    };
}

// `InitFallingEmbers(object, minRate, maxRate)`: the falling embers started round where the object is (a human the
// scripts made, or a flag), its position taken once; a handle that names neither does nothing. The rates are read as
// the wrapper (0x003781d8) reads them, saturating at 0 and 0xffffffff (unsignedArg()), and handed on as the signed
// numbers Embers_Setup divides.
// @orig 0x00179758 Embers_Init (FallingEmbers.cpp)
NativeFunction makeInitFallingEmbers(const BindingContext& context) {
    return [context = &context, locate = locatorOf(context)](std::span<const Value> args) {
        if (context->effects == nullptr) {
            return binding::none();
        }
        const double handle = handleArg(args, 0);
        std::optional<std::array<float, 3>> at;
        if (const std::optional<world_objects::Placement> human = locate(handle)) {
            at = human->position;
        } else if (const world_objects::WorldFlag* flag =
                       context->flags != nullptr ? context->flags->find(handle) : nullptr) {
            at = world_objects::WorldFlags::position(*flag, locate);
        }
        if (at) {
            const auto rate = [&args](std::size_t i) {
                return static_cast<std::int32_t>(binding::unsignedArg(args, i));
            };
            context->effects->embers.start(anim::Vec3{(*at)[0], (*at)[1], (*at)[2]}, rate(1), rate(2));
        }
        return binding::none();
    };
}

// `TermFallingEmbers()`: the falling embers deleted, with every ember in flight.
// @orig 0x001797e8 Embers_Term (FallingEmbers.cpp)
NativeFunction makeTermFallingEmbers(const BindingContext& context) {
    return [context = &context](std::span<const Value> /*args*/) {
        if (context->effects != nullptr) {
            context->effects->embers.end();
        }
        return binding::none();
    };
}

// The four numbers of the colour table argument `i` as the rain's wrappers read them (field `c` as a number, 0 when
// missing, through the saturating unsigned conversion), written back into the table as read. Nothing to write back
// when the argument is not a table (all four 0). Both wrappers' colour steps, shared.
// @orig 0x00368670 lua_StartRain (unknown)
// @orig 0x00368550 lua_CfgRaindrops (unknown)
std::array<std::uint32_t, 4> rainColourArg(std::span<const Value> args, std::size_t i) {
    std::array<std::uint32_t, 4> colour{};
    if (i >= args.size() || args[i].table() == nullptr) {
        return colour;
    }
    Table& table = *args[i].table();
    for (std::size_t c = 0; c < colour.size(); ++c) {
        colour.at(c) = binding::toUnsigned(table.get(Value(static_cast<double>(c + 1))).number().value_or(0.0));
    }
    for (std::size_t c = 0; c < colour.size(); ++c) {
        if (!table.set(Value(static_cast<double>(c + 1)), Value(static_cast<double>(colour.at(c))))) {
            break; // a whole-number key is always set
        }
    }
    return colour;
}

// `StartRain(texture1, tilesV1, tilesU1, driftU1, fallV1, colour1, texture2, tilesV2, tilesU2, driftU2, fallV2,
// colour2)`: each layer's sprite and repeats as unsigned integers (the repeats kept as bytes), its scrolls as floats
// and its colour's four numbers as bytes, the tables written back as read; then the rain layer started with them, which
// switches the raindrops on.
// @orig 0x00368670 lua_StartRain (unknown)
NativeFunction makeStartRain(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        // The layers' arguments come six to a layer.
        constexpr std::size_t kPerLayer = 6;
        effects::RainLayerSettings settings;
        for (std::size_t layer = 0; layer < settings.layers.size(); ++layer) {
            const std::size_t at = layer * kPerLayer;
            effects::RainLayerSettings::Layer& out = settings.layers.at(layer);
            out.sprite = binding::unsignedArg(args, at);
            out.tilesV = static_cast<std::uint8_t>(binding::unsignedArg(args, at + 1));
            out.tilesU = static_cast<std::uint8_t>(binding::unsignedArg(args, at + 2));
            out.driftU = binding::floatArg(args, at + 3);
            out.fallV = binding::floatArg(args, at + 4);
            const std::array<std::uint32_t, 4> colour = rainColourArg(args, at + 5);
            for (std::size_t c = 0; c < colour.size(); ++c) {
                out.colour.at(c) = static_cast<std::uint8_t>(colour.at(c));
            }
        }
        if (context->effects != nullptr) {
            context->effects->rainLayer.start(settings, context->effects->raindrops);
        }
        return binding::none();
    };
}

// `EndRain()`: the rain layer ended and the raindrops switched off.
// @orig 0x00368970 lua_EndRain (unknown)
NativeFunction makeEndRain(const BindingContext& context) {
    return [context = &context](std::span<const Value> /*args*/) {
        if (context->effects != nullptr) {
            context->effects->rainLayer.end(context->effects->raindrops);
        }
        return binding::none();
    };
}

// `CfgRaindrops(colour, count, scale)`: the count and the colour's four numbers as unsigned integers (the table
// written back as read), the scale as a float; the colour packed `r << 24 | g << 16 | b << 8 | a` from the whole
// numbers, so one past 255 spills into the next byte up, as the original's does.
// @orig 0x00368550 lua_CfgRaindrops (unknown)
// @orig 0x0018dd58 ScreenFx_SetRaindrops (ScreenEffectsManager.cpp)
NativeFunction makeCfgRaindrops(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        const std::uint32_t count = binding::unsignedArg(args, 1);
        const float scale = binding::floatArg(args, 2);
        const std::array<std::uint32_t, 4> c = rainColourArg(args, 0);
        if (context->effects != nullptr) {
            const std::uint32_t packed = (c[0] << 24U) | (c[1] << 16U) | (c[2] << 8U) | c[3];
            context->effects->raindrops.configure(scale, count, packed);
        }
        return binding::none();
    };
}

// `CfgSteam(object, colour, interval, puffInterval, size, growth, life, speed, rise, dragH, dragV, still)`: message
// `0x27` to a steam vent (the colour table is left as it is).
// @orig 0x0039be28 Steam_Configure (unknown)
NativeFunction makeCfgSteam(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        if (context->effects == nullptr) {
            return binding::none();
        }
        const std::array<std::uint8_t, 4> c = colourArg(args, 1);
        const auto f = [&args](std::size_t i) { return static_cast<float>(binding::number(args, i)); };
        static_cast<void>(context->effects->particles.configureSteam(
            handleArg(args, 0),
            effects::SteamSettings{.colour = (std::uint32_t{c[0]} << 24U) | (std::uint32_t{c[1]} << 16U) |
                                             (std::uint32_t{c[2]} << 8U) | std::uint32_t{c[3]},
                                   .interval = static_cast<std::uint32_t>(wholeArg(args, 2)),
                                   .puffInterval = static_cast<std::uint32_t>(wholeArg(args, 3)),
                                   .size = f(4),
                                   .growth = f(5),
                                   .life = f(6),
                                   .speed = f(7),
                                   .rise = f(8),
                                   .dragH = f(9),
                                   .dragV = f(10),
                                   .still = boolArg(args, 11)}));
        return binding::none();
    };
}

// `SetupRadio(object, onPickUp, track, onSegment, djLine)`: the object made a radio and pinned.
// @orig 0x00379ea0 SetupRadio (unknown)
NativeFunction makeSetupRadio(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        if (context->radios == nullptr) {
            return binding::none();
        }
        const double object = handleArg(args, 0);
        if (context->spawnRecords != nullptr) {
            context->spawnRecords->setPinned(object, true);
        }
        context->radios->setup(object, nameArg(args, 1), static_cast<int>(wholeArg(args, 2)), nameArg(args, 3),
                               static_cast<int>(wholeArg(args, 4)));
        return binding::none();
    };
}

// Whether `object` can be a tag spot: with the level's particles known, it must be one of their systems (a class-bit
// 0x10 object); without them any handle is taken.
// @coney-only lookup glue: the original checks the object's class bit itself
bool tagObject(const BindingContext& context, double object) {
    return context.tagSpots != nullptr &&
           (context.effects == nullptr || context.effects->particles.find(object) != nullptr);
}

// `CfgTagSettings(object, sprite, start, fade, depth)`: a particle system's tag spot configured; others ignored.
// @orig 0x0039bc28 Tag_Configure (unknown)
NativeFunction makeCfgTagSettings(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        const double object = handleArg(args, 0);
        if (!tagObject(*context, object)) {
            return binding::none();
        }
        const auto f = [&args](std::size_t i, double fallback) {
            return static_cast<float>(absent(args, i) ? fallback : binding::number(args, i));
        };
        context->tagSpots->configure(object, static_cast<std::uint32_t>(wholeArg(args, 1)), f(2, 0.5), f(3, 0.005),
                                     f(4, 1.0));
        return binding::none();
    };
}

// `ProcessTag(tag, second, instant)`: instant false sets the look (state 6 painted, 4 blank); true only chooses what
// the next spray does (message 0x39 paint in, 0x3a wipe out). Only a particle system's spot is told.
// @orig 0x0039bd50 ProcessTag (unknown)
NativeFunction makeProcessTag(const BindingContext& context) {
    return [context = &context](std::span<const Value> args) {
        const double tag = handleArg(args, 0);
        if (!tagObject(*context, tag)) {
            return binding::none();
        }
        const bool second = boolArg(args, 1);
        if (boolArg(args, 2)) {
            context->tagSpots->setSprayMode(tag, second);
        } else {
            context->tagSpots->setState(tag, second ? kTagPainted : kTagBlank);
        }
        return binding::none();
    };
}

} // namespace

// Registers the story effects' bindings in `vm`.
// @coney-only registration glue; each binding carries its own @orig
void addStoryEffectsBindings(LuaVm& vm, const BindingContext& context, std::function<double()> nextHandle) {
    vm.registerFunction("CamAddPoizoPoint", makeCamAddPoizoPoint(context));
    vm.registerFunction("CamAddPoizoPointCam", makeCamAddPoizoPointCam(context));
    vm.registerFunction("CamReversePoizo", makeCamReversePoizo(context));
    vm.registerFunction("CamCanSee", makeCamCanSee(context));
    vm.registerFunction("CamGhostDoor", makeCamGhostDoor(context));
    vm.registerFunction("CameraGetActive", makeCameraGetActive(context));
    vm.registerFunction("CameraSetClipping", makeCameraSetClipping(context));
    vm.registerFunction("CfgRaindrops", makeCfgRaindrops(context));
    vm.registerFunction("CfgSteam", makeCfgSteam(context));
    vm.registerFunction("CfgTagSettings", makeCfgTagSettings(context));
    vm.registerFunction("ProcessTag", makeProcessTag(context));
    vm.registerFunction("EndGarbage", makeGarbage(context, false));
    vm.registerFunction("EndRain", makeEndRain(context));
    vm.registerFunction("End3DFog", makeEnd3DFog(context));
    vm.registerFunction("InitFallingEmbers", makeInitFallingEmbers(context));
    vm.registerFunction("MaxFogParticles", makeMaxFogParticles(context));
    vm.registerFunction("Start3DFog", makeStart3DFog(context));
    vm.registerFunction("StartGarbage", makeGarbage(context, true));
    vm.registerFunction("StartRain", makeStartRain(context));
    vm.registerFunction("CamGetPos", makeCamGetPos(context));
    vm.registerFunction("CamSetFollowPos", makeCamSetFollowPos(context));
    vm.registerFunction("CamSetupPoizo", makeCamSetupPoizo(context, std::move(nextHandle)));
    vm.registerFunction("EndParticle", makeParticleSwitch(context, false));
    vm.registerFunction("SoundEnableEffects", makeSoundEnableEffects(context));
    vm.registerFunction("SoundEnableSystemMusic", makeSoundEnableSystemMusic(context));
    vm.registerFunction("SoundSetEffect", makeSoundSetEffect(context));
    vm.registerFunction("SoundSetMusicTrack", makeSoundSetMusicTrack(context));
    vm.registerFunction("SoundSetSystemMusicState", makeSoundSetSystemMusicState(context));
    vm.registerFunction("SetupRadio", makeSetupRadio(context));
    vm.registerFunction("StartParticle", makeParticleSwitch(context, true));
    vm.registerFunction("TermFallingEmbers", makeTermFallingEmbers(context));
}

} // namespace coney::script
