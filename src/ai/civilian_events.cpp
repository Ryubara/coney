// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/civilian_events.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <vector>

#include "ai/brain.h"
#include "ai/brain_events.h"
#include "ai/fidget_action.h"
#include "ai/gangs.h"
#include "ai/goal.h"
#include "ai/hub_goals.h"
#include "ai/threats.h"
#include "animation/anim_math.h"
#include "human/human.h"

namespace coney::ai {

namespace {

// The goal ids the civilian's handlers test that Coney builds no goal for: CallPolice, the `0x11` goal and Hostile.
constexpr int kCallPoliceGoal = 0x6d;
constexpr int kGoal0x11 = 0x11;
constexpr int kHostileGoal = 0x72;
// The bum's class roles (`CharClass` `+0x11b` 6 and 7).
constexpr int kBumRole = 6;
constexpr int kBumRoleOther = 7;
// The ped type who stands up to attackers (`+0x26c`), and the threat response he fights with.
constexpr int kStandsUpPedType = 3;
constexpr int kFightingThreat = 2;
// How near a civilian must be to the violence to react, metres squared (15 m).
constexpr float kReactRangeSquared = 225.0F;
// The shopkeeper's spotted player: within the range squared over 4, at least this, metres squared (4 m).
constexpr float kShopReturnFloorSquared = 16.0F;
constexpr float kShopReturnShare = 0.25F;
// The shopkeeper's disturbance reasons.
constexpr int kReasonAttack = 1;
constexpr int kReasonViolence = 2;

// The squared distance between two brains' humans, in 3D (`Vec_DistSq`).
// @coney-only a shorthand for the distance the handlers measure in place
float distanceSquared(const Brain& brain, const Brain& other) {
    const anim::Vec3 offset = anim::subtract(other.human().position(), brain.human().position());
    return anim::dot(offset, offset);
}

// The squared distance between two brains' humans across the ground (x and y only), as the shopkeeper's event 10
// measures it in place.
// @coney-only a shorthand for the distance the shopkeeper's handler measures in place
float groundDistanceSquared(const Brain& brain, const Brain& other) {
    const anim::Vec3 offset = anim::subtract(other.human().position(), brain.human().position());
    return (offset.x * offset.x) + (offset.y * offset.y);
}

// The top goal's id as the original's numbers it, -1 for none.
// @coney-only a shorthand for the top goal's type test the handlers make in place
int topGoalId(const Brain& brain) {
    const Goal* top = brain.topGoal();
    return top == nullptr ? -1 : static_cast<int>(top->type());
}

// Whether `brain` is a bum (his class role, `CharClass` `+0x11b`, 6 or 7).
// @coney-only a shorthand for the class test the civilian's handler makes in place
bool isBum(const Brain& brain) {
    const std::optional<int> role = classRole(brain);
    return role.has_value() && (*role == kBumRole || *role == kBumRoleOther);
}

// A MoveToUseFlag goal on top is popped before a civilian reacts.
// @coney-only a shorthand for the pop the civilian's handler makes in place
void popUseFlag(Brain& brain) {
    if (topGoalId(brain) == static_cast<int>(GoalType::MoveToUseFlag)) {
        brain.popGoal();
    }
}

// The pedestrian reaction against `target` pushed on `brain` (`PedReactionGoal_Push(brain, target, 0)`). **Coney
// stand-ins**: the goal is Coney's flight from where `target` stands (PedestrianReactionGoal), and the human's clip is
// not stopped first (`Human_UseAnim(0, 0)`).
// @orig 0x002aa490 PedReactionGoal_Push (unknown)
void pushPedReaction(Brain& brain, const Brain& target) {
    static_cast<void>(brain.pushGoal(std::make_unique<PedestrianReactionGoal>(target.human().position())));
}

// Whether a civilian may react to a crime (`CivilianBrain_CanReactToCrime`): his brain not dead, his human not down or
// dead, and either no goal, or a top goal other than PedReaction, MoveToExitFlag, CallPolice, CallGang, ThrowObject,
// `0x11`, Peddler and StationaryThrower with no fight goal and no gang tactic. Under BumLogic the bum's own test
// answers. **Coney stand-in**: Coney's BumLogic keeps no deal state, so the bum's test (`Bum_IsBusy`) answers no; a
// brain with no gang has no tactic.
// @orig 0x002ff198 CivilianBrain_CanReactToCrime (unknown)
bool canReactToCrime(Brain& brain) {
    constexpr std::array<int, 8> kBusyGoals{static_cast<int>(GoalType::PedestrianReaction),
                                            static_cast<int>(GoalType::MoveToExitFlag),
                                            kCallPoliceGoal,
                                            static_cast<int>(GoalType::CallGang),
                                            static_cast<int>(GoalType::ThrowObject),
                                            kGoal0x11,
                                            static_cast<int>(GoalType::Peddler),
                                            static_cast<int>(GoalType::StationaryThrower)};
    if (brain.dead() || humanIsDownOrDead(brain)) {
        return false;
    }
    const int top = topGoalId(brain);
    if (top < 0) {
        return true;
    }
    bool can = false;
    if (std::ranges::find(kBusyGoals, top) == kBusyGoals.end() && !brain.hasFightGoal()) {
        can = brain.gang() == nullptr || brain.gang()->tactic() == nullptr;
    }
    if (top == static_cast<int>(GoalType::BumLogic)) {
        can = false; // stand-in: Bum_IsBusy, no deal state in Coney's BumLogic
    }
    return can;
}

// A civilian's answer to an attack by `attacker` (`CivilianBrain_OnAttackWarning`): a help call within 30 m; when he
// may react, a MoveToUseFlag or PlayDynIdle goal on top popped, then ped type 3 fights an attacker who is not a friend
// (the gangs made enemies unless he is already a threat, threat response 2) and is done; anyone else flees from him.
// An attacker who is not a friend raises the attack-warning count (`+0x200`). **Coney stand-ins**: an attacker throwing
// at him gets no help call first (`Brain_CallForHelp` is not built, as for the soldier); the attacker's head does not
// turn to a busy civilian. **Not built** (#1749, #640): a CallPolice goal's line and a Peddler goal's hurt answer.
// @orig 0x002ff898 CivilianBrain_OnAttackWarning (unknown)
void civilianAttacked(Brain& brain, Brain* attacker) {
    if (attacker == nullptr) {
        return;
    }
    // stand-in: Brain_CallForHelp for a thrower is not built
    broadcastHelpCall(brain, kHelpCallBystander, attacker);
    const int top = topGoalId(brain);
    if (canReactToCrime(brain)) {
        if (top == static_cast<int>(GoalType::MoveToUseFlag) || top == static_cast<int>(GoalType::PlayDynIdle)) {
            brain.popGoal();
        }
        if (brain.senses().pedType == kStandsUpPedType && !isFriendly(brain, *attacker)) {
            if (!isThreat(brain, *attacker)) {
                makeGangsEnemies(brain, *attacker);
            }
            brain.setThreatResponse(kFightingThreat);
            const TargetCauseScope cause(brain, TargetCause::HitBack);
            static_cast<void>(brain.fight(*attacker, kNoFightLimit));
            return;
        }
        pushPedReaction(brain, *attacker);
    }
    // Not built (#1749, #640): CallPolice_SayOnce under a CallPolice top goal, PeddlerGoal_OnAttacked under a Peddler.
    if (!isFriendly(brain, *attacker)) {
        brain.countAttackWarning();
    }
    // stand-in: the attacker's head turn to a busy civilian (Brain_LookAtTarget, 3 s) is not built
}

// A civilian's answer to violence (event `0x14`) by `aggressor` on `victim`, the side picked first: see
// civilianEvent().
// @orig 0x002ffb30 CivilianBrain_OnEvent (unknown)
void civilianSeesViolence(Brain& brain, const BrainEvent& event) {
    if (brain.dead() || !brain.senses().reactsToViolence) {
        return;
    }
    Brain* victim = event.victim;
    Brain* side = pickSideInFight(brain, event);
    // Strangers fighting: a flight from the victim within 15 m of him, unless he stands up to them.
    if (side == nullptr) {
        if (brain.senses().pedType == kStandsUpPedType || victim == nullptr) {
            return;
        }
        if (distanceSquared(brain, *victim) < kReactRangeSquared && canReactToCrime(brain)) {
            popUseFlag(brain);
            pushPedReaction(brain, *victim);
        }
        return;
    }
    // The other party: the victim, or the aggressor when the victim is the side picked.
    Brain* injured = side == victim ? event.other : victim;
    if (injured != nullptr && topGoalId(*injured) == kHostileGoal) {
        return;
    }
    // Not built (#1749): the crime's kind by the injured party's brain type, which only the police call reads.
    if (distanceSquared(brain, *side) >= kReactRangeSquared || !canReactToCrime(brain)) {
        return;
    }
    popUseFlag(brain);
    // Ped type 3 stands. Not built (#1749): in a kind-0x17 gang, his human's +0x3b8 clear and the victim's set, the
    // fight with line 0xcd.
    if (brain.senses().pedType == kStandsUpPedType) {
        return;
    }
    // stand-in: Coney has no crime state, so the crime is never reportable (GameState_CanReportCrime) and the police
    // or gang call (CallPolice, CallGang, #1749) never comes: the fallback flight from the offender.
    pushPedReaction(brain, *side);
}

// Whether a dealer may react to a hit (`DealerBrain_CanReactToHit`): not down or dead, and an empty stack or on top the
// dealer goal (`0x80`), goal 1 (MoveToFlag), or a Spectate goal (`0x10`) while he has no fight goal.
// @orig 0x00302df8 DealerBrain_CanReactToHit (unknown)
bool canReactToHit(Brain& brain) {
    if (humanIsDownOrDead(brain)) {
        return false;
    }
    const int top = topGoalId(brain);
    if (top < 0 || top == static_cast<int>(GoalType::Dealer) || top == static_cast<int>(GoalType::MoveToFlag)) {
        return true;
    }
    return top == static_cast<int>(GoalType::Spectate) && !brain.hasFightGoal();
}

// A dealer's answer to an attack by `attacker` (`DealerBrain_OnHit`): a Warrior who is no threat counts only when the
// dealer is his gang's chosen target; then a help call within 30 m; when he may react, a gang soldier's attack ends
// there; an attacker who is not a friend raises the attack-warning count (`+0x200`). **Coney stand-in**: an attacker
// throwing at him gets no help call first (`Brain_CallForHelp`). **Not built** (#75): the flight or fight for an
// attacker who is not a gang soldier (`DealerBrain_FleeOrFight`, the dealer goal's state 5 and its run chance).
// @orig 0x00302ff0 DealerBrain_OnHit (unknown)
void dealerAttacked(Brain& brain, Brain* attacker) {
    if (attacker == nullptr) {
        return;
    }
    // stand-in: Brain_CallForHelp for a thrower is not built
    if (attacker->type() == BrainType::Warrior && !isThreat(brain, *attacker)) {
        const Gang* theirs = attacker->gang();
        if (theirs == nullptr || theirs->chosenTarget() != &brain) {
            return;
        }
    }
    broadcastHelpCall(brain, kHelpCallBystander, attacker);
    if (canReactToHit(brain)) {
        if (attacker->type() == BrainType::Gang) {
            return;
        }
        // Not built (#75): the dealer goal's state 5 and DealerBrain_FleeOrFight with its run chance (50 without the
        // goal).
    }
    if (!isFriendly(brain, *attacker)) {
        brain.countAttackWarning();
    }
}

// Whether a shopkeeper is free to fight (`Brain_IsFreeToFight`): not down or dead, and no fight goal.
// @orig 0x00304030 Brain_IsFreeToFight (unknown)
bool freeToFight(Brain& brain) { return !humanIsDownOrDead(brain) && !brain.hasFightGoal(); }

// Pops `brain`'s goals down to the Shopkeeper goal, which the caller has found on the stack.
// @coney-only a shorthand for the loop the shopkeeper's handlers make in place
void popToShopkeeper(Brain& brain) {
    while (topGoalId(brain) != static_cast<int>(GoalType::Shopkeeper) && brain.goalCount() > 0) {
        brain.popGoal();
    }
}

// A shopkeeper disturbed by `offender` (`ShopkeeperBrain_OnDisturbance(brain, offender, reason, object, callHelp)`):
// with `callHelp` a help call within 30 m; free to fight and minding a store, his goals above the Shopkeeper goal
// popped; an offender who is not a friend raises the attack-warning count (`+0x200`). **Coney stand-in**: a thrower
// gets no help call first (`Brain_CallForHelp`). **Not built** (#640): the goal is not told
// (`ShopkeeperGoal_OnDisturbed`, with the reason and the object), so `reason` is unread; Coney's goal watches his
// health and the store's crimes itself.
// @orig 0x00304070 ShopkeeperBrain_OnDisturbance (unknown)
void shopkeeperDisturbed(Brain& brain, Brain* offender, int reason, bool callHelp) {
    if (offender == nullptr) {
        return;
    }
    // stand-in: Brain_CallForHelp for a thrower is not built
    if (callHelp) {
        broadcastHelpCall(brain, kHelpCallBystander, offender);
    }
    if (freeToFight(brain) && brain.findGoal(GoalType::Shopkeeper) != nullptr) {
        popToShopkeeper(brain);
        // Not built (#640): ShopkeeperGoal_OnDisturbed(goal, him, offender, reason, object).
        static_cast<void>(reason);
    }
    if (!isFriendly(brain, *offender)) {
        brain.countAttackWarning();
    }
}

// A shopkeeper told a player is spotted (event 10): minding his store undisturbed, a player within half its range (at
// least 4 m) across the ground (x and y only) sends him back to the Shopkeeper goal. **Coney stand-ins**: the goal's
// undisturbed state (`+0x54` clear,
// `+0x30` 0) is Coney's minding mood; the players are the scene's player brains.
// @orig 0x00304228 CivlCoDiBrain_OnEvent (unknown)
void shopkeeperSpotted(Brain& brain) {
    auto* goal = dynamic_cast<ShopkeeperGoal*>(brain.findGoal(GoalType::Shopkeeper));
    if (goal == nullptr) {
        return;
    }
    // stand-in: the undisturbed state is the minding mood
    if (goal->mood() != ShopkeeperGoal::Mood::Minding) {
        return;
    }
    const float limit = std::max(goal->range() * goal->range() * kShopReturnShare, kShopReturnFloorSquared);
    const std::vector<std::unique_ptr<Brain>>* peers = brain.peers();
    if (peers == nullptr) {
        return;
    }
    // stand-in: the game state's player list is the scene's player brains
    const bool near = std::ranges::any_of(*peers, [&](const std::unique_ptr<Brain>& peer) {
        return peer->type() == BrainType::Player && groundDistanceSquared(brain, *peer) <= limit;
    });
    if (near) {
        popToShopkeeper(brain);
    }
}

} // namespace

bool civilianEvent(Brain& brain, const BrainEvent& event) {
    switch (event.id) {
    case 0:
        // A bum under BumLogic: the bum takes the money. Not built (#1749): Bum_TakeMoney, which takes the event when
        // it answers 1; without it every event 0 goes on to the shared handler.
        return false;
    case kEventDamaged:
        if (isBum(brain)) {
            // A bum gives his hitter an item first (not built, #1749: Bum_GiveItem); under BumLogic on top the attack
            // answer follows whether the hit hurts or not.
            if (topGoalId(brain) == static_cast<int>(GoalType::BumLogic)) {
                civilianAttacked(brain, event.other);
                return true;
            }
        }
        if (event.hurt) {
            civilianAttacked(brain, event.other);
        }
        return true;
    case 7:
        // A theft seen within 15 m: the police call. Not built (#1749): GameState_CanReportCrime, the spawners and
        // CallPolice; Coney sends no event 7, so it is taken with no work, as a new enemy (0xb) is.
    case kEventEnemyAdded:
        return true;
    case kEventAttackWarning:
        civilianAttacked(brain, event.other);
        return true;
    case kEventViolence:
        civilianSeesViolence(brain, event);
        return true;
    case 0x17:
        // A crime seen within 15 m of its object: Brain_OnCrimeSeen. stand-in: Coney's events carry no crime object,
        // so it is taken as beyond 15 m and goes on to the shared handler (Brain_OnCrimeSeen is #1749's).
    default:
        return false;
    }
}

bool dealerEvent(Brain& brain, const BrainEvent& event) {
    switch (event.id) {
    case 0:
        // stand-in: the deal (DealerGoal_OnBuy under the dealer goal on top) is reached from the play mode
        // (DealerGoal::deal()), not as event 0, which is taken with no work.
        return true;
    case kEventDamaged:
        if (event.hurt) {
            dealerAttacked(brain, event.other);
        }
        return true;
    case kEventEnemyAdded:
    case kEventViolence:
        return true;
    case kEventAttackWarning:
        dealerAttacked(brain, event.other);
        return true;
    default:
        return false;
    }
}

bool shopkeeperEvent(Brain& brain, const BrainEvent& event) {
    switch (event.id) {
    case 0:
        // Not built (#640): ShopkeeperGoal_OnPlayerAction under the Shopkeeper goal on top.
        return true;
    case kEventDamaged:
        if (event.hurt) {
            shopkeeperDisturbed(brain, event.other, kReasonAttack, true);
        }
        return true;
    case 6:
    case 7:
        // Not built (#640): an object taken from the store's box (Box_ContainsObject) disturbs him, reason 0, no call;
        // Coney sends neither event.
        return true;
    case kEventSpottedPlayer:
        shopkeeperSpotted(brain);
        return true;
    case kEventEnemyAdded:
        return true;
    case kEventAttackWarning:
        shopkeeperDisturbed(brain, event.other, kReasonAttack, true);
        return true;
    case kEventViolence:
        shopkeeperDisturbed(brain, pickSideInFight(brain, event), kReasonViolence, false);
        return true;
    default:
        return false;
    }
}

} // namespace coney::ai
