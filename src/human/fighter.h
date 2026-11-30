// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "animation/anim_math.h"
#include "characters/anim_set.h"
#include "combat/anim_ranges.h"
#include "combat/being_hit.h"
#include "combat/commands.h"
#include "combat/grabbed.h"
#include "combat/meters.h"
#include "combat/player_combat.h"
#include "combat/power_class.h"
#include "combat/rage_awards.h"
#include "human/combatant.h"
#include "human/holdable.h"
#include "human/human_animator.h"
#include "human/human_flags.h"
#include "human/human_sounds.h"
#include "human/locomotion.h"
#include "human/turn_and_slide.h"
#include "human/victim.h"

// The player's combat inside the human: combat::PlayerCombat decides each update from the command, the stick, the gait
// and the targets around; the fighter plays what it decided through the human's animator (the attacks, their chains,
// the block, the grab, the tackle, the throws, the mugging), lands the hits on the targets with the victim's clips,
// keeps the target it is locked onto, and tells the human when combat, not the stick, moves the body. It is also the
// player's victim side: the hits, warnings and grabs another human aims at it.
// The work is split by subject: fighter.cpp (the update, the attacks and the targets), fighter_grab.cpp (posing and
// playing a grab the player holds) and fighter_victim.cpp (the player hit, warned and grabbed).
// Research: docs/research/combat/index.md, docs/research/combat-grabs.md#grab-posing (the pair's placement:
// human/pair_placement.h)

namespace coney::raycast {
class CollisionMesh;
} // namespace coney::raycast

namespace coney::human {

/// How a grab's two bodies are held together (docs/research/combat-grabs.md#grab-posing).
enum class PairStage : std::uint8_t {
    None,     ///< No grab, or a tackle's intro.
    Intro,    ///< The grab's intro (71) plays; the victim waits.
    Moving,   ///< Paired clips that carry both bodies play (the connecting 72 / 73 or 74 / 75, a spin 78 / 79 or
              ///< 80 / 81): each body is moved by its own root motion until the snap at their end.
    Attached, ///< The victim stands at its stored offset in the grabber's frame, placed every update.
};

/// The part a human plays in a tandem (docs/research/combat-moves.md#tandem).
enum class TandemRole : std::uint8_t {
    None,     ///< In no tandem.
    Attacker, ///< Strikes the victim from his front (the set's ids + 2 and + 5).
    Grabber,  ///< Holds the victim from his rear (+ 0 and + 3), then lets go into the fight stance.
    Victim,   ///< Held and struck (+ 1 and + 4), then on the ground.
};

/// A strike reaches a target within the attack's far range (combat::AnimRangeList::farRange()), or this far when the
/// list has none (**Coney's choice**), and in front of the attacker (within 90° of its facing).
inline constexpr float kDefaultStrikeReach = 2.0F;
/// The target search (`Player_PickTarget`): humans within the range × 1.1 and this many degrees of the stick's heading
/// (or the facing with the stick at rest); with no current target, within the range × 0.9 at any angle; then within
/// the range × 0.7 at any angle (docs/research/combat-targets.md#targeting).
inline constexpr float kPickConeDegrees = 54.0F;
inline constexpr float kPickConeScale = 1.1F;
inline constexpr float kPickAnyScale = 0.9F;
inline constexpr float kPickWideScale = 0.7F;
/// The player's fight stance each update (`Player_UpdateSprint` `0x0027ce90`,
/// docs/research/combat-targets.md#fight-stance) runs only while the record's `+0x08` holds none of these bits (the
/// dispatcher's busy gate, `0x0027c120`).
inline constexpr std::uint32_t kStanceGate = 0x5c7fee0;
/// A target farther than this many metres loses L1's lock bit (`0x8`; 169 squared).
inline constexpr float kL1ForgetDistance = 13.0F;
/// Letting go of L1 opens a window of this many ms (record `+0xf4`, `Player_OnL1Released` `0x00227b98`) in which the
/// stance keeps its target.
inline constexpr std::uint64_t kL1ReleaseWindowMs = 264;
/// The `+0x08` bits under which the stance may still take a target (`0x320100`): any other held bit refuses it.
inline constexpr std::uint32_t kStanceTakeAllowed = 0x320100;
/// A target whose record `+0x08` holds this bit (a dive or a paired move under way) is kept by the stance even when it
/// is out (`Player_UpdateSprint` `0x0027ce90`).
inline constexpr std::uint32_t kStanceKeepHeld = 0x400000;
/// The stance's enemy search refuses a human whose record `+0x08` holds this bit (`TargetFilter_StanceEnemy`
/// `0x002791b0`, `Human_HasHeld40`).
inline constexpr std::uint32_t kStanceRefuseHeld = 0x40;
/// The `+0x08` bit under which L1 held does nothing (`Player_OnL1Held` `0x0027dc00`).
inline constexpr std::uint32_t kL1HeldRefused = 0x2000000;
/// The stick length above which its heading leads the search.
inline constexpr float kPickStick = 0.01F;
/// Targets more than this far above or below are skipped.
inline constexpr float kPickHeight = 2.0F;
/// The object search's second, wider pass: objects within this many degrees of the heading (`0x0051096c` set to
/// 2.356 rad).
inline constexpr float kObjectWideConeDegrees = 135.0F;
/// That wider pass searches the world objects within the range × this (`Player_PickTarget`).
inline constexpr float kPickObjectWideScale = 0.8F;
/// The armed special's throw of a melee weapon (docs/research/combat-throws.md#armed-special): the target search skips
/// what lies nearer than this (record `+0xd8`), the counter search looks this far, and a target this near refuses the
/// throw (metres).
inline constexpr float kThrowNearest = 2.0F;
/// The throw's target search (`Player_PickThrowTarget`) reaches this far (metres) ...
inline constexpr float kThrowRange = 20.0F;
/// ... first within this many degrees of the aim and kPickHeight in height (`0x0051096c` set to 0.471 rad) ...
inline constexpr float kThrowConeDegrees = 27.0F;
/// ... then within the range × this, kPickConeDegrees and this height (metres, `0x00510970` set to 6) ...
inline constexpr float kThrowWideScale = 0.75F;
inline constexpr float kThrowWideHeight = 6.0F;
/// ... and, for a pick that may take objects, the world objects within the range × kThrowWideScale and this many
/// degrees (0.314 rad).
inline constexpr float kThrowObjectConeDegrees = 18.0F;
/// A standing throw of a melee weapon (491, 502) blends in over this long (seconds, `Human_StartMeleeThrow`).
inline constexpr float kMeleeThrowFade = 0.2F;
/// The strong grapple's search range without an Anim Range List (Rembrandt's, **Coney's choice**).
inline constexpr float kStrongGrappleFallbackRange = 3.0F;
/// Beyond the attack's far range the attacker only turns, onto the target led by his velocity; a lead faster than
/// this (m/s) is cut to it (`Attack_TurnToTarget` `0x00276008`, docs/research/combat-targets.md#attack-steer).
inline constexpr float kTurnLeadMaxSpeed = 8.0F;
/// The player's health (Rembrandt's 900 at runtime, record `+0x146`).
inline constexpr int kPlayerHealth = 900;
/// A held human frees itself after this many of its own updates without its grabber keeping the hold
/// (Fighter::keepHold()). **Coney's choice**: the humans act in an order that alternates each step, so a live grabber
/// keeps the hold at most 2 of the victim's updates apart; 3 means it has stopped.
inline constexpr int kHoldLostUpdates = 3;

/// Which of the world's lists an object target is in: the searches go through each list with its own filter
/// (docs/research/combat-targets.md#targets).
enum class ObjectKind : std::uint8_t {
    Glass,       ///< A glass pane (world `+0x84c`), through `Target_GlassFilter`.
    WorldObject, ///< A world object (world `+0x840`), through `Target_ObjectFilter`.
    Car,         ///< A car (world `+0x844`) the car pass took (world_objects::carTargetable()).
};

/// An object an attack may strike: a glass pane, a world object or a car, its handle and the point an attack aims at.
struct ObjectTarget {
    double handle = 0;
    anim::Vec3 point{}; ///< The pane's centre, the object's position, the car's aim point.
    ObjectKind kind = ObjectKind::Glass;
    std::uint32_t bodyFlags = 0; ///< A world object's body flags (world_objects::bodyFlagsOf()).
    bool hasBody = true;         ///< The object query (vtable `+0xf4`) holds: a pane or object not yet broken.
};

/// What a target search found: a human, or one of FighterInput::objects (the original's target is one object, and
/// `Human_GetTarget` of an object is null). Both null for nothing.
struct TargetPick {
    Combatant* human = nullptr;
    const ObjectTarget* object = nullptr;
};

/// Whether the target searches take world object `object` for a searcher at `from` aiming along `along` (radians)
/// within `cone` degrees: a world object with a body, within the cone and 2 m in height, whose body makes it a strike
/// target (docs/research/combat-targets.md#targets).
/// @orig 0x0027a120 Target_ObjectFilter (unknown)
[[nodiscard]] bool objectTargetable(const ObjectTarget& object, anim::Vec3 from, float along, float cone);
/// Whether the target searches take glass pane `pane` for a searcher at `from` aiming along `along` within `cone`
/// degrees: a pane with a body, within the cone and 2 m in height (docs/research/combat-targets.md#targets).
/// @orig 0x0027a070 Target_GlassFilter (unknown)
[[nodiscard]] bool glassTargetable(const ObjectTarget& pane, anim::Vec3 from, float along, float cone);

/// Where a fighter's searches find the humans it may fight, asked for on demand: the targets within a radius, whether
/// one is still a target, whether the fight stance refuses one. The original's searches ask the same of its 60 human
/// slots (`Humans_FindInRange` `0x00227598`: the slots in order, the distance first, then the search's filter); a
/// source stands for that walk, so no list of every opposed human is built for every human every step (issue 1550).
/// Its members are those FighterInput::targets would hold, in the same order (the passive targets first, then the
/// humans in slot order), so every nearest-wins tie falls the same way.
/// @coney-only Coney's per-slot target query, the dispatcher's input (human::Humans gives it)
class TargetSource {
  public:
    TargetSource() = default;
    TargetSource(const TargetSource&) = default;
    TargetSource& operator=(const TargetSource&) = default;
    TargetSource(TargetSource&&) = default;
    TargetSource& operator=(TargetSource&&) = default;
    virtual ~TargetSource() = default;
    /// Every target within `radius` of `from` across the ground, and perhaps some beyond it, in the targets' order. The
    /// span is good until the next call.
    [[nodiscard]] virtual std::span<Combatant* const> within(const anim::Vec3& from, float radius) const = 0;
    /// Whether `target` is among the targets (compared as a pointer, never read: it may be gone).
    [[nodiscard]] virtual bool listed(const Combatant* target) const = 0;
    /// Whether the fight stance never takes `target` (FighterInput::calm's members: no threat, or a pad player).
    [[nodiscard]] virtual bool calm(const Combatant* target) const = 0;
};

/// What the fighter is given each update.
struct FighterInput {
    combat::CommandId command = combat::command::kNone; ///< From the command matcher.
    std::uint16_t buttons = 0;                          ///< The held buttons.
    combat::Stick stick{};                              ///< The camera-turned stick in the facing frame.
    combat::Stick padStick{};                           ///< The stick as the pad reads it (the minigames').
    Gait gait = Gait::Standing;
    anim::Vec3 position;                   ///< The player's feet.
    float heading = 0.0F;                  ///< The player's heading, radians.
    std::uint64_t nowMs = 0;               ///< Game time, whole milliseconds.
    std::span<Combatant* const> targets{}; ///< The humans that can be fought.
    std::span<Combatant* const> calm{};    ///< Of `targets`, those the fight stance never takes (no threat, a player).
    /// Where the searches find the targets in place of `targets` and `calm`, when set (human::Humans gives one).
    const TargetSource* source = nullptr;
    float stepSeconds = kStepSeconds;        ///< The characters' step: 1/30 s, less in slow motion.
    std::span<const ObjectTarget> objects{}; ///< The breakable objects square may strike.
    bool strikeShapes = false; ///< The human has strike shapes: its free attacks strike through them (strikeContact()).
    const raycast::CollisionMesh* mesh = nullptr; ///< The level's collision, for the wall throw's ray (none: no wall).
    bool sprinting = false;    ///< L2 held with stamina left: the sprint state (`0x1000000`), which drops the target.
    bool padControlled = true; ///< The per-player record's `+0x1b` (HumanRecord::padDriven).
    bool throwAiming = false;  ///< In a throw aim (`Human_MoveThrowAim` drives it), where L1 held does nothing.
    bool cuffed = false;       ///< Arrested (state `0x20000`): the death chain's cuffed clips.
    bool wounded = false;      ///< Wounded (state `0x10000`): the death chain's wounded clip.
    bool knockedOut = false;   ///< Knocked out by a script (state `0x40000`).
    /// The human this fighter is, as another's grab or mount holds it: a mount's reversal hands the mounter over to
    /// the human that reversed it (Holdable::takeReversedMount()). Null when none (then nothing can reverse it).
    Holdable* self = nullptr;
};

/// The targets a search within `radius` of the fighter reads: the source's when the input has one, else the list.
/// Every search asks for at least its own reach across the ground, so the source leaves out only what the search would.
/// @coney-only Coney's per-slot target query, the dispatcher's input
[[nodiscard]] inline std::span<Combatant* const> targetsWithin(const FighterInput& input, float radius) {
    return input.source != nullptr ? input.source->within(input.position, radius) : input.targets;
}
/// Whether `target` is among the input's targets.
/// @coney-only Coney's per-slot target query, the dispatcher's input
[[nodiscard]] inline bool targetListed(const FighterInput& input, const Combatant* target) {
    if (input.source != nullptr) {
        return input.source->listed(target);
    }
    return std::ranges::find(input.targets, target) != input.targets.end();
}
/// Whether `target` is among the input's calm targets, those the fight stance never takes.
/// @coney-only Coney's per-slot target query, the dispatcher's input
[[nodiscard]] inline bool targetCalm(const FighterInput& input, const Combatant* target) {
    if (input.source != nullptr) {
        return input.source->calm(target);
    }
    return std::ranges::find(input.calm, target) != input.calm.end();
}

/// The camera shake a reaction asks for (docs/research/camera/index.md#shake): on the attacker's camera when a player
/// hit, and from level 2 on the victim's when it is a player.
struct ReactionShake {
    int level = 0;                 ///< The hit code's strength bits, 0-3 (0 stops a shake).
    bool attackerIsPlayer = false; ///< A player's hit.
};

/// The character class category (`+0x11b`) of the bosses and big fighters (`Human_IsClass13`, `0x00223e20`).
inline constexpr int kBossCategory = 13;

/// What kind of fighter a human is: the rules that differ between a player and a human no player controls.
struct FighterProfile {
    /// A player (human `+0x1b0` not -1): its hits ignore the victim's hit armour; as a victim it has the human flags
    /// `0x400` (combo hits keep their strength) and `0x20000000000` (the health floor), and its own hit armour while it
    /// winds up. **Coney choice**: a human no player controls has none of those flags (its flags are not researched).
    bool player = true;
    /// Its power class (the player's, class 64, unless given).
    combat::PowerClass powerClass = combat::kPlayerPowerClass;
    /// Its health's maximum (record `+0x146`).
    int health = 0;
    /// Its class's `+0x11b` is kBossCategory (the bosses and big fighters): its punches sound as `BOSS_FIST` and a hit
    /// on it as on the head (docs/research/sound-events.md#strike-human).
    bool bossClass = false;
    /// Its Warrior class's rage (a player's, `CfgWarriorClass`); class 6's by default. Only a player gains rage.
    combat::RageClass rage = combat::kPlayerRageClass;
};

/// A grab another human has caught the player in, at the end of its intro (docs/research/combat-grabs.md#grabbed).
struct GrabCatch {
    const characters::AnimSet* grabberAnims = nullptr; ///< The grabber's set: the player plays its reaction clips.
    bool fromRear = false;                             ///< The grabber holds the player from behind.
    combat::GrabberState grabber;                      ///< The grabber's numbers now.
};

/// The player's combat, played through its animator.
// The fields stay grouped by the mechanic they serve (grab, hold, hits, reactions) rather than by size: there is one
// Fighter per human, so the few dozen padding bytes cost nothing worth the lost readability.
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
class Fighter {
  public:
    /// A fighter whose damage comes from `ranges` (may be null: no damage), coin flips seeded with `seed`, of `profile`
    /// (the player's power class and kPlayerHealth by default; a profile's health of 0 takes kPlayerHealth): its power
    /// meter is its power class's (`+0x28`, `+0x2a`) and its rage meter its profile's rage
    /// (docs/research/characters-classes.md#stats).
    explicit Fighter(const combat::AnimRangeList* ranges, std::uint32_t seed = 1, const FighterProfile& profile = {});

    /// One update: the hits, warnings and grab taken since the last update (the victim's side), the timers of a
    /// reaction, then a grab's alignment turns and its pair's moments (the connect, the snap at a clip's end), then
    /// combat decides, the fighter plays the clips, turns `heading` to a target it attacks, grabs or tackles, lands the
    /// hits, keeps or drops its target, and puts an attached victim at its offset.
    /// @coney-only Coney's per-human combat update, which runs the original's pieces (each tagged) in their order
    void update(const FighterInput& input, HumanAnimator& animator, float& heading);

    /// What the run log calls this fighter (`human 12 warr_cl`), set by whoever names the human (the AI's brains);
    /// `player` or `human` until then (docs/guides/run-log.md).
    /// @coney-only a name for Coney's run log (docs/guides/run-log.md)
    void setLogName(std::string name) { m_logName = std::move(name); }
    [[nodiscard]] const std::string& logName() const;

    /// Whether combat's states move the body this update rather than the stick: blocking, holding someone or held,
    /// mugging, a theft, or reacting to a hit (stunned, down, getting up). These stand for the state word's part of
    /// the original's busy test (`0x00223cb0`); a move's clip holds the stick through the record's `+0x08` and the
    /// locomotion gate (human/locomotion_gate.h). The states are a stand-in for those bits.
    /// @orig 0x00223cb0 Human_IsBusy (unknown)
    [[nodiscard]] bool holdsMovement(const HumanAnimator& animator) const;
    /// Whether the block is up (combat::PlayerCombat::blocking()).
    [[nodiscard]] bool blocking() const { return m_combat.blocking(); }
    /// The combat dispatcher's state: its mode, meters and chain.
    [[nodiscard]] const combat::PlayerCombat& combat() const { return m_combat; }
    /// The combat dispatcher's state, to change (the meters, a script's mode).
    [[nodiscard]] combat::PlayerCombat& combat() { return m_combat; }
    /// The output of the last update.
    [[nodiscard]] const combat::CombatOutput& last() const { return m_last; }
    /// The victim held in a grab, a tackle or a mugging; null when none.
    [[nodiscard]] const Holdable* held() const { return m_held; }
    [[nodiscard]] Holdable* held() { return m_held; }
    /// The hold is from the victim's rear (a grab from behind, after a spin or in the mugging).
    [[nodiscard]] bool fromRear() const { return m_rear; }
    /// How the grab's two bodies are held together now.
    [[nodiscard]] PairStage pairStage() const { return m_pair; }
    /// The velocity (m/s, horizontal) a grab's alignment slides the body at this update, counting the slide down; zero
    /// when none. The human calls it once per update while combat holds the movement.
    /// @coney-only the alignment's slide handed to Coney's locomotion
    [[nodiscard]] anim::Vec3 takeSlide();
    /// One state update's step of `dt` of an attack's steer onto its target (TurnAndSlide::step()): the turn to add to
    /// the heading and the slide's velocity, on top of the clip's root motion. The human calls it once per update.
    [[nodiscard]] TurnAndSlideStep takeSteer(float dt) { return m_steer.step(dt); }
    /// The attack's steer still under way.
    [[nodiscard]] const TurnAndSlide& steering() const { return m_steer; }
    /// The revive's led steer (`Revive_Start` calls `Attack_SteerLed` for clip 351,
    /// docs/research/combat-reactions.md#revive): from `position` and `heading`, a turn to the line to `downed`'s head
    /// (less 351's direction) and a slide to the point 351's reach (the Anim Range List's `+0x04`) short of it, both
    /// over 351's time to its first event + 0.1 s. Without a reach for 351 he only turns.
    /// @orig 0x00275678 Attack_SteerLed (unknown)
    void steerRevive(const Combatant& downed, anim::Vec3 position, float heading, const HumanAnimator& animator);
    /// The uncuff's steer (`Uncuff_Start` calls `Attack_SteerToTarget` for clip 325 with 0.1 s,
    /// docs/research/crimes.md#uncuff-pose): from `position` and `heading`, the attacks' plain steer onto `cuffed`
    /// (steerOnto() without the lead): turned so that he lies along 325's direction and slid to 325's reach from him
    /// (longer for a big human, else shorter from behind him), both over the smaller of 0.1 s and 325's time to its
    /// first event + 0.1 s. 325's own root turn then brings the freer round to face him.
    /// @orig 0x002761c8 Attack_SteerToTarget (unknown)
    void steerUncuff(const Combatant& cuffed, anim::Vec3 position, float heading, const HumanAnimator& animator);
    /// Drops what is left of the steer's turn and slide (`Human_ClearTurn`, which `Attack_SteerToTarget` calls on its
    /// target before steering the attacker).
    /// @orig 0x0023cf70 Human_ClearTurn (unknown)
    void clearSteer() { m_steer.clear(); }

    /// This human, thrown, is carried round its thrower: from `position` and `heading` it turns to `targetHeading` and
    /// slides to `goal`, each at a constant rate over `seconds` (TurnAndSlide), on top of its clip's root motion, as
    /// the steer of an attack does (Holdable::carryOver(), docs/research/combat-throws.md#throw-direction).
    void carryOver(anim::Vec3 position, float heading, anim::Vec3 goal, float targetHeading, float seconds);
    /// The target human the search would pick for an attack of `range` metres with `current` as the current human
    /// target (null for none): pickTargetOrObject() seen as a human, so null when a car, a world object or a pane wins
    /// (`Human_GetTarget` of an object is null).
    /// @orig 0x0027a6c0 Player_PickTarget (unknown)
    [[nodiscard]] static Combatant* pickTarget(const FighterInput& input, float range,
                                               const Combatant* current = nullptr);
    /// `Player_PickTarget` in full, the first pass that finds anything ending it: `currentObject`, an object target,
    /// kept while objectTargetable() takes it (135°); the enemies within range × 1.1 and 54° of the aim; a car;
    /// the world objects within range and 54° (objectTargetable()); the panes within range and 54°
    /// (glassTargetable()); with no current human target, the enemies within range × 0.9 at any angle; then the world
    /// objects within range × 0.8 and 135°, and the humans within range × 0.7 at any angle, a downed one too. The
    /// nearest of that pass wins; with none, the current target (`current`, else `currentObject`) when it is no car,
    /// has a body and is within range (docs/research/combat-targets.md#targets).
    /// @orig 0x0027a6c0 Player_PickTarget (unknown)
    [[nodiscard]] static TargetPick pickTargetOrObject(const FighterInput& input, float range,
                                                       const Combatant* current = nullptr,
                                                       const ObjectTarget* currentObject = nullptr);
    /// `Player_FindAttackTarget`'s passes at the far range `far` along the aim `along` (radians): the enemies within
    /// 54°, the world objects, the panes, then with no current human target the enemies at any angle and the humans at
    /// any angle, a downed one too. The nearest of the first pass that finds any; with none, the current human target
    /// as it is, else `currentObject` when it is no car and has a body (docs/research/combat-targets.md#targeting).
    /// @orig 0x0027a4b0 Player_FindAttackTarget (unknown)
    [[nodiscard]] static TargetPick attackSearch(const FighterInput& input, float far, float along,
                                                 const Combatant* current, const ObjectTarget* currentObject = nullptr);
    /// `Attack_FindNearestInReach`'s passes between `nearest` and `far` metres within 54° of the stick's heading (the
    /// facing at rest): the standing enemies, then the world objects, then the panes; the nearest of the first pass
    /// that finds any (docs/research/combat/index.md#charge-aim).
    /// @orig 0x0027b058 Attack_FindNearestInReach (unknown)
    [[nodiscard]] static TargetPick reachSearch(const FighterInput& input, float nearest, float far);
    /// `Player_PickThrowTarget`: a throw's target beyond `nearest` metres (kThrowNearest), aimed along the stick's
    /// heading (the facing at rest). The standing enemies within `range` inside kThrowConeDegrees and kPickHeight, then
    /// within `range` × kThrowWideScale inside kPickConeDegrees and kThrowWideHeight; unless `humansOnly`, then the
    /// world objects within `range` × kThrowWideScale inside kThrowObjectConeDegrees and the panes there inside
    /// kPickConeDegrees (kThrowConeDegrees on the move: a jog, or a run or sprint with `heldFlags` 0). The nearest of
    /// the first pass that finds any; with none, `current` (else `currentObject` unless `humansOnly`) kept at any
    /// distance (docs/research/combat-throws.md#armed-special). **Coney stand-ins**: the distances are across the
    /// ground (#1396), and the world objects pass objectTargetable() in place of `TargetFilter_ThrowObject`
    /// (`0x0027a1e8`, not traced).
    /// @orig 0x0027ad80 Player_PickThrowTarget (unknown)
    [[nodiscard]] static TargetPick pickThrowTarget(const FighterInput& input, float nearest, float range,
                                                    bool humansOnly, std::uint32_t heldFlags, const Combatant* current,
                                                    const ObjectTarget* currentObject = nullptr);
    // Circle + cross's search (combat::nearestInCone() along the stick, combat::strongGrappleRange()): makes the human
    // found the target and returns it when it may be grabbed, else null.
    // @orig 0x00263c90 Player_SpecialAttack (unknown)
    Holdable* strongGrappleTarget(const FighterInput& input);
    // What the chain's next step reads of the targets (docs/research/combat-moves.md#input): whether the current target
    // is low, and for the snap this update's press or the buffer holds, the snap's search along that snap's side.
    // @orig 0x00280708 Player_UpdateChain (unknown)
    [[nodiscard]] combat::ChainTargets chainTargets(const FighterInput& input);
    /// The snap's target: the nearest human within combat::kSnapSearchRange, combat::kSnapSearchCone of the stick's
    /// direction and combat::kSnapSearchHeight, standing, with health left and targetable (null for none).
    /// The friendly and gang tests (`Human_IsFriendly` `0x00222a90`) are the targets list's: it holds only opposed
    /// humans.
    /// The original's search is `0x0027aa38(h, 0x80)` (docs/research/combat/index.md#attacks).
    /// @orig 0x0027aa38 Player_FindSnapTarget (unknown)
    [[nodiscard]] static Combatant* snapTarget(const FighterInput& input);
    /// The same search along heading `along` (radians). **Coney stand-in**: TargetFilter_Enemy's tests of the states
    /// `0xe0000` and `0x1c00000000` and the held flags `0x40` and `0x402000` are not built.
    /// @orig 0x0027aa38 Player_FindSnapTarget (unknown)
    [[nodiscard]] static Combatant* snapTarget(const FighterInput& input, float along);
    /// Hits that reached a target, and the damage they did.
    [[nodiscard]] int hitsLanded() const { return m_hitsLanded; }
    /// The damage the hits that reached a target did, summed.
    [[nodiscard]] int damageDealt() const { return m_damageDealt; }
    /// The anim ids of the hits this player's human struck a victim with in its last update (landed or met by a
    /// block alike), oldest first: what the combat tutorial's callback hears
    /// (docs/research/hud-messages.md#tutorial-callback). An AI's hits are not kept.
    [[nodiscard]] const std::vector<int>& strikes() const { return m_strikes; }
    /// Whether `animId` is the free attack playing that strikes through the human's strike shapes: started out of a
    /// hold by a human with shapes (FighterInput::strikeShapes) from a clip that switches one on. Such an attack hits a
    /// body with shapes only where one of its shapes touches the body's spine or head (Human::testStrikes()), so its
    /// hit has no fixed update and can miss; a target without shapes takes it at its hit update
    /// (docs/research/combat-moves.md#timing). So does a thrown victim's flight and the extreme reaction it knocks a
    /// bystander into (clips::carriesStrike(), docs/research/combat-throws.md#throws).
    /// @coney-only Coney's flag for the attacks whose hit waits on the strike test
    [[nodiscard]] bool strikesWithShapes(int animId) const;
    /// The human this one threw last (its throw clip's victim), which that victim's flight does not strike.
    /// **Coney's choice**: what keeps the thrower out of the original's strike test is not traced.
    [[nodiscard]] const Holdable* lastThrown() const { return m_lastThrown; }
    /// A strike shape of this human's attack `animId` met `victim` in the strike test (Human::testStrikes(),
    /// human/strike_shapes.h): the hit lands as a free hit does, with the clip's Anim Range List damage, from
    /// `position` at game time `nowMs`, earning its rage; strikes() reports it after the update's actions. `animator`
    /// is the attacker's, for the hit's sound. A stand-in: objects take hits on the object attack's path instead.
    /// @orig 0x0021b290 Strike_Contact (unknown)
    void strikeContact(Combatant& victim, int animId, anim::Vec3 position, std::uint64_t nowMs,
                       const HumanAnimator& animator);
    /// The object an object attack's hit struck this update (its handle); nothing otherwise.
    [[nodiscard]] std::optional<double> objectHit() const { return m_objectHit; }
    /// Starts the stereo theft (mode 3) at game time `nowMs`, a stage `stageTurns` turns of the stick: 683
    /// `STEREO_STEAL_INTRO`, then the loop 684 while the game runs (docs/research/combat-targets.md#stereo-theft).
    /// @orig 0x0022dd98 StereoTheft_Start (unknown)
    void startStereoTheft(HumanAnimator& animator, std::uint64_t nowMs, float stageTurns);
    /// The held object's anim set from now on (0 for none), which square and cross branch on (combat::armedAttack()).
    void setAnimSet(int set) { m_animSet = set; }
    /// The held object's anim set (0 for none).
    [[nodiscard]] int animSet() const { return m_animSet; }
    /// Whether a world object is in the hand from now on, whatever its anim set (combat::CombatInput::holdingObject).
    void setHoldingObject(bool holding) { m_holdingObject = holding; }
    /// Whether the human has spray paint left from now on (combat::CombatInput::hasSprayPaint).
    void setSprayPaint(bool has) { m_hasSprayPaint = has; }
    /// How many sprays (circle + triangle, 664) started since the last call: for each, whoever keeps the hand and the
    /// inventory drops what is held and takes one spray paint (`Human_DropHeld`, `Human_AddSprayPaint(h, -1)`).
    [[nodiscard]] int takeSprays() { return std::exchange(m_sprays, 0); }

    /// The target kept (human `+0xc8`); null when none.
    [[nodiscard]] const Combatant* target() const { return m_target; }
    [[nodiscard]] Combatant* target() { return m_target; }
    /// The target of the lock-on movement (`Human_FightStanceMove` `0x00241b90`), null when the human moves freely. A
    /// player's lock-on movement starts only from his stance update (an enemy within 2 m, not running) or L1
    /// (`Player_LockOn` `0x00280158`), never from an attack's pick, and ends with the stance or the target; in it he
    /// walks in the combat walk (Human::combatWalk(), which faces the target within CombatTuning::stanceMid or while
    /// l1Locked()). An AI human's is its target while the lock-on settings lock (combat::lockedOn()), or the target of
    /// its fight goal's stance (setAiStance()).
    /// @coney-only Coney's query for the movement the original's record holds (`+0x1c0`)
    [[nodiscard]] const Combatant* lockTarget() const;
    /// Whether L1 locks the target (`Human_IsLocked` `0x00227c88`: state `0x8` and `0x4`), which refuses a pad player's
    /// target changes and lets the lock-on walk face a target beyond CombatTuning::stanceMid.
    [[nodiscard]] bool l1Locked() const { return m_l1Lock && m_lockOn; }
    /// Whether the human is in a fight stance (record `+0x00` `0x1` or `0x2`, `0x00228340`): a player's from his stance
    /// update, an attack's start or the block; an AI human's while it is locked onto a target (**Coney stand-in**: the
    /// goals' own `Human_EnterFightStance` is not modelled).
    /// @orig 0x00228340 Human_IsInFightStance (unknown)
    [[nodiscard]] bool inFightStance() const;
    /// The sounds its hits asked for since the last call (the hit sound of a hit it took), oldest first.
    /// @coney-only the hit sounds handed to Coney's audio
    [[nodiscard]] std::vector<HumanSound> takeSounds() { return std::exchange(m_sounds, {}); }
    /// Keeps the target from locking (`blocked`) or lets it lock again: while the human is hidden L1 picks a target
    /// but `Player_LockOn` is skipped, so it keeps its walk and never enters the fight stance by itself
    /// (docs/research/stealth.md#stealth-kill).
    void setLockBlocked(bool blocked) { m_lockBlocked = blocked; }
    /// An AI human's fight stance, as its brain's fight goal enters it (`Human_EnterFightStance` `0x0022fe80`) round
    /// `target`, or leaves it (null, `Human_LeaveFightStance` `0x0022fef0`): while it is on, lockTarget() is `target`,
    /// so the AI control walks the stance (or stands in the fight idle) out of the lock-on settings' range too
    /// (docs/research/ai-moving.md#move-melee). Never set for a player.
    /// @coney-only the goals' stance kept as the target the AI's lock-on movement walks round
    void setAiStance(const Combatant* target) { m_aiStance = target; }
    /// Whether the player entered the fight stance through an attack, a grab, a tackle, a miss or a tandem since the
    /// last call (`Player_EnterStance` `0x00280068`), which ends his hiding: the human clears it
    /// (Human::clearHiding()).
    /// @coney-only the hand-off of Player_EnterStance's unhide from the fighter to the human that owns the hiding
    [[nodiscard]] bool takeStanceEntered() { return std::exchange(m_stanceEntered, false); }
    /// Whether it fights as a player (FighterProfile::player).
    [[nodiscard]] bool player() const { return m_player; }
    /// Its class's `+0x11b` is kBossCategory (FighterProfile::bossClass).
    [[nodiscard]] bool bossClass() const { return m_bossClass; }
    /// Whether its brain is a Warrior's (brain type 3): its hits on class `0x80` are quartered (applyHit()). Its brain
    /// keeps it (ai::Brain's constructor and Brain::setType()); false by default.
    [[nodiscard]] bool warriorBrain() const { return m_warriorBrain; }
    /// Sets whether the human's brain is a Warrior's (warriorBrain()).
    void setWarriorBrain(bool warrior) { m_warriorBrain = warrior; }
    /// Whether a hit on `victim` earns rage at all: not on a man knocked out, dying or dead
    /// (Combatant::knockedOutOrDying()), nor on a class of category 13 with flag `0x10`
    /// (docs/research/combat-rage.md#hit-score-skips).
    /// @orig 0x002653d8 Stats_AttackRage (unknown)
    [[nodiscard]] static bool scoresRageOn(const Combatant& victim);

    // The human flag word (human `+0xe0`, human/human_flags.h): what the scripts switch on a human and combat reads.

    /// The flags; a player's start as flag::kPlayerFlags, any other human's as 0.
    [[nodiscard]] std::uint64_t flags() const { return m_flags; }
    /// Whether any of the bits of `bit` is set in the flags.
    [[nodiscard]] bool hasFlag(std::uint64_t bit) const { return (m_flags & bit) != 0; }
    /// Replaces the flags.
    void setFlags(std::uint64_t flags) { m_flags = flags; }
    /// Sets (`on`) or clears the bits of `bits`.
    void setFlag(std::uint64_t bits, bool on) { m_flags = on ? (m_flags | bits) : (m_flags & ~bits); }

    // What the scripts do to a fighter (docs/references/bindings/character.md).

    /// Up into its idle after a wake (the original's state `0x20000000`, its anim state chosen again): the ground, a
    /// stun and a reaction end and the idle plays.
    /// @coney-only Coney's controller choosing the anim state again for a human woken by Human::revive()
    void standUp(HumanAnimator& animator);
    /// The fight stance's state bit (`0x1`), which `Human_EnterFightStance` sets; it shows in inFightStance() for a
    /// player, an AI human's stance being its fight goal's (setAiStance()).
    void setStanceOn(bool on) { m_stanceOn = on; }
    /// The fighter's steps of the normal mode (Human::setNormalMode(), docs/research/scenes.md#join-reset): a grab it
    /// holds or is held in ends, a downed human gets up, a stun ends and a player leaves the fight stance and drops his
    /// target; with `full` also a health at or below the pending damage becomes 1 (the pending damage 0) and the human
    /// stands in its idle.
    /// @orig 0x002325e0 Human_ResetForMode (unknown)
    void setNormal(HumanAnimator& animator, bool full);
    /// `Human_Stun` for a set time: stunned until `nowMs + durationMs` in the stun's loop (356), however long the
    /// class's stun is. **Coney reading**: the loop plays at once, as after a stunning hit's reaction.
    /// @orig 0x0022f658 Human_Stun (unknown)
    void stunFor(HumanAnimator& animator, std::uint64_t nowMs, std::uint64_t durationMs);
    /// `Human_EndStun` from outside: the stun's time is over now (Victim::expireStun()). Standing, the stun ends and
    /// 357 plays on this update's step when no clip drives the human, else once that clip ends, so stunned() stays true
    /// until then; knocked down, the stun is forgotten at once. **Coney's reading**: the original clears the stun's
    /// state at once either way. `nowMs` is the caller's and no longer needed.
    /// @orig 0x0022f8d8 Human_EndStun (unknown)
    void endStun(std::uint64_t nowMs);
    /// Breaks any pair this human is in from outside, as every placement of it does (a teleport, a scene's end
    /// placement): it plays no clip and is free at once; a victim it holds is unlinked and plays its reaction (145
    /// from a front grab, 107 from the rear or a mugging, 245 then the rise 199 from the mount) and stands free; a
    /// grab holding it ends, its grabber playing its own reaction on its next update (pairBroken()). Not the grab's
    /// release: 95 / 94 never play.
    /// @orig 0x00258a88 Human_BreakPair (unknown)
    void breakPair();
    /// Whether this human is in a pair: holding, held or mounted, or held in another human's grab. A scene's start
    /// leaves such a human out (docs/research/scenes.md#humans, `0x002263d8`).
    /// @coney-only Coney's query of the pair state
    [[nodiscard]] bool inPair() const;
    /// The hold this human was in when a placement broke it (breakPair()), once: its grabber reads it on its next
    /// update to play its side's reaction; nothing otherwise.
    [[nodiscard]] std::optional<TargetState> takeBrokenHold() { return std::exchange(m_brokenFrom, std::nullopt); }
    /// Puts back a broken hold taken from the fighter this one replaces (a placement starts the fighting afresh, but
    /// the grabber must still hear of the break).
    void setBrokenHold(std::optional<TargetState> broken) { m_brokenFrom = broken; }
    /// The AI counter (command 3) this human (one no pad drives) pressed on its last update while free to counter
    /// (combat::aiCounterAllowed()), with what each counter would deal from its Anim Range List, once: the grabber or
    /// tackler whose intro is under way takes it and plays the pair (answerCounter()).
    /// Research: docs/research/ai-fights.md#block
    [[nodiscard]] std::optional<CounterPress> takeCounterPress();
    /// Whether a circle at this human mounts it where it lies (the grounded mount): `Human_CanBeGrabbed`'s test of a
    /// knocked-down human, read through Coney's clips. It lies in the grounded idle 196 (not in the knockdown's
    /// reaction or a ground hit's 195, whose held bits the original refuses), or its rise 199 is under half played; it
    /// has health left, is in no pair and has no flag `0x40`. **Coney's reading**: Coney's victim leaves the ground
    /// as 199 starts, so the rise is read by its clip rather than the down state.
    /// Research: docs/research/combat-reactions.md#ground-escape
    /// @orig 0x002256a0 Human_CanBeGrabbed (unknown)
    [[nodiscard]] bool mountableOnGround(const HumanAnimator& animator) const;
    /// The reversal of the mount this human is held down in: it is out from under `mounter` and on top of it, playing
    /// 242 then the mounting idle 210 (seated onto `mounter` there, seatMount()), while `mounter` plays 243 from this
    /// human's set and then the mounted idle 207. **Coney stand-in**: the original unlinks the pair for the reversal's
    /// clips and links it the other way at 242's end (`Mount_OnReversalEnd` 0x00272310, which also gets off at once
    /// from a new victim with flag `0x20000`); Coney links it at once, and the auto-escape flag is not read there.
    /// Research: docs/research/combat-reactions.md#ground-escape
    /// @orig 0x002723e8 Mount_StartReversal (unknown)
    void reverseMount(Holdable& mounter, HumanAnimator& animator);
    /// The grabbing player's movement: with the hold standing still (no move playing) and the stick beyond
    /// CombatTuning::grabTurnStick, turns `heading` towards the stick's heading `stickHeading` + 180° (the grabber's
    /// back to the stick) by combat::grabTurnStep() and returns the pair's backward walk (m/s, world axes); zero
    /// otherwise.
    /// @orig 0x00245310 Human_MoveGrabbing (unknown)
    [[nodiscard]] anim::Vec3 moveGrab(float stickHeading, float stickMagnitude, const HumanAnimator& animator,
                                      float& heading);

    // The victim side: the entry points an attacking human and the tests use.

    /// A hit on the player, applied at its next update (the update keeps its largest).
    void takeHit(const IncomingHit& hit) { m_victim.hit(hit); }
    /// An attacker's clip warns the player of its hit, acted on at its next update: a blocking player ducks (616,
    /// the attack passing over it) or plays its block reaction early.
    void warn(const AttackNotice& notice) { m_notice = notice; }
    /// Another human's grab catches the player (the end of its intro), acted on at its next update with that update's
    /// command: R1 pressed counters it (combat::counterAtCatch()), else the player is held.
    void catchInGrab(const GrabCatch& grab) { m_catch = grab; }
    /// The grabber's numbers this update, while the player is held.
    void updateGrabber(const combat::GrabberState& grabber);
    /// The grabber lets go of the player (its let-go 95, or a break): the player plays 94 and is free.
    void releaseFromGrab(HumanAnimator& animator);
    /// Another human's grab or tackle that drives this one (the player holding an AI's human, Holdable) puts it in
    /// `targetState`: Held or Mounted holds it (what it was doing ends; it neither moves itself nor acts until let go),
    /// Standing frees it, Grounded knocks it down to rise later; a stun ends. The clips are the caller's.
    /// @coney-only Coney's hold state, which the tagged grab and mount pieces set on their victim
    void enterHold(TargetState targetState, HumanAnimator& animator, std::uint64_t nowMs);
    /// Its grabber still drives the hold this update (Holdable::keepHold()). A held human whose grabber has not kept
    /// the hold for kHoldLostUpdates of its own updates is let go (freeFromLostGrabber()).
    void keepHold() { m_holdUnkept = 0; }
    /// Its grabber's numbers this update while a grab holds it attached (Holdable::heldInGrab()): its next update
    /// decides a struggle, strike back or escape against them (struggleInHold()).
    /// @coney-only Coney's hand-off between the pair's fighters; the original's victim reads its grabber's record
    void heldInGrab(const combat::GrabberState& grabber, bool fromRear) {
        m_heldGrabber = HeldGrabber{.grabber = grabber, .fromRear = fromRear};
    }
    /// What it decided against its grabber while held, once (Holdable::takeGrabbedReport()).
    /// @coney-only Coney's hand-off of the victim's decision back to its grabber
    [[nodiscard]] GrabbedReport takeHeldReport() { return std::exchange(m_heldReport, GrabbedReport{}); }
    /// Its grabber's side of the hold this update (Holdable::holdSide()): a grab from its rear or not.
    void setRearHeld(bool rear) { m_rearHeld = rear && m_holdState.has_value(); }
    /// In state `0x20`: held attached in a grab from its rear (Combatant::heldFromRear()).
    [[nodiscard]] bool heldFromRear() const { return m_holdState == TargetState::Held && m_holdAttached && m_rearHeld; }

    // The tandem (fighter_tandem.cpp, docs/research/combat-moves.md#tandem). Any fighter's square, cross or circle at
    // a victim another human holds from behind starts it (combat::PlayerCombat decides, startTandem() plays it), a
    // player's or an AI's alike, so an AI's attack command reaches it through the same dispatcher (#84).

    /// The part this human plays in a tandem now.
    [[nodiscard]] TandemRole tandemRole() const { return m_tandemRole; }
    /// The victim's side of a tandem starting (Holdable::startTandem()): it plays the set's victim intro and end from
    /// the attacker's set, holding combat::kTandemVictimHeld, then the grounded idle; keeps the set for its grabber
    /// (takeTandemRequest()); and arms the damage its intro's end deals (`cuffed`, `knockedOut`: its state, for
    /// combat::damageDefeats()). Refused (false) unless it is held from the rear and in no tandem.
    bool startTandemVictim(const TandemStart& start, HumanAnimator& animator, bool cuffed, bool knockedOut);
    /// The victim's side of a paired move started on it while it stands (Holdable::takePairedMove(), the stealth kill,
    /// docs/research/stealth.md#stealth-kill): its flag `0x8` cleared when the move asks; a damage that defeats it
    /// (combat::damageDefeats(), with `input`'s cuffed and knocked-out states) takes all its health and plays the death
    /// chain with its side, the attacker's next id from the attacker's set, as the dying clip; any other takes the
    /// damage and plays its side, then the ground. `input` gives its place, the time and its script's states. False
    /// when it is already out of health or the move names no set.
    /// @orig 0x00262ac8 Attack_StartPaired (unknown)
    bool takePairedMove(const PairedMove& move, const FighterInput& input, HumanAnimator& animator);
    /// Whether its stealth kill's clip plays (startStealthKill()), for the tests and the debug overlay.
    [[nodiscard]] bool stealthKilling() const { return m_stealthKillClip.has_value(); }
    /// The tandem its grabber joins, once (Holdable::takeTandemRequest()).
    [[nodiscard]] std::optional<int> takeTandemRequest() { return std::exchange(m_tandemRequest, std::nullopt); }
    /// Placed by its grabber each update (Holdable::setAttached()); only while held.
    void setHoldAttached(bool attached) { m_holdAttached = attached && m_holdState.has_value(); }
    /// Whether its grabber places it this update (setHoldAttached()).
    [[nodiscard]] bool holdAttached() const { return m_holdAttached; }
    /// Held or Mounted while a grab or a tackle another human drives holds it (enterHold()); none otherwise.
    [[nodiscard]] std::optional<TargetState> holdState() const { return m_holdState; }
    /// What the player did to its grabber in the last update.
    [[nodiscard]] const GrabbedReport& grabbedReport() const { return m_report; }
    /// The shake the reaction played in the last update asks for; none when it played none.
    [[nodiscard]] const std::optional<ReactionShake>& reactionShake() const { return m_reactionShake; }
    /// Whether rage started from the pad in the last update (`Rage_Enter` ran: a level-1 shake on the player's camera).
    [[nodiscard]] bool rageStarted() const { return m_rageStarted; }
    /// Held in another human's grab.
    [[nodiscard]] bool grabbed() const { return m_grabbed.has_value(); }
    /// Held in another human's grab from behind.
    [[nodiscard]] bool grabbedFromRear() const { return m_grabbed.has_value() && m_grabbed->fromRear; }
    /// The player's health (record `+0x144`).
    [[nodiscard]] const combat::Health& health() const { return m_health; }
    [[nodiscard]] combat::Health& health() { return m_health; }
    /// Its health ran out and its dying reaction has ended, so `Human_OnHealthOut` has knocked it out: the original
    /// runs that as the end callback of the death chain's last clip, not at the hit
    /// (docs/research/combat-reactions.md#knockout-timing). A heal ends it.
    [[nodiscard]] bool healthOut() const { return m_healthOut && m_health.depleted(); }
    /// Whether `Human_OnHealthOut` ran since the last call: true once on the update healthOut() begins (the death
    /// chain's last clip ended), so the play mode makes the human's drop then (human::dropCarried()). A heal before it
    /// is taken forgets it.
    /// @orig 0x002674c0 Human_OnHealthOut (unknown)
    [[nodiscard]] bool takeHealthOut() { return std::exchange(m_healthOutBegan, false); }
    /// A defeating hit taken while a paired move holds its death back (a tandem's victim during his end clip): its
    /// health is gone but no reaction played, so it is in none of the down states yet (`Human_ApplyPendingDamage`
    /// `0x00265f70` takes the health of a human holding `0x1c16a40` and plays nothing).
    /// @coney-only the death held back, which the original leaves in its pending health and its state word
    [[nodiscard]] bool deathPending() const { return m_deathPending.has_value(); }
    /// The player's reactions, stun and ground timers.
    [[nodiscard]] const Victim& victim() const { return m_victim; }
    /// The game time, ms, until which a hit keeps an AI busy (record `+0x108`, set to the time + the power class's
    /// `+0x32` as a hit lands; docs/research/characters-classes.md#power-class-bytes). 0 until an AI is hit; never set
    /// for a player. While readBusyUntilAs() holds a value, that value instead.
    [[nodiscard]] std::uint64_t busyUntilMs() const { return m_busyReadAs.value_or(m_busyUntilMs); }
    /// Makes busyUntilMs() read `untilMs` (nullopt: the record again). The original sends a hit's event 1 at the strike
    /// (`Human_DealDamage`, `0x0021d680`), before the victim's update writes `+0x108`; Coney sends it after the hit is
    /// applied (ai::Brains::reportDamage()), so for that event the timer reads as it was before the hit
    /// (docs/research/characters-classes.md#power-class-bytes).
    /// @coney-only lets Coney's late event 1 see the hit timer as the original's event at the strike does
    void readBusyUntilAs(std::optional<std::uint64_t> untilMs) { m_busyReadAs = untilMs; }
    /// Hurt: below the power class's hurt fraction of its health.
    [[nodiscard]] bool hurt() const { return m_health.fraction() < m_victim.powerClass().hurtFraction; }
    /// Reacting to a hit, stunned, down or getting up: the player cannot act.
    /// @coney-only Coney's summary of the states and clips that keep a fighter from acting
    [[nodiscard]] bool helpless(const HumanAnimator& animator) const;
    /// Hits that reached the player, blocked, ducked under, or taken under the hit armour (no reaction).
    [[nodiscard]] int hitsTaken() const { return m_hitsTaken; }
    /// Of hitsTaken(), the hits the block met.
    [[nodiscard]] int hitsBlocked() const { return m_hitsBlocked; }
    /// Of hitsTaken(), the hits ducked under.
    [[nodiscard]] int hitsDucked() const { return m_hitsDucked; }
    /// Of hitsTaken(), the hits taken under the hit armour, with no reaction.
    [[nodiscard]] int hitsArmoured() const { return m_hitsArmoured; }
    /// Hits taken in a move whose held flags cancel the reaction (combat::heldCancelsReaction(): the charge, the dive).
    [[nodiscard]] int hitsShrugged() const { return m_hitsShrugged; }
    /// Duck counters played (617-620).
    [[nodiscard]] int duckCounters() const { return m_duckCounters; }
    /// Counters played from the rise (617-620 out of 199, riseCounter()).
    [[nodiscard]] int riseCounters() const { return m_riseCounters; }
    /// Mounts reversed from below (242, then on top: `Mount_StartReversal`, the statistics' combat event 4).
    [[nodiscard]] int mountReversals() const { return m_mountReversals; }
    /// The repeat tracker of the player's hits.
    [[nodiscard]] const combat::RepeatTracker& repeats() const { return m_repeat; }
    /// Whether a hit plays no reaction (human `+0xe0` bit `0x800`): the hit still takes its health, but the human's
    /// clip goes on. The AI's block goal sets it for its first updates (docs/research/ai-fights.md#block).
    [[nodiscard]] bool hitReactionsOff() const { return hasFlag(flag::kNoReact); }
    /// Turns the hit reactions off (`off`) or on: flag::kNoReact (hitReactionsOff()).
    void setHitReactionsOff(bool off) { setFlag(flag::kNoReact, off); }

  private:
    // --- fighter.cpp: the update, the attacks and the targets.

    // The nearest standing (or grounded, with `grounded`) target within `range` in front of the player: within 90° of
    // its facing turned by `offset` radians (an attack's direction, attackDirection()).
    // @coney-only Coney's search for the human in front, for the object attack's gate and a hit's victim
    [[nodiscard]] Combatant* inFront(const FighterInput& input, float range, bool grounded, float offset = 0.0F) const;
    // The angle of attack `animId`'s direction from the facing (radians, positive to the left, as headings): the Anim
    // Range List's offset (`+0x00`, `+0x02`), a unit vector in the attacker's frame; without one a snap's side (right,
    // left or back) and 0 for any other attack. An attack's steer turns this direction, not the front, at its target.
    // @orig 0x00254418 AttackTable_GetOffset (unknown)
    [[nodiscard]] float attackDirection(int animId) const;
    // `Player_FindAttackTarget`: one search at the far range of `farId` (not × 1.1) within 54° of the aim (the stick's
    // heading above 0.01, else the facing turned to `farId`'s direction); with no current target, at any angle at the
    // same range; the nearest, else the current target when it is standing within that range.
    // @orig 0x0027a4b0 Player_FindAttackTarget (unknown)
    [[nodiscard]] Combatant* findAttackTarget(const FighterInput& input, int farId) const;
    // The object that is this human's target, in this update's `input.objects`: square's object target while no human
    // is the target and its attack has not landed (**Coney stand-in** for an object at human `+0xc8`,
    // docs/research/combat-targets.md#q-object-target); null for none.
    // @coney-only finds Coney's object target in this update's list, as the original holds it at +0xc8
    [[nodiscard]] const ObjectTarget* objectTargetIn(const FighterInput& input) const;
    // The target attack `animId` goes for (combat::attackTarget()): `chainStep` when the chain's buffer played it.
    // @orig 0x00286cc8 Player_Square (unknown)
    // @orig 0x00287a18 Player_Cross (unknown)
    [[nodiscard]] Combatant* attackTargetOf(int animId, const FighterInput& input, bool chainStep) const;
    // The far range of attack `animId` (AnimRangeList::farRange()); 2 m without a record, a stand-in.
    // @orig 0x00254508 AttackTable_GetFarRange (unknown)
    [[nodiscard]] float reachOf(int animId) const;
    // The attack warning of attack `animId`'s start (event 0x10): to its one target only, never to the other humans
    // around. A player's pad path warns the target it picked at any distance, an AI's start only one within the clip's
    // far range; the charge warns the target it has (a player with none, the nearest in its reach band). Each warned
    // brain then makes its own sight test (ai::Brain::update()). **Coney choices**: a player's standing square warns
    // once, where the original's pad path and Attack_Start each warn (the brain counts 2); the dive warns the one its
    // own search (nearestInReach()) dives at, as the research does not list it; a block try only asks for a warning.
    // Research: docs/research/combat/index.md#attack-warnings
    // @orig 0x0021d5c0 Human_WarnOfAttack (unknown)
    void warnTarget(int animId, const FighterInput& input, bool chainStep) const;
    // The dispatcher's input from the world: square's target, circle's search, the hold, and the record's +0x08.
    // @coney-only glue: Coney's dispatcher input, gathered from the world
    [[nodiscard]] combat::CombatInput combatInput(const FighterInput& input, const HumanAnimator& animator,
                                                  bool helpless);
    // Rage's start, once the dispatcher has started the meter's rage (RageMeter::start(), its part of
    // `Human_StartRageMode`): the rage sound asked for, a pair broken unless a held move keeps it, then 643 full-body
    // when free (combat::rageEnterSteps(), docs/research/combat-rage.md#rage-effects).
    // @orig 0x00284340 Rage_Enter (unknown)
    void enterRage(HumanAnimator& animator);
    // Plays what the dispatcher decided: the block, rage, a grab or tackle, the grab's moves, the mugging, a theft,
    // an attack.
    // @coney-only glue: plays what Coney's dispatcher decided, through the tagged pieces
    void playDecisions(const combat::CombatOutput& out, combat::CombatMode before, const FighterInput& input,
                       HumanAnimator& animator, float& heading);
    // Plays an attack the dispatcher started (`animId`), with what follows it, turning and sliding to its target: the
    // clip's pose at once (kAttackFade), the dive's after kDiveFade, a chain step's after kCombatFade
    // (docs/research/combat-moves.md#input).
    // @orig 0x002625a8 Attack_Start (unknown)
    void playAttack(int animId, const FighterInput& input, HumanAnimator& animator, float& heading, bool chainStep);
    // The armed special's target, for a player whose cross + square may throw a melee weapon (heldFlags clear of the
    // attack phases, a melee weapon in hand, no no-throw flag): the counter search's human when he is not down,
    // else pickThrowTarget() of the humans, kept aside (m_throwTarget) until the dispatcher reaches the armed special,
    // which alone makes it the target (combat::CombatOutput::throwTargetTaken): the dispatcher's busy gate and its
    // routes return before it. Returns whether it stands within kThrowNearest, which refuses the throw
    // (combat::CombatInput::throwTargetNear). **Coney stand-in** for `Player_FindCounterTarget`
    // (`0x0027ac30`): the nearest enemy within kThrowNearest inside kPickConeDegrees (at any angle with no target),
    // else the current target; down is grounded or out of health (docs/research/combat-throws.md#armed-special).
    // @orig 0x00288838 Player_ArmedSpecial (unknown)
    bool armedSpecialTargetNear(const FighterInput& input, std::uint32_t heldFlags);
    // Plays the throw of a melee weapon the armed special started (`animId`: 491, 502, 471 or 472): a player picks its
    // target again (pickThrowTarget(), objects too), turns to face it over the time to the clip's first event, and the
    // clip plays: 471 and 472 at once holding the run attack's 0x1000000, 491 and 502 over kMeleeThrowFade holding
    // 0x10, then the fight idle with a target (389 and the idle with none); the target, a human, is warned
    // (docs/research/combat-throws.md#armed-special).
    // @orig 0x00288698 Player_ThrowMeleeWeapon (unknown)
    // @orig 0x00261e78 Human_StartMeleeThrow (unknown)
    void playMeleeThrow(int animId, const FighterInput& input, HumanAnimator& animator, float& heading);
    // Turns (and within the far range slides) towards the target of attack `animId`, as Attack_Start steers: within
    // the far range through steerOnto() with the time to the clip's first event; beyond it the attack's direction
    // turns onto the led target over that time, with no slide.
    // @orig 0x00276008 Attack_TurnToTarget (unknown)
    void steer(int animId, const FighterInput& input, const HumanAnimator& animator, float& heading, bool chainStep);
    // A snap's steer onto the target its search found (m_snapTarget), through steerOnto() with
    // combat::kSnapSteerSeconds as the caller's time, when it is within the snap's far range; nothing beyond. The
    // original's snap (`0x00264460`) steers so (docs/research/combat/index.md#attacks).
    // @orig 0x002761c8 Attack_SteerToTarget (unknown)
    void steerSnap(int animId, const FighterInput& input, const HumanAnimator& animator, float heading);
    // The dive's search and steer (Player_StartDive): the nearest standing human between its reach and far range
    // within 54° of the stick or the facing becomes the target (none clears it unless locked on), and the non-led steer
    // takes it there over 0.1 s (docs/research/combat/index.md#charge-aim).
    // @orig 0x00264878 Player_StartDive (unknown)
    void steerDive(const FighterInput& input, const HumanAnimator& animator, float heading);
    // The reach search of attack `animId` (the dive's, the charge's): reachSearch() between its reach and far range.
    // The dive's warning and steer (warnTarget(), steerDive()) and a player's charge warning (warnTarget(), as
    // Player_StartCharge `0x00264a80` searches) use it; an object found is no human, null.
    // @orig 0x0027b058 Attack_FindNearestInReach (unknown)
    [[nodiscard]] Combatant* nearestInReach(int animId, const FighterInput& input) const;
    // The turn and the slide onto the reach of attack `animId` from `target`, at a constant rate from the next state
    // update (m_steer), the target led by its velocity x (`toEvent` + 0.1 s). The attack's flag 0x8 (ledSteer())
    // picks the steer: the led one takes `toEvent` + 0.1 s, the other `seconds`, cut to `toEvent` + 0.1 s. The led
    // one aims at the target's head (Combatant::ledPoint()) read as the attack starts, the other at its position
    // (docs/research/combat-targets.md#led-steer). With `ledAllowed` false the other steer is taken whatever the flag
    // (the dive).
    // @orig 0x00275678 Attack_SteerLed (unknown)
    // @orig 0x002761c8 Attack_SteerToTarget (unknown)
    void steerOnto(int animId, const Combatant& target, const FighterInput& input, float toEvent, float seconds,
                   float heading, bool ledAllowed = true);
    // Whether attack `animId` takes the led steer: its Anim Range List hit code has flag 0x8 (`AttackTable_GetFlags`
    // `0x00254d60`; the gate word `0x005102c4` beside it is 1 on the disc and never written).
    // @orig 0x002625a8 Attack_Start (unknown)
    [[nodiscard]] bool ledSteer(int animId) const;
    // The time from the start of attack `animId`'s clip to its first contact event; 0 without the clip.
    // @orig 0x002625a8 Attack_Start (unknown)
    [[nodiscard]] static float timeToEvent(int animId, const HumanAnimator& animator);
    // Where an attack of clip `clipId` at `target`, `distance` away, should stand from it: the clip's reach, which
    // the led steer (`led`) takes as it is and the other makes 0.07 m longer for a big target, else 0.1 m shorter from
    // behind it (never both); without a reach, where the target stands.
    // @orig 0x00275678 Attack_SteerLed (unknown)
    // @orig 0x002761c8 Attack_SteerToTarget (unknown)
    [[nodiscard]] float steerReach(std::uint32_t clipId, const Combatant& target, const FighterInput& input,
                                   float distance, bool led) const;
    // The block's clip: the shuffle with the stick pushed, the sustain otherwise. The clip half of
    // Player_UpdateActions' block step: R1 held sets the state 0x8001, whose anim state picks the clip
    // (docs/research/combat/index.md#block).
    // @orig 0x0027c120 Player_UpdateActions (unknown)
    static void playBlock(const FighterInput& input, HumanAnimator& animator);
    // Lands a hit of attack `animId` and `damage`, and gives the rage it earns.
    // @coney-only Coney's hit at the clip's hit update, standing in for the strike test where no strike shape lands
    void landHit(int animId, int damage, const FighterInput& input, const HumanAnimator& animator);
    // Applies a hit of attack `animId` and `damage` to `victim` from `attacker` (`heldMove`: a move in a hold, which
    // plays its own victim clips), counts it and gives the rage it earns at `nowMs`; `animator` is the attacker's. A
    // free hit of a killer (human flag 0x20) takes all the victim's health and double damage (0x4000) doubles it.
    // @orig 0x00264bd8 Human_AddPendingDamage (unknown)
    void applyHit(Combatant& victim, int animId, int damage, bool heldMove, anim::Vec3 attacker, std::uint64_t nowMs,
                  const HumanAnimator& animator);
    // The striking material of attack `animId` (record `range`, may be null) for its hit sound: the limb its clip
    // strikes with and the hit's strength (docs/research/sound-events.md#strike-human).
    // @orig 0x00220df0 Hit_ResolveBlock (unknown)
    [[nodiscard]] std::uint32_t strikeMaterialOf(int animId, const combat::AnimRange* range,
                                                 const HumanAnimator& animator) const;
    // Reports the hit sound of `hit` landing on this human, struck as `struck` (docs/research/sound-events.md).
    void reportHitSound(const IncomingHit& hit, std::uint32_t struck);
    // Gives the rage hit `animId` earns (`isThrow`: the throw bonus), only to a human that may rage (flag 0x2000000,
    // `Human_AddRage`).
    // @orig 0x002653d8 Hit_Score (unknown)
    // @orig 0x00264cf8 Human_AddRage (unknown)
    void earnRage(int animId, std::uint64_t nowMs, bool isThrow = false);
    // `damage` as `victim` takes it from this fighter: quartered for class 0x80 from a Warrior's brain.
    // @orig 0x00264bd8 Human_AddPendingDamage (unknown)
    [[nodiscard]] int quarteredFor(const Combatant& victim, int damage) const;

    // Remembers the clip playing at the end of the update and its time (the pair's moments, the duck's window).
    // @coney-only bookkeeping of the clip seen, for Coney's pair moments and the duck's window
    void noteClip(const HumanAnimator& animator);
    // An AI human's target: dropped when it is gone, out of health or down, or beyond CombatTuning::stanceMid without a
    // hold; L1 (a scripted pad) picks one. A player's is the stance update's (updateStance()).
    // @coney-only an AI human's own target rules (combat::keepsTarget()); its brain picks targets in the original
    void trackTarget(const FighterInput& input);
    // The player's fight stance and target each update, before his commands (docs/research/combat-targets.md#fight-
    // stance): the nearest threat within 3 m (else the target he has, unless he is out); a target out is dropped; L2
    // or a run drops the target and leaves the stance; a threat or the target within 2 m enters it and locks on, unless
    // he runs; a target within 3 m keeps it; beyond, the target goes and the stance ends. `phase` is the record's
    // `+0x08`.
    // @orig 0x0027ce90 Player_UpdateSprint (unknown)
    // @orig 0x0027d5a0 Player_UpdateStanceOrIdle (unknown)
    void updateStance(const FighterInput& input, std::uint32_t phase);
    // The dispatcher's L1 handlers, after the stance update and only where `Player_UpdateActions` reaches them (out of
    // the block, the busy gate and a hold; no command clears L1's bit). Pressed or held: with no target one is picked;
    // one held is locked on (state `0x8`, `Player_LockOn`). Let go, the lock ends and the release window opens.
    // `phase` is the record's `+0x08`.
    // @orig 0x0027dc00 Player_OnL1Held (unknown)
    // @orig 0x00227b98 Player_OnL1Released (unknown)
    void updateL1(const FighterInput& input, std::uint32_t phase);
    // The stance's nearest enemy within `range` (`TargetFilter_StanceEnemy` `0x002791b0`): a target of `input` not in
    // its calm list, standing with health left, targetable, within 2 m in height and not holding `+0x08` `0x40`. With
    // none, the target held unless it is out. Null for neither.
    // @orig 0x0027b1a0 Player_FindNearestEnemy (unknown)
    // @orig 0x002791b0 TargetFilter_StanceEnemy (unknown)
    [[nodiscard]] Combatant* nearestStanceEnemy(const FighterInput& input, float range) const;
    // Takes `target` (null drops it), unless L1 locks the one held (`Human_SetTarget` `0x00226c30`, `Human_DropTarget`
    // `0x00226f70`).
    // @orig 0x00226c30 Human_SetTarget (unknown)
    void takeTarget(Combatant* target);
    // Leaves the stance and the lock-on movement (`Player_ExitStanceAndLock` `0x002801e8`).
    // @orig 0x002801e8 Player_ExitStanceAndLock (unknown)
    void leaveStance();
    // Enters a player's fight stance (state 0x1) and ends his hiding (takeStanceEntered()), as an attack's or a grab's
    // start does.
    // @orig 0x00280068 Player_EnterStance (unknown)
    void enterStance();
    // The stance step of circle's starts: a grab, a tackle, a mount, a miss or a tandem enters the stance; the strong
    // grapple does not (the rest of Player_GrabOrTackle is combat::PlayerCombat's and startHold()'s).
    // @orig 0x00284920 Player_GrabOrTackle (unknown)
    void enterStanceForHold(const combat::CombatOutput& out);

    // --- fighter_grab.cpp: a grab the player holds.

    // The victim held is gone from the targets (removed from the level), or something other than this grab freed it
    // (a script's normal mode, a hit that knocked it down, a placement that broke the pair): the hold ends without
    // touching a victim that is gone; after a broken pair this side plays its reaction (138 or 106, or 244 from the
    // mount; docs/research/combat-grabs.md#pair-break).
    // @coney-only Coney's end of a hold whose victim left the targets, which the original's handles make for it
    void dropLostHold(const FighterInput& input, HumanAnimator& animator);
    // A grab or tackle started on `victim`: the intro plays (the player turning to face it), the victim waits. A grab
    // connects with front clip `connect` (72, or a strong grapple's strike), the rear one 2 on.
    // @orig 0x0026c548 Grab_Start (unknown)
    void startHold(Holdable& victim, const FighterInput& input, float& heading, bool tackle, int connect,
                   HumanAnimator& animator);
    // The grabber's connecting clip for the side the grab is on; the victim plays the next id.
    [[nodiscard]] std::uint32_t connectClip() const { return static_cast<std::uint32_t>(m_connect + (m_rear ? 2 : 0)); }
    // What landGrapple() dealt, for scoreGrapple() once the victim is in the hold: whether the hit landed (the grabber
    // had power) and whether it may earn rage (the victim had health before it).
    struct LandedGrapple {
        bool landed = false;
        bool scoresRage = false;
    };
    // A strong grapple's connect or the mount's pick-up (`clip`) has ended, before the reach gate: the victim takes the
    // clip's damage, reported as the hold's id (docs/research/combat-grabs.md#strong-grapple, #mount).
    // @orig 0x0026bad8 Grab_ConnectEnd (unknown)
    LandedGrapple landGrapple(const FighterInput& input, std::uint32_t clip);
    // The gate has passed and the victim is snapped: the hit landGrapple() dealt scores as `clip`, the grab's base id
    // (rage and the repeat note), as Grab_ConnectEnd scores only after the snap.
    // @orig 0x0026bad8 Grab_ConnectEnd (unknown)
    void scoreGrapple(const FighterInput& input, std::uint32_t clip, LandedGrapple landed);
    // During its grab's or tackle's intro, the victim's counter press (Holdable::takeCounterPress()), face to face:
    // the hold ends, the victim plays the counter (76 or 9) and this human the reaction from the victim's set (77 or
    // 10), takes the counter's damage and is stunned. Returns whether it played.
    // @orig 0x0027d6e0 Player_TryCounterGrab (unknown)
    // @orig 0x00262ac8 Attack_StartPaired (unknown)
    bool answerCounter(const FighterInput& input, HumanAnimator& animator, float heading);
    // A power move in a grab (57, 63 and their extensions) has played out: the grab ends, the grabber settling through
    // 389 as queued, the victim on the ground, to get up after its time (docs/research/combat-grabs.md#grabbing).
    void endPowerMove();
    // The pair's moments, read from the grabber's clip at the start of an update: the connecting clip starting (the
    // alignment and the victim's paired clip), a connecting clip or a spin ending (the gate and the snap), and a spin
    // starting (detachForSpin()). The connect's and the pick-up's ends port Grab_ConnectEnd (with landGrapple()
    // and holdGatePasses()); the connect's start is Grab_Connect's (connect()).
    // @orig 0x0026bad8 Grab_ConnectEnd (unknown)
    void followPairClips(const FighterInput& input, HumanAnimator& animator, float heading);
    // A spin has started: the victim leaves its offset and moves by its own clip until the spin's end.
    void detachForSpin(const HumanAnimator& animator);
    // The connecting clip has started: align the pair over the alignment's time and start the victim's clip, or fail
    // the grab beyond the far range.
    // @orig 0x0026be68 Grab_Connect (unknown)
    void connect(const FighterInput& input, HumanAnimator& animator, float heading);
    // Puts the victim at `offset` in the grabber's frame, turned by `turn` from the grabber's heading, and attaches it
    // there (the offset stored).
    // @orig 0x00276d98 Pair_SnapAttach (unknown)
    // @orig 0x002802a0 Pair_Attach (unknown)
    void snapAttach(const FighterInput& input, float heading, anim::Vec3 offset, float turn);
    // One update of the alignment's turns: the grabber's (on `heading`) and the victim's.
    void stepAlignment(float& heading);
    // Whether the held victim stands in its place for a move in the hold (the current hold's point).
    [[nodiscard]] bool victimInPlace(const FighterInput& input) const;
    // The moves inside a grab, with the victim's clips.
    void playGrabAction(const combat::CombatOutput& out, HumanAnimator& animator);
    // The tackle's hit clip has started: the victim goes down under the player by its own clip, unattached, until
    // 210 seats the pair (seatMount()).
    void mountVictim(const HumanAnimator& animator);
    // Plays the mount's move the dispatcher decided: a strike and the victim's reaction (the next id), back to the
    // mount; the pick-up to the front hold; or getting off, the victim rising (docs/research/combat-grabs.md#mount).
    // Only the pick-up (MountAction::ToHold) ports Mount_ReturnToFrontGrab and only getting off (MountAction::GetOff)
    // ports Mount_GetOff; the strike cases play the clips Player_UpdateMounting (`0x0027ec20`) starts.
    // @orig 0x00271808 Mount_ReturnToFrontGrab (unknown)
    // @orig 0x00271098 Mount_GetOff (unknown)
    void playMountAction(const combat::CombatOutput& out, HumanAnimator& animator);
    // The grab's mount or the tackle has played (210 started): the mounter turns and slides over 0.1 s to stand with
    // the victim at clip 210's offset (0.120 m left, 0.032 m ahead), facing it; the victim does not move
    // (docs/research/combat-grabs.md#mount). **Coney's choice**: Mount_OnStrikeEnd's get-off (the victim more than 0.2
    // m above or below, too far, or no clear line) is not built.
    // @orig 0x00277248 Human_AlignToVictimFacing (unknown)
    // @orig 0x0026ef68 Grab_MountClipEnd (unknown)
    void seatMount(const FighterInput& input, const HumanAnimator& animator, float heading);
    // The seat's slide is over: the victim is attached where it lies.
    void attachSeat(const FighterInput& input, float heading);
    // Whether a victim escapes when the grab's power runs out (`Human_UpdateMeters` `0x002562d0`): it lacks
    // 0x2000000000, and it has flag 0x4000 or 0x20000 or the grabber is hurt (docs/research/combat-grabs.md#grabbed).
    // @orig 0x002562d0 Human_UpdateMeters (unknown)
    [[nodiscard]] bool powerOutEscape(const Combatant& victim) const;
    // The grab broke at 0 power and the victim escapes (powerOutEscape()), or it won its escape roll
    // (applyHeldReport()): the victim escapes (100 / 112), the player is knocked down and stunned (101 / 113 from the
    // victim's set).
    // @orig 0x0026cc18 Grab_Escape (unknown)
    void victimEscapes(const FighterInput& input, HumanAnimator& animator);
    // Lets go of the victim: the let-go clips (95 / 94) with `letGo`, else straight to the idles (a release, the
    // victim out of health).
    void releaseHold(HumanAnimator& animator, bool letGo);
    // Moves an attached victim to its stored offset from the grabber (`input.position` facing `heading`): it is swept
    // there against the level, and what it falls short by sweeps the grabber back, up to three rounds; a pair still
    // unsettled then is put back where it stood.
    // @orig 0x00244e78 Human_MoveAttached (unknown)
    void placeAttached(const FighterInput& input, float heading);
    // Held or mounted, but the grabber has stopped driving the hold (removed, out of the update): the human frees
    // itself with the victim's side of a broken pair (docs/research/combat-grabs.md#pair-break) rather than stay in the
    // held loop. **Coney's choice**: in the original every way a grabber leaves breaks the pair; Coney's grabber may
    // stop updating without that, so the victim's side makes sure.
    void freeFromLostGrabber(HumanAnimator& animator);

    // --- fighter_tandem.cpp: the tandem.

    // The victim held from the rear that square, cross or circle may start a tandem at: the current target when it
    // allows one (combat::tandemCanStart()) within `range`, else the nearest such target within `range`; null for none.
    // **Coney's reading**: the original's target rules for the tandem (Player_PickTarget, the grab's search) are not
    // traced for a held target, which Coney's searches skip; this search stands in for them.
    // @coney-only Coney's stand-in search for the tandem's target (Coney's reading above)
    [[nodiscard]] Holdable* tandemTarget(const FighterInput& input, float range) const;
    // The attacker's side of a tandem with the set from `base` at `victim`: the victim starts its side (the grabber
    // joins from it), the attacker turns and slides to its intro's place (alignTandem()) and plays its intro and end,
    // holding combat::kTandemAttackerHeld, then the fight idle.
    // @orig 0x0026f860 Tandem_Start (unknown)
    // @orig 0x0022b1a0 Tandem_LinkThree (unknown)
    void startTandem(Holdable& victim, int base, const FighterInput& input, HumanAnimator& animator, float heading);
    // Turns the attacker to the victim and slides him to where the victim stands at his intro's pair point (its Anim
    // Range List direction × reach, straight ahead at the reach without a direction), over the alignment's time, as a
    // grab's connect aligns (kAlignShare of the intro's time to its first event). The victim and the grabber stay.
    // **Coney's reading**: which of the three moves and by which offsets is not on the page.
    // @orig 0x00277458 Tandem_AlignThree (unknown)
    void alignTandem(const Holdable& victim, int base, const FighterInput& input, const HumanAnimator& animator,
                     float heading);
    // The grabber's side, started by its victim's request (takeTandemRequest()): the grab ends for the dispatcher (no
    // drain, no moves), the victim stays attached at the hold, and the grabber plays its intro and end, holding
    // combat::kTandemAttackerHeld, then the fight idle.
    void joinTandem(int base, HumanAnimator& animator);
    // One update of the part this human plays: the attacker and the grabber leave the tandem when their end clip is
    // over (the grabber lets the victim go); the victim takes the damage when his intro ends and goes down when his
    // end is over.
    void followTandem(const FighterInput& input, HumanAnimator& animator);
    // The victim's intro has ended: the attacker's damage lands, all of his health when combat::damageDefeats() says
    // it defeats him; a defeated victim's death waits for his end clip (takePending()).
    // @orig 0x0026f780 Tandem_OnVictimIntroEnd (unknown)
    void tandemVictimIntroEnd(const FighterInput& input);
    // Out of health: whatever it held goes, a hold on it ends, and the death chain for `hit` plays (nothing while its
    // loop 349 already plays, as `Human_PlayLethalReaction` 0x00267e48 tests), with `named` as its dying clip when
    // given (Victim::die()).
    // @coney-only Coney's end of a lethal hit for its fighter's pair state; Human_PlayLethalReaction is not ported
    // whole
    void dieNow(const IncomingHit& hit, const FighterInput& input, HumanAnimator& animator,
                const NamedDying* named = nullptr);

    // --- fighter_stealth.cpp: the stealth kill (docs/research/stealth.md#stealth-kill).

    // A hidden player's square, cross or circle (the hidden branch's buttons): with L1's bit set and no weapon of set
    // 4-6, a pad player runs only the kill test (a target, the player in its rear quarter and it in his front one, one
    // he may grab, the way clear) and starts the kill when it passes; the press is used either way (true). Any other
    // press, or one without L1's bit, goes on to the dispatcher's strike, kick, grab and the weapon's own cross
    // (false).
    // @orig 0x0027e040 Player_UpdateActionsHidden (unknown)
    bool tryStealthKill(const FighterInput& input, HumanAnimator& animator, float& heading);
    // Whether `target` may be grabbed by this human now: a human it can hold, standing with health left, within
    // kGrabbableHeight above or below, its clip holding none of kGrabRefusedHeld; its hold view, or null.
    // @orig 0x00225520 Human_CanBeGrabbedBy (unknown)
    [[nodiscard]] static Holdable* grabbableNow(Combatant& target, const FighterInput& input);
    // The kill itself: the clip by the weapon held (637 bare-handed, 639 set 1, 641 set 2 or 3), and for a pad player
    // still in the target's rear quarter the paired move, the victim's flag 0x8 cleared and its side holding 0x400000.
    // @orig 0x00264738 Player_StartStealthKill (unknown)
    void startStealthKill(Holdable& victim, const FighterInput& input, HumanAnimator& animator, float& heading);
    // A paired move of `clip` on `victim` standing free (`Attack_StartPaired`'s branch for a victim not held): the
    // pair aligned (refused beyond the clip's far range), the power endurance needed and spent when the move deals
    // damage, the victim's side (Holdable::takePairedMove()) and this human's clip, then the fight idle. Returns
    // whether it started.
    // @orig 0x00262ac8 Attack_StartPaired (unknown)
    bool startPairedMove(Holdable& victim, std::uint32_t clip, const PairedMove& move, const FighterInput& input,
                         HumanAnimator& animator, float& heading);
    // The kill's clip is over: the pair's end ends the hiding, and the killer stands in the fight stance.
    // @coney-only Coney's watch for the kill clip's end; the original's pair-end callback (Human_BreakPair) is not
    // ported whole
    void followStealthKill(const HumanAnimator& animator);

    // --- fighter_victim.cpp: the player hit, warned and grabbed.

    // The warning and the hit taken since the last update, as Human_ApplyPendingDamage takes them: a duck lets the
    // attack pass, a held block cancels it, the health floor, the hit armour, then the reaction.
    void takePending(const FighterInput& input, HumanAnimator& animator);
    // Acts on an attacker's warning: a blocking player ducks or plays its block reaction early.
    // @orig 0x00245920 Human_HandleMessage (unknown)
    // @orig 0x00254e78 Human_UpdateActions (unknown)
    void takeNotice(const FighterInput& input, HumanAnimator& animator);
    // The duck's counter: square or cross while the duck's own events 0x25 fire asks for it (record +0x14 = 0xe);
    // on a later update 617-620 plays by the side the foe stands on, once he stands within counterRange() (measured
    // in 3D to where he is then). Returns whether this update's command went to it.
    // @orig 0x00254e78 Human_UpdateActions (unknown)
    // @orig 0x002617f8 Block_DuckCounter (unknown)
    bool duckCounter(const FighterInput& input, HumanAnimator& animator);
    // How far the counter reaches its foe: 1.25 x 617's far range (reachOf(), `AttackTable_GetFarRange`)
    // (docs/research/combat-reactions.md#ground-escape).
    // @orig 0x00254e78 Human_UpdateActions (unknown)
    [[nodiscard]] float counterRange() const;
    // The counter from the rise (or from any reaction clip carrying 0x25): a player free to react whose square or
    // cross arrives while the clip's own 0x25 events fire asks for it (record +0x14 = 0xe), and it plays at once at
    // the target within counterRange(), ending the clip and the stun; without a target the request lasts while he
    // stays free to react. Run while he is still reacting, before the ground's update skips the dispatcher. Returns
    // whether the counter played. An AI's Grounded goal says no through the whole rise, so only a player counters.
    // Research: docs/research/combat-reactions.md#ground-escape
    // @orig 0x00254e78 Human_UpdateActions (unknown)
    bool riseCounter(const FighterInput& input, HumanAnimator& animator);
    // Plays the counter 617-620 at `target` (by its side), its pose from its first update, and starts it as the
    // dispatcher's attack.
    // @orig 0x002617f8 Block_DuckCounter (unknown)
    void playCounter(const FighterInput& input, HumanAnimator& animator, anim::Vec3 target);
    // The reaction's frame of the player now.
    [[nodiscard]] VictimFrame frame(const FighterInput& input) const;
    // Its state as the death chain reads it (Victim::die()): the original's state bits from what Coney keeps.
    // @coney-only Coney's view of its script, ground and pair states as the original's state word
    [[nodiscard]] DyingState dyingState(const FighterInput& input) const;
    // The timers of a reaction (the stun's end, the rise) and the mash while down; returns whether the player is
    // still helpless. Reads the command for the mash (the head of `Human_UpdateDown`, whose rest is Victim::step).
    // @orig 0x00256a60 Human_UpdateDown (unknown)
    bool stepVictim(const FighterInput& input, HumanAnimator& animator);
    // A grab caught the player this update: a counter, or the held player's clips.
    void startGrabbed(const FighterInput& input, HumanAnimator& animator);
    // One update held in a grab: the struggle, the strike back, the escape, the reversal, or the grabber out of power.
    // @orig 0x0027fd68 Player_UpdateGrabbed (unknown)
    void updateGrabbed(const FighterInput& input, HumanAnimator& animator);
    // The player breaks out of the grab with `clip` (an escape: knocked-down grabber), taking the clip's damage.
    void escapeGrab(int clip, HumanAnimator& animator);
    // One update held attached in a grab another human drives (heldInGrab()): this update's command decides a
    // struggle, a strike back or an escape against the grabber's numbers, reported for the grabber to play
    // (takeHeldReport()); nothing is played here. **Coney's choice**: the reversal (R1) is not offered this way.
    // @orig 0x0027fd68 Player_UpdateGrabbed (unknown)
    void struggleInHold(const FighterInput& input, const HumanAnimator& animator);
    // One update held down in a mount another human drives (heldInGrab() gives the mounter's numbers): this update's
    // command decides a struggle, a break or a reversal (combat::updateTackled()), reported for the mounter to play
    // (takeHeldReport()); nothing is played here. Its own clips gate the input: the mounted idle reads everything, the
    // struggle 250 only the drain, any other clip nothing (**Coney's reading** of the held bits 0x1 and 0x5c7eee0).
    // @orig 0x0027f1a0 Player_UpdateTackled (unknown)
    void struggleInMount(const FighterInput& input, const HumanAnimator& animator);
    // The wall a throw to the stick's side would meet (`Player_Throw` `0x0026dd08`,
    // docs/research/combat-throws.md#throws): a ray 1.4 m up along the side's body axis for the side's wall-throw far
    // range + 0.2 m, then along the stick's own direction; a steep face (normal · up below cos 80°) within the far
    // range gives the wall throw.
    struct WallThrow {
        anim::Vec3 vector;   // the ray's direction × the distance to the wall (the victim's +0x5c0)
        anim::Vec3 normal;   // the face's normal
        bool headOn = false; // within 45° of head-on: the pair aligns to it
    };
    // The wall a throw from the hold would hit this update, along the throw's side up to a little past its far range;
    // none without a face steep enough (docs/research/combat-throws.md#throws).
    [[nodiscard]] std::optional<WallThrow> wallThrow(const FighterInput& input) const;
    // A head-on wall throw turns the pair so the throw's side faces the wall square, as `Player_Throw` (`0x0026dd08`)
    // aligns it with `Human_AlignToObject` over 0.01 s: the heading from the hit's face normal and the side, the victim
    // carried round at the hold's offset (docs/research/combat-throws.md#throws). The grabber is not moved onto the
    // wall point (a stand-in, commented at the code).
    // @orig 0x002759c0 Human_AlignToObject (unknown)
    void alignWallThrow(const combat::CombatOutput& out, const FighterInput& input, float& heading);
    // Whether a throw now takes the rear hold's path (`Grab_StartPairedMove`): holding from behind without human flag
    // 0x40000000. The spin to the front plays first, and nothing turns.
    [[nodiscard]] bool rearThrowPath() const;
    // The updates the spin to the front (80) lasts at its rate, at least 1: a rear hold's throw starts after it.
    [[nodiscard]] int spinToFrontUpdates(const HumanAnimator& animator, float stepSeconds) const;
    // A front hold's plain throw (147-153) turns the pair onto the stick over 1/6 s: the thrower so the throw's side
    // points along the stick, the victim carried round him at its offset and turned to face him.
    // Research: docs/research/combat-throws.md#throw-direction
    // @orig 0x0026dd08 Player_Throw (unknown)
    void turnThrow(Holdable& victim, int animId, const FighterInput& input, float heading);
    // The spin in front of a rear hold's throw has handed over to the throw's clip: the victim plays its side of the
    // throw and is let go. (The spin and the throw are started by playGrabAction().)
    // Research: docs/research/combat-throws.md#throw-direction
    // @orig 0x00263380 Grab_StartPairedMove (unknown)
    void throwAfterSpin(const HumanAnimator& animator);
    // The grabber's numbers its victim's struggle reads (power, hurt, rage, flag 0x40, its class's divisor).
    [[nodiscard]] combat::GrabberState grabberState() const;
    // The grabber's side of what its held victim decided: the power it costs, the move's pair of clips and damage,
    // or the escape that knocks the grabber down; in a mount, applyMountReport() takes it.
    // @coney-only Coney's hand-off of the held human's decision to the pieces that play it
    void applyHeldReport(const GrabbedReport& report, const FighterInput& input, HumanAnimator& animator);
    // The mounter's side of what its mounted victim decided: the struggle's drain, then its strike (the victim 250 and
    // the mounter 251 from the victim's set, the victim's damage of 250 to the mounter), the break (getOffMount()) or
    // the reversal (the victim mounts this one, Holdable::takeReversedMount()). **Coney stand-in**: a struggle that
    // empties the mounter's health ends the mount as a let-go does (the victim rises with 199), not with the mounter's
    // death reaction from 211; the doubled damage of the victim's flag 0x4000 is not read.
    // @orig 0x00271ef0 Mount_Strike (unknown)
    void applyMountReport(const GrabbedReport& report, const FighterInput& input, HumanAnimator& animator);
    // The mount is broken from below or its power is out: the victim plays 246 and the mounter 247 from the victim's
    // set, both to the fight idle, both free; nothing while the mounter's own grounded mount (237-240) still plays (its
    // 0x2000).
    // @orig 0x00271470 Mount_GetOff (unknown)
    void getOffMount(HumanAnimator& animator);
    // The grounded mount on `victim`, lying where a circle mounts it (Holdable::mountableOnGround()), refused (false,
    // nothing played) when it lies beyond the far range of 237 + the side the mounter stands on (× 1.25 for a player).
    // Otherwise the mounter faces it and plays that clip then the mounting idle 210, where it is seated onto the
    // victim (seatMount()); the victim plays 241 then the mounted idle 207, mounted from now on; the mounter is in
    // the mount. **Coney's choice**: the 0.1 s steer onto the clip's reach is the seat at 210; the paired tasks' 0.1 s
    // blends are Coney's fades; the victim is not warned (`Human_WarnOfAttack`).
    // @orig 0x00271b30 Mount_StartOnGrounded (unknown)
    bool startGroundedMount(Holdable& victim, const FighterInput& input, float& heading, HumanAnimator& animator);
    // The grounded mount's clip (237-240) has ended: a victim with the auto-escape flag gets this mounter off, and one
    // pressing circle wins on a coin, reversing the mount with his stick at rest or breaking out with it pushed
    // (combat::mountClipEnd()). Coney stand-in: the reach, height and clear-line tests are the seat at 210's, the move
    // is not scored (`Grab_ScoreMove`) and the record's +0xb8 is not cleared; a mount strike's end is not tested here.
    // @orig 0x002700a8 Mount_OnStrikeEnd (unknown)
    void endGroundedMountClip(const FighterInput& input, HumanAnimator& animator);

    const combat::AnimRangeList* m_ranges;
    std::uint64_t m_flags = 0; // the human flag word (+0xe0)
    combat::PlayerCombat m_combat;
    combat::CombatOutput m_last;
    Holdable* m_held = nullptr;
    Holdable* m_thrown = nullptr;             // the victim of the throw whose hit has not landed yet
    Holdable* m_lastThrown = nullptr;         // the victim of the last throw (lastThrown())
    int m_spinThrow = combat::anim_id::kNone; // a rear hold's throw waiting for the spin in front of it
    std::optional<WallThrow> m_wallThrow;     // this update's wall for a throw (wallThrow())
    Holdable* m_candidate = nullptr;          // what the grab or tackle search found this update
    Holdable* m_tandemCandidate = nullptr;    // what the tandem's search found this update (tandemTarget())
    TandemRole m_tandemRole = TandemRole::None;
    int m_tandemBase = combat::anim_id::kNone; // the tandem's set's first id
    int m_tandemDamage = 0;                    // the victim's: the damage his intro's end deals
    bool m_tandemIntroOver = false;            // the victim's: his intro has ended and the damage landed
    bool m_tandemCuffed = false;               // the victim's state at the start, for combat::damageDefeats()
    bool m_tandemKnockedOut = false;
    bool m_tandemByPlayer = false;             // a player started it
    anim::Vec3 m_tandemAttacker;               // where the attacker stood at the start
    std::optional<int> m_tandemRequest;        // the victim's: the set its grabber has not joined yet
    std::optional<IncomingHit> m_deathPending; // a defeating hit taken while a paired move holds the death back
    bool m_healthOut = false;                  // healthOut(): the dying reaction ended with the health out
    bool m_healthOutBegan = false;             // takeHealthOut(): healthOut() began and nobody has taken it
    Combatant* m_target = nullptr;             // the target kept (human +0xc8)
    Combatant* m_throwTarget = nullptr;        // the armed special's target for this update's cross + square
    Combatant* m_snapTarget = nullptr;         // what the snap's search found for this update's square (not the target)
    int m_connect = 72;            // the grab's front connecting clip: 72, or the strong grapple's 657 (649 in rage)
    int m_grabBase = 72;           // the grab's base id (record +0xb4): 72, the tackle's 5 or a strong grapple's id
    anim::Vec3 m_slide;            // a grab's alignment's slide velocity, m/s
    int m_slideUpdates = 0;        // updates of slide left
    TurnAndSlide m_steer;          // an attack start's turn and slide onto its target
    anim::Vec3 m_holdOffset;       // the attached victim's place in the grabber's frame
    float m_holdTurn = 0.0F;       // the attached victim's heading less the grabber's
    std::uint32_t m_lastClip = 0;  // the grabber's clip at the end of the last update
    float m_turnStep = 0.0F;       // the grabber's alignment turn per update, radians
    float m_victimTurnStep = 0.0F; // the victim's
    int m_turnUpdates = 0;         // updates of turn left
    float m_grabTurn = 0.0F;       // the grab's stick turn of the last update, radians
    int m_duckCounters = 0;        // the duck counters played
    int m_riseCounters = 0;        // the counters played from the rise
    int m_mountReversals = 0;      // mounts reversed from below (mountReversals())
    int m_hitsLanded = 0;
    int m_animSet = 0;                          // the anim set a held weapon applied (record +0x10's top)
    bool m_holdingObject = false;               // a world object in hand (setHoldingObject())
    bool m_hasSprayPaint = false;               // spray paint left (setSprayPaint())
    int m_sprays = 0;                           // sprays started since takeSprays()
    std::vector<int> m_strikes;                 // a player's struck hits' anim ids in the last update
    std::optional<double> m_objectTarget;       // the object square's object attack aims at
    std::optional<double> m_objectHit;          // the object an object attack struck this update
    std::vector<int> m_shapeStrikes;            // strikeContact()'s hits since the last update, for strikes()
    int m_shapeAttack = combat::anim_id::kNone; // the free attack playing that strikes through the shapes
    int m_damageDealt = 0;

    // The victim side.
    combat::Health m_health;
    Victim m_victim;
    std::optional<AttackNotice> m_notice;
    std::optional<GrabCatch> m_catch;
    std::optional<GrabCatch> m_grabbed;      // the grab holding the player, its grabber's numbers kept up to date
    std::optional<TargetState> m_holdState;  // held or mounted by a grabber that drives it (enterHold())
    std::optional<TargetState> m_brokenFrom; // the hold a placement broke, for its grabber (takeBrokenHold())
    GrabbedReport m_report;
    // The grabber driving this human's hold, as it last reported (heldInGrab()); used once by struggleInHold().
    struct HeldGrabber {
        combat::GrabberState grabber;
        bool fromRear = false;
    };
    std::optional<HeldGrabber> m_heldGrabber;
    GrabbedReport m_heldReport;                   // what struggleInHold() decided, until the grabber takes it
    std::optional<ReactionShake> m_reactionShake; // the last update's reaction's shake
    const Combatant* m_duckFoe = nullptr;         // the attacker that made the player duck (Human_GetFoe)
    std::uint32_t m_clipSeen = 0;                 // the clip playing at the end of the last update, and its time
    float m_clipTimeSeen = 0.0F;
    combat::CombatRandom m_grabbedRandom;
    combat::RepeatTracker m_repeat;   // halves the rage of a long run of one kind; the throw bonus
    std::vector<HumanSound> m_sounds; // takeSounds()
    std::string m_logName;            // setLogName(); empty: the default logName() gives
    int m_hitsTaken = 0;
    int m_hitsBlocked = 0;
    int m_hitsDucked = 0;
    int m_hitsArmoured = 0;
    int m_hitsShrugged = 0;
    int m_holdUnkept = 0;              // own updates held since the grabber last kept the hold (keepHold())
    std::uint64_t m_l1WindowEndMs = 0; // record +0xf4: L1's release window's end
    std::optional<std::uint32_t> m_stealthKillClip; // the stealth kill's clip while it plays (startStealthKill())
    std::uint64_t m_busyUntilMs = 0;                // record +0x108: busyUntilMs()
    std::optional<std::uint64_t> m_busyReadAs;      // readBusyUntilAs(): what busyUntilMs() reads while event 1 is sent
    // The flags, together so the class packs.
    bool m_player = true;                  // FighterProfile::player
    bool m_bossClass = false;              // FighterProfile::bossClass
    bool m_warriorBrain = false;           // setWarriorBrain(): brain type 3
    bool m_l1Held = false;                 // L1 held this update
    bool m_stanceOn = false;               // a player's fight stance (record +0x00 0x1)
    bool m_stanceEntered = false;          // enterStance() ran since takeStanceEntered(): the hiding ends
    bool m_lockOn = false;                 // a player's lock (0x4) and lock-on movement (Human_FightStanceMove)
    bool m_l1Lock = false;                 // L1's lock bit (0x8)
    bool m_lockBlocked = false;            // setLockBlocked(): hidden, the target does not lock
    const Combatant* m_aiStance = nullptr; // setAiStance(): the fight goal's stance round this target
    bool m_lockMoveFree = false;           // locked, but a throw put him on the free movement (0x00240e38)
    bool m_tacklePending = false;          // the tackle's intro plays; the victim reacts when its hit clip starts
    bool m_mountPending = false;           // the grab's mount (118) or the tackle plays; the mounter is seated at 210
    bool m_groundMount = false;        // this update's circle found its human lying where it mounts him (m_candidate)
    bool m_groundMountLanding = false; // the grounded mount's clip plays; its end is tested at 210
    int m_seatUpdates = 0;             // the updates of the seat's slide left; the victim is attached when it ends
    bool m_mugOnTarget = false;
    bool m_rear = false;     // the hold is from the victim's rear
    bool m_rearHeld = false; // held: its grabber holds it from its rear in a grab (setRearHeld())
    PairStage m_pair = PairStage::None;
    bool m_reacting = false;         // a hit's reaction (or an escape, a let-go) holds the player until it is over
    bool m_justCaught = false;       // the grab caught the player this update
    bool m_holdAttached = false;     // placed by that grabber each update
    bool m_rageStarted = false;      // rage started in the last update
    bool m_counterAsked = false;     // the duck's counter was asked for (record +0x14 = 0xe)
    bool m_riseCounterAsked = false; // the counter was asked for from the rise, with no target in reach yet
    bool m_counterPressed = false;   // command 3 pressed on the last update while free to counter (an AI's)
    bool m_hitReactionsOff = false;  // human +0xe0 0x800
};

} // namespace coney::human
