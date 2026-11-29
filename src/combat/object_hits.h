// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

// An object's hit on a human: what a world object's body touching a human deals (a thrown object, or one swung in a
// hand), whether the hit hurts, and the reaction the victim plays for it.
// Research: docs/research/combat-throws.md#object-hits

namespace coney::combat {

/// What the damage of an object's hit reads. The attacker is the object's holder, or else its last holder (`+0x11c`,
/// who threw it); the caller answers the tests on the humans.
struct ObjectHitInput {
    int typeDamage = 0;        ///< The type's `CfgObj` u16 `+0x58`.
    int objectKind = 0;        ///< The type's kind `+0x86`.
    float holderFactor = 1.0F; ///< The holder's power-class first float (`Human_GetClassRecord`); read only when held.
    bool held = false;         ///< In a hand: the damage is × holderFactor.
    bool flying = false;       ///< Object flag `0x4000000` (thrown or dropped, in the air).
    bool attacker = false;     ///< A holder, or else a last holder: without one the hit deals nothing.
    bool lastHolder = false;   ///< `+0x11c` names a human (a thrown object's thrower); a held object's is empty.
    bool friendOfAttacker = false;       ///< `Human_IsFriendly(attacker, victim)`.
    int attackerGait = 0;                ///< The attacker's stored gait `+0x1a8`.
    bool attackerKiller = false;         ///< The attacker has human flag `0x20` (`Human_DealDamage`).
    bool lastHolderWarriorBrain = false; ///< The last holder's brain is of type 3 (a Warrior's).
    bool lastHolderPlayer = false;       ///< The last holder is a pad player (`+0x1b0` not −1).
    /// A thrown knife: the victim is its last holder's target, or not his friend.
    bool knifeAimedAtVictim = false;
    bool victimClass13 = false; ///< `Human_IsClass13(victim)`.
    int victimCharType = 0;     ///< The victim's character type `+0xcc`.
    int victimHealth = 0;       ///< The victim's health (record `+0x144`).
};

/// What an object's hit deals.
struct ObjectHitDamage {
    int damage = 0;     ///< The damage `Human_DealDamage` is given; negative against a friend (it takes no health).
    bool hurt = false;  ///< `Human_DealDamage`'s fifth argument, event 1's flag `+0x11`: false against a friend.
    bool dealt = false; ///< False with no attacker: the hit only sounds.
    bool knife = false; ///< A thrown knife at its target: it sticks in him unless it breaks on the hit.
};

/// The damage of an object's hit on a human: the type's `+0x58` (× the holder's class factor when held), negated
/// against a friend of the attacker with the hurt flag off; × 0.25 for kind `0x24` from an attacker whose stored gait
/// is above 2; a thrown knife at its last holder's target or a stranger to him deals the type's `+0x58` (the victim's
/// health for character type `0x4f`); then, with a last holder, × 0.5 from a Warrior-brained one against class 13,
/// and from a player × 3 against character types `0x77` and `0x78` and × 1.25 against `0x87`. The damage is truncated
/// to an integer, and a killer attacker's nonzero damage becomes the victim's health. The held object's class factor is
/// `WorldObject_OnContact`'s (`0x00394050`), which hands the damage over. **Coney stand-ins** (`Human_DealDamage`):
/// the hurt flag is not cleared for an attacker hidden in a shadow (brain `+0x2d4`, which Coney's brains do not keep)
/// who is out of the victim's sight or over 12 m from him; event 1 goes at the brains' next report
/// (ai::Brains::objectHit()) without the hit's body part or object; and the props an uncuffed victim carries are not
/// dropped on the hit (`Human_ReleaseCarriedProps`).
/// @orig 0x00392b88 ThrownObject_HitHuman (unknown)
/// @orig 0x0021d680 Human_DealDamage (unknown)
[[nodiscard]] ObjectHitDamage objectHitDamage(const ObjectHitInput& input);

/// The reaction an object's hit plays.
struct ObjectHitReaction {
    std::uint8_t code = 0;   ///< The hit code (combat::decodeHitCode()): straight, its height and strength.
    bool stuns = false;      ///< The reaction is asked to stun (a type weighing 20 to 49).
    bool fromObject = false; ///< The side is the object's (kinds `0x22`, `0x1d`, 8), not the attacker's.
};

/// `HitReact_FromObject`'s reaction by the type: anim set 2 strength 3 for kind 10 else 2, high; set 3 strength 2,
/// low; any other by the weight `+0x62`: under 20 strength 0, 20-49 strength 1 and a stun, 50 and over strength 2,
/// each high; always straight. The side is the object's for kinds `0x22`, `0x1d` and 8, else the attacker's. (The
/// original's other branch, a side from a stored point and none for kind 8, is for a hit with no object, which an
/// object's hit never is.)
/// @orig 0x0026b170 HitReact_FromObject (unknown)
[[nodiscard]] ObjectHitReaction objectHitReaction(int animSet, int objectKind, int weight);

} // namespace coney::combat
