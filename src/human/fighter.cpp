// SPDX-License-Identifier: GPL-3.0-or-later
#include "human/fighter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "animation/anim_task.h"
#include "combat/ai_counter.h"
#include "combat/anim_ids.h"
#include "combat/attack_target.h"
#include "combat/combat_tuning.h"
#include "combat/grab.h"
#include "combat/lock_on.h"
#include "combat/rage_awards.h"
#include "combat/rage_enter.h"
#include "combat/reactions.h"
#include "combat/revive.h"
#include "combat/tandem.h"
#include "core/pad.h"
#include "human/fighter_clips.h"
#include "human/strike_shapes.h"
#include "world_objects/props.h"

namespace coney::human {

namespace {

namespace id = combat::anim_id;

constexpr float kDegrees = std::numbers::pi_v<float> / 180.0F;
// A hit is one step stronger in its sound with these Anim Range flags, or from this anim id (`Hit_ResolveBlock`).
constexpr std::uint16_t kStrongerHitFlags = 0x600;
constexpr int kStrongerHitAnim = 11;
// The record bits of the run attack, the charge and the dive: a strike with them also sounds as body on body.
constexpr std::uint32_t kChargeFlags = 0x1400000;

// Whether a player's attack `animId` enters the fight stance: its original start calls `Player_EnterStance`
// (`0x00280068`). A grab, tackle, mount, miss or tandem does not come here (enterStanceForHold() enters it). The charge
// (Player_Charge), the walk and run attacks 23 and 24 and the armed run sweep 501 (Player_StartCharge), the specials
// 653 and 645 and their rear ids (Player_Special and Player_SpecialAttack, 0x00287730 and 0x00263c90), the spray 664,
// rage's start 643 (Player_TryStartRage) and a held object's throws (sets 4-6, Player_CrossWithWeapon 0x002880d8) do
// not. Nor do square's solo 22 and the armed special's throw of a melee weapon (Player_ThrowMeleeWeapon), which plays
// through playMeleeThrow(), not here (docs/research/combat-targets.md#fight-stance).
// @coney-only a list of the attack starts that call Player_EnterStance; the original makes the call in each start
bool attackEntersStance(int animId) {
    switch (animId) {
    case id::kRunningAttackCharge:
    case id::kAttackFromWalk:
    case id::kAttackFromRun:
    case id::kArmedAttackFromRun:
    case id::kSpecial:
    case id::kSpecialRear:
    case id::kSpecialRage:
    case id::kSpecialRageRear:
    case id::kSpraySpecial:
    case id::kRageStart:
    case id::kOneHandedThrow:
    case id::kOneHandedThrowFromWalk:
    case id::kOneHandedThrowFromRun:
    case id::kBarrelThrow:
    case id::kBarrelThrowFromWalk:
    case id::kBarrelThrowFromRun:
    case id::kGhettoThrow:
    case id::kGhettoThrowFromWalk:
    case id::kGhettoThrowFromRun:
        return false;
    default:
        return true;
    }
}

// Whether `animId` is a moving attack, after which the run may go on.
// @coney-only Coney's grouping of the run attacks, for the animator's holds and the run resumed after them
bool isMovingAttack(int animId) {
    return animId == id::kRunningAttackCharge || animId == id::kRunningAttackDive || animId == id::kAttackFromRun ||
           animId == id::kArmedAttackFromRun;
}

// Whether `clip` switches a strike shape on (one bone's, or all of them): its attack strikes through the shapes.
// @coney-only a test over the clip's events, for Coney's strike-shape attacks
bool switchesStrikeShapes(const anim::AnimClip& clip) {
    return std::ranges::any_of(clip.events, [](const anim::ClipEvent& event) {
        return event.type == kEventStrikeOn || event.type == kEventStrikeAllOn;
    });
}

// The horizontal distance between two points.
// @coney-only a maths helper
float flatDistance(const anim::Vec3& a, const anim::Vec3& b) { return std::hypot(b.x - a.x, b.y - a.y); }

// The character class whose damage from a Warrior is quartered: `bopp_bo`, the Boppers' boss.
constexpr int kQuarteredClass = 0x80;

// A quarter of `damage` as the original takes it, an arithmetic shift right by 2 (`sra`), which rounds down.
// @orig 0x00264bd8 Human_AddPendingDamage (unknown)
int quarterOf(int damage) { return damage >= 0 ? damage / 4 : -((-damage + 3) / 4); }

} // namespace

Fighter::Fighter(const combat::AnimRangeList* ranges, std::uint32_t seed, const FighterProfile& profile)
    : m_ranges(ranges), m_flags(profile.player ? flag::kPlayerFlags : 0),
      m_combat(ranges, 0, seed, profile.powerClass.powerMax, profile.powerClass.refillPerSecond, profile.rage),
      m_health(profile.health > 0 ? profile.health : kPlayerHealth), m_victim(profile.powerClass, seed),
      m_grabbedRandom(seed + 1U), m_player(profile.player), m_bossClass(profile.bossClass) {}

/// The fighter's name in the run log, or `player` or `human` before anyone names it.
/// @coney-only a name for Coney's run log (docs/guides/run-log.md)
const std::string& Fighter::logName() const {
    static const std::string kPlayer = "player";
    static const std::string kHuman = "human";
    if (!m_logName.empty()) {
        return m_logName;
    }
    return m_player ? kPlayer : kHuman;
}

// Human_IsBusy's state word and "out" state, as Coney's combat states; the stealth kill's clip stands for the killer's
// +0x08 bit 1 (Attack_StartPaired 0x00262ac8). The airborne and +0x08 tests are the locomotion gate's (stickBusy), and
// the pad lock (+0x1e) is not ported (#1011). A stand-in for those state bits.
bool Fighter::holdsMovement(const HumanAnimator& animator) const {
    return m_combat.blocking() || m_combat.mode() != combat::CombatMode::Free || grabbed() || m_holdState.has_value() ||
           m_tandemRole != TandemRole::None || m_stealthKillClip.has_value() || helpless(animator);
}

anim::Vec3 Fighter::takeSlide() {
    if (m_slideUpdates <= 0) {
        return {};
    }
    --m_slideUpdates;
    return m_slide;
}

float Fighter::reachOf(int animId) const {
    const float far = m_ranges != nullptr && animId >= 0 ? m_ranges->farRange(static_cast<std::size_t>(animId)) : 0.0F;
    return far > 0.0F ? far : kDefaultStrikeReach;
}

Combatant* Fighter::inFront(const FighterInput& input, float range, bool grounded, float offset) const {
    // Those in reach and ahead filed in a search's list, and the sort's first taken, as the searches pick.
    combat::TargetList<Combatant*> listed;
    const anim::Vec3 ahead = facing(input.heading + offset);
    for (Combatant* target : targetsWithin(input, range)) {
        const bool fightable =
            target->state() == TargetState::Standing || (grounded && target->state() == TargetState::Grounded);
        if (!fightable) {
            continue;
        }
        const anim::Vec3 to = anim::subtract(target->position(), input.position);
        if (std::hypot(to.x, to.y) <= range && (to.x * ahead.x) + (to.y * ahead.y) >= 0.0F &&
            !listed.add(target, combat::targetKey(input.position, target->position()))) {
            break;
        }
    }
    return listed.first(nullptr);
}

namespace {

// Whether `target` may be an attack's target: standing, with health left, targetable and at most 2 m above or below
// `from` (the enemy filters `0x00279410` / `0x00279568`; the gang test is the targets list's). With `down`, one knocked
// down with health left counts too: the wide filter (`TargetFilter_Wide` `0x002796a0`) skips only the knocked out
// (state `0x100000000`), not the down, which is how square finds a downed human for the grounded strike 193
// (docs/research/combat-targets.md#targeting).
// @orig 0x0027a6c0 Player_PickTarget (unknown)
// @orig 0x0027a4b0 Player_FindAttackTarget (unknown)
// @orig 0x0027b058 Attack_FindNearestInReach (unknown)
bool fightable(const Combatant& target, const anim::Vec3& from, bool down = false) {
    const bool state = target.state() == TargetState::Standing || (down && target.state() == TargetState::Grounded);
    return state && !target.health().depleted() && target.targetable() &&
           std::fabs(target.position().z - from.z) <= kPickHeight;
}

// The nearest fightable target of `input` within `reach` and, when `cone` is above 0, within `cone` degrees of the
// heading `along`, a downed one too with `down`, across the ground (**Coney stand-in**, #1396); null for none. Those
// the filter takes are filed in the search's list, up to 32, and the sort's first is taken.
// @orig 0x0027a6c0 Player_PickTarget (unknown)
// @orig 0x0027a4b0 Player_FindAttackTarget (unknown)
Combatant* nearestFightable(const FighterInput& input, float along, float reach, float cone, bool down = false) {
    combat::TargetList<Combatant*> listed;
    for (Combatant* target : targetsWithin(input, reach)) {
        if (!fightable(*target, input.position, down)) {
            continue;
        }
        const anim::Vec3 to = anim::subtract(target->position(), input.position);
        const float off = std::fabs(wrapAngle(headingOf(to) - along));
        if (std::hypot(to.x, to.y) <= reach && (cone <= 0.0F || off <= cone * kDegrees) &&
            !listed.add(target, combat::targetKey(input.position, target->position()))) {
            break;
        }
    }
    return listed.first(nullptr);
}

// The nearest of `input.objects` of `kind` between `nearest` and `reach` metres that `accepts` takes, or null: one
// object list's search with its filter, up to 32 filed, then the sort by distance and its first. The lists skip what
// lies nearer than record `+0xd8` (`nearest`: 0 for the pick and the attack search, the attack's reach for the
// charge's and the dive's). The pick's car pass is keyed by its aim point's y, not by distance: `SortRecordsByKey`
// `0x00386920` sorts the 32-byte records of `CarManager_FindTarget` `0x0038e860` by their float at `+0x04`, the aim
// point's y (the squared distance at `+0x14` is not read), so of cars the one aimed at the lowest y comes first.
// @orig 0x0027a6c0 Player_PickTarget (unknown)
// @orig 0x0027a4b0 Player_FindAttackTarget (unknown)
// @orig 0x0027b058 Attack_FindNearestInReach (unknown)
template <typename Accepts>
const ObjectTarget* nearestObject(const FighterInput& input, ObjectKind kind, float nearest, float reach,
                                  const Accepts& accepts) {
    combat::TargetList<const ObjectTarget*> listed;
    for (const ObjectTarget& object : input.objects) {
        if (object.kind != kind || !accepts(object)) {
            continue;
        }
        // **Coney stand-in** (#1396): across the ground, where the original measures in 3D (run r-20261114-pick-
        // object-distance-3d), until the object attack's approach is built (combat-targets.md#searches-coney).
        const anim::Vec3 to = anim::subtract(object.point, input.position);
        const float distance = std::hypot(to.x, to.y);
        const float key = kind == ObjectKind::Car ? object.point.y : combat::targetKey(input.position, object.point);
        if (distance >= nearest && distance <= reach && !listed.add(&object, key)) {
            break;
        }
    }
    return listed.first(nullptr);
}

// The current human target a search keeps when nothing is found: among the targets (**Coney stand-in** for a handle
// that resolves) and within `range` across the ground (stand-in, #1396: Object_Distance is 3D), whatever his state.
// @orig 0x0027a6c0 Player_PickTarget (unknown)
// @orig 0x0027a4b0 Player_FindAttackTarget (unknown)
Combatant* keptTarget(const FighterInput& input, const Combatant* current, float range) {
    if (current == nullptr || flatDistance(input.position, current->position()) > range) {
        return nullptr;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): the targets hold this very pointer
    return targetListed(input, current) ? const_cast<Combatant*>(current) : nullptr;
}

// An object target kept when nothing is found: no car, a body, `range` across the ground (**Coney stand-in**, #1396).
// @orig 0x0027a6c0 Player_PickTarget (unknown)
// @orig 0x0027a4b0 Player_FindAttackTarget (unknown)
const ObjectTarget* keptObject(const FighterInput& input, const ObjectTarget* current, float range) {
    if (current == nullptr || current->kind == ObjectKind::Car || !current->hasBody ||
        flatDistance(input.position, current->point) > range) {
        return nullptr;
    }
    return current;
}

// The heading a search runs along: the stick's when it is pushed (its angle is positive to the right, headings grow to
// the left), else the facing turned by `offset`.
// @orig 0x0027a6c0 Player_PickTarget (unknown)
// @orig 0x0027a4b0 Player_FindAttackTarget (unknown)
// @orig 0x0027b058 Attack_FindNearestInReach (unknown)
float aimHeading(const FighterInput& input, float offset) {
    return input.stick.magnitude() > kPickStick ? input.heading - (input.stick.angleDegrees() * kDegrees)
                                                : wrapAngle(input.heading + offset);
}

// The input with no objects: L1's and the counters' stand-in picks (pickTarget()) search the humans only, as the
// original's L1 and counter searches (0x0027b2a8, `Player_FindCounterTarget` 0x0027ac30) have no object or pane pass.
// @coney-only the input of the stand-in picks of L1 and the counters, which have no search of their own here
FighterInput humansOnly(const FighterInput& input) {
    FighterInput only = input;
    only.objects = {};
    return only;
}

// Whether `point` lies within `cone` degrees of the aim `along` and 2 m above or below `from`: the filters' angle
// (`Target_AngleFromAimHeading` 0x002790a8) and height (`0x00510970`) tests.
// @orig 0x0027a120 Target_ObjectFilter (unknown)
// @orig 0x0027a070 Target_GlassFilter (unknown)
bool inConeAndHeight(anim::Vec3 point, anim::Vec3 from, float along, float cone) {
    if (std::fabs(wrapAngle(headingOf(anim::subtract(point, from)) - along)) > cone * kDegrees) {
        return false;
    }
    return std::fabs(point.z - from.z) <= kPickHeight;
}

} // namespace

bool objectTargetable(const ObjectTarget& object, anim::Vec3 from, float along, float cone) {
    // A body (the object query), then the angle and the height, then a world object whose body is a strike target.
    if (!object.hasBody || !inConeAndHeight(object.point, from, along, cone)) {
        return false;
    }
    return object.kind == ObjectKind::WorldObject && world_objects::isStrikeTarget(object.bodyFlags);
}

bool glassTargetable(const ObjectTarget& pane, anim::Vec3 from, float along, float cone) {
    // A body, then the angle and the height; a pane needs no strike-target body.
    return pane.hasBody && inConeAndHeight(pane.point, from, along, cone);
}

Combatant* Fighter::pickTarget(const FighterInput& input, float range, const Combatant* current) {
    // The pick seen as a human: an object found is no human (`Human_GetTarget` after `Human_SetTargetObject`).
    return pickTargetOrObject(input, range, current).human;
}

TargetPick Fighter::pickTargetOrObject(const FighterInput& input, float range, const Combatant* current,
                                       const ObjectTarget* currentObject) {
    const float along = aimHeading(input, 0.0F);
    // 1. An object target the object filter still takes is kept as it is; a human target is always searched for
    // again. **Coney stand-in**: the filter tests the wide cone and this update's aim, where the original reads the
    // cone and aim the last search left (docs/research/combat-targets.md#targets).
    if (currentObject != nullptr && objectTargetable(*currentObject, input.position, along, kObjectWideConeDegrees)) {
        return TargetPick{.object = currentObject};
    }
    const auto objectIn = [&input, along](float cone) {
        return [&input, along, cone](const ObjectTarget& object) {
            return objectTargetable(object, input.position, along, cone);
        };
    };
    const auto paneIn = [&input, along](const ObjectTarget& pane) {
        return glassTargetable(pane, input.position, along, kPickConeDegrees);
    };
    // 2. The enemies within range × 1.1 inside 54°.
    if (Combatant* found = nearestFightable(input, along, range * kPickConeScale, kPickConeDegrees); found != nullptr) {
        return TargetPick{.human = found};
    }
    // 3. A car the car pass took ends the search (the platform's carTargetable() is its 1 m and filter).
    const auto anyCar = [](const ObjectTarget& /*car*/) { return true; };
    if (const ObjectTarget* car =
            nearestObject(input, ObjectKind::Car, 0.0F, std::numeric_limits<float>::max(), anyCar);
        car != nullptr) {
        return TargetPick{.object = car};
    }
    // 4. The world objects within range inside 54°, then the panes.
    if (const ObjectTarget* found =
            nearestObject(input, ObjectKind::WorldObject, 0.0F, range, objectIn(kPickConeDegrees));
        found != nullptr) {
        return TargetPick{.object = found};
    }
    if (const ObjectTarget* found = nearestObject(input, ObjectKind::Glass, 0.0F, range, paneIn); found != nullptr) {
        return TargetPick{.object = found};
    }
    // 5. With no human target, the enemies within range × 0.9 at any angle.
    if (current == nullptr) {
        if (Combatant* found = nearestFightable(input, along, range * kPickAnyScale, 0.0F); found != nullptr) {
            return TargetPick{.human = found};
        }
    }
    // 6. The cone widens to 135°: the world objects within range × 0.8 inside it, then the humans within range × 0.7
    // at any angle, a downed one too.
    if (const ObjectTarget* found = nearestObject(input, ObjectKind::WorldObject, 0.0F, range * kPickObjectWideScale,
                                                  objectIn(kObjectWideConeDegrees));
        found != nullptr) {
        return TargetPick{.object = found};
    }
    if (Combatant* found = nearestFightable(input, along, range * kPickWideScale, 0.0F, true); found != nullptr) {
        return TargetPick{.human = found};
    }
    // 7. Nothing found: the target kept when no car, with a body, within range (**Coney stand-in**: objectTargetIn()).
    if (current != nullptr) {
        return TargetPick{.human = keptTarget(input, current, range)};
    }
    return TargetPick{.object = keptObject(input, currentObject, range)};
}

TargetPick Fighter::attackSearch(const FighterInput& input, float far, float along, const Combatant* current,
                                 const ObjectTarget* currentObject) {
    // The enemies at the far range inside 54°, then the world objects, then the panes; the first that finds any ends
    // the search.
    if (Combatant* found = nearestFightable(input, along, far, kPickConeDegrees); found != nullptr) {
        return TargetPick{.human = found};
    }
    const auto objectIn = [&input, along](const ObjectTarget& object) {
        return objectTargetable(object, input.position, along, kPickConeDegrees);
    };
    if (const ObjectTarget* found = nearestObject(input, ObjectKind::WorldObject, 0.0F, far, objectIn);
        found != nullptr) {
        return TargetPick{.object = found};
    }
    const auto paneIn = [&input, along](const ObjectTarget& pane) {
        return glassTargetable(pane, input.position, along, kPickConeDegrees);
    };
    if (const ObjectTarget* found = nearestObject(input, ObjectKind::Glass, 0.0F, far, paneIn); found != nullptr) {
        return TargetPick{.object = found};
    }
    // With no human target, the any-angle pass, then the wide one, which takes a downed human as well.
    if (current == nullptr) {
        if (Combatant* found = nearestFightable(input, along, far, 0.0F); found != nullptr) {
            return TargetPick{.human = found};
        }
        if (Combatant* found = nearestFightable(input, along, far, 0.0F, true); found != nullptr) {
            return TargetPick{.human = found};
        }
    }
    // Nothing found: the target kept as it is (**Coney stand-in**: an object target is only objectTargetIn()'s).
    if (current != nullptr) {
        return TargetPick{.human = keptTarget(input, current, std::numeric_limits<float>::max())};
    }
    return TargetPick{.object = keptObject(input, currentObject, std::numeric_limits<float>::max())};
}

TargetPick Fighter::reachSearch(const FighterInput& input, float nearest, float far) {
    const float along = aimHeading(input, 0.0F);
    // The standing enemies between the reach and the far range inside 54°, up to 32 filed, the sort's first taken.
    combat::TargetList<Combatant*> listed;
    for (Combatant* target : targetsWithin(input, far)) {
        if (!fightable(*target, input.position)) {
            continue;
        }
        const anim::Vec3 to = anim::subtract(target->position(), input.position);
        const float distance = std::hypot(to.x, to.y); // **Coney stand-in** (#1396): the original's list is in 3D
        const float off = std::fabs(wrapAngle(headingOf(to) - along));
        if (distance >= nearest && distance <= far && off <= kPickConeDegrees * kDegrees &&
            !listed.add(target, combat::targetKey(input.position, target->position()))) {
            break;
        }
    }
    if (Combatant* found = listed.first(nullptr); found != nullptr) {
        return TargetPick{.human = found};
    }
    // Then the world objects, then the panes, in the same band and cone.
    const auto objectIn = [&input, along](const ObjectTarget& object) {
        return objectTargetable(object, input.position, along, kPickConeDegrees);
    };
    if (const ObjectTarget* object = nearestObject(input, ObjectKind::WorldObject, nearest, far, objectIn);
        object != nullptr) {
        return TargetPick{.object = object};
    }
    const auto paneIn = [&input, along](const ObjectTarget& pane) {
        return glassTargetable(pane, input.position, along, kPickConeDegrees);
    };
    return TargetPick{.object = nearestObject(input, ObjectKind::Glass, nearest, far, paneIn)};
}

const ObjectTarget* Fighter::objectTargetIn(const FighterInput& input) const {
    if (m_target != nullptr || !m_objectTarget.has_value()) {
        return nullptr;
    }
    const double handle = *m_objectTarget;
    const auto found =
        std::ranges::find_if(input.objects, [handle](const ObjectTarget& object) { return object.handle == handle; });
    return found != input.objects.end() ? &*found : nullptr;
}

TargetPick Fighter::pickThrowTarget(const FighterInput& input, float nearest, float range, bool humansOnly,
                                    std::uint32_t heldFlags, const Combatant* current,
                                    const ObjectTarget* currentObject) {
    const float along = aimHeading(input, 0.0F);
    // The standing enemies between `nearest` and `reach` inside `cone` degrees and `height` metres up or down, up to
    // 32 filed, and the sort's first.
    const auto nearestEnemy = [&input, along, nearest](float reach, float cone, float height) {
        combat::TargetList<Combatant*> listed;
        for (Combatant* target : targetsWithin(input, reach)) {
            if (target->state() != TargetState::Standing || target->health().depleted() || !target->targetable() ||
                std::fabs(target->position().z - input.position.z) > height) {
                continue;
            }
            // **Coney stand-in** (#1396): across the ground, where the original measures in 3D.
            const anim::Vec3 to = anim::subtract(target->position(), input.position);
            const float distance = std::hypot(to.x, to.y);
            const float off = std::fabs(wrapAngle(headingOf(to) - along));
            if (distance >= nearest && distance <= reach && off <= cone * kDegrees &&
                !listed.add(target, combat::targetKey(input.position, target->position()))) {
                break;
            }
        }
        return listed.first(nullptr);
    };
    // 1. Within the range inside the narrow cone, then within three quarters of it inside the wider one and higher.
    Combatant* found = nearestEnemy(range, kThrowConeDegrees, kPickHeight);
    if (found == nullptr) {
        found = nearestEnemy(range * kThrowWideScale, kPickConeDegrees, kThrowWideHeight);
    }
    if (found != nullptr) {
        return TargetPick{.human = found};
    }
    // 2. A pick that may take objects: the world objects within three quarters of the range inside 18°, then the panes
    // there inside 54°, or 27° on the move (a jog, or a free run or sprint).
    if (!humansOnly) {
        const bool free = heldFlags == 0;
        const bool moving =
            input.gait == Gait::Jog || ((input.gait == Gait::Run || input.gait == Gait::Sprint) && free);
        const float reach = range * kThrowWideScale;
        // **Coney stand-in**: the attack's object filter for `TargetFilter_ThrowObject` (not traced).
        const auto objectIn = [&input, along](const ObjectTarget& object) {
            return objectTargetable(object, input.position, along, kThrowObjectConeDegrees);
        };
        if (const ObjectTarget* object = nearestObject(input, ObjectKind::WorldObject, nearest, reach, objectIn);
            object != nullptr) {
            return TargetPick{.object = object};
        }
        const float paneCone = moving ? kThrowConeDegrees : kPickConeDegrees;
        const auto paneIn = [&input, along, paneCone](const ObjectTarget& pane) {
            return glassTargetable(pane, input.position, along, paneCone);
        };
        if (const ObjectTarget* pane = nearestObject(input, ObjectKind::Glass, nearest, reach, paneIn);
            pane != nullptr) {
            return TargetPick{.object = pane};
        }
    }
    // 3. Nothing found: the current target kept at any distance, with a body; a pick of humans only keeps a human.
    if (current != nullptr) {
        return TargetPick{.human = keptTarget(input, current, std::numeric_limits<float>::max())};
    }
    if (humansOnly) {
        return TargetPick{};
    }
    return TargetPick{.object = keptObject(input, currentObject, std::numeric_limits<float>::max())};
}

bool Fighter::armedSpecialTargetNear(const FighterInput& input, std::uint32_t heldFlags) {
    m_throwTarget = nullptr;
    // Only for a player whose cross + square reaches the melee throw's target test: not in an attack's phases, a melee
    // weapon in hand, the throw not forbidden.
    if (!m_player || input.command != combat::command::kCrossSquare ||
        (heldFlags & combat::kAttackRefusingPhases) != 0 || m_animSet < 1 || m_animSet > 3 ||
        hasFlag(flag::kNoThrowWeapon)) {
        return false;
    }
    // The counter search (**Coney stand-in** for `Player_FindCounterTarget`): an enemy within reach inside the cone, at
    // any angle with no target, else the target.
    const float along = aimHeading(input, 0.0F);
    Combatant* counter = nearestFightable(input, along, kThrowNearest, kPickConeDegrees);
    if (counter == nullptr && m_target == nullptr) {
        counter = nearestFightable(input, along, kThrowNearest, 0.0F);
    }
    if (counter == nullptr) {
        counter = keptTarget(input, m_target, std::numeric_limits<float>::max());
    }
    // One down or out (**Coney stand-in**: grounded or out of health) takes the throw's own pick of the humans instead;
    // the one chosen becomes the target.
    const bool down = counter != nullptr && (counter->state() == TargetState::Grounded || counter->health().depleted());
    Combatant* target = counter != nullptr && !down
                            ? counter
                            : pickThrowTarget(input, kThrowNearest, kThrowRange, true, heldFlags, m_target).human;
    m_throwTarget = target;
    // **Coney stand-in** (#1396): the distance across the ground, where `Object_Distance` measures in 3D.
    return target != nullptr && flatDistance(input.position, target->position()) <= kThrowNearest;
}

void Fighter::playMeleeThrow(int animId, const FighterInput& input, HumanAnimator& animator, float& heading) {
    m_steer.clear();
    // A player picks the target again, a world object or a pane too; the pick replaces the target.
    if (m_player) {
        const TargetPick pick = pickThrowTarget(input, kThrowNearest, kThrowRange, false, animator.flags(), m_target,
                                                objectTargetIn(input));
        m_target = pick.human;
        m_objectTarget = pick.object != nullptr ? std::optional<double>(pick.object->handle) : std::nullopt;
    }
    // With a target, he turns to face it by the clip's first event; no slide.
    const ObjectTarget* object = objectTargetIn(input);
    std::optional<anim::Vec3> at;
    if (m_target != nullptr) {
        at = m_target->position();
    } else if (object != nullptr) {
        at = object->point;
    }
    if (at.has_value()) {
        const anim::Vec3 to = anim::subtract(*at, input.position);
        if (std::hypot(to.x, to.y) > 1e-4F) {
            m_steer.turnToOver(heading, headingOf(to), timeToEvent(animId, animator));
        }
    }
    // **Coney stand-in**: the weapon's message 4 (its state 1) has no counterpart, as Coney keeps no melee weapon
    // state.
    // **Coney stand-in**: no aiming move style is ever on here, as the aim takes only a set 5 object.
    // **Coney stand-in**: the held object's anim set is not taken off here but follows the hand, which the release
    // empties (the play mode sets it each step).
    const auto clip = clips::one(clips::clipOf(animId));
    // **Coney stand-in**: the walking and running throws of sets 4 and 6 (506 / 552, 507 / 553) never come here; they
    // are Player_CrossWithWeapon's, which Coney plays as attacks (playAttack()).
    if (animId == id::kOneHandedThrowFromWalk || animId == id::kOneHandedThrowFromRun) {
        // On the move: at once, holding the run attack's bit, back to the human's own movement after it.
        animator.playCombat(clip, clips::kIdle, AnimState::Attack, kAttackFade, clips::kMovingAttackHolds);
    } else if (m_target != nullptr) {
        // Standing: blended in, holding 0x10, then the fight idle (record +0x18 = 0xb). **Coney stand-in**: the
        // animator's own blend stands for the 1/30 s blend-out task (0.1 s in a shadow) and the push sphere left on,
        // and 467's chain from 466 is set 5's, which never comes here.
        animator.playCombat(clip, kAnimFightIdle, AnimState::Attack, kMeleeThrowFade, clips::kMeleeThrowHolds);
    } else {
        // With nobody to face, the fight idle gives way to 389 and the idle, as at runtime.
        const std::array<std::uint32_t, 2> settle{clips::clipOf(animId), kAnimNormalFromFight};
        animator.playCombat(settle, clips::kIdle, AnimState::Attack, kMeleeThrowFade, clips::kMeleeThrowHolds);
    }
    // The target, when it is a human, hears of the throw.
    if (m_target != nullptr) {
        m_target->announceAttack(input.position);
    }
}

Combatant* Fighter::findAttackTarget(const FighterInput& input, int farId) const {
    // The search's aim is the stick's, else the facing turned to the id's direction; an object or a pane found is no
    // human.
    return attackSearch(input, reachOf(farId), aimHeading(input, attackDirection(farId)), m_target,
                        objectTargetIn(input))
        .human;
}

Combatant* Fighter::attackTargetOf(int animId, const FighterInput& input, bool chainStep) const {
    // The spray searches afresh at its own far range, whatever is in hand (`Player_Special`'s
    // `Player_FindAttackTarget(h, 664)`, docs/research/combat-targets.md#targeting). An object or a pane its passes
    // find between the human ones makes the spray play at no one (`Object_AsHuman` gives null).
    if (animId == id::kSpraySpecial) {
        return findAttackTarget(input, id::kSpraySpecial);
    }
    const bool cross = !chainStep && input.command == combat::command::kCrossLongHold;
    const bool armed = m_animSet >= 1 && m_animSet <= 3;
    const combat::AttackTarget how = combat::attackTarget(animId, cross, armed, chainStep, lockTarget() != nullptr);
    switch (how.search) {
    case combat::TargetSearch::KeepCurrent: {
        // A player re-picks with none, or with one beyond 3 m; a human no player controls keeps what it has.
        const bool repick = m_target == nullptr ||
                            (m_player && flatDistance(input.position, m_target->position()) > combat::kKeepTargetRange);
        if (!repick) {
            return keptTarget(input, m_target, std::numeric_limits<float>::max());
        }
        return pickTarget(input, how.range, m_target);
    }
    case combat::TargetSearch::Pick:
        return pickTarget(input, how.range, m_target);
    case combat::TargetSearch::FindAttack:
        return findAttackTarget(input, how.farId);
    case combat::TargetSearch::Snap:
        break;
    }
    return nullptr;
}

const Combatant* Fighter::lockTarget() const {
    // A player's lock-on movement runs while he is locked, unless a throw put him on the free one.
    if (m_player) {
        return m_lockOn && !m_lockMoveFree ? m_target : nullptr;
    }
    if (m_lockBlocked) {
        return nullptr;
    }
    // The fight goal's stance walks round its man whatever the distance; otherwise the lock-on settings decide.
    if (m_aiStance != nullptr) {
        return m_aiStance;
    }
    return combat::lockedOn(combat::combatTuning(), m_target != nullptr, m_l1Held) ? m_target : nullptr;
}

bool Fighter::inFightStance() const { return m_player ? m_stanceOn : lockTarget() != nullptr; }

void Fighter::update(const FighterInput& input, HumanAnimator& animator, float& heading) {
    // The strikes reported are the strike test's of this update's state pass, then this update's own.
    m_strikes = std::exchange(m_shapeStrikes, {});
    m_objectHit.reset();
    const combat::CombatTuning& tuning = combat::combatTuning();
    const combat::CombatMode before = m_combat.mode();
    m_report = GrabbedReport{};
    m_reactionShake.reset();
    m_rageStarted = false;
    m_l1Held = (input.buttons & pad::kL1) != 0;
    m_counterPressed = false;
    // The flags the meters follow: a locked rage meter, tireless power. A demi-god at or below its health floor is a
    // god from now on (0x00256f28).
    m_combat.rage().setLocked(hasFlag(flag::kRageLocked), input.nowMs);
    m_combat.power().setUnlimited(hasFlag(flag::kTireless));
    if (hasFlag(flag::kDemiGod) && m_health.fraction() <= tuning.healthFloor) {
        setFlag(flag::kGod, true);
    }
    // The power meter's maximum follows the hurt state; the throw bonus lasts only while grabbing from the front or
    // throwing.
    m_combat.power().setHurt(hurt(), m_victim.powerClass().hurtPowerFactor);
    const bool frontGrab = m_combat.mode() == combat::CombatMode::Grabbing && !m_rear;
    if (!frontGrab && !clips::isThrow(static_cast<int>(animator.animId()))) {
        m_repeat.resetBonus();
    }
    // 1. The victim's side first, as the original applies the pending damage before the actions: a grab caught on
    // the player, a warning, the update's hit, then the reaction's timers. A hold whose grabber has stopped driving it
    // frees this human; a hold this human drives is kept for its victim.
    // A tandem's victim stays in the hold after his grabber lets go, until his own end clip is over.
    if (m_holdState.has_value() && m_tandemRole != TandemRole::Victim && ++m_holdUnkept >= kHoldLostUpdates) {
        freeFromLostGrabber(animator);
    }
    dropLostHold(input, animator);
    if (m_held != nullptr) {
        m_held->keepHold();
        // What the victim did in its last update: its struggle's cost, a move to play, an escape.
        applyHeldReport(m_held->takeGrabbedReport(), input, animator);
        // A tandem started on the victim this one holds attached: the grabber joins with its side.
        if (m_held != nullptr && m_pair == PairStage::Attached && m_tandemRole == TandemRole::None) {
            if (const std::optional<int> base = m_held->takeTandemRequest(); base.has_value()) {
                joinTandem(*base, animator);
            }
        }
    }
    if (m_catch.has_value()) {
        startGrabbed(input, animator);
    }
    // A tandem's moments come before the hits, so the victim's intro-end damage lands on the update it ends.
    if (m_tandemRole != TandemRole::None) {
        followTandem(input, animator);
    }
    takeNotice(input, animator);
    takePending(input, animator);
    // A lethal hit held back while a paired clip held 0xc12200: the death plays once the flags have dropped.
    if (m_deathPending.has_value() && (animator.flags() & combat::kTandemRefusingHeld) == 0) {
        dieNow(*m_deathPending, input, animator);
    }
    // The counter from the rise comes before the ground's update would skip the dispatcher: a counter played frees
    // the player, and the dispatcher takes no command this update (as for the duck's).
    bool riseCountered = false;
    // Out of health, the knock-out comes the update the dying clip has ended and the ground's loop plays
    // (`Human_PlayDeathReaction` 0x00267a00 gives the chain's last clip `Human_OnHealthOut` as its end callback); a
    // lethal hit held back plays its paired clip first. With health back, it is over (healthOut()).
    if (!m_health.depleted()) {
        m_healthOut = false;
        m_healthOutBegan = false;
    } else if (!m_deathPending.has_value() && !animator.drivingClipPlaying()) {
        // `Human_OnHealthOut` runs once, on the update the health out begins (takeHealthOut()).
        m_healthOutBegan = m_healthOutBegan || !m_healthOut;
        m_healthOut = true;
    }
    bool reacting = stepVictim(input, animator);
    if (reacting) {
        // The counters' stand-in pick searches the humans only (humansOnly()).
        riseCountered = riseCounter(humansOnly(input), animator);
        reacting = !riseCountered;
    } else {
        m_riseCounterAsked = false;
    }
    // An AI's counter press (command 3) is kept for the grabber or tackler whose intro it answers. A tackle holds its
    // victim from the intro's start (Coney's stand-in), so a human held only that way may still press it.
    const bool waitingForTackle = m_holdState == TargetState::Held && !m_holdAttached;
    m_counterPressed = !m_player && input.command == combat::command::kR1Pressed &&
                       combat::aiCounterAllowed(combat::AiCounterSide{
                           .padControlled = false,
                           .standing = !reacting && !grabbed() && m_held == nullptr && !m_victim.grounded() &&
                                       (!m_holdState.has_value() || waitingForTackle),
                           .phaseFlags = animator.flags(),
                           .holdingObject = m_animSet != 0,
                           .hurt = hurt()});
    const bool cannotAct = reacting || grabbed() || m_holdState.has_value();
    if (cannotAct) {
        // Only the meters run; a held player struggles.
        m_last = m_combat.update(combatInput(input, animator, true), tuning);
        if (grabbed()) {
            updateGrabbed(input, animator);
        } else if (m_holdState == TargetState::Held) {
            struggleInHold(input, animator);
        } else if (m_holdState == TargetState::Mounted) {
            struggleInMount(input, animator);
        }
        noteClip(animator);
        return;
    }

    // 2. A grab or tackle of this human's own that the victim's counter answered ends here.
    if (answerCounter(input, animator, heading)) {
        noteClip(animator);
        return;
    }

    // 3. A grab's alignment turns, then its pair's moments as the grabber's clips change; a stealth kill's end.
    stepAlignment(heading);
    followPairClips(input, animator, heading);
    followStealthKill(animator);

    // 4. A player's stance and target, then the L1 handlers, before his commands (`Player_UpdateActions` `0x0027c120`
    // runs `Player_UpdateStanceOrIdle` just ahead of them); the duck's counter takes a square or cross in its window;
    // then the dispatcher decides, and the fighter plays what it decided. **Coney's choice**: the original skips the
    // stance update and the L1 handlers on an update where `Player_BufferChain` (`0x00280630`) takes a chain press or
    // starts the chained attack; Coney's chain runs inside the dispatcher after them (PlayerCombat::update()), so on
    // that update they run too, at most one update apart from the original.
    // While a throw or a grab's power move plays (state 0x1000, `Human_IsThrowing` `0x002239e0`) the dispatcher runs
    // `Player_UpdatePowerMove` (`0x0027df38`) in their place.
    const bool powerMove = clips::isThrow(static_cast<int>(animator.animId())) ||
                           (m_combat.mode() == combat::CombatMode::Grabbing && m_combat.powerMove() != id::kNone);
    if (m_player && !powerMove) {
        updateStance(input, animator.flags());
        // L1's stand-in pick searches the humans only (humansOnly()).
        updateL1(humansOnly(input), animator.flags());
    }
    combat::CombatInput in = combatInput(input, animator, false);
    // **Coney's stand-in** (#683): the duck's counter runs after the warnings and the pending hit (takeNotice(),
    // takePending()); Human_UpdateActions handles the request 0xe (0x002550f4) before them (0x00255218, 0x00255338)
    // and returns once Block_DuckCounter has played, so a counter and a hit on one update land in the other order.
    if (riseCountered || duckCounter(humansOnly(input), animator)) {
        in.command = combat::command::kNone;
    }
    // Hidden, L1's bit makes square, cross and circle the stealth kill's test (Player_UpdateActionsHidden 0x0027e040),
    // which uses the press whether or not the kill starts. **Coney's choice**: while the kill's clip plays the killer
    // takes no command, as for the tandem's clips.
    if (m_player && !powerMove && tryStealthKill(input, animator, heading)) {
        in.command = combat::command::kNone;
    }
    if (m_stealthKillClip.has_value()) {
        in.command = combat::command::kNone;
        // The killer is a paired move's attacker (state 0x1000, set by Grab_BreakOnHit 0x0022b960 from
        // Attack_StartPaired 0x00262ac8), so Human_UpdateDown 0x00256a60 neither refills his power meter nor counts
        // the kill's time toward the next refill (stealth.md#stealth-kill; run r-20261119-stealth-kill-power: 300 for
        // the kill's 52 updates).
        m_combat.power().hold(input.nowMs);
    }

    // **Coney's choice**: the attacker and the grabber take no command until their tandem clips are over (the
    // dispatcher's phase gate does not hold 0x800000, and what keeps the original's tandem whole is not traced).
    if (m_tandemRole != TandemRole::None) {
        in.command = combat::command::kNone;
    }
    const combat::CombatOutput out = m_combat.update(in, tuning);
    m_last = out;
    playDecisions(out, before, input, animator, heading);

    // 5. The tackle's hit, then the attack's.
    if (m_tacklePending && m_held != nullptr &&
        (animator.animId() == clips::kTackleHit || animator.animId() == clips::kMountingIdle)) {
        mountVictim(animator);
    }
    if (m_seatUpdates > 0 && m_held != nullptr) {
        --m_seatUpdates;
        if (m_seatUpdates == 0) {
            attachSeat(input, heading);
        }
    }
    if (m_mountPending && m_held != nullptr && animator.animId() == clips::kMountingIdle) {
        seatMount(input, animator, heading);
    }
    // The grounded mount's clip has ended (210 plays): the victim's chance to get out as it lands. A mount that ended
    // another way first has nothing to test.
    if (m_held == nullptr || m_combat.mode() != combat::CombatMode::Tackling) {
        m_groundMountLanding = false;
    }
    if (m_groundMountLanding && m_held != nullptr && animator.animId() == clips::kMountingIdle) {
        endGroundedMountClip(input, animator);
    }
    // An attack's hit; on a body with strike shapes a free attack lands through them instead (landHit()).
    if (out.hitAnim != id::kNone) {
        if ((out.hitAnim == id::kBreakObjectLow || out.hitAnim == id::kBreakObjectMid) && m_objectTarget) {
            m_objectHit = std::exchange(m_objectTarget, std::nullopt);
        } else {
            landHit(out.hitAnim, out.hitDamage, input, animator);
        }
    }

    // 6. A hold ends when the victim has no health left; a mount whose power meter is empty breaks as circle's
    // break does, 246 / 247 (`Human_UpdateMeters` 0x002562d0 calls `Mount_GetOff` on a tackling human at 0 power while
    // the victim has health above its +0x118, docs/research/combat-reactions.md#ground-escape). Coney stand-in: the
    // +0x118 test is read as the victim having health left (the branch above lets go of one with none).
    const combat::CombatMode mode = m_combat.mode();
    const bool holding = mode == combat::CombatMode::Grabbing || mode == combat::CombatMode::Tackling ||
                         mode == combat::CombatMode::Mugging;
    if (holding && m_held != nullptr && m_held->health().depleted()) {
        releaseHold(animator, false);
    } else if (mode == combat::CombatMode::Tackling && m_held != nullptr && m_combat.power().value() == 0 &&
               !m_tacklePending) {
        getOffMount(animator);
    }
    // 7. A spin the dispatcher started lets go of the offset; an attached victim follows the grabber: its transform
    // times the stored offset. Then the target is kept or dropped.
    detachForSpin(animator);
    if (m_pair == PairStage::Attached && m_held != nullptr) {
        placeAttached(input, heading);
        // The victim hears the grabber's numbers, for its struggle next update (a grab, not the mugging).
        const bool grabbing = m_combat.mode() == combat::CombatMode::Grabbing;
        if (grabbing) {
            m_held->heldInGrab(grabberState(), m_rear);
        }
        // And the hold's side: a grab from its rear (state 0x20) is what a tandem starts at.
        m_held->holdSide(grabbing && m_rear);
    }
    // A mounted victim hears the mounter's numbers from the moment the mount links them, attached or not
    // (Player_UpdateTackled reads them through the link; its own clips decide what it may do).
    if (m_held != nullptr && m_combat.mode() == combat::CombatMode::Tackling &&
        m_held->state() == TargetState::Mounted) {
        m_held->heldInGrab(grabberState(), false);
    }
    if (!m_player) {
        trackTarget(input);
    }
    noteClip(animator);
}

void Fighter::noteClip(const HumanAnimator& animator) {
    m_lastClip = animator.animId();
    // Once another clip has taken the top, the attack's shapes are no longer its.
    if (m_shapeAttack != id::kNone && m_lastClip != clips::clipOf(m_shapeAttack)) {
        m_shapeAttack = id::kNone;
    }
    m_clipSeen = m_lastClip;
    const anim::AnimTask* top = animator.tasks().top();
    m_clipTimeSeen = top != nullptr ? top->time() : 0.0F;
}

combat::CombatInput Fighter::combatInput(const FighterInput& input, const HumanAnimator& animator, bool helpless) {
    const combat::CombatTuning& tuning = combat::combatTuning();
    combat::CombatInput in;
    in.command = input.command;
    in.buttons = input.buttons;
    in.stick = input.stick;
    in.padStick = input.padStick;
    in.gait = input.gait;
    in.nowMs = input.nowMs;
    in.helpless = helpless;
    in.animSet = m_animSet;
    in.holdingObject = m_holdingObject;
    in.player = m_player;
    in.padControlled = input.padControlled;
    in.hasSprayPaint = m_hasSprayPaint;
    in.fightStance = inFightStance();
    in.noThrowWeapon = hasFlag(flag::kNoThrowWeapon);
    in.throwAiming = input.throwAiming;
    m_snapTarget = nullptr;
    m_wallThrow.reset();
    if (helpless) {
        return in;
    }
    // Cross + square with a melee weapon: the armed special's target, and whether it is too near to throw at.
    in.throwTargetNear = armedSpecialTargetNear(input, animator.flags());
    // Circle in a grab with the stick out throws: into a wall within the side's reach, the wall throw. Circle is its
    // press, tap or hold (`PlayerCmd_IsCircleAny`): an AI's throw is the tap.
    const bool circle = input.command == combat::command::kCirclePressed ||
                        input.command == combat::command::kCircleTapped ||
                        input.command == combat::command::kCircleHeld;
    if (m_combat.mode() == combat::CombatMode::Grabbing && circle) {
        m_wallThrow = wallThrow(input);
        in.wallInReach = m_wallThrow.has_value();
    }
    // Square's target decides the grounded strike: the current target in the stance within 3 m, else a fresh
    // Player_PickTarget (2.0 m, 2.5 m armed), whose wide pass finds a downed human at any angle when no standing one
    // is near (docs/research/combat-targets.md#targeting). A standing human picked first takes the plain attack.
    const bool keep = in.fightStance && m_target != nullptr &&
                      flatDistance(input.position, m_target->position()) <= combat::kKeepTargetRange;
    const bool armed = m_animSet >= 1 && m_animSet <= 3;
    const TargetPick picked =
        keep ? TargetPick{.human = m_target}
             : pickTargetOrObject(input, armed ? combat::kArmedPickRange : combat::kAttackPickRange, m_target,
                                  objectTargetIn(input));
    in.target = picked.human != nullptr && picked.human->state() == TargetState::Grounded ? combat::TargetKind::Grounded
                                                                                          : combat::TargetKind::None;
    // An object the pick found (a car, a world object or a pane, whose passes run between the human ones) is square's
    // object attack's target: Player_ObjectAttack picks the clip by its height
    // (docs/research/combat-targets.md#targets). **Coney stand-in** (#1396): the object attack has no approach
    // (`Human_AlignForObjectAttack`), so an object picked up to 2 m away is struck from where the player stands.
    if (input.command == combat::command::kSquarePressed) {
        if (const ObjectTarget* object = picked.object; object != nullptr) {
            in.target = combat::TargetKind::Breakable;
            // A car's aim point at the feet (its low parts, docs/research/cars.md) is made from where the feet
            // were when the targets were given; the ground snap may have moved them by a hair since, which must not
            // make it "below the feet" (194).
            constexpr float kAtFeet = 0.01F;
            const float height = object->point.z - input.position.z;
            in.objectHeight = std::fabs(height) < kAtFeet ? 0.0F : height;
            m_objectTarget = object->handle;
        }
    }
    m_candidate = nullptr;
    m_groundMount = false;
    const combat::GrabKind kind =
        input.command == combat::command::kCircleHeld ? combat::GrabKind::Tackle : combat::GrabKind::Grab;
    const float circleRange = m_ranges != nullptr ? combat::grabSearchRange(*m_ranges, kind, tuning.grabSearchScale)
                                                  : (kind == combat::GrabKind::Tackle ? 3.75F : 3.12F);
    if (input.command == combat::command::kCircleTapped || input.command == combat::command::kCircleHeld) {
        const float range = circleRange;
        // Any human that can be held (Combatant::holdable(): a passive target, or a human without flag 0x40) standing
        // with health left; with none, one lying where a circle mounts him (Holdable::mountableOnGround()), as
        // Player_FindCounterTarget's second pass takes a downed human its first refuses. **Coney stand-in**: an AI's
        // circle searches the same way instead of taking its own target.
        const auto lyingToMount = [](Combatant& target) {
            const Holdable* holdable = target.holdable();
            return holdable != nullptr && holdable->mountableOnGround();
        };
        const std::span<Combatant* const> near = targetsWithin(input, range);
        std::vector<combat::TargetCandidate> candidates;
        candidates.reserve(near.size());
        for (Combatant* target : near) {
            candidates.push_back(combat::TargetCandidate{
                target->position(), target->holdable() != nullptr && target->state() == TargetState::Standing &&
                                        !target->health().depleted() && !lyingToMount(*target)});
        }
        // The first of the sorted list, as Player_FindCounterTarget's list and sort (SortByKeyAscending) leave it.
        std::size_t found = combat::nearestTarget(input.position, candidates, range);
        if (found == combat::kNoTarget) {
            for (std::size_t i = 0; i < candidates.size(); ++i) {
                candidates[i].available = lyingToMount(*near[i]);
            }
            found = combat::nearestTarget(input.position, candidates, range);
            m_groundMount = found != combat::kNoTarget;
        }
        m_candidate = found != combat::kNoTarget ? near[found]->holdable() : nullptr;
    } else if (input.command == combat::command::kCircleCross) {
        m_candidate = strongGrappleTarget(input);
    }
    // Square, cross and circle test the tandem: a victim another human holds from his rear, this one in his front
    // cone. Circle searches at its grab's or tackle's range, square and cross where they keep a target (3 m).
    m_tandemCandidate = nullptr;
    if (input.command == combat::command::kCircleTapped || input.command == combat::command::kCircleHeld) {
        m_tandemCandidate = tandemTarget(input, circleRange);
    } else if (input.command == combat::command::kSquarePressed || input.command == combat::command::kCrossLongHold) {
        m_tandemCandidate = tandemTarget(input, combat::kKeepTargetRange);
    }
    // A human found lying is mounted before the tandem is tried (Player_GrabOrTackle tests him first).
    in.tandemTarget = m_tandemCandidate != nullptr && !m_groundMount;
    in.grabTargetInReach = m_candidate != nullptr;
    in.grabBlocked = hasFlag(flag::kBlockFrontGrab) && hasFlag(flag::kBlockRearGrab);
    // Square with the stick asking for a snap: the snap's own search. The current target found means no snap.
    if (input.command == combat::command::kSquarePressed && combat::snapForStick(input.stick) != id::kNone) {
        Combatant* found = snapTarget(input);
        m_snapTarget = found != m_target ? found : nullptr;
    }
    in.snapTarget = m_snapTarget != nullptr;
    in.chain = chainTargets(input);
    // The record's +0x08: the bits the clips playing hold (an attack's phases, the grab bit, the duck's).
    in.phase = animator.flags();
    in.fromRear = m_rear;
    in.victimMuggable = m_held != nullptr && !m_held->health().depleted();
    in.victimInPlace = victimInPlace(input);
    in.rearThrowSpinUpdates = rearThrowPath() ? spinToFrontUpdates(animator, input.stepSeconds) : 0;
    return in;
}

Holdable* Fighter::strongGrappleTarget(const FighterInput& input) {
    // Humans that can be held, standing with health left, in the cone along the stick: a stand-in for the search
    // Player_FindAttackTarget makes (no any-angle, wide or kept-target pass). The one found becomes the target.
    const float range = m_ranges != nullptr ? combat::strongGrappleRange(*m_ranges) : kStrongGrappleFallbackRange;
    const std::span<Combatant* const> near = targetsWithin(input, range);
    std::vector<combat::TargetCandidate> candidates;
    candidates.reserve(near.size());
    for (Combatant* target : near) {
        candidates.push_back(combat::TargetCandidate{
            target->position(), target->holdable() != nullptr && target->targetable() &&
                                    target->state() == TargetState::Standing && !target->health().depleted()});
    }
    const float along =
        input.stick.magnitude() > kPickStick ? input.heading - (input.stick.angleDegrees() * kDegrees) : input.heading;
    const std::size_t found = combat::nearestInCone(input.position, facing(along), candidates, range,
                                                    combat::kStrongGrappleCone, combat::kStrongGrappleHeight);
    if (found == combat::kNoTarget) {
        return nullptr;
    }
    Combatant* target = near[found];
    m_target = target;
    // The paired clip needs one that may be grabbed: within a quarter metre in height. **Coney's choice**: the clear
    // line to it (`0x0021c0a8`) is not tested.
    if (std::fabs(target->position().z - input.position.z) > combat::kGrabbableHeight) {
        return nullptr;
    }
    return target->holdable();
}

float Fighter::attackDirection(int animId) const {
    const combat::AnimRange* range = m_ranges != nullptr && animId >= 0
                                         ? m_ranges->find(static_cast<std::uint32_t>(clips::clipOf(animId)))
                                         : nullptr;
    if (range != nullptr && (range->directionX != 0.0F || range->directionY != 0.0F)) {
        // x is to the attacker's right, y ahead; headings grow to the left.
        return std::atan2(-range->directionX, range->directionY);
    }
    // Without one, the snaps' directions on the disc: (1, 0) right, (-1, 0) left, (0, -1) back (formats/animation.md);
    // every other attack straight ahead.
    if (animId != id::kSnapRight && animId != id::kSnapLeft && animId != id::kSnapBack) {
        return 0.0F;
    }
    if (animId == id::kSnapBack) {
        return std::numbers::pi_v<float>;
    }
    return animId == id::kSnapRight ? -std::numbers::pi_v<float> / 2.0F : std::numbers::pi_v<float> / 2.0F;
}

Combatant* Fighter::snapTarget(const FighterInput& input) {
    // Along the stick's direction (its angle is positive to the right, headings grow to the left).
    return snapTarget(input, input.heading - (input.stick.angleDegrees() * kDegrees));
}

Combatant* Fighter::snapTarget(const FighterInput& input, float along) {
    // Humans that can be fought: standing (not down, grabbed or tackled), with health left, targetable.
    const std::span<Combatant* const> near = targetsWithin(input, combat::kSnapSearchRange);
    std::vector<combat::TargetCandidate> candidates;
    candidates.reserve(near.size());
    for (Combatant* target : near) {
        candidates.push_back(combat::TargetCandidate{target->position(), target->targetable() &&
                                                                             target->state() == TargetState::Standing &&
                                                                             !target->health().depleted()});
    }
    const std::size_t found = combat::nearestInCone(input.position, facing(along), candidates, combat::kSnapSearchRange,
                                                    combat::kSnapSearchCone, combat::kSnapSearchHeight);
    return found != combat::kNoTarget ? near[found] : nullptr;
}

combat::ChainTargets Fighter::chainTargets(const FighterInput& input) {
    combat::ChainTargets targets;
    if (!m_combat.chain().active()) {
        return targets;
    }
    // `Human_IsHighOrBusy` (`0x00225200`): the target down, or the attacker 1.3 to 1.8 m above it.
    if (m_target != nullptr) {
        const float above = input.position.z - m_target->position().z;
        targets.targetLow = m_target->state() == TargetState::Grounded ||
                            (above > combat::kLowTargetAboveMin && above < combat::kLowTargetAboveMax);
    }
    // The snap the chain would play: this update's press (which replaces the buffer), else the buffered one. Its
    // target is searched for within the far range of 25, whatever its side.
    int snap = combat::chainSnap(combat::chainButton(input.command, input.stick));
    if (snap == id::kNone) {
        snap = combat::chainSnap(m_combat.chain().buffered());
    }
    if (snap == id::kNone) {
        return targets;
    }
    // **Coney's reading**: the search runs along the buffered snap's side of the facing (the stick may have moved
    // since the press). The current target found means no snap, as for a fresh one.
    Combatant* found = snapTarget(input, input.heading + attackDirection(snap));
    if (found == nullptr || found == m_target) {
        return targets;
    }
    const float far = m_ranges != nullptr ? m_ranges->farRange(static_cast<std::size_t>(id::kSnapRight)) : 0.0F;
    const float range = far > 0.0F ? far : combat::kChainSnapRange;
    const anim::Vec3 to = anim::subtract(found->position(), input.position);
    if (std::hypot(to.x, to.y) <= range) {
        targets.snapInReach = true;
        // The snap steers onto it as a fresh one does.
        m_snapTarget = found;
    }
    return targets;
}

void Fighter::enterRage(HumanAnimator& animator) {
    // The rage sound first, 2D and the game's one (`GameState_PlayRageSound`): the game's sound plays it.
    m_sounds.push_back(HumanSound{.kind = HumanSound::Kind::RageStart, .at = {}, .sceneFeet = std::nullopt});
    m_rageStarted = true;
    // What the original tests: the pair (state 0x18003ff0, Coney's pairs), the held bits (+0x08, the clips' holds) and
    // down (0xe0000: knocked down or out). Cuffed (0x20000) never comes here: Player_UseItemCommand gives a cuffed
    // human only the key (docs/research/combat-rage.md#flash).
    const combat::RageEnterSteps steps = combat::rageEnterSteps(
        {.paired = inPair(), .held = animator.flags(), .downOrCuffed = m_victim.grounded() || healthOut()});
    if (steps.breakPair) {
        breakPair();
    }
    // Rage itself started in the dispatcher, before this (RageMeter::start()); the original starts it here, between the
    // break and the clip, on the same update.
    if (steps.playClip) {
        // **Coney's choice**: 643 holds the attack's phases as every move the dispatcher starts, not the original's
        // 0x2000 (`Human_PlayActionClip`), which Coney's gates do not read yet.
        animator.playCombat(clips::one(id::kRageStart), kAnimFightIdle, AnimState::Attack, kCombatFade,
                            clips::kAttackHolds);
    }
}

void Fighter::playDecisions(const combat::CombatOutput& out, combat::CombatMode before, const FighterInput& input,
                            HumanAnimator& animator, float& heading) {
    // The block: its clip unless a clip under it plays (an attack, a block reaction, a duck; a move's closing 389 gives
    // way). Let go, once the block's own loop plays again (a duck or a block reaction plays out first), the player
    // goes to the idle through its builder, whose fade holds 0x10000000 for 5 updates: the stick turns him on the spot
    // and he takes presses, then the walk start begins (docs/research/tasks.md#locomotion-gate).
    if (out.blocking) {
        // An attack in its end phase gives way at once (the dispatcher only blocks there or with no attack playing).
        const bool endPhase = (animator.flags() & combat::kPhaseEnd) != 0;
        if (!animator.drivingClipPlaying() || animator.settling() || endPhase) {
            playBlock(input, animator);
        }
    } else if (m_combat.mode() == combat::CombatMode::Free && animator.state() == AnimState::Hold &&
               (animator.animId() == clips::kBlockSustain || animator.animId() == clips::kBlockShuffle)) {
        animator.settleToIdle();
    }

    // What the dispatcher started. A spray is counted for whoever keeps the hand and the paint (takeSprays()); its 664
    // plays below as any attack does.
    if (out.sprayed) {
        ++m_sprays;
    }
    bool consumed = false;
    // The armed special reached its target step: the target it chose becomes the target, thrown at or not.
    if (out.throwTargetTaken) {
        m_target = m_throwTarget;
    }
    if (out.rageStarted) {
        enterRage(animator);
        consumed = true;
    }
    enterStanceForHold(out);
    if (out.tandemBase != id::kNone) {
        // The tandem at the victim the search found (no candidate: nothing starts, as with a vanished target).
        if (m_tandemCandidate != nullptr) {
            startTandem(*m_tandemCandidate, out.tandemBase, input, animator, heading);
        }
        consumed = true;
    }
    if ((out.grabStarted || out.tackleStarted) && m_candidate != nullptr && m_groundMount) {
        // The search found him lying: the grounded mount, or nothing at all when it refuses (out of its reach).
        if (!startGroundedMount(*m_candidate, input, heading, animator)) {
            m_combat.release();
        }
        consumed = true;
    } else if ((out.grabStarted || out.tackleStarted) && m_candidate != nullptr) {
        const int connect = out.grappleAnim != id::kNone ? out.grappleAnim : static_cast<int>(clips::kGrabFrontEnd);
        startHold(*m_candidate, input, heading, out.tackleStarted, connect, animator);
        consumed = true;
    } else if (out.grabMissed) {
        // Each miss ends in 389, then the idle (docs/research/combat/index.md#input-return).
        if (input.command == combat::command::kCircleHeld) {
            const std::array<std::uint32_t, 3> miss{id::kTacklePlayerIntro, clips::kTackleMiss,
                                                    clips::kNormalFromFight};
            animator.playCombat(miss, clips::kIdle, AnimState::Attack, kCombatFade, clips::kGrabHolds);
        } else {
            const std::array<std::uint32_t, 3> miss{id::kGrabPlayerIntro, clips::kGrabMiss, clips::kNormalFromFight};
            animator.playCombat(miss, clips::kIdle, AnimState::Attack, kCombatFade, clips::kGrabHolds);
        }
        consumed = true;
    }
    if (out.grabPowerOut && m_held != nullptr && powerOutEscape(*m_held)) {
        // Out of power: a victim with the escape flags, or held by a hurt grabber, escapes rather than being let go.
        victimEscapes(input, animator);
        consumed = true;
    } else if (out.grabAction != combat::GrabAction::None) {
        // A throw from the front hold turns the pair first: onto a head-on wall, or a plain throw onto the stick. The
        // rear hold's path turns nothing (docs/research/combat-throws.md#throw-direction).
        const bool frontThrow = out.grabAction == combat::GrabAction::Throw && m_held != nullptr && !rearThrowPath();
        Holdable* thrown = frontThrow ? m_held : nullptr;
        if (frontThrow) {
            alignWallThrow(out, input, heading);
        }
        // The throw ends the grab with no Grab_End: the grabbing movement (`Human_MoveGrabbing` `0x00245310`) finds
        // him grabbing no one and puts the free locomotion (`Human_PlayerLocomotion` `0x00240e38`) in place of the
        // lock-on movement it had saved. The lock (0x4) and the target stay. Off the lock-on movement the stance
        // update's step 3 may enter again: a threat within 2 m, or L1's lock held, locks him at once. With neither, as
        // at runtime, the stance dropped the thrown target 5.6 m off on the update the throw's clip ended and 413
        // walked him at once (run r-20261026-target-throw-end). A let-go (Grab_End) restores the lock-on movement
        // instead.
        if (out.grabAction == combat::GrabAction::Throw) {
            m_lockMoveFree = m_lockOn;
        }
        playGrabAction(out, animator);
        if (thrown != nullptr) {
            turnThrow(*thrown, out.startAnim, input, heading);
        }
        consumed = true;
    } else if (out.mountAction != combat::MountAction::None) {
        playMountAction(out, animator);
        consumed = true;
    }
    if (before == combat::CombatMode::Mugging && out.game != combat::GameResult::Running && m_held != nullptr) {
        // The mugging is over: on success the money is taken and the victim spun back to the front hold.
        if (out.game == combat::GameResult::Succeeded) {
            const std::array<std::uint32_t, 2> end{clips::kMugEnd, id::kGrabSpinToFront};
            const std::array<std::uint32_t, 2> endReact{clips::kMugEndReact, id::kGrabSpinToFront + 1};
            animator.playCombat(end, clips::kGrabHold, AnimState::Hold, kCombatFade, clips::kGrabHolds);
            m_held->play(endReact, clips::kGrabHeld, AnimState::Hold, TargetState::Held);
            m_rear = false;
        } else {
            // A failure plays its own end, then the pair is back in the rear hold.
            animator.playCombat(clips::one(clips::kMugFail), clips::kGrabRearHold, AnimState::Hold, kCombatFade,
                                clips::kGrabHolds);
            m_held->play(clips::one(clips::kMugFailReact), clips::kGrabRearHeld, AnimState::Hold, TargetState::Held);
        }
    } else if (const auto& mugging = m_combat.mugging(); m_combat.mode() == combat::CombatMode::Mugging &&
                                                         mugging.has_value() && m_held != nullptr &&
                                                         !animator.drivingClipPlaying()) {
        // While the stick is on target the struggle clips play.
        const bool onTarget = mugging->onTarget();
        if (onTarget != m_mugOnTarget) {
            m_mugOnTarget = onTarget;
            animator.playCombat(clips::kNoClips, onTarget ? clips::kMugStruggle : clips::kMugLoop, AnimState::Hold);
            m_held->play(clips::kNoClips, onTarget ? clips::kMugStruggleReact : clips::kMugLoopReact, AnimState::Hold,
                         TargetState::Held);
        }
    }
    if (before == combat::CombatMode::Theft) {
        if (out.startAnim != id::kNone) {
            animator.playCombat(clips::one(clips::clipOf(out.startAnim)), clips::kIdle, AnimState::Attack, kCombatFade,
                                clips::kAttackHolds);
        }
        consumed = true;
    }
    // The armed special's throw of a melee weapon plays as `Human_StartMeleeThrow` plays it, not as an attack.
    if (out.meleeThrow && out.startAnim != id::kNone && !consumed) {
        playMeleeThrow(out.startAnim, input, animator, heading);
        consumed = true;
    }
    if (out.startAnim != id::kNone && !consumed) {
        playAttack(out.startAnim, input, animator, heading, out.chainStep);
    }
}

void Fighter::startStereoTheft(HumanAnimator& animator, std::uint64_t nowMs, float stageTurns) {
    m_combat.startTheft(combat::TheftKind::Rotate, nowMs, stageTurns);
    animator.playCombat(clips::one(clips::kStereoStealIntro), clips::kStereoStealLoop, AnimState::Hold, kCombatFade);
}

void Fighter::playBlock(const FighterInput& input, HumanAnimator& animator) {
    const std::uint32_t wanted =
        input.stick.magnitude() > locomotionTuning().stickDeadZone ? clips::kBlockShuffle : clips::kBlockSustain;
    if (animator.state() == AnimState::Hold && animator.animId() == wanted) {
        return;
    }
    animator.playCombat(clips::kNoClips, wanted, AnimState::Hold);
}

void Fighter::warnTarget(int animId, const FighterInput& input, bool chainStep) const {
    // The charge warns the target it already has or, for a player with none, the nearest human its reach search
    // finds (Player_StartCharge's Attack_FindNearestInReach with the charge's reach and far range); it takes none
    // (docs/research/combat/index.md#charge-aim).
    if (animId == id::kRunningAttackCharge) {
        Combatant* target = m_target != nullptr ? m_target : m_player ? nearestInReach(animId, input) : nullptr;
        if (target != nullptr) {
            target->announceAttack(input.position);
        }
        return;
    }
    // **Coney choice**: the dive warns the human its own search dives at (nearestInReach(), the same search steerDive()
    // makes next), none when it finds none; the research does not list the dive's warning
    // (docs/research/combat/index.md#attack-warnings).
    if (animId == id::kRunningAttackDive) {
        if (Combatant* target = nearestInReach(id::kRunningAttackDive, input); target != nullptr) {
            target->announceAttack(input.position);
        }
        return;
    }
    // Every other start warns the target it takes: a player's pad path warns the one it picked wherever he stands,
    // an AI's attack only one within the clip's far range (out of range it only turns).
    Combatant* target = attackTargetOf(animId, input, chainStep);
    if (target != nullptr && (m_player || flatDistance(input.position, target->position()) <= reachOf(animId))) {
        target->announceAttack(input.position);
    }
}

void Fighter::playAttack(int animId, const FighterInput& input, HumanAnimator& animator, float& heading,
                         bool chainStep) {
    // The dive's start fades in from the pose before it; every other start shows the clip's pose at once.
    const float fade = chainStep ? kCombatFade : animId == id::kRunningAttackDive ? kDiveFade : kAttackFade;
    // The start warns the attack's one target (event 0x10), whose brain then decides whether its range and field of
    // view take it in; no one else hears of it (docs/research/combat/index.md#attack-warnings). The spray warns no
    // one: nothing on Player_Special's path to Attack_StartAtTarget (`0x00261c80`) calls Human_WarnOfAttack.
    const bool spray = animId == id::kSpraySpecial;
    if (!spray) {
        warnTarget(animId, input, chainStep);
    }
    // The special's id adds 2 when the attacker stands on its target's rear (`Player_SpecialAttack` `0x00263c90`,
    // after its target search): 655, 647 in rage (docs/research/combat/index.md#attacks).
    if (animId == id::kSpecial || animId == id::kSpecialRage) {
        const Combatant* target = attackTargetOf(animId, input, chainStep);
        if (target != nullptr &&
            combat::victimSide(target->position(), target->heading(), input.position) == combat::Side::Rear) {
            animId += 2;
        }
    }
    const auto clip = clips::one(clips::clipOf(animId));
    // Whether this attack strikes through its shapes: a free attack (not a strike in a hold) of a human with shapes
    // whose clip switches one on. Its hit has no fixed update (docs/research/combat-moves.md#timing).
    m_shapeAttack = id::kNone;
    const HeldFlags held = animId == id::kRunningAttackDive ? clips::kDiveHolds
                           : isMovingAttack(animId)         ? clips::kMovingAttackHolds
                                                            : clips::kAttackHolds;
    // Mounted on a tackled victim, the strike returns to the mount.
    if (m_combat.mode() == combat::CombatMode::Tackling) {
        animator.playCombat(clip, clips::kMountingIdle, AnimState::Hold, kCombatFade, held);
        return;
    }
    const anim::AnimClip* own = animator.anims().clip(clips::clipOf(animId));
    if (input.strikeShapes && own != nullptr && switchesStrikeShapes(*own)) {
        m_shapeAttack = animId;
    }
    // The spray turns and slides to the human its search found but keeps the target it had (human `+0xc8`): neither
    // Attack_StartAtTarget nor the clip's use event (message `0xc1`, which only reads the target) writes it
    // (docs/research/combat/index.md#run-attacks), so the steer's take is undone. **Coney stand-in**: that event's
    // paint on the kept target (its `+0x644` takes the sprayer's colour) is not built.
    Combatant* const kept = m_target;
    steer(animId, input, animator, heading, chainStep);
    if (spray) {
        m_target = kept;
    }
    // A moving attack with the stick still at a run: the run resumes after it.
    if (isMovingAttack(animId) && input.stick.magnitude() > locomotionTuning().runThreshold) {
        animator.playCombatThenRun(clip, fade, held);
        return;
    }
    // With a target the fight idle follows; with none the attack ends in 389, then the idle, as at runtime with
    // nobody near (docs/research/combat/index.md#input-return). **Coney's reading**: the target kept decides between
    // the two (the original's test is not traced).
    if (m_target != nullptr) {
        animator.playCombat(clip, kAnimFightIdle, AnimState::Attack, fade, held);
        return;
    }
    const std::array<std::uint32_t, 2> settle{clips::clipOf(animId), kAnimNormalFromFight};
    animator.playCombat(settle, clips::kIdle, AnimState::Attack, fade, held);
}

void Fighter::steer(int animId, const FighterInput& input, const HumanAnimator& animator, float& heading,
                    bool chainStep) {
    m_steer.clear();
    // A player's attack enters the fight stance (`Player_EnterStance` `0x00280068`, state 0x1) only where its start
    // calls it: Square, Cross, the dive and the ground strike (attackEntersStance()). The grab, the tackle, a miss and
    // a tandem enter it in enterStanceForHold().
    if (m_player && attackEntersStance(animId)) {
        enterStance();
    }
    // A snap steers onto the human its own search found, which becomes the target
    // (docs/research/combat/index.md#attacks).
    if (m_snapTarget != nullptr && (animId == id::kSnapRight || animId == id::kSnapLeft || animId == id::kSnapBack)) {
        m_target = m_snapTarget;
        steerSnap(animId, input, animator, heading);
        return;
    }
    // The charge neither steers nor takes a target: it runs along the facing, which the stick still turns (its record
    // bit 0x1000000 does not make the human busy), and only warns the human ahead, as every attack's start does here
    // (docs/research/combat/index.md#charge-aim).
    // @orig 0x00264a80 Player_StartCharge (unknown)
    if (animId == id::kRunningAttackCharge) {
        return;
    }
    // The walk and run attacks (23, 24) and the armed run sweep (501) play the same way (`Player_Square` `0x00286cc8`
    // starts them through Player_StartCharge): the pick (2.0 m, 2.5 m armed) is only stored as the target, and only
    // warned; no steer, no turn, and no stance or lock (docs/research/combat-targets.md#fight-stance).
    if (animId == id::kAttackFromWalk || animId == id::kAttackFromRun || animId == id::kArmedAttackFromRun) {
        m_target = attackTargetOf(animId, input, chainStep);
        return;
    }
    if (animId == id::kRunningAttackDive) {
        steerDive(input, animator, heading);
        return;
    }
    const float far = reachOf(animId);
    Combatant* target = attackTargetOf(animId, input, chainStep);
    if (target == nullptr) {
        return;
    }
    // The attack takes it as the target (human +0xc8).
    m_target = target;
    const anim::Vec3 to = anim::subtract(target->position(), input.position);
    const float distance = std::hypot(to.x, to.y);
    if (distance < 1e-4F) {
        return;
    }
    // The steer turns the attack's direction, not the front, at the target.
    const float direction = attackDirection(animId);
    const float toEvent = timeToEvent(animId, animator);
    // Beyond the far range it only turns (`Attack_TurnToTarget` `0x00276008`): the attack's direction onto the target
    // led by his velocity over the time to the clip's first event, a lead faster than 8 m/s cut to that speed, the turn
    // spread over the same time; no slide. **Coney stand-in**: the original also drops the target's own turn
    // (Human_ClearTurn on him), which a Combatant does not offer, as in steerOnto().
    // @orig 0x00276008 Attack_TurnToTarget (unknown)
    if (distance > far) {
        const anim::Vec3 velocity = target->velocity();
        const float speed = std::sqrt(velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z);
        const float leadSeconds = speed > kTurnLeadMaxSpeed ? toEvent * (kTurnLeadMaxSpeed / speed) : toEvent;
        const anim::Vec3 led =
            anim::subtract(anim::add(target->position(), anim::scale(velocity, leadSeconds)), input.position);
        const float aim = std::hypot(led.x, led.y) > 1e-4F ? headingOf(led) : headingOf(to);
        m_steer.turnToOver(heading, wrapAngle(aim - direction), toEvent);
        return;
    }
    // Within it, the steer the attack's flag picks; Attack_Start gives the other steer the time to the first event.
    steerOnto(animId, *target, input, toEvent, toEvent, heading);
}

Combatant* Fighter::nearestInReach(int animId, const FighterInput& input) const {
    // Attack_FindNearestInReach: the band between the attack's reach and its far range (reachSearch()), seen as a
    // human (an object or a pane found is none).
    const combat::AnimRange* range = m_ranges != nullptr ? m_ranges->find(static_cast<std::size_t>(animId)) : nullptr;
    const float nearest = range != nullptr ? range->reach : 0.0F;
    return reachSearch(input, nearest, reachOf(animId)).human;
}

void Fighter::steerDive(const FighterInput& input, const HumanAnimator& animator, float heading) {
    const int dive = id::kRunningAttackDive;
    Combatant* found = nearestInReach(dive, input);
    // The result is the target; none found clears it, unless the player is locked on.
    if (found != nullptr || lockTarget() == nullptr) {
        m_target = found;
    }
    if (found == nullptr) {
        return;
    }
    // The steer onto it over 0.1 s (Attack_SteerToTarget, the non-led one): turned and slid onto the standing point
    // at the reach in 3 updates.
    const float toEvent = timeToEvent(dive, animator);
    steerOnto(dive, *found, input, toEvent, combat::kSnapSteerSeconds, heading, false);
}

void Fighter::steerSnap(int animId, const FighterInput& input, const HumanAnimator& animator, float heading) {
    // The turn puts the target along the snap's own direction (its side, the Anim Range List's offset), where its clip
    // strikes, not straight ahead (docs/research/combat-targets.md#targeting).
    const Combatant* target = m_snapTarget;
    const anim::Vec3 to = anim::subtract(target->position(), input.position);
    const float distance = std::hypot(to.x, to.y);
    if (distance < 1e-4F || distance > reachOf(animId)) {
        return;
    }
    // Attack_StartSnap gives the other steer 0.1 s; the snaps 25, 27 and 29 have flag 0x8 and take the led one.
    steerOnto(animId, *target, input, timeToEvent(animId, animator), combat::kSnapSteerSeconds, heading);
}

void Fighter::steerOnto(int animId, const Combatant& target, const FighterInput& input, float toEvent, float seconds,
                        float heading, bool ledAllowed) {
    const bool led = ledAllowed && ledSteer(animId);
    const float time = led ? toEvent + kSteerLeadExtraSeconds : std::min(seconds, toEvent + kSteerLeadExtraSeconds);
    // The led steer aims at the target's head (slot point 0), read once here as the attack starts, and stands at the
    // plain reach; the other aims at its position and takes the big and rear changes
    // (docs/research/combat-targets.md#led-steer).
    const anim::Vec3 point = led ? target.ledPoint() : target.position();
    const anim::Vec3 to = anim::subtract(point, input.position);
    const auto clipId = static_cast<std::uint32_t>(clips::clipOf(animId));
    const float reach = steerReach(clipId, target, input, std::hypot(to.x, to.y), led);
    // Turn to face the led target and slide to stand at the reach from it. **Coney's reading**: the turn faces the led
    // target, not the standing point, which lies behind the attacker when the target is nearer than the reach (the
    // original's XX2 at a target 0.83 m away, inside its 1.12 m reach, turned under 1°).
    const SteerGoal goal = attackSteerGoal(input.position, point, target.velocity(), reach, toEvent);
    const anim::Vec3 toAim = anim::subtract(goal.aim, input.position);
    const float aim = std::hypot(toAim.x, toAim.y) > 1e-4F ? headingOf(toAim) : headingOf(to);
    // **Coney stand-in**: both steers first drop the target's own turn (Human_ClearTurn on him), which a Combatant
    // does not offer; the attacker's was dropped as the attack started (steer()).
    m_steer.turnToOver(heading, wrapAngle(aim - attackDirection(animId)), time);
    m_steer.moveToOver(input.position, goal.stand, time);
}

void Fighter::steerRevive(const Combatant& downed, anim::Vec3 position, float heading, const HumanAnimator& animator) {
    constexpr auto kAnim = static_cast<int>(combat::kReviveBeginAnim);
    m_steer.clear();
    // The led steer's point is the downed human's head as the revive starts; the time 351's first event + 0.1 s (the
    // 0.1 Revive_Start passes is not read).
    const float toEvent = timeToEvent(kAnim, animator);
    const float time = toEvent + kSteerLeadExtraSeconds;
    const anim::Vec3 point = downed.ledPoint();
    const anim::Vec3 to = anim::subtract(point, position);
    const float distance = std::hypot(to.x, to.y);
    const combat::AnimRange* range = m_ranges != nullptr ? m_ranges->find(combat::kReviveBeginAnim) : nullptr;
    const float reach = range != nullptr && range->reach > 0.0F ? range->reach : distance;
    const SteerGoal goal = attackSteerGoal(position, point, downed.velocity(), reach, toEvent);
    const anim::Vec3 toAim = anim::subtract(goal.aim, position);
    const float aim = std::hypot(toAim.x, toAim.y) > 1e-4F ? headingOf(toAim) : headingOf(to);
    m_steer.turnToOver(heading, wrapAngle(aim - attackDirection(kAnim)), time);
    m_steer.moveToOver(position, goal.stand, time);
}

void Fighter::steerUncuff(const Combatant& cuffed, anim::Vec3 position, float heading, const HumanAnimator& animator) {
    // Uncuff_Start passes 0.1 s and clip 325; the plain steer aims at his position (he stands still, so no lead).
    constexpr auto kAnim = static_cast<int>(clips::kReleaseIntro);
    constexpr float kUncuffSteerSeconds = 0.1F;
    m_steer.clear();
    FighterInput input;
    input.position = position;
    input.heading = heading;
    steerOnto(kAnim, cuffed, input, timeToEvent(kAnim, animator), kUncuffSteerSeconds, heading, false);
}

bool Fighter::ledSteer(int animId) const {
    const combat::AnimRange* range =
        m_ranges != nullptr ? m_ranges->find(static_cast<std::size_t>(clips::clipOf(animId))) : nullptr;
    return range != nullptr && (range->kind & combat::kLedSteerFlag) != 0;
}

float Fighter::timeToEvent(int animId, const HumanAnimator& animator) {
    const auto clipId = static_cast<std::uint32_t>(clips::clipOf(animId));
    const anim::AnimClip* clip = animator.clip(clipId);
    return clip != nullptr ? firstContactTime(*clip, animator.anims().rate(clipId)) : 0.0F;
}

float Fighter::steerReach(std::uint32_t clipId, const Combatant& target, const FighterInput& input, float distance,
                          bool led) const {
    const combat::AnimRange* range = m_ranges != nullptr ? m_ranges->find(clipId) : nullptr;
    float reach = range != nullptr && range->reach > 0.0F ? range->reach : distance;
    // Attack_SteerLed stands at the plain reach (AttackTable_GetReach): no change for a big target or from behind.
    if (led) {
        return reach;
    }
    // Either-or (0x002762f8-0x00276344): a big target takes the longer reach and skips the side test.
    if (target.bodyScale() > kSteerBigScale) {
        reach += kSteerBigReach;
    } else if (combat::victimSide(target.position(), target.heading(), input.position) == combat::Side::Rear) {
        reach -= kSteerRearReach;
    }
    return reach;
}

void Fighter::landHit(int animId, int damage, const FighterInput& input, const HumanAnimator& animator) {
    // The victim: the thrown one for a throw, the held one for a move in a hold, else whoever stands in reach.
    Combatant* victim = nullptr;
    bool heldMove = false;
    if (m_thrown != nullptr && clips::isThrow(animId)) {
        victim = m_thrown;
        m_thrown = nullptr;
        heldMove = true;
    } else if (m_held != nullptr && m_combat.mode() != combat::CombatMode::Free) {
        victim = m_held;
        heldMove = true;
    } else {
        // A target without strike shapes: the attack's own target when it stands in reach, else the nearest in front of
        // the attack's direction (a snap strikes to its side). **Coney stand-in** for a strike test against it.
        const float reach = reachOf(animId);
        const bool ownInReach =
            m_target != nullptr &&
            (m_target->state() == TargetState::Standing || m_target->state() == TargetState::Grounded) &&
            targetListed(input, m_target) && flatDistance(input.position, m_target->position()) <= reach;
        victim = ownInReach ? m_target : inFront(input, reach, true, attackDirection(animId));
    }
    if (victim == nullptr || (!heldMove && flatDistance(input.position, victim->position()) > reachOf(animId))) {
        return;
    }
    // A free attack that strikes through its shapes lands on a body with shapes only where a shape touches it (the
    // strike test, strikeContact()); a target without shapes takes it here, at the hit update.
    if (!heldMove && strikesWithShapes(animId) && victim->struckByShapes()) {
        return;
    }
    applyHit(*victim, animId, damage, heldMove, input.position, input.nowMs, animator);
}

bool Fighter::strikesWithShapes(int animId) const {
    return animId != combat::anim_id::kNone && (animId == m_shapeAttack || clips::carriesStrike(animId));
}

void Fighter::strikeContact(Combatant& victim, int animId, anim::Vec3 position, std::uint64_t nowMs,
                            const HumanAnimator& animator) {
    const int damage = m_ranges != nullptr ? combat::strikeDamage(*m_ranges, animId) : 0;
    applyHit(victim, animId, damage, false, position, nowMs, animator);
    // Reported with the next actions pass's strikes(), which starts from these.
    if (m_player) {
        m_shapeStrikes.push_back(m_strikes.back());
        m_strikes.pop_back();
    }
}

bool Fighter::powerOutEscape(const Combatant& victim) const {
    // No-escape is tested first: with it the grab is released whatever else holds.
    const std::uint64_t flags = victim.flags();
    if ((flags & flag::kNoEscape) != 0) {
        return false;
    }
    return (flags & (flag::kDoubleDamage | flag::kAutoEscape)) != 0 || hurt();
}

void Fighter::applyHit(Combatant& victim, int animId, int damage, bool heldMove, anim::Vec3 attacker,
                       std::uint64_t nowMs, const HumanAnimator& animator) {
    const combat::AnimRange* range = m_ranges != nullptr ? m_ranges->find(clips::clipOf(animId)) : nullptr;
    // A free strike of a killer (flag 0x20, `Strike_Contact`) takes all the victim's health, and double damage (flag
    // 0x4000, `Human_AddPendingDamage`) doubles it. **Coney's reading**: a move in a hold is the grab's own damage
    // path (`Grab_Strike`), which the page gives its own doubling, so neither applies to it. The doubling and the
    // quarter are the victim's, after its largest test (Victim::hit()); `dealt` is what it takes when kept.
    const bool doubled = !heldMove && hasFlag(flag::kDoubleDamage);
    if (!heldMove && hasFlag(flag::kKiller)) {
        damage = victim.health().value();
    }
    const bool quartered = m_warriorBrain && victim.characterClass() == kQuarteredClass;
    const int dealt = quarteredFor(victim, doubled ? damage * 2 : damage);
    // The rage award reads the victim as it was before this hit (Hit_Score runs before the hit's reaction).
    const bool scores = scoresRageOn(victim);
    // A move in a hold plays its own victim clips; a free hit picks the victim's reaction. A player's hits ignore
    // hit armour, as do double damage's.
    victim.hit(IncomingHit{.damage = damage,
                           .attackAnim = animId,
                           .code = range != nullptr ? range->kind : 0,
                           .flags = range != nullptr ? range->flags : std::uint16_t{0},
                           .attacker = attacker,
                           .react = !heldMove,
                           .ignoresArmour = m_player || hasFlag(flag::kIncreasedReact) || doubled,
                           .attackerFlag200000 = hasFlag(flag::kIncreasedReact),
                           .attackerIsPlayer = m_player,
                           .strikeMaterial = strikeMaterialOf(animId, range, animator),
                           .charge = (animator.flags() & kChargeFlags) != 0,
                           .attackerName = logName(),
                           .doubled = doubled,
                           .quartered = quartered});
    ++m_hitsLanded;
    m_damageDealt += dealt;
    if (m_player) {
        m_strikes.push_back(animId);
    }
    // The hit earns its rage (**Coney choice**: never the blocked award, as a blocked hit is not reported back to the
    // attacker), then goes into the repeat tracker; a throw takes the bonus its grab strikes built.
    if (scores) {
        earnRage(animId, nowMs, clips::isThrow(animId));
    }
    m_repeat.note(animId, nowMs);
}

int Fighter::quarteredFor(const Combatant& victim, int damage) const {
    // `Human_AddPendingDamage` (`0x00264bd8`) quarters the stored damage, after the doubling, when the victim is of
    // class 0x80 and the attacker's brain is a Warrior's (type 3), whatever the path that dealt it.
    if (m_warriorBrain && victim.characterClass() == kQuarteredClass) {
        return quarterOf(damage);
    }
    return damage;
}

bool Fighter::scoresRageOn(const Combatant& victim) {
    // `Hit_Score` (`0x002653d8`) gives nothing for a hit on a man in state 0x180040000 (knocked out, dying or dead) or
    // on a class of category 13 with flag 0x10; it reads no health.
    if (victim.knockedOutOrDying()) {
        return false;
    }
    return !(victim.bossClass() && (victim.flags() & flag::kGod) != 0);
}

std::uint32_t Fighter::strikeMaterialOf(int animId, const combat::AnimRange* range,
                                        const HumanAnimator& animator) const {
    // The strength: the hit code's (**Coney stand-in** for the reaction's bits 4-5, which Hit_PickReaction picks from
    // the height and the flags), one more for the Anim Range flags 0x600 or anim 11, at most 3
    // (docs/research/sound-events.md#strike-human).
    int strength = range != nullptr ? combat::decodeHitCode(range->kind).strength : 0;
    if ((range != nullptr && (range->flags & kStrongerHitFlags) != 0) || animId == kStrongerHitAnim) {
        ++strength;
    }
    const anim::AnimClip* clip = animator.clip(clips::clipOf(animId));
    const StrikeLimb limb = clip != nullptr ? strikeLimbOfClip(clip->name) : StrikeLimb::Hand;
    return strikeMaterial(limb, std::min(strength, 3), m_bossClass);
}

void Fighter::earnRage(int animId, std::uint64_t nowMs, bool isThrow) {
    // `Hit_Score` scores only a pad-driven attacker whose brain is a player's (type 0; Coney: a player,
    // FighterProfile), and `Human_AddRage` only one that may rage.
    if (m_player && hasFlag(flag::kRageAllowed)) {
        combat::awardHitRage(m_combat.rage(), animId, false, combat::combatTuning(), nowMs, m_repeat, isThrow);
    }
}

void Fighter::trackTarget(const FighterInput& input) {
    const combat::CombatTuning& tuning = combat::combatTuning();
    // A target that left the fight is dropped: gone from the list, out of health, or down.
    if (m_target != nullptr) {
        const bool listed = targetListed(input, m_target);
        const bool fightable = listed && !m_target->health().depleted() &&
                               (m_target->state() == TargetState::Standing || m_target == m_held);
        const bool held = m_l1Held || m_target == m_held;
        if (!fightable || !combat::keepsTarget(tuning, flatDistance(input.position, m_target->position()), held)) {
            m_target = nullptr;
        }
    }
    // L1 pressed or held picks one when there is none. **Coney's choice**: it searches as far as a target is kept.
    if (m_target == nullptr &&
        (input.command == combat::command::kL1Pressed || input.command == combat::command::kL1Held)) {
        m_target = pickTarget(humansOnly(input), tuning.stanceMid);
    }
}

Combatant* Fighter::nearestStanceEnemy(const FighterInput& input, float range) const {
    // **Coney's choice**: the original first sets the search's half-angle (54 degrees, kPickConeDegrees) and stores the
    // aim heading in record +0xd4 / +0xd8 for the searches after it; Coney's searches each work the aim out themselves.
    // The threats within range filed in the search's list, up to 32, and the sort's first taken.
    combat::TargetList<Combatant*> listed;
    for (Combatant* target : targetsWithin(input, range)) {
        // The attacks pick from every target; the stance only from the threats (TargetFilter_StanceEnemy refuses a
        // friend, a pad player and a human that is no threat, Human_IsThreatTo). Its down, dead and state 0xe0000
        // refusals are Coney's Standing test in fightable(); its +0x08 0x40 refusal is the held bit's.
        if (!fightable(*target, input.position) || (target->heldFlags() & kStanceRefuseHeld) != 0 ||
            targetCalm(input, target)) {
            continue;
        }
        if (flatDistance(input.position, target->position()) <= range &&
            !listed.add(target, combat::targetKey(input.position, target->position()))) {
            break;
        }
    }
    Combatant* best = listed.first(nullptr);
    // **Coney stand-in**: the original keeps the nearest only when the line to him is clear (`Human_IsClearToTarget`
    // `0x0021c240`, a capsule cast), and returns the target held when it is not; Coney makes no clear-line test, so
    // the nearest is always taken (docs/research/combat-targets.md#open-questions).
    if (best != nullptr) {
        return best;
    }
    // None found: the target held, unless he is out (knocked out, dying or dead: Coney's targets with no health left).
    return m_target != nullptr && !m_target->health().depleted() ? m_target : nullptr;
}

void Fighter::takeTarget(Combatant* target) {
    // A pad player locked by L1 keeps the target he has (Human_SetTarget and Human_DropTarget refuse). The stance's
    // candidates are already targetable (fightable()). **Coney's choice**: the original also hands the target to the
    // player's brain (Brain_SetTarget); Coney's player has no brain.
    if (!l1Locked()) {
        m_target = target;
    }
}

void Fighter::leaveStance() {
    // The stance bit and the lock (0x5), and with it the lock-on movement (Human_RestoreControl). **Coney's choice**:
    // the power move's extension count (+0xbc) that the original zeroes here is zeroed where each power move starts.
    m_stanceOn = false;
    m_lockOn = false;
}

void Fighter::enterStance() {
    // `Human_ClearHiddenState` (`0x00230140`) first, then state 0x1; the human ends the hiding when it reads
    // takeStanceEntered(). **Coney's choice**: the stance timer the original also sets (`0x002800b8`) is read by
    // nothing, so it is not kept.
    m_stanceEntered = true;
    m_stanceOn = true;
}

void Fighter::enterStanceForHold(const combat::CombatOutput& out) {
    // A grab, a tackle (or a mount on a downed victim), a miss and a tandem enter the fight stance as they start:
    // `Player_GrabOrTackle` calls `Player_EnterStance` before each, found target or not, and Square and Cross before a
    // tandem. The strong grapple, which `Player_SpecialAttack` starts through `Grab_Start`, enters none
    // (docs/research/combat-targets.md#fight-stance). The rest of `Player_GrabOrTackle` is
    // PlayerCombat::grabOrTackle()'s (the refusals, the tandem first, the miss), combatInput()'s (the searches) and
    // startHold()'s and startTandem()'s (the starts). **Coney stand-in** (#1011): of it these are not built: circle in
    // a throw aim and the tackle with flag `0x100000000` (flag::kBlockTackle) are not refused; the search runs for a
    // brain-driven player too and a miss keeps the target instead of setting the none found; a downed human is not
    // mounted (the search skips him); a tackle at a human who is tackling does not pull him off; command 33's check
    // before a grab is not made; a circle tap with both grab-block flags still starts a tandem, which the original
    // refuses before its tandem test; and a grab or tackle does not warn its victim (`Human_WarnOfAttack`). The
    // record's `+0xb8` count is zeroed where each power move starts, and a Coney target always has an anim stack
    // (`+0xd8`).
    const bool holdStarted = (out.grabStarted || out.tackleStarted) && out.grappleAnim == id::kNone;
    if (m_player && (holdStarted || out.grabMissed || out.tandemBase != id::kNone)) {
        enterStance();
    }
}

void Fighter::updateStance(const FighterInput& input, std::uint32_t phase) {
    const combat::CombatTuning& tuning = combat::combatTuning();
    // The block (R1 held, Player_UpdateActions): the lock and its movement end, the stance stays (state 0x8001), and
    // nothing else of the stance runs while R1 is held.
    if (blocking()) {
        m_lockOn = false;
        m_stanceOn = true;
        return;
    }
    // The lock-on movement hands control back to the free one once there is no target (Human_FightStanceMove).
    if (m_lockOn && m_target == nullptr) {
        m_lockOn = false;
    }
    // The dispatcher's busy gate: a moving attack, a grab's start, a rise and the like keep the stance as it is. A
    // human holding another runs the hold's own update instead, and one in a throw aim runs no stance update
    // (Player_UpdateStanceOrIdle). A grab's or a tackle's intro is not yet a hold: the grabbing state (0xc0) comes at
    // the connect and the tackling one (0x400) from `Tackle_StartMount` at the intro's end (`Tackle_OnIntroEnd`
    // `0x00270560`), so `Player_UpdateActions` (`0x0027c120`) still runs the stance through the intro and its step 3
    // locks the victim. The original also skips it in states 0xf0000, goes to Player_UpdateActionsHidden
    // (0x0027e040) for a hidden player, drops the target of a player in a scene and ends a throw aim on L2.
    // **Coney's choice**: Coney's fighter reaches here in neither down state and runs the same update hidden (only the
    // lock is refused), the scene's drop is not made, and its throw aim is a script's, which L2 does not end.
    const bool holding = m_held != nullptr && m_pair != PairStage::Intro && !m_tacklePending;
    if ((phase & kStanceGate) != 0 || holding || input.throwAiming) {
        return;
    }
    // A target gone from the list is gone: the original's handle resolves to no one.
    if (m_target != nullptr && !targetListed(input, m_target)) {
        m_target = nullptr;
    }
    // 0. The nearest threat within the far distance, else the target held unless he is out. Then a target that is
    // out (knocked out, dying or dead) is dropped with L1's bit, unless his +0x08 holds 0x400000; a target knocked
    // over with health left is kept. When the nearest was the target dropped, there is none. **Coney stand-in**: the
    // original also drops a target in a scene (Human_IsInSceneState), which Coney's targets do not report.
    Combatant* nearest = nearestStanceEnemy(input, tuning.stanceFar);
    if (m_target != nullptr && m_target->health().depleted() && (m_target->heldFlags() & kStanceKeepHeld) == 0) {
        if (nearest == m_target) {
            nearest = nullptr;
        }
        m_l1Lock = false;
        m_target = nullptr;
    }
    const float toNearest =
        nearest != nullptr ? flatDistance(input.position, nearest->position()) : tuning.stanceFar + 1.0F;
    // 1. The sprint (L2 with stamina, +0x08 free of 0x10: the state 0x1000000 that input.sprinting is) clears L1's
    // bit and drops the target; a target beyond 13 m loses L1's bit. **Coney's choice**: the original also ends the
    // hidden state (0x200000, Human_ClearHiddenState) here and in step 2; Coney's ends it in Human::updateHiding(),
    // which reads the same sprint.
    if (input.sprinting && (phase & combat::kPhaseGrabStart) == 0) {
        m_l1Lock = false;
        takeTarget(nullptr);
    }
    const float toTarget = m_target != nullptr ? flatDistance(input.position, m_target->position()) : tuning.stanceFar;
    if (toTarget > kL1ForgetDistance) {
        m_l1Lock = false;
    }
    // 2. L2 held, a free run or a free sprint: nothing else happens, and a stance with +0x08 clear is left with its
    // target. The lock-on walk moves at the combat walk's speed (gait 3), so a run never starts inside it.
    // **Coney's choice**: the original's other cause (flag +0xe0 0x8000000000 while not locked) and a state code 0xe
    // (in step 5 also 0xb) turning into action 7 on the way out have no counterpart in Coney's player.
    const bool l2 = (input.buttons & pad::kL2) != 0;
    const bool running = (input.gait == Gait::Run || input.gait == Gait::Sprint) && phase == 0;
    if (l2 || running) {
        if (m_stanceOn && phase == 0) {
            m_l1Lock = false;
            takeTarget(nullptr);
            leaveStance();
        }
        return;
    }
    // 3. Off the lock-on movement (`Human_FightStanceMove`: not locked, or locked while a throw put him on the free
    // movement) and not hidden (state 0x200000, setLockBlocked()), a threat (or the target kept) within the near
    // distance, or L1's lock (0x8 with 0x4, which a throw keeps), enters the stance: the nearest becomes the target
    // (the first only while +0x08 holds nothing outside 0x320100) and the lock-on movement starts (Player_LockOn). A
    // player holding a set-4 object enters nothing. **Coney's choice**: the original also tests flag +0xe0
    // 0x200000000000, and clears states 0x1008000 on entering; Coney's player has neither (the sprint is
    // input.sprinting, made again each update).
    const bool lockWalk = m_lockOn && !m_lockMoveFree;
    if (!lockWalk && !m_lockBlocked && (toNearest <= tuning.stanceNear || l1Locked())) {
        if (m_animSet == 4) {
            return;
        }
        m_stanceOn = true;
        if (m_target == nullptr && (phase & ~kStanceTakeAllowed) == 0) {
            takeTarget(nearest);
        }
        if (m_target != nullptr) {
            takeTarget(nearest);
            m_lockOn = m_target != nullptr;
            m_lockMoveFree = false;
        }
        return;
    }
    // 4. It holds while L1's release window runs, or while the target is within the far distance; a target beyond the
    // mid distance is swapped for a threat within the near one. No target counts as at the far distance (0x0027d034),
    // so a hidden player, whom step 3 skips, still takes a threat within the near one as his target, without the stance
    // or the lock (docs/research/combat-targets.md#fight-stance, step 4; issue #356).
    if (m_target != nullptr && input.nowMs < m_l1WindowEndMs) {
        return;
    }
    if (toNearest <= tuning.stanceNear && toTarget > tuning.stanceMid) {
        if (phase == 0) {
            takeTarget(nearest);
        }
        return;
    }
    // It also holds while L1's bit is set and he is hidden (0x00227cd8).
    if (toTarget < tuning.stanceFar || input.nowMs <= m_l1WindowEndMs || phase != 0 || l1Locked() ||
        (m_l1Lock && m_lockBlocked)) {
        return;
    }
    // 5. It ends: the target is dropped and the stance and its lock are left. **Coney stand-in**: the original keeps a
    // standing player in the stance (no lock) while an alerted enemy stands within 20 m in his 120 degree view (brain
    // list +0x164, +0x21c); Coney's fighter does not see the brains' lists, so that stance is not entered.
    m_target = nullptr;
    leaveStance();
}

void Fighter::updateL1(const FighterInput& input, std::uint32_t phase) {
    // Player_UpdateActions reaches the L1 handlers only out of the block (R1 held), the busy gate and a hold; the
    // stance update's own returns do not skip them. With no command it clears L1's bit (0x8008). **Coney's choice**:
    // its Human_IsBusy (0x00228258) state test, which also clears the bit, and the hidden branch's clearing of state
    // 0x8000 first are not made: Coney's player keeps no such state word.
    if (blocking() || (phase & kStanceGate) != 0 || m_held != nullptr) {
        return;
    }
    // **Coney's choice**: the hidden player's state 0x20000000, set with the clear, is not kept either.
    if (input.command == combat::command::kNone) {
        m_l1Lock = false;
        return;
    }
    // Let go (the matcher's release command). Hidden (Player_UpdateActionsHidden 0x0027e040), L1's bit clears (0x8
    // only, not the lock's 0x4) and the release window opens whether or not he is in a throw aim, and only then is a
    // throw aim ended. Out of hiding (Player_UpdateActions 0x0027c120) a throw aim is ended instead of
    // Player_OnL1Released, which clears L1's bit and the lock (0xc) and opens the window.
    // **Coney's choice**: the hidden player's state 0x20000000, set with the clear, is not kept, and the aim is not
    // ended in either branch: a throw aim is a script's, which L1 does not end.
    if (input.command == combat::command::kL1Released) {
        if (m_lockBlocked) {
            m_l1Lock = false;
            m_l1WindowEndMs = input.nowMs + kL1ReleaseWindowMs;
        } else if (!input.throwAiming) {
            m_l1Lock = false;
            m_lockOn = false;
            m_l1WindowEndMs = input.nowMs + kL1ReleaseWindowMs;
        }
        return;
    }
    if (input.command != combat::command::kL1Pressed && input.command != combat::command::kL1Held) {
        return;
    }
    // Held does nothing with a set-5 object in hand (the dispatcher's test), under +0x08 0x2000000, while locked, in a
    // throw aim or at a sprint. **Coney stand-in**: the per-player action delay (PlayerRec_GetActionDelayLeft, player
    // state +0x4d / +0x50) that also refuses it is not modelled, and a press is taken as a hold (Player_OnL1Pressed
    // 0x0027da10 picks only inside the release window, and the hold that follows picks anyway).
    if (m_animSet == 5 || (phase & kL1HeldRefused) != 0 || l1Locked() || input.throwAiming ||
        input.gait == Gait::Sprint) {
        return;
    }
    // With no target one is picked, and one there is locked (state 0x8 and Player_LockOn, which a hidden player
    // skips). Hidden, while L1's bit is still clear, a target that is not standing (state 0x3800f0000) is dropped
    // instead; once the hold has set the bit he is kept. **Coney stand-in**: the pick is square's within the mid
    // distance; the original's L1 search (`Player_FindLockTarget` 0x0027b2a8) runs its own passes out to 6 m
    // (docs/research/combat-targets.md#open-questions).
    if (m_target == nullptr) {
        m_target = pickTarget(input, combat::combatTuning().stanceMid);
    }
    if (m_target == nullptr) {
        return;
    }
    if (m_lockBlocked && !m_l1Lock && m_target->state() != TargetState::Standing) {
        m_target = nullptr;
        return;
    }
    if (!m_lockBlocked) {
        m_lockOn = true;
        m_lockMoveFree = false;
        m_stanceOn = true;
    }
    // L1's bit (0x8). **Coney's choice**: a hidden player's hold also sets state 0x20000000, which Coney's player keeps
    // no state word for.
    m_l1Lock = true;
}

} // namespace coney::human
