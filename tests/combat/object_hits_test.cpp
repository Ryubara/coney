// SPDX-License-Identifier: GPL-3.0-or-later
// An object's hit on a human (combat/object_hits.h): the damage `ThrownObject_HitHuman` deals and whether it hurts
// (docs/research/combat-throws.md#object-hits), and the reaction `HitReact_FromObject` plays for it.
#include "combat/object_hits.h"

#include <catch2/catch_test_macros.hpp>

#include "combat/reactions.h"

using coney::combat::decodeHitCode;
using coney::combat::ObjectHitDamage;
using coney::combat::objectHitDamage;
using coney::combat::ObjectHitInput;
using coney::combat::objectHitReaction;
using coney::combat::ObjectHitReaction;

namespace {

// A thrown object of `damage` (CfgObj +0x58) from an AI thrower who is still its last holder.
ObjectHitInput thrown(int damage) {
    return ObjectHitInput{.typeDamage = damage, .flying = true, .attacker = true, .lastHolder = true};
}

} // namespace

TEST_CASE("a thrown object deals its type's damage to a stranger and hurts him", "[combat][object-hit]") {
    // Expected: combat-throws.md#object-hits, confirmed (code)
    const ObjectHitDamage hit = objectHitDamage(thrown(80));
    CHECK(hit.dealt);
    CHECK(hit.damage == 80);
    CHECK(hit.hurt);
    CHECK_FALSE(hit.knife);
}

TEST_CASE("a thrown object's hit on a friend of the thrower is negated and does not hurt", "[combat][object-hit]") {
    // Expected: combat-throws.md#object-hits, confirmed (runtime), run r-20261128-level34-looters-friend-hits (a
    // looter's throw at a fellow looter dealt -80 with the hurt flag 0)
    ObjectHitInput input = thrown(80);
    input.friendOfAttacker = true;
    const ObjectHitDamage hit = objectHitDamage(input);
    CHECK(hit.dealt);
    CHECK(hit.damage == -80);
    CHECK_FALSE(hit.hurt);
}

TEST_CASE("a held object deals its type's damage times the holder's class factor", "[combat][object-hit]") {
    // Expected: combat-throws.md#bat-knockdown, confirmed (runtime) (90 and 72 from a bat in a Fury's hand), and run
    // r-20261128-level34-looters-friend-hits (a held dyn_pipe_a, damage 150, dealt -97 on a fellow looter)
    ObjectHitInput bat{.typeDamage = 90, .holderFactor = 0.8F, .held = true, .attacker = true};
    CHECK(objectHitDamage(bat).damage == 72);
    ObjectHitInput pipe{
        .typeDamage = 150, .holderFactor = 0.65F, .held = true, .attacker = true, .friendOfAttacker = true};
    CHECK(objectHitDamage(pipe).damage == -97);
    // In flight the factor is not applied.
    ObjectHitInput flying = thrown(150);
    flying.holderFactor = 0.65F;
    CHECK(objectHitDamage(flying).damage == 150);
}

TEST_CASE("an object with no holder and no last holder deals nothing", "[combat][object-hit]") {
    // Expected: combat-throws.md#object-hits, confirmed (code): no attacker, the contact only sounds; the same flight
    // with its thrower deals the type's damage.
    const ObjectHitDamage hit = objectHitDamage(ObjectHitInput{.typeDamage = 80, .flying = true});
    CHECK_FALSE(hit.dealt);
    CHECK(hit.damage == 0);
    const ObjectHitDamage withThrower = objectHitDamage(thrown(80));
    CHECK(withThrower.dealt);
    CHECK(withThrower.damage == 80);
}

TEST_CASE("a thrown object's damage changes by kind, thrower and victim", "[combat][object-hit]") {
    // Expected: combat-throws.md#object-hits, confirmed (code)
    // Kind 0x24 from a thrower whose stored gait is above 2: a quarter.
    ObjectHitInput running = thrown(80);
    running.objectKind = 0x24;
    running.attackerGait = 3;
    CHECK(objectHitDamage(running).damage == 20);
    running.attackerGait = 2;
    CHECK(objectHitDamage(running).damage == 80);
    // A Warrior-brained thrower against class 13: half.
    ObjectHitInput warrior = thrown(80);
    warrior.lastHolderWarriorBrain = true;
    warrior.victimClass13 = true;
    CHECK(objectHitDamage(warrior).damage == 40);
    // A player thrower: three times against character types 0x77 and 0x78, 1.25 times against 0x87.
    ObjectHitInput player = thrown(80);
    player.lastHolderPlayer = true;
    player.victimCharType = 0x77;
    CHECK(objectHitDamage(player).damage == 240);
    player.victimCharType = 0x87;
    CHECK(objectHitDamage(player).damage == 100);
    player.victimCharType = 0x10;
    CHECK(objectHitDamage(player).damage == 80);
    // With no last holder (a held swing), neither applies.
    ObjectHitInput held{.typeDamage = 80, .held = true, .attacker = true, .lastHolderPlayer = true};
    held.victimCharType = 0x77;
    CHECK(objectHitDamage(held).damage == 80);
}

TEST_CASE("a thrown knife at its thrower's target deals its type's damage whatever the friend rule",
          "[combat][object-hit]") {
    // Expected: combat-throws.md#object-hits, confirmed (code)
    ObjectHitInput knife = thrown(200);
    knife.objectKind = 0x0b;
    knife.friendOfAttacker = true;
    knife.knifeAimedAtVictim = true;
    const ObjectHitDamage hit = objectHitDamage(knife);
    CHECK(hit.damage == 200);
    CHECK(hit.knife);
    // Character type 0x4f takes his whole health.
    knife.victimCharType = 0x4f;
    knife.victimHealth = 333;
    CHECK(objectHitDamage(knife).damage == 333);
    // Not aimed at him (a friend who is not the target): the friend rule stands.
    knife.knifeAimedAtVictim = false;
    knife.victimCharType = 0;
    const ObjectHitDamage missed = objectHitDamage(knife);
    CHECK(missed.damage == -200);
    CHECK_FALSE(missed.knife);
}

TEST_CASE("a killer's object hit takes the victim's whole health", "[combat][object-hit]") {
    // Expected: combat-throws.md#object-hits, confirmed (code) (Human_DealDamage)
    ObjectHitInput input = thrown(80);
    input.attackerKiller = true;
    input.victimHealth = 250;
    CHECK(objectHitDamage(input).damage == 250);
}

TEST_CASE("an object's hit reaction comes from its anim set or weight", "[combat][object-hit]") {
    // Expected: combat-throws.md#object-hits, confirmed (code)
    // Light (weight under 20): strength 0, high, straight.
    ObjectHitReaction light = objectHitReaction(5, 0, 10);
    CHECK(decodeHitCode(light.code).strength == 0);
    CHECK(decodeHitCode(light.code).height == 2);
    CHECK(decodeHitCode(light.code).direction == 2);
    CHECK_FALSE(light.stuns);
    // 20-49: strength 1 and a stun.
    ObjectHitReaction middle = objectHitReaction(5, 0, 20);
    CHECK(decodeHitCode(middle.code).strength == 1);
    CHECK(middle.stuns);
    // 50 and over: strength 2.
    CHECK(decodeHitCode(objectHitReaction(4, 0, 50).code).strength == 2);
    // Set 2: strength 3 for kind 10, else 2; set 3: strength 2, low.
    CHECK(decodeHitCode(objectHitReaction(2, 10, 10).code).strength == 3);
    CHECK(decodeHitCode(objectHitReaction(2, 3, 10).code).strength == 2);
    const ObjectHitReaction bat = objectHitReaction(3, 3, 50);
    CHECK(decodeHitCode(bat.code).strength == 2);
    CHECK(decodeHitCode(bat.code).height == 0);
    // Kinds 0x22, 0x1d and 8 react toward the object, the others toward the attacker.
    CHECK(objectHitReaction(5, 0x22, 10).fromObject);
    CHECK(objectHitReaction(5, 8, 10).fromObject);
    CHECK_FALSE(objectHitReaction(5, 0, 10).fromObject);
}
