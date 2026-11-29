// SPDX-License-Identifier: GPL-3.0-or-later
#include "combat/grab.h"

#include <algorithm>
#include <cmath>

namespace coney::combat {

namespace {

// Straight-line distance between two points.
float distanceBetween(const anim::Vec3& a, const anim::Vec3& b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
}

} // namespace

bool grabAllowed(std::uint32_t phaseFlags) { return (phaseFlags & kGrabRefusingPhases) == 0; }

float grabSearchRange(const AnimRangeList& ranges, GrabKind kind, float scale) {
    const int id = kind == GrabKind::Tackle ? anim_id::kTackleIntro : anim_id::kGrabIntro;
    return ranges.farRange(static_cast<std::size_t>(id)) * scale;
}

bool replacesKept(float distance, float kept, bool any) {
    // SortByKeyAscending sorts the pairs by their key with Libc_QsortBsd and Cmp_KeyAscending (0 for equal keys): below
    // 7 entries an insertion sort that swaps only past a greater key, so the earliest of the smallest keys comes first.
    // Coney's stand-in: the same rule from 7 entries, where the qsort's partition may put a later equal first (left for
    // #1742, which builds the searches' lists and sorts them with the port, coney::sortByKeyAscending()).
    return any ? distance < kept : distance <= kept;
}

std::size_t nearestTarget(const anim::Vec3& from, std::span<const TargetCandidate> candidates, float range) {
    std::size_t best = kNoTarget;
    float bestDistance = range;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (!candidates[i].available) {
            continue;
        }
        const float distance = distanceBetween(from, candidates[i].position);
        if (replacesKept(distance, bestDistance, best != kNoTarget)) {
            best = i;
            bestDistance = distance;
        }
    }
    return best;
}

float strongGrappleRange(const AnimRangeList& ranges) {
    const auto id = static_cast<std::size_t>(anim_id::kRunningAttackDive);
    const AnimRange* range = ranges.find(id);
    const float scaledReach = range != nullptr ? range->reach * 1.25F : 0.0F;
    return std::max(ranges.farRange(id), scaledReach);
}

std::size_t nearestInCone(const anim::Vec3& from, const anim::Vec3& aim, std::span<const TargetCandidate> candidates,
                          float range, float halfAngle, float maxHeight) {
    const float aimLength = std::hypot(aim.x, aim.y);
    const float cosLimit = std::cos(halfAngle);
    std::size_t best = kNoTarget;
    float bestDistance = range;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const anim::Vec3& at = candidates[i].position;
        const float dx = at.x - from.x;
        const float dy = at.y - from.y;
        const float distance = std::hypot(dx, dy);
        if (!candidates[i].available || std::fabs(at.z - from.z) > maxHeight ||
            !replacesKept(distance, bestDistance, best != kNoTarget)) {
            continue;
        }
        // Within the cone: the cosine of the angle between the aim and the way to it (one standing on the player's
        // feet is in every cone).
        if (distance > 1e-4F && aimLength > 1e-4F && (dx * aim.x + dy * aim.y) / (distance * aimLength) < cosLimit) {
            continue;
        }
        best = i;
        bestDistance = distance;
    }
    return best;
}

int throwAttack(Side side, bool wallInReach) {
    switch (side) {
    case Side::Front:
        return wallInReach ? anim_id::kThrow2Front : anim_id::kThrow1Front;
    case Side::Right:
        return wallInReach ? anim_id::kThrow2Right : anim_id::kThrow1Right;
    case Side::Rear:
        return wallInReach ? anim_id::kThrow2Rear : anim_id::kThrow1Rear;
    case Side::Left:
        return wallInReach ? anim_id::kThrow2Left : anim_id::kThrow1Left;
    }
    return anim_id::kThrow1Front;
}

GrabOutcome updateGrab(const GrabInput& input, PowerMeter& power, const CombatTuning& tuning, CombatRandom& random) {
    GrabOutcome outcome;
    // Spends `fraction` of the meter, except in rage.
    const auto spend = [&](float fraction) { return input.raging ? 0 : power.spend(fraction); };
    // A power move goes ahead with more than the endurance fraction (or in rage), else the grab is released.
    const auto powerMove = [&](GrabAction action, int animId) {
        if (!input.raging && power.fraction() <= tuning.powerEndurance) {
            outcome.action = GrabAction::Release;
            return;
        }
        outcome.action = action;
        outcome.animId = animId;
        outcome.powerSpent = spend(tuning.powerEndurance);
    };
    // A move with a partner point needs the victim in its place: otherwise nothing happens.
    const bool placed = input.victimInPlace;
    switch (input.command) {
    case command::kSquarePressed:
        if (!placed) {
            break;
        }
        outcome.action = GrabAction::Strike;
        outcome.animId = random.coin() ? anim_id::kGrabComboStrike2 : anim_id::kGrabComboStrike1;
        outcome.powerSpent = spend(tuning.grabStrikeCost * kPlayerStrikeCostShare);
        break;
    case command::kCrossLongHold:
        if (!placed) {
            break;
        }
        outcome.action = GrabAction::Strike;
        outcome.animId = anim_id::kGrabComboStrike3;
        outcome.powerSpent = spend(tuning.grabStrikeCost * kPlayerStrikeCostShare);
        break;
    case command::kCrossSquare: {
        // (Circle + cross is 63 for an AI grabber only: a player's grab has no branch for it.)
        if (!placed) {
            break;
        }
        powerMove(GrabAction::PowerStrike, input.raging ? anim_id::kGrabPower2Strike1 : anim_id::kGrabPower1Strike1);
        outcome.spinFirst = outcome.action == GrabAction::PowerStrike && input.fromRear;
        break;
    }
    case command::kTrianglePressed:
        if (input.victimMuggable) {
            outcome.action = GrabAction::Mug;
        }
        break;
    case command::kCirclePressed:
    case command::kCircleTapped:
    case command::kCircleHeld:
        // Circle is any of its press, tap and hold (`PlayerCmd_IsCircleAny`): an AI grabber's throws and its circle
        // are the tap's 0xd. A player's later tap or hold reaches here only once the press's move has given back its
        // bits. The stick decides between a throw and, from the rear, the spin to the front.
        if (input.stick.magnitude() > kThrowStick) {
            // Only a front hold's plain throw (147-153, `Attack_StartPaired`) checks the place: not a wall throw, and
            // not the rear hold's path (`Grab_StartPairedMove`), which spins to the front first
            // (docs/research/combat-throws.md#throw-direction, items 4 and 5).
            if (!placed && !input.rearThrow && !input.wallInReach) {
                break;
            }
            powerMove(GrabAction::Throw, throwAttack(sideOf(input.stick.angleDegrees()), input.wallInReach));
            outcome.spinFirst = outcome.action == GrabAction::Throw && input.rearThrow;
        } else if (input.fromRear) {
            outcome.action = GrabAction::Spin;
            outcome.animId = anim_id::kGrabSpinToFront;
        } else {
            // From the front, no check and no cost: the pair goes down to the mount.
            outcome.action = GrabAction::Mount;
            outcome.animId = anim_id::kGrabMount;
        }
        break;
    case command::kR1Pressed:
    case command::kGrabSpin:
        outcome.action = GrabAction::Spin;
        outcome.animId = input.fromRear ? anim_id::kGrabSpinToFront : anim_id::kGrabSpinToRear;
        break;
    case command::kL2Held:
        outcome.action = GrabAction::LetGo;
        outcome.animId = anim_id::kGrabLetGo;
        break;
    default:
        break;
    }
    return outcome;
}

MountOutcome updateMount(const MountInput& input, PowerMeter& power, const CombatTuning& tuning, CombatRandom& random) {
    MountOutcome outcome;
    // Spends `fraction` of the meter, except in rage.
    const auto spend = [&](float fraction) { return input.raging ? 0 : power.spend(fraction); };
    switch (input.command) {
    case command::kSquarePressed:
        outcome.action = MountAction::Strike;
        outcome.animId = random.coin() ? anim_id::kMountStrike2 : anim_id::kMountStrike1;
        outcome.powerSpent = spend(tuning.grabStrikeCost * kPlayerStrikeCostShare);
        break;
    case command::kCrossLongHold:
        outcome.action = MountAction::Strike;
        outcome.animId = anim_id::kMountStrike3;
        outcome.powerSpent = spend(tuning.grabStrikeCost * kPlayerStrikeCostShare);
        break;
    case command::kCrossSquare:
        // A power strike needs more than the endurance fraction (or rage); short of it the player gets off.
        if (!input.raging && power.fraction() <= tuning.powerEndurance) {
            outcome.action = MountAction::GetOff;
            outcome.animId = anim_id::kMountRelease;
            break;
        }
        outcome.action = MountAction::PowerStrike;
        outcome.animId = input.raging ? anim_id::kMountPower2 : anim_id::kMountPower1;
        outcome.powerSpent = spend(tuning.powerEndurance);
        break;
    case command::kCirclePressed:
    case command::kCircleTapped:
    case command::kCircleHeld:
        outcome.action = MountAction::ToHold;
        outcome.animId = anim_id::kMountPickup;
        break;
    case command::kL2Held:
        outcome.action = MountAction::GetOff;
        outcome.animId = anim_id::kMountRelease;
        break;
    default:
        break;
    }
    return outcome;
}

} // namespace coney::combat
