// SPDX-License-Identifier: GPL-3.0-or-later
#include "combat/object_hits.h"

namespace coney::combat {

namespace {

// The object kinds (`+0x86`) the hit reads.
constexpr int kKindKnife = 0x0b;
constexpr int kKindRunQuartered = 0x24;
constexpr int kKindStrongSet2 = 10;
constexpr int kKindPointSideA = 0x22;
constexpr int kKindPointSideB = 0x1d;
constexpr int kKindObjectSide = 8;
// The character types a player's throw deals more to, and the type a knife takes all the health of.
constexpr int kCharTripled1 = 0x77;
constexpr int kCharTripled2 = 0x78;
constexpr int kCharQuarterMore = 0x87;
constexpr int kCharKnifeKills = 0x4f;
// The multipliers.
constexpr float kRunQuarter = 0.25F;
constexpr float kWarriorOnClass13 = 0.5F;
constexpr float kPlayerTriple = 3.0F;
constexpr float kPlayerQuarterMore = 1.25F;
// A stored gait above this is a jog or faster.
constexpr int kJogGait = 2;
// The weights the reaction's strength steps at.
constexpr int kLightWeight = 20;
constexpr int kHeavyWeight = 50;

// A hit code: straight (2), at `height`, of `strength`.
// @coney-only helper of objectHitReaction()
std::uint8_t straightCode(int strength, int height) {
    constexpr int kStraight = 2;
    return static_cast<std::uint8_t>((strength << 4) | (height << 2) | kStraight);
}

} // namespace

ObjectHitDamage objectHitDamage(const ObjectHitInput& input) {
    // WorldObject_OnContact's damage: the type's, times the holder's class factor while held.
    float damage = static_cast<float>(input.typeDamage);
    if (input.held) {
        damage *= input.holderFactor;
    }
    ObjectHitDamage out;
    // No attacker: the contact only sounds.
    if (!input.attacker) {
        return out;
    }
    out.dealt = true;
    out.hurt = true;
    if (input.friendOfAttacker) {
        damage = -damage;
        out.hurt = false;
    }
    if (input.objectKind == kKindRunQuartered && input.attackerGait > kJogGait) {
        damage *= kRunQuarter;
    }
    // A thrown knife at its thrower's target, or at a stranger to him, deals its type's damage outright.
    if (input.flying && input.objectKind == kKindKnife && input.lastHolder && input.knifeAimedAtVictim) {
        out.knife = true;
        damage = static_cast<float>(input.victimCharType == kCharKnifeKills ? input.victimHealth : input.typeDamage);
    }
    // The last holder's own changes (a held object has none).
    if (input.lastHolder) {
        if (input.lastHolderWarriorBrain && input.victimClass13) {
            damage *= kWarriorOnClass13;
        }
        if (input.lastHolderPlayer) {
            if (input.victimCharType == kCharTripled1 || input.victimCharType == kCharTripled2) {
                damage *= kPlayerTriple;
            } else if (input.victimCharType == kCharQuarterMore) {
                damage *= kPlayerQuarterMore;
            }
        }
    }
    out.damage = static_cast<int>(damage);
    // Human_DealDamage: a killer's hit takes the whole health.
    if (out.damage != 0 && input.attackerKiller) {
        out.damage = input.victimHealth;
    }
    return out;
}

ObjectHitReaction objectHitReaction(int animSet, int objectKind, int weight) {
    constexpr int kHigh = 2;
    constexpr int kLow = 0;
    constexpr int kSet2 = 2;
    constexpr int kSet3 = 3;
    ObjectHitReaction out;
    out.fromObject = objectKind == kKindPointSideA || objectKind == kKindPointSideB || objectKind == kKindObjectSide;
    if (animSet == kSet2) {
        out.code = straightCode(objectKind == kKindStrongSet2 ? 3 : 2, kHigh);
    } else if (animSet == kSet3) {
        out.code = straightCode(2, kLow);
    } else if (weight < kLightWeight) {
        out.code = straightCode(0, kHigh);
    } else if (weight < kHeavyWeight) {
        out.code = straightCode(1, kHigh);
        out.stuns = true;
    } else {
        out.code = straightCode(2, kHigh);
    }
    return out;
}

} // namespace coney::combat
