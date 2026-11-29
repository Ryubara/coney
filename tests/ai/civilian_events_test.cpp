// SPDX-License-Identifier: GPL-3.0-or-later
// The civilian's, dealer's and shopkeeper's own event handlers (docs/research/ai-brain-types.md#think-civilian,
// docs/research/ai-brain-types.md#think-dealer, docs/research/ai-brain-types.md#think-shopkeeper): which events each
// takes before the shared handler, the 30 m help calls of their attack answers in place of the shared 20 m one, a
// civilian's flight from violence and a shopkeeper's return to his store. Synthetic scenes.
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ai/brain.h"
#include "ai/brain_events.h"
#include "ai/gangs.h"
#include "ai/goal.h"
#include "ai/hub_goals.h"
#include "ai/idle_goals.h"
#include "support/ai_fixtures.h"

using coney::ai::Brain;
using coney::ai::BrainEvent;
using coney::ai::BrainType;
using coney::ai::GoalType;
using coney::anim::Vec3;
using coney::test::AiScene;

namespace {

// A gang of kind `kind` named `name` with one member of `type` at `feet`.
Brain& member(AiScene& scene, int kind, const std::string& name, Vec3 feet, BrainType type = BrainType::Gang) {
    const int gang = scene.brains.gangs().create(kind, name);
    Brain& brain = scene.add(feet, 0.0F, type);
    scene.brains.gangs().addMember(gang, brain);
    return brain;
}

// A gang soldier of `friendOf`'s gang at `feet` who hears help calls 40 m off: within 30 m he answers a 30 m call, and
// a 20 m one only within 20 m.
Brain& keenFriend(AiScene& scene, const Brain& friendOf, Vec3 feet) {
    Brain& brain = scene.add(feet, 0.0F);
    scene.brains.gangs().addMember(friendOf.gang()->id(), brain);
    brain.senses().helpHearRange = 40.0F;
    return brain;
}

} // namespace

// --- Civilians (type 4) -----------------------------------------------------------------------------------------

TEST_CASE("a civilian takes a new enemy (0xb) as used and calls no one for help", "[ai][events][civilian]") {
    // Expected: ai-brain-types.md#think-civilian, confirmed (code): CivilianBrain_OnEvent 0x002ffb30 returns 1 for 0xb
    // before Brain_DefaultOnEvent 0x00292d80, whose 0xb is the 20 m help call flagged new
    AiScene scene;
    Brain& civilian = member(scene, 1, "Civilians", {44.0F, 40.0F, 0.0F}, BrainType::Civilian);
    Brain& mate = keenFriend(scene, civilian, {48.0F, 40.0F, 0.0F});
    Brain& hostile = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(civilian.onEvent(BrainEvent{.id = coney::ai::kEventEnemyAdded, .other = &hostile}));
    CHECK(civilian.helpCalls() == 0);
    CHECK(mate.target() == nullptr);
}

TEST_CASE("a civilian warned of a stranger's attack calls for help within 30 m and flees from him",
          "[ai][events][civilian]") {
    // Expected: ai-brain-types.md#think-civilian, confirmed (code): CivilianBrain_OnEvent 0x002ffb30 sends 0x10 to
    // CivilianBrain_OnAttackWarning 0x002ff898: a help call within 30 m, a PedReaction goal (0x6b) against the
    // attacker when he may react, and +0x200 raised for an attacker who is not a friend
    AiScene scene;
    Brain& civilian = member(scene, 1, "Civilians", {44.0F, 40.0F, 0.0F}, BrainType::Civilian);
    Brain& mate = keenFriend(scene, civilian, {44.0F, 65.0F, 0.0F}); // 25 m off
    Brain& attacker = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(civilian.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &attacker}));
    CHECK(civilian.helpCalls() == 1);
    CHECK(mate.target() == &attacker);
    REQUIRE(civilian.topGoal() != nullptr);
    CHECK(civilian.topGoal()->type() == GoalType::PedestrianReaction);
    CHECK(civilian.attackWarnings() == 1);
}

TEST_CASE("a civilian hit hard by a stranger answers as to an attack warning; a hit that does not hurt does nothing",
          "[ai][events][civilian]") {
    // Expected: ai-brain-types.md#think-civilian, confirmed (code): CivilianBrain_OnEvent 0x002ffb30 sends event 1 with
    // +0x11 = 1 to CivilianBrain_OnAttackWarning 0x002ff898 and takes event 1 either way
    AiScene scene;
    Brain& civilian = member(scene, 1, "Civilians", {44.0F, 40.0F, 0.0F}, BrainType::Civilian);
    Brain& hitter = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(civilian.onEvent(BrainEvent{.id = coney::ai::kEventDamaged, .other = &hitter, .value = 10, .hurt = false}));
    CHECK(civilian.helpCalls() == 0);
    CHECK(civilian.topGoal() == nullptr);

    CHECK(civilian.onEvent(BrainEvent{.id = coney::ai::kEventDamaged, .other = &hitter, .value = 10}));
    CHECK(civilian.helpCalls() == 1);
    REQUIRE(civilian.topGoal() != nullptr);
    CHECK(civilian.topGoal()->type() == GoalType::PedestrianReaction);
}

TEST_CASE("a civilian of ped type 3 attacked by a stranger fights him instead of fleeing", "[ai][events][civilian]") {
    // Expected: ai-brain-types.md#think-civilian, confirmed (code): CivilianBrain_OnAttackWarning 0x002ff898: ped type
    // 3
    // (+0x26c) and an attacker who is not a friend: threat response 2 and Brain_Fight(attacker, -1, 0)
    AiScene scene;
    Brain& civilian = member(scene, 1, "Civilians", {44.0F, 40.0F, 0.0F}, BrainType::Civilian);
    civilian.senses().pedType = 3;
    Brain& attacker = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(civilian.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &attacker}));
    CHECK(civilian.threatResponse() == 2);
    CHECK(civilian.target() == &attacker);
    CHECK(civilian.findGoal(GoalType::Fight) != nullptr);
    CHECK(civilian.findGoal(GoalType::PedestrianReaction) == nullptr);
}

TEST_CASE("a civilian already reacting is not made to react again", "[ai][events][civilian]") {
    // Expected: ai-brain-types.md#think-civilian, confirmed (code): CivilianBrain_CanReactToCrime 0x002ff198 answers 0
    // under a top goal PedReaction (0x6b), so CivilianBrain_OnAttackWarning 0x002ff898 pushes nothing (it still calls)
    AiScene scene;
    Brain& civilian = member(scene, 1, "Civilians", {44.0F, 40.0F, 0.0F}, BrainType::Civilian);
    Brain& attacker = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);
    REQUIRE(civilian.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &attacker}));
    REQUIRE(civilian.goalCount() == 1);

    CHECK(civilian.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &attacker}));
    CHECK(civilian.goalCount() == 1);
    CHECK(civilian.helpCalls() == 2);
    // With no friend about to take his side, nobody makes the gangs enemies: the shared handler's warning did.
    CHECK_FALSE(coney::ai::Gangs::enemies(civilian.gang(), attacker.gang()));
}

TEST_CASE("a civilian who sees strangers fight within 15 m of the victim flees; beyond, or of ped type 3, he does not",
          "[ai][events][civilian]") {
    // Expected: ai-brain-types.md#think-civilian, confirmed (code): CivilianBrain_OnEvent 0x002ffb30, event 0x14 with
    // no side (Brain_PickSideInFight 0x002912b0): ped type 3 ignores it; others within 15 m (225 squared) of the victim
    // who may react push PedReaction (0x6b)
    AiScene scene;
    Brain& near = member(scene, 1, "Civilians", {44.0F, 50.0F, 0.0F}, BrainType::Civilian);
    Brain& far = scene.add({44.0F, 60.0F, 0.0F}, 0.0F, BrainType::Civilian);
    scene.brains.gangs().addMember(near.gang()->id(), far);
    Brain& tough = scene.add({46.0F, 50.0F, 0.0F}, 0.0F, BrainType::Civilian);
    scene.brains.gangs().addMember(near.gang()->id(), tough);
    tough.senses().pedType = 3;
    Brain& victim = member(scene, 19, "Punks", {44.0F, 40.0F, 0.0F});
    Brain& aggressor = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);
    const BrainEvent violence{.id = coney::ai::kEventViolence, .other = &aggressor, .victim = &victim};

    CHECK(near.onEvent(violence));
    REQUIRE(near.topGoal() != nullptr);
    CHECK(near.topGoal()->type() == GoalType::PedestrianReaction);
    CHECK(far.onEvent(violence)); // 20 m off
    CHECK(far.topGoal() == nullptr);
    CHECK(tough.onEvent(violence));
    CHECK(tough.topGoal() == nullptr);
    CHECK(near.helpCalls() + far.helpCalls() + tough.helpCalls() == 0);
}

TEST_CASE("a civilian who does not react to violence leaves it alone", "[ai][events][civilian]") {
    // Expected: ai-brain-types.md#think-civilian, confirmed (code): CivilianBrain_OnEvent 0x002ffb30 returns 1 for 0x14
    // when +0x09 is set or +0x267 is clear
    AiScene scene;
    Brain& civilian = member(scene, 1, "Civilians", {44.0F, 45.0F, 0.0F}, BrainType::Civilian);
    civilian.senses().reactsToViolence = false;
    Brain& victim = member(scene, 19, "Punks", {44.0F, 40.0F, 0.0F});
    Brain& aggressor = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(civilian.onEvent(BrainEvent{.id = coney::ai::kEventViolence, .other = &aggressor, .victim = &victim}));
    CHECK(civilian.topGoal() == nullptr);
}

TEST_CASE("a civilian who hears a friend's help call flees from the aggressor", "[ai][events][civilian]") {
    // Expected: ai-brain-types.md#think-civilian, confirmed (code): CivilianBrain_OnEvent 0x002ffb30, event 0x14 with a
    // side (the aggressor, a threat once he hits a friend): within 15 m of him and free to react, PedReaction against
    // him. Coney stand-in: no crime is reported (CallPolice and CallGang are #1749's), so it is the fallback
    // PedReaction of 0x00300214
    AiScene scene;
    Brain& victim = member(scene, 1, "Civilians", {44.0F, 40.0F, 0.0F}, BrainType::Civilian);
    Brain& civilian = scene.add({44.0F, 48.0F, 0.0F}, 0.0F, BrainType::Civilian);
    scene.brains.gangs().addMember(victim.gang()->id(), civilian);
    Brain& aggressor = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);

    coney::ai::broadcastHelpCall(victim, coney::ai::kHelpCallShared, &aggressor);
    REQUIRE(civilian.topGoal() != nullptr);
    CHECK(civilian.topGoal()->type() == GoalType::PedestrianReaction);
}

// --- Dealers (type 5) -------------------------------------------------------------------------------------------

TEST_CASE("a dealer takes a new enemy (0xb) and violence (0x14) as used and calls no one for help",
          "[ai][events][dealer]") {
    // Expected: ai-brain-types.md#think-dealer, confirmed (code): DealerBrain_OnEvent 0x00303178 returns 1 for 0xb and
    // 0x14 with no other work. The 0x14 check pins only the return value: the shared handler has nothing for 0x14
    AiScene scene;
    Brain& dealer = member(scene, 24, "Dealers", {44.0F, 40.0F, 0.0F}, BrainType::Dealer);
    Brain& mate = keenFriend(scene, dealer, {48.0F, 40.0F, 0.0F});
    Brain& hostile = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(dealer.onEvent(BrainEvent{.id = coney::ai::kEventEnemyAdded, .other = &hostile}));
    CHECK(dealer.helpCalls() == 0);
    CHECK(mate.target() == nullptr);
    CHECK(dealer.onEvent(BrainEvent{.id = coney::ai::kEventViolence, .other = &hostile, .victim = &mate}));
}

TEST_CASE("a dealer attacked by a stranger calls for help within 30 m and makes no gang enemies",
          "[ai][events][dealer]") {
    // Expected: ai-scripting.md#dealer-buy, confirmed (code): DealerBrain_OnHit 0x00302ff0 (events 0x10 and 1 with
    // +0x11 = 1): Gang_BroadcastHelpCall at 30 m; a gang soldier's attack on a dealer who may react
    // (DealerBrain_CanReactToHit 0x00302df8, an empty stack) returns before +0x200 is raised; the gangs are made
    // enemies only in its fight branch (DealerBrain_FleeOrFight, #75)
    AiScene scene;
    Brain& dealer = member(scene, 24, "Dealers", {44.0F, 40.0F, 0.0F}, BrainType::Dealer);
    Brain& mate = keenFriend(scene, dealer, {44.0F, 65.0F, 0.0F}); // 25 m off
    Brain& attacker = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(dealer.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &attacker}));
    CHECK(dealer.helpCalls() == 1);
    CHECK(mate.target() == &attacker);
    CHECK(dealer.attackWarnings() == 0);

    CHECK(dealer.onEvent(BrainEvent{.id = coney::ai::kEventDamaged, .other = &attacker, .value = 10, .hurt = false}));
    CHECK(dealer.helpCalls() == 1);
    CHECK(dealer.onEvent(BrainEvent{.id = coney::ai::kEventDamaged, .other = &attacker, .value = 10}));
    CHECK(dealer.helpCalls() == 2);
}

TEST_CASE("a dealer hit by a Warrior who is no threat calls only when he is the Warriors' chosen target",
          "[ai][events][dealer]") {
    // Expected: ai-scripting.md#dealer-buy, confirmed (code): DealerBrain_OnHit 0x00302ff0: a Warrior (type 3) attacker
    // who is no threat (Human_IsThreatTo) counts only when the dealer is his gang's target (gang +0x10)
    AiScene scene;
    Brain& dealer = member(scene, 24, "Dealers", {44.0F, 40.0F, 0.0F}, BrainType::Dealer);
    Brain& warrior = member(scene, 0, "Warriors", {45.0F, 40.0F, 0.0F}, BrainType::Warrior);
    scene.run(1);

    CHECK(dealer.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &warrior}));
    CHECK(dealer.helpCalls() == 0);
    CHECK(dealer.attackWarnings() == 0);

    warrior.gang()->setChosenTarget(&dealer);
    CHECK(dealer.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &warrior}));
    CHECK(dealer.helpCalls() == 1);
    CHECK(dealer.attackWarnings() == 1);
}

TEST_CASE("a dealer attacked by a stranger counts the attack unless he may react and the attacker is a gang soldier",
          "[ai][events][dealer]") {
    // Expected: ai-scripting.md#dealer-buy, confirmed (code): DealerBrain_OnHit 0x00302ff0 returns before raising
    // +0x200 only when DealerBrain_CanReactToHit 0x00302df8 answers 1 (not down or dead; an empty stack, or the dealer
    // goal 0x80, goal 1, or Spectate 0x10 with no fight goal on top) and the attacker's brain is a gang soldier's (type
    // 2); otherwise a stranger raises it
    AiScene scene;
    Brain& idle = member(scene, 24, "Dealers", {44.0F, 40.0F, 0.0F}, BrainType::Dealer);
    Brain& busy = scene.add({44.0F, 44.0F, 0.0F}, 0.0F, BrainType::Dealer);
    scene.brains.gangs().addMember(idle.gang()->id(), busy);
    Brain& soldier = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    Brain& passer = member(scene, 1, "Civilians", {45.0F, 44.0F, 0.0F}, BrainType::Civilian);
    scene.run(1);
    REQUIRE(busy.pushGoal(std::make_unique<coney::ai::IdleGoal>()));

    CHECK(idle.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &soldier}));
    CHECK(idle.attackWarnings() == 0);
    CHECK(idle.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &passer}));
    CHECK(idle.attackWarnings() == 1);
    // An Idle goal on top: he may not react, so the soldier's attack counts.
    CHECK(busy.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &soldier}));
    CHECK(busy.attackWarnings() == 1);
}

// --- Shopkeepers (type 6) ---------------------------------------------------------------------------------------

namespace {

// A shopkeeper minding a store of `range` with no services (nothing runs his goal here), one Idle goal above it.
struct Shop {
    coney::ai::HubGoalServices services;
    std::vector<coney::ai::SaidLine> said;
    Brain* keeper = nullptr;

    Shop(AiScene& scene, Vec3 feet, float range) {
        keeper = &member(scene, 25, "Shop", feet, BrainType::CivilianDi);
        REQUIRE(keeper->pushGoal(
            std::make_unique<coney::ai::ShopkeeperGoal>(0.0, 2, false, range, "", "", false, services, said)));
        REQUIRE(keeper->pushGoal(std::make_unique<coney::ai::IdleGoal>()));
    }
};

} // namespace

TEST_CASE("a shopkeeper takes a new enemy (0xb) as used and calls no one for help", "[ai][events][shopkeeper]") {
    // Expected: ai-brain-types.md#think-shopkeeper, confirmed (code): CivlCoDiBrain_OnEvent 0x00304228 returns 1 for
    // 0xb
    AiScene scene;
    Shop shop(scene, {44.0F, 40.0F, 0.0F}, 10.0F);
    Brain& mate = keenFriend(scene, *shop.keeper, {48.0F, 40.0F, 0.0F});
    Brain& hostile = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(shop.keeper->onEvent(BrainEvent{.id = coney::ai::kEventEnemyAdded, .other = &hostile}));
    CHECK(shop.keeper->helpCalls() == 0);
    CHECK(mate.target() == nullptr);
}

TEST_CASE("a shopkeeper attacked calls for help within 30 m and goes back to minding his store",
          "[ai][events][shopkeeper]") {
    // Expected: ai-brain-types.md#think-shopkeeper, confirmed (code): CivlCoDiBrain_OnEvent 0x00304228 sends 0x10 to
    // ShopkeeperBrain_OnDisturbance 0x00304070 (reason 1, call help): a help call within 30 m; free to fight
    // (Brain_IsFreeToFight 0x00304030) with a Shopkeeper goal, the goals above it popped; +0x200 raised
    AiScene scene;
    Shop shop(scene, {44.0F, 40.0F, 0.0F}, 10.0F);
    Brain& mate = keenFriend(scene, *shop.keeper, {44.0F, 65.0F, 0.0F}); // 25 m off
    Brain& attacker = member(scene, 21, "Others", {45.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(shop.keeper->onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &attacker}));
    CHECK(shop.keeper->helpCalls() == 1);
    CHECK(mate.target() == &attacker);
    CHECK(shop.keeper->attackWarnings() == 1);
    REQUIRE(shop.keeper->topGoal() != nullptr);
    CHECK(shop.keeper->topGoal()->type() == GoalType::Shopkeeper);
}

TEST_CASE("a shopkeeper who sees violence goes back to his store without calling for help",
          "[ai][events][shopkeeper]") {
    // Expected: ai-brain-types.md#think-shopkeeper, confirmed (code): CivlCoDiBrain_OnEvent 0x00304228 sends 0x14 to
    // ShopkeeperBrain_OnDisturbance 0x00304070 with the side Brain_PickSideInFight 0x002912b0 picks, reason 2, no call
    AiScene scene;
    Shop shop(scene, {44.0F, 40.0F, 0.0F}, 10.0F);
    Brain& victim = scene.add({46.0F, 40.0F, 0.0F}, 0.0F);
    scene.brains.gangs().addMember(shop.keeper->gang()->id(), victim);
    Brain& aggressor = member(scene, 21, "Others", {47.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(shop.keeper->onEvent(BrainEvent{.id = coney::ai::kEventViolence, .other = &aggressor, .victim = &victim}));
    CHECK(shop.keeper->helpCalls() == 0);
    REQUIRE(shop.keeper->topGoal() != nullptr);
    CHECK(shop.keeper->topGoal()->type() == GoalType::Shopkeeper);
}

TEST_CASE("a shopkeeper told of a player spotted goes back to minding only with the player within half his range",
          "[ai][events][shopkeeper]") {
    // Expected: ai-brain-types.md#think-shopkeeper, confirmed (code): CivlCoDiBrain_OnEvent 0x00304228, event 10: with
    // a Shopkeeper goal not disturbed (+0x54) in state 0 (+0x30), a player whose squared distance is within the goal's
    // range squared (+0x38, ShopkeeperGoal_Init 0x002e5ae0) over 4, at least 16, pops the goals above it
    AiScene scene;                                       // the player stands at (40, 40)
    Shop beyondHalf(scene, {40.0F, 50.0F, 0.0F}, 16.0F); // 10 m off, half the range 8 m
    Shop near(scene, {40.0F, 34.0F, 0.0F}, 16.0F);       // 6 m off, within 8 m
    Shop floor(scene, {43.5F, 40.0F, 0.0F}, 2.0F);       // 3.5 m off: half the range is 1 m, the floor 4 m
    Shop beyondFloor(scene, {45.0F, 45.0F, 0.0F}, 2.0F); // 7.1 m off, beyond the 4 m floor
    scene.run(1);

    for (Shop* shop : {&beyondHalf, &near, &floor, &beyondFloor}) {
        CHECK(shop->keeper->onEvent(BrainEvent{.id = coney::ai::kEventSpottedPlayer, .victim = shop->keeper}));
    }
    CHECK(beyondHalf.keeper->topGoal()->type() == GoalType::Idle);
    CHECK(near.keeper->topGoal()->type() == GoalType::Shopkeeper);
    CHECK(floor.keeper->topGoal()->type() == GoalType::Shopkeeper);
    CHECK(beyondFloor.keeper->topGoal()->type() == GoalType::Idle);
}

TEST_CASE("a shopkeeper told of a player spotted measures the player's distance across the ground only",
          "[ai][events][shopkeeper]") {
    // Expected: ai-brain-types.md#think-shopkeeper, confirmed (code): CivlCoDiBrain_OnEvent 0x00304228, event 10, sums
    // the squares of the x and y offsets only (no z term, unlike Vec_DistSq 0x00336ce0), so a player on another floor
    // within half the range across the ground sends the shopkeeper back to minding
    AiScene scene;                                   // the player stands at (40, 40, 0)
    Shop raised(scene, {40.0F, 34.0F, 6.0F}, 16.0F); // 6 m off across the ground, 8.5 m in 3D; half the range 8 m
    scene.run(1);

    CHECK(raised.keeper->onEvent(BrainEvent{.id = coney::ai::kEventSpottedPlayer, .victim = raised.keeper}));
    CHECK(raised.keeper->topGoal()->type() == GoalType::Shopkeeper);
}

TEST_CASE("a dealer or a shopkeeper attacked with no friend about makes no gang enemies", "[ai][events][dealer]") {
    // Expected: ai-scripting.md#dealer-buy and ai-brain-types.md#think-shopkeeper, confirmed (code): DealerBrain_OnHit
    // 0x00302ff0 and ShopkeeperBrain_OnDisturbance 0x00304070 make no gang enemies (the dealer's fight branch, #75,
    // does), where Brain_DefaultOnEvent 0x00292d80's attack warning makes the gangs enemies
    AiScene scene;
    Brain& dealer = member(scene, 24, "Dealers", {44.0F, 40.0F, 0.0F}, BrainType::Dealer);
    Shop shop(scene, {54.0F, 40.0F, 0.0F}, 10.0F);
    Brain& attacker = member(scene, 21, "Others", {49.0F, 40.0F, 0.0F});
    scene.run(1);

    CHECK(dealer.onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &attacker}));
    CHECK(shop.keeper->onEvent(BrainEvent{.id = coney::ai::kEventAttackWarning, .other = &attacker}));
    CHECK_FALSE(coney::ai::Gangs::enemies(dealer.gang(), attacker.gang()));
    CHECK_FALSE(coney::ai::Gangs::enemies(shop.keeper->gang(), attacker.gang()));
}
