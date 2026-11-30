// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "animation/anim_math.h"
#include "animation/skeleton.h"
#include "camera/cameras.h"
#include "camera/follow_camera.h"
#include "camera/stick_turn_cameras.h"
#include "characters/anim_set.h"
#include "characters/character_assets.h"
#include "characters/character_data.h"
#include "characters/character_types.h"
#include "combat/anim_ranges.h"
#include "combat/commands.h"
#include "combat/power_class.h"
#include "core/chunk_system.h"
#include "core/error.h"
#include "core/pad.h"
#include "fileio/wad.h"
#include "human/combatant.h"
#include "human/human.h"
#include "human/humans.h"
#include "raycast/collision_mesh.h"

// Player 1 in a level: the character it plays, the human the pad drives and the follow camera behind it, stepped
// together in the characters' order (the pad into the human's record, the characters' step, then cameras).
// Platform-neutral: the play mode draws it, the disc tests drive it headless.
// Research: docs/research/characters/index.md#update, docs/research/tasks.md#humans-update,
// docs/research/camera/index.md

namespace coney::human {

/// The player's model: Rembrandt, as `level99.lua` creates him (docs/research/characters/index.md#creation).
inline constexpr std::string_view kPlayerModel = "warr_re_cv";
/// The character type of kPlayerModel: Rembrandt as `level99.lua` creates him (`HuCreate` type 32).
inline constexpr int kPlayerType = 32;

/// Rembrandt's body scale (`+0x65c`) as read at runtime: his walking sphere is 0.35 × 0.97 = 0.34 m
/// (docs/research/characters-ground.md#walls). How the game derives it is open, so Coney uses the value read.
inline constexpr float kPlayerBodyScale = 0.97F;

/// Where a level's script puts player 1: the feet (game axes) and the heading in degrees.
struct PlayerStart {
    anim::Vec3 position;
    float headingDegrees = 0.0F;
};

/// The start the research gives for `level` (`HuCreate` at level99 checkpoint 1: (-284.4, 120.4, 0.3), heading 0),
/// or nothing for a level whose start is not researched yet.
[[nodiscard]] std::optional<PlayerStart> researchedPlayerStart(std::string_view level);

/// A character's resources as the player plays them: its model, its own character data, the generic character data
/// that answers its default slots (characters::kGenericAnimDataHash), the anim set over both and its skeleton. Not
/// copyable or movable: the anim set points into the two character datas.
class PlayerCharacter {
  public:
    /// Loads `name` through the Character List of `wad` with `table` (which needs the character data handlers), and the
    /// generic character data. Fails as characters::loadCharacterAssets() and loadCharacterData() do, and with
    /// ErrorCode::NotFound when a clip the locomotion plays is missing.
    [[nodiscard]] static std::expected<std::unique_ptr<PlayerCharacter>, Error>
    load(const io::Wad& wad, const chunk::ChunkHandlerTable& table, std::string_view name);
    /// As load(), for the character at `index` in `list` (the Character List of `wad`): what a client draws a human a
    /// snapshot names by his character id with. Fails as load() does, and with ErrorCode::NotFound past the list.
    [[nodiscard]] static std::expected<std::unique_ptr<PlayerCharacter>, Error>
    loadAt(const io::Wad& wad, const chunk::ChunkHandlerTable& table, const characters::CharacterList& list,
           std::size_t index);
    /// A character from resources already decoded: `assets` (its model and character data), the generic character data
    /// `generic` and its Anim Range List `ranges`; load() without the disc, for the core simulation built where no disc
    /// is (the tests of PlayLevelSimulation's step). Checks nothing load() would not: a clip missing from the
    /// locomotion plays as none.
    /// @coney-only Coney's way to build a character from decoded parts; the original loads its characters only
    [[nodiscard]] static std::unique_ptr<PlayerCharacter>
    fromParts(characters::CharacterAssets assets, characters::CharacterData generic, combat::AnimRangeList ranges);

    PlayerCharacter(const PlayerCharacter&) = delete;
    PlayerCharacter& operator=(const PlayerCharacter&) = delete;
    PlayerCharacter(PlayerCharacter&&) = delete;
    PlayerCharacter& operator=(PlayerCharacter&&) = delete;
    ~PlayerCharacter() = default;

    [[nodiscard]] const characters::CharacterAssets& assets() const { return m_assets; }
    [[nodiscard]] const characters::AnimSet& anims() const { return m_anims; }
    /// The generic character data, which answers the ids the character's own data leaves to the defaults.
    [[nodiscard]] const characters::CharacterData& generic() const { return m_generic; }
    [[nodiscard]] const anim::Skeleton& skeleton() const { return m_skeleton; }
    /// The character's Anim Range List, decoded: its moves' damage and reach (combat::AnimRangeList).
    [[nodiscard]] const combat::AnimRangeList& ranges() const { return m_ranges; }

  private:
    PlayerCharacter(characters::CharacterAssets assets, characters::CharacterData generic,
                    combat::AnimRangeList ranges);
    // The rest of a load once `assets` are found: the generic character data, the ranges and the locomotion check;
    // `label` names the character in a failure.
    [[nodiscard]] static std::expected<std::unique_ptr<PlayerCharacter>, Error>
    finishLoad(const io::Wad& wad, const chunk::ChunkHandlerTable& table, characters::CharacterAssets assets,
               std::string_view label);

    characters::CharacterAssets m_assets;
    characters::CharacterData m_generic;
    characters::AnimSet m_anims;
    anim::Skeleton m_skeleton;
    combat::AnimRangeList m_ranges;
};

/// What drawing the player needs from one simulation step, and nothing else: drawing reads only these, so a renderer
/// can draw between two steps by interpolating the previous and the current one.
struct PlayerSnapshot {
    anim::Vec3 feet;         ///< The human's position (game axes).
    float heading = 0.0F;    ///< Radians, 0 facing +y.
    float lean = 0.0F;       ///< The body's lean into a turn, radians, positive to the left (Human::lean()).
    anim::Pose pose;         ///< The blended animation pose.
    anim::Vec3 cameraEye;    ///< The current camera's position.
    anim::Vec3 cameraTarget; ///< A point ahead on its view direction (the follow camera's look-at point).
    anim::Vec3 cameraUp{0.0F, 0.0F, 1.0F}; ///< Its up: world +z, or tipped by a scripted camera's roll.
    std::uint32_t cameraCuts = 0;          ///< The cameras' cut count (Cameras::cuts()): a change is a cut.
    float fieldOfView = 65.0F;             ///< The current camera's lens: horizontal degrees, near and far clip.
    float nearClip = 0.1F;
    float farClip = 115.0F;
};

/// The snapshot `alpha` (0 to 1) of the way from `previous` to `current`: positions lerped, the heading along the
/// shorter way round, the pose blended as two animation poses are (each bone's rotation slerped); across a camera cut
/// the camera is `current`'s. Returns `current`
/// itself at alpha 1 or more and `previous` at 0 or less, so a render at alpha 1 (test mode, `--fps-cap 30`) draws
/// exactly the newest step (docs/guides/conventions.md#update-and-render).
[[nodiscard]] PlayerSnapshot interpolate(const PlayerSnapshot& previous, const PlayerSnapshot& current, float alpha);

/// What a player takes from his character type's configuration beyond the model and its files
/// (characters::PlayerTraits): the class's damage table (`CfgChar` `+0xb8`), scaled by his Warrior class's percentage
/// and written over his own copy of the Anim Range List (combat::applyClassDamage()), and his power class. Empty, the
/// list's own damage plays unscaled with class 64's runtime values (a level without a configuration).
struct PlayerClass {
    std::vector<std::int16_t> damage;
    int damagePercent = 0;                        ///< The Warrior class byte `+0x06`; 0 leaves the damage unscaled.
    std::optional<combat::PowerClass> powerClass; ///< Nothing keeps combat::kPlayerPowerClass.
    /// His health: the type's times the Warrior class's byte `+0x05` (characters::PlayerTraits::health); 0 keeps
    /// kPlayerHealth.
    int health = 0;
    std::optional<combat::RageClass> rage; ///< His Warrior class's rage; nothing keeps combat::kPlayerRageClass.
};

/// The fighter profile of a player of `playerClass`: his power class, health and rage, each the player's default
/// (class 64, kPlayerHealth, class 6's rage) where the class gives none.
[[nodiscard]] FighterProfile playerProfileOf(const PlayerClass& playerClass);

/// The class a player made as `type` plays with, from `types` (characters::CharacterTypes::playerTraitsOf()); empty
/// when `types` has no such type. The one path for every player, the one a level starts with and a changed one alike,
/// as the original writes the class's damage when any human is made (docs/research/combat/index.md#damage-table).
[[nodiscard]] PlayerClass playerClassOf(const characters::CharacterTypes& types, int type);

/// Gives `player` the meters a human has when the game makes it a player (`HuChangePlayerGang` handing player 1 to
/// `chosen`): `chosen`'s own health and maximum, each times the Warrior class's health percentage `healthPercent`
/// (byte `+0x05`) and rounded, the power and the stamina full, and `chosen`'s rage
/// (docs/research/teleports.md#handover). It ports the meters part of `Human_MakePlayer` only; the flags, the brain
/// and the record it also writes are the hand-over's (ai::ScriptedBrains::changePlayerGang()). Coney's hand-over moves
/// player 1's human onto `chosen` (a stand-in), so it copies them; the original's chosen human keeps its own and is
/// scaled where it stands. A `healthPercent` of 0 leaves them unscaled: Coney's "no class recorded" (a type with no
/// `CfgWarriorClass` record, as characters::PlayerTraits::healthPercent gives it), where the original always has one.
/// The maximum is at least 1, so a class percentage that rounds it to 0 cannot leave a player whose health has no
/// maximum (combat::Health needs one).
/// @orig 0x00229c40 Human_MakePlayer (unknown)
void takeMetersOf(Human& player, const Human& chosen, int healthPercent);

/// Makes `player`, moved onto `chosen` by Coney's hand-over, the human `chosen` is as the game makes it a player: it
/// stands afresh (Human::settle(): no stun, stance, attack, pair or clip of the old body carried over), then takes
/// `chosen`'s meters (takeMetersOf()). The original's new player 1 is the chosen human itself, with its own state.
/// @coney-only the hand-over's stand-in: Coney has one player human, which takes the chosen human's place
void makePlayerOf(Human& player, const Human& chosen, int healthPercent);

/// The noclip's flying speed across the ground with the left stick pushed fully, and its rise and descent with a
/// trigger pulled fully, in metres a second: **Coney's choice**, a little under the run's 7.5 so that a short push
/// places him exactly (docs/guides/debug-menu.md#noclip).
inline constexpr float kNoclipSpeed = 6.0F;
/// How many times faster he flies with R1 held: **Coney's choice**, to cross a level in seconds.
inline constexpr float kNoclipFastFactor = 4.0F;

/// How the noclip flies the player for `pad` (port 1): kNoclipSpeed across the ground (the stick sets the share), R2
/// rising and L2 descending by how far each trigger is pulled (its pressure; a held button with no pressure, as a
/// script gives, is a full pull), both times kNoclipFastFactor while R1 is held.
[[nodiscard]] Flight noclipFlight(const Pad& pad);

/// Player 1: the human and its follow camera.
class Player {
  public:
    /// A player playing `character` (which must outlive it), spawned at `start` on `mesh` (may be null), the camera
    /// set up behind it, with `playerClass`'s damage and power class (docs/research/combat/index.md#damage-table).
    Player(const PlayerCharacter& character, const raycast::CollisionMesh* mesh, const PlayerStart& start,
           const PlayerClass& playerClass = {});
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;
    Player(Player&&) = delete;
    Player& operator=(Player&&) = delete;
    /// Hands the follow camera back: cameras given with setCameras() no longer refer to it. Reads nothing of his
    /// human's clips, which may belong to a character that is already gone (a paired move's attacker).
    ~Player();

    /// Makes him `character` (which must outlive him) with `playerClass` where he stands, as a player made as that
    /// character would be (the constructor's class, anim set, Anim Range List and skeleton), spawned afresh at his
    /// feet and heading on `mesh` (may be null). He stays the same object, so whatever holds him (the brains, the
    /// cameras, the scripts' handle) keeps him; the follow camera stays where it is.
    void changeCharacter(const PlayerCharacter& character, const raycast::CollisionMesh* mesh,
                         const PlayerClass& playerClass);

    /// One update of 1/30 s from `pad` (port 1): the buttons turned into a command (combat::CommandMatcher with the
    /// street's tables) and written with the left stick and the camera's view into the human's per-player record, the
    /// characters' step (humans()) with `targets` to fight, then the camera with the right stick. A human that fell
    /// out of the world is put back at the start (**Coney's choice**: the original fails the mission, which Coney has
    /// no flow for yet). The left stick's frame is the pad's camera-turned stick when the pads update turned it
    /// (docs/research/input.md#turned-stick).
    /// @coney-only player 1's pad, record and camera around the characters' step, in the original's order
    /// (docs/research/tasks.md#humans-update)
    void update(const Pad& pad, const raycast::CollisionMesh* mesh, std::span<Combatant* const> targets = {});

    /// Moves the human to `start` as `TeleportToFlag` moves a human (place(), then Human::resetMotion(): his move
    /// stops), so its health, meters and clip stay. The camera is left alone: it follows him by its own rules, gliding
    /// after a short move and putting itself behind him when lost (docs/research/camera-follow.md#update). The scripts'
    /// `TeleportToFlag`, a scene's release and the hand-over use it.
    /// @orig 0x00385db0 Object_TeleportToFlag (unknown)
    void teleport(const raycast::CollisionMesh* mesh, const PlayerStart& start);
    /// Moves the human to `start` as `Teleport` moves a human: the placement alone (Human::place() with `mesh` as the
    /// ground, null for none), so his move goes on (docs/research/teleports.md#motion-reset); the camera is left alone,
    /// as by teleport(). The brain's part of the placement is the caller's (ai::Brain::placed()).
    /// @orig 0x00385bb8 Object_Teleport (unknown)
    void place(const raycast::CollisionMesh* mesh, const PlayerStart& start);
    /// The human settled as after a walk (Human::settle()), then teleport() and resetCamera(): the debug menus'
    /// teleport and `--start`, which stand for the walk there.
    /// @coney-only a test aid's walk stand-in; the original has none
    void standAt(const raycast::CollisionMesh* mesh, const PlayerStart& start);
    /// Places the camera behind the human again as `CameraReset` does (camera::FollowCamera::reset()), keeping what the
    /// scripts set on it, with nothing to blend from: the debug menus' camera reset.
    /// @coney-only the debug menus' reset; the scripts' CameraReset goes through camera::Cameras::reset()
    void resetCamera();
    /// Places the camera `distance` metres from the human's look-at point with its view facing `viewHeading` (radians),
    /// with nothing to blend from (camera::FollowCamera::place()): a trace's `--start`.
    void placeCamera(float distance, float viewHeading);
    /// The enemy query the camera's sprint zoom asks the player's brain (`0x0021d408`): the distance to his nearest
    /// enemy, or none when he has none. Coney has no brains yet, so whatever owns the enemies sets it; none until then.
    void setNearestEnemy(std::optional<float> distance) { m_nearestEnemy = distance; }
    /// Takes the pad away from the human or gives it back: while it is away update() leaves the stick centred and no
    /// command in the record, so only the brain moves him (a player's brain set dead,
    /// docs/research/ai-scripting.md#scripted).
    void setPadControlled(bool padControlled);
    /// Whether the pad drives the human (true until setPadControlled(false)).
    [[nodiscard]] bool padControlled() const { return m_padControlled; }
    /// Switches the debug noclip on or off (docs/guides/debug-menu.md#noclip; Coney's own, no original counterpart).
    /// While it is on, update() flies the driven human by the pad (noclipFlight(), Human::setFlight()) with the stick
    /// turned by the camera as for a walk, through walls and floors with no gravity, and no button acts in the game;
    /// the right stick still turns the camera. Off, he drops from where he is with the normal physics.
    void setNoclip(bool on);
    /// Whether the noclip is on.
    [[nodiscard]] bool noclip() const { return m_noclip; }
    /// Whether the camera frames his fight after the last update (`Camera_IsCombatFraming`, `0x00233c50`): the pad
    /// holds L1 at his fight target and he is not in a grab (docs/research/sound-events.md#players).
    [[nodiscard]] bool combatFraming() const { return m_combatFraming; }
    /// Hands the player's follow camera to `cameras` (which must outlive the player, or be detached with nullptr):
    /// from then on update() steps the cameras rather than the follow camera alone, the stick is turned by the current
    /// camera's view, the snapshots show it, and the player's slow-motion events reach it; the characters' step asks it
    /// whether a player's camera sees a down human.
    /// @coney-only wiring of the cameras' manager to the player's follow camera and his characters' step
    void setCameras(camera::Cameras* cameras);
    /// The follow camera's look direction when it is the camera shown (its own when no cameras were given); nothing
    /// under any other camera. A throw's aim takes its heading from it on the first frame
    /// (docs/research/objects.md#throws).
    [[nodiscard]] std::optional<anim::Vec3> followForward() const;

    /// `HuSwitchPlayer`'s hand-over: the pad drives `human` (in the step; it must outlive its use, or be handed back)
    /// from now on, as player 1, and the follow camera follows it; the human driven before keeps only its brain's
    /// commands. The player's own human (body()) stays in the step and is still drawn from the snapshots.
    /// Research: docs/research/rumble.md#switch-player
    void drive(Human& human);
    /// The human the pad drives: body() until drive() hands it on.
    [[nodiscard]] const Human& human() const { return *m_driven; }
    [[nodiscard]] Human& human() { return *m_driven; }
    /// The human the player was made with, which the snapshots show whoever the pad drives.
    [[nodiscard]] const Human& body() const { return m_human; }
    [[nodiscard]] Human& body() { return m_human; }
    /// The characters' step the player's human is slot 0 of; other humans (and the brains' hook) join it here.
    [[nodiscard]] Humans& humans() { return m_humans; }
    /// The last update's command.
    [[nodiscard]] combat::CommandId command() const { return m_matcher.command(); }
    [[nodiscard]] const camera::FollowCamera& camera() const { return m_camera; }
    [[nodiscard]] camera::FollowCamera& camera() { return m_camera; }
    /// His cameras as the pads update reads them to turn his stick (Pads::turnSticks()): the follow camera and the
    /// manager it belongs to.
    [[nodiscard]] camera::PlayerStickCameras stickCameras() { return camera::PlayerStickCameras(m_camera, m_cameras); }
    /// Where a human that fell out of the world is put back: the start it was made at.
    [[nodiscard]] const PlayerStart& start() const { return m_start; }
    /// Makes `start` where a fall out of the world puts the human back: a level script making player 1 again.
    void setStart(const PlayerStart& start) { m_start = start; }
    /// How often the human has been put back at the start.
    [[nodiscard]] std::uint32_t respawns() const { return m_respawns; }
    /// The state after the last update and the one before it (the same until the first update).
    [[nodiscard]] const PlayerSnapshot& current() const { return m_current; }
    [[nodiscard]] const PlayerSnapshot& previous() const { return m_previous; }

  private:
    // The snapshot of the state now.
    [[nodiscard]] PlayerSnapshot capture() const;

    PlayerStart m_start;
    combat::CommandTables m_tables = combat::CommandTables::street();
    combat::CommandMatcher m_matcher;
    Human m_human;
    Humans m_humans;            // holds m_human, which is why the player is neither copied nor moved
    Human* m_driven = &m_human; // the human the pad drives (drive())
    camera::FollowCamera m_camera;
    camera::Cameras* m_cameras = nullptr; // the manager the follow camera belongs to; null steps it alone
    std::uint32_t m_respawns = 0;
    bool m_padControlled = true;
    bool m_noclip = false;               // noclip()
    bool m_combatFraming = false;        // combatFraming()
    std::optional<float> m_nearestEnemy; // the distance to the nearest enemy, none with no enemies
    PlayerSnapshot m_previous;
    PlayerSnapshot m_current;
};

} // namespace coney::human
