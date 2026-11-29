// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/brain_events.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "ai/attack_kinds.h"
#include "ai/brain.h"
#include "ai/civilian_events.h"
#include "ai/gangs.h"
#include "ai/move_action.h"
#include "ai/reaction_goals.h"
#include "ai/route_planner.h"
#include "ai/script_services.h"
#include "ai/swap_prompt.h"
#include "ai/taunt_action.h"
#include "ai/threats.h"
#include "ai/turn_action.h"
#include "animation/anim_math.h"
#include "combat/ai_counter.h"
#include "combat/anim_ids.h"
#include "combat/commands.h"
#include "core/crowd_limits.h"
#include "human/fighter.h"
#include "human/human.h"

namespace coney::ai {

namespace {

// The gang kind whose members leave violence alone (`0x17`).
constexpr int kIgnoresViolenceKind = 0x17;
// HelpRespond: a target within this share of the far range is watched, not walked to.
constexpr float kNearShare = 1.1F;
// HelpRespond: the look at a near target, ms.
constexpr std::uint64_t kLookMs = 3000;
// HelpRespond: beyond this distance, or with no enemies listed, he runs, metres.
constexpr float kRunBeyond = 10.0F;
constexpr int kWalkGait = 2;
constexpr int kRunGait = 4;
// HelpRespond: how often, in updates, it checks for enemies listed.
constexpr int kEnemyCheckUpdates = 30;

// Whether `brain`'s human is busy (`Human_IsBusy`: his record bits and his state).
bool busy(const Brain& brain) { return humanBusy(brain.human()); }

// Whether `other` is a friend of `brain` (their gangs, `Gang_AreFriends`).
bool friendly(const Brain& brain, const Brain& other) { return Gangs::friends(brain.gang(), other.gang()); }

// A stranger's hit's answer by a gang soldier (GangBrain_OnEvent's plain path): the gangs made enemies and, unless he
// is busy, a fight with the hitter, or the hitter added and targeted when a fight goal is on (Brain_HasFightGoal: Melee
// or 0x3f); either way his slot on the hitter is claimed with force. Returns whether the hitter is not a friend (the
// hit taken).
// @orig 0x00304fa8 GangBrain_OnEvent (unknown)
bool fightHitter(Brain& brain, Brain& hitter) {
    if (friendly(brain, hitter) || &hitter == &brain) {
        return false;
    }
    makeGangsEnemies(brain, hitter);
    if (busy(brain)) {
        return true;
    }
    const TargetCauseScope cause(brain, TargetCause::HitBack);
    if (brain.hasFightGoal()) {
        brain.addEnemy(hitter);
        brain.setTarget(&hitter, true);
    } else {
        static_cast<void>(brain.fight(hitter, kNoFightLimit, true));
    }
    return true;
}

// The gang soldier's handler (`GangBrain_OnEvent`): a hit that hurts (event flag +0x11) by a stranger, violence seen;
// nothing for the other ids (the shared handler takes them, and it has nothing for violence). Coney's violence events
// are all help calls, whose +0x04 is always 0 (docs/research/ai-brain-types.md#help-calls), so the original's test of
// it always holds. **Coney stand-ins**: the top goals' own hit handlers (GrabTarget, BumLogic, the boss goals, Riot)
// are not reached here (a boss's tactic takes its hits first); a hitter throwing at him gets no help call first; the
// hitter's head does not turn to a busy soldier; the gangs are made enemies even when the hitter is already a threat
// to him (Human_IsThreatTo); a crime seen (0x17, Brain_OnCrimeSeen) is not built. After his answer a stranger's hit
// goes on to the shared handler, as the original falls through at 0x003052c4.
// @orig 0x00304fa8 GangBrain_OnEvent (unknown)
bool gangEvent(Brain& brain, const BrainEvent& event) {
    if (event.id == kEventDamaged && event.hurt && event.other != nullptr && !friendly(brain, *event.other)) {
        const bool wasBusy = busy(brain);
        static_cast<void>(fightHitter(brain, *event.other));
        // Busy, hit by a player: a call to everyone within 30 m.
        if (wasBusy && event.other->type() == BrainType::Player) {
            broadcastHelpCall(brain, kHelpCallBusy, event.other);
        }
        // Then the shared handler too (the original falls through at 0x003052c4): its 20 m help call.
        return false;
    }
    if (event.id == kEventViolence) {
        if (brain.gang() == nullptr || brain.gang()->kind() != kIgnoresViolenceKind) {
            onViolenceSeen(brain, event);
        }
        return true;
    }
    return false;
}

// The Warrior's handler (`WarriorBrain_OnEvent`): a hit that hurts (+0x11) by a stranger, a new enemy noted (taken),
// violence seen (its +0x04 test always holds, as for a soldier); the hit and violence go on to the shared handler.
// **Coney stand-ins**: the prompt (0) and the chief's hit (`WarriorBrain_OnHitByChief`) are not built; danger near
// (`0x18`) has no sender; the gangs are made enemies even against a threat (Human_IsThreatTo); the state mask
// 0x1f80974000 is read as humanInBusyState(); the new enemy is not kept (brain +0x27c, +0x280).
// Returns whether the id was taken (the shared handler is then skipped).
// @orig 0x003063b0 WarriorBrain_OnEvent (unknown)
bool warriorEvent(Brain& brain, const BrainEvent& event) {
    switch (event.id) {
    case kEventDamaged:
        // A stranger's hit that hurts (+0x11): the gangs made enemies and, unless his state is in the mask
        // 0x1f80974000, a fight with the hitter (Brain_Fight, a fight goal pushed even when one is on).
        if (event.hurt && event.other != nullptr && event.other != &brain && !friendly(brain, *event.other)) {
            makeGangsEnemies(brain, *event.other);
            if (!humanInBusyState(brain.human())) {
                const TargetCauseScope cause(brain, TargetCause::HitBack);
                static_cast<void>(brain.fight(*event.other, kNoFightLimit, true));
            }
        }
        return false;
    case kEventEnemyAdded:
    case kEventIgnored:
        return true;
    case kEventViolence:
        onViolenceSeen(brain, event);
        return false;
    default:
        return false;
    }
}

// The player's handler (`PlayerBrain_OnEvent`): a new enemy (0xb, his near-enemy scan's), event 0xc and violence
// (0x14, a help call among them) are taken with no other work, so the shared handler's 20 m help call for a new enemy
// never runs for him; every other id goes on to the shared handler. **Not built** (#550): the prompt (event 0,
// PlayerBrain_OnPrompt 0x00303468, the two-player swap); Coney's player 1 swap is asked outside the events
// (PlayLevelSimulation::trySwap), so event 0 goes on to the shared handler, which has nothing for it.
// Returns whether the id was taken (the shared handler is then skipped).
// @orig 0x00303e90 PlayerBrain_OnEvent (unknown)
bool playerEvent(const BrainEvent& event) {
    switch (event.id) {
    case kEventEnemyAdded:
    case kEventIgnored:
    case kEventViolence:
        return true;
    default:
        return false;
    }
}

// The shared handler (`Brain_DefaultOnEvent`): a hit that hurts (+0x11) sends a help call naming the hitter; the reset
// clears the target, the actions, the goals and the enemies; a new enemy sends a help call flagged new; an attack
// warning is counted, makes the gangs enemies, sends a help call and, under a fight goal, may be countered; the lull's
// taunts are gloatOver()'s. **Coney stand-ins**: the attack warning's sight test runs where it is announced
// (Brain::update()); the StationaryShooter and BigFighter answers and the pattern block are not built; the reset skips
// a cop because the cop's own handler (CopBrain_OnEvent 0x00302340), which takes event 2 first, is not built.
// **Known differences** (#636): a new enemy who is throwing at him still gets the help call, and the top goals the
// original pops (0x5e) or stops (0xc) after it are left; the gangs are made enemies even when the attacker is already
// a threat (Human_IsThreatTo); the warning is counted before the friendly test, where the original counts it after;
// the hit, the reset and a new enemy answer true where the original answers 0.
// @orig 0x00292d80 Brain_DefaultOnEvent (unknown)
bool sharedEvent(Brain& brain, const BrainEvent& event) {
    switch (event.id) {
    case kEventDamaged:
        // A hit that does not hurt (+0x11 clear: an object's hit from a friend) calls no one.
        if (event.other == nullptr || !event.hurt) {
            return false;
        }
        broadcastHelpCall(brain, kHelpCallShared, event.other, event.value);
        return true;
    case kEventReset:
        if (brain.type() == BrainType::Cop) {
            return false;
        }
        {
            const TargetCauseScope cause(brain, TargetCause::Order); // the original buckets the reset as an order
            brain.setTarget(nullptr);
        }
        brain.clearActions();
        brain.clearGoals();
        brain.clearEnemies();
        return true;
    case kEventEnemyAdded:
        if (event.other == nullptr) {
            return false;
        }
        broadcastHelpCall(brain, kHelpCallShared, event.other, 0, true);
        return true;
    case kEventAttackWarning: {
        brain.countAttackWarning();
        Brain* attacker = event.other;
        if (attacker == nullptr || friendly(brain, *attacker)) {
            return true;
        }
        makeGangsEnemies(brain, *attacker);
        broadcastHelpCall(brain, kHelpCallShared, attacker);
        // Under a fight goal, a grab or tackle on his way in may be countered (command 3).
        const Goal* top = brain.topGoal();
        const Brain* target = brain.target();
        if (top != nullptr && top->type() == GoalType::Fight && target != nullptr &&
            combat::aiCounterFor(static_cast<int>(target->human().animator().animId())) != combat::anim_id::kNone &&
            static_cast<float>(brain.rand100()) < brain.counterChance()) {
            brain.clearActions();
            if (brain.actionCount() == 0) {
                brain.press(combat::command::kR1Pressed);
            }
        }
        return true;
    }
    case kEventPutDown:
        gloatOver(brain);
        return true;
    default:
        return false;
    }
}

} // namespace

void gloatOver(Brain& downed) {
    // The classes that never gloat, the downed spacing of a gang that piles on, the Defend tactic, the line draw.
    constexpr std::array<int, 3> kNoGloatClasses{0x77, 0x6a, 0xb2};
    constexpr int kPileOnSpacing = 4;
    constexpr int kDefendTactic = 2;
    constexpr int kCheerLinePercent = 50;
    constexpr int kPercentDraw = 100;
    constexpr int kCheerLine = 0x10;
    constexpr int kCheerLineOther = 0x8f;
    constexpr int kTurnDelayLowMs = 50;
    constexpr int kTurnDelayHighMs = 100;
    const Brain* fighting = downed.target();
    const float middle = (downed.meleeNear() + downed.meleeFar()) / 2.0F;
    const anim::Vec3 where = downed.human().position();
    const std::vector<Brain*>& holders = downed.attackSlots();
    for (Brain* taunter : holders) {
        if (taunter == nullptr ||
            std::ranges::find(kNoGloatClasses, taunter->characterClass()) != kNoGloatClasses.end() ||
            taunter->gangFight().downSpacing == kPileOnSpacing) {
            continue;
        }
        const Goal* top = taunter->topGoal();
        if (top == nullptr || top->type() != GoalType::Fight) {
            continue;
        }
        const Gang* gang = taunter->gang();
        const Tactic* tactic = gang != nullptr ? gang->tactic() : nullptr;
        if (taunter->type() == BrainType::Warrior && tactic != nullptr && tactic->type() == kDefendTactic) {
            continue;
        }
        // `Random_Int(100)` draws 0-100 inclusive.
        const int line =
            rollRange(taunter->random(), 0, kPercentDraw) < kCheerLinePercent ? kCheerLine : kCheerLineOther;
        const bool isTarget = taunter == fighting;
        if (!isTarget && taunter->distanceTo(downed) < middle) {
            continue;
        }
        const int kind = isTarget ? kTauntAtTaunt : kCheerTaunt;
        taunter->clearActions();
        if (taunter->actionCount() >= 1) {
            continue;
        }
        taunter->stopMove();
        const auto turnDelay =
            static_cast<std::int16_t>(rollRange(taunter->random(), kTurnDelayLowMs, kTurnDelayHighMs));
        static_cast<void>(taunter->queueAction(TurnAction::toPoint(where, turnDelay)));
        static_cast<void>(taunter->queueAction(std::make_unique<TauntAction>(kind, isTarget ? 0 : line, kRandomDelay)));
        if (!isTarget) {
            // His next attack waits twice the cheer's length.
            ScriptServices* services = taunter->services();
            const float seconds = services != nullptr ? services->playTime(*taunter, tauntAnim(kind)) : 0.0F;
            // The cheer's length in whole ms, doubled.
            const auto delay = 2U * static_cast<std::uint64_t>(1000.0F * seconds);
            taunter->setNextAttackMs(std::max(taunter->nextAttackMs(), taunter->nowMs()) + delay);
        }
    }
}

bool answerEvent(Brain& brain, const BrainEvent& event) {
    switch (brain.type()) {
    case BrainType::Gang:
        if (gangEvent(brain, event)) {
            return true;
        }
        break;
    case BrainType::Warrior:
        if (warriorEvent(brain, event)) {
            return true;
        }
        break;
    case BrainType::Player:
        if (playerEvent(event)) {
            return true;
        }
        break;
    case BrainType::Civilian:
        if (civilianEvent(brain, event)) {
            return true;
        }
        break;
    case BrainType::Dealer:
        if (dealerEvent(brain, event)) {
            return true;
        }
        break;
    case BrainType::CivilianDi:
        if (shopkeeperEvent(brain, event)) {
            return true;
        }
        break;
    default:
        break;
    }
    return sharedEvent(brain, event);
}

void broadcastHelpCall(Brain& caller, float range, Brain* aggressor, int value, bool newEnemy) {
    // Counted for the trace at the call, as the original's hook on the function's entry logs it, however many hear.
    caller.countHelpCall();
    const std::vector<std::unique_ptr<Brain>>* peers = caller.peers();
    if (peers == nullptr) {
        return;
    }
    // Who is in reach first, then the calls: a hearer's answer may not change the list under the loop.
    std::vector<Brain*> hearers;
    // Stand-in (limit): the original's list holds 60, its table's size; past 60 humans every one in reach hears
    // (crowd::humanListCap(), docs/engine/crowd-rules.md#lists).
    const std::size_t mostHearers = crowd::humanListCap(peers->size(), caller.engineLimits());
    for (const std::unique_ptr<Brain>& peer : *peers) {
        // Stand-in: every brain is looked at, where the original's search also leaves out a slot whose flag word
        // lacks bit 0 (Humans_FindAhead's mask 1).
        if (peer.get() == &caller) {
            continue;
        }
        // In 3D, as the original: Humans_FindAhead's squared distance (x, y and z) within the range squared, then
        // Brain_IsInHearRange's test of the same square against the hearer's +0x138 squared.
        const anim::Vec3 offset = anim::subtract(peer->human().position(), caller.human().position());
        const float distanceSquared = anim::dot(offset, offset);
        const float hearing = peer->senses().helpHearRange;
        if (distanceSquared <= range * range && distanceSquared <= hearing * hearing) {
            hearers.push_back(peer.get());
            if (hearers.size() == mostHearers) {
                break;
            }
        }
    }
    for (Brain* hearer : hearers) {
        static_cast<void>(deliverEvent(
            *hearer,
            BrainEvent{
                .id = kEventViolence, .other = aggressor, .value = value, .victim = &caller, .newEnemy = newEnemy}));
    }
}

Brain* pickSideInFight(Brain& hearer, const BrainEvent& event) {
    Brain* victim = event.victim;
    Brain* aggressor = event.other;
    // No aggressor named: the victim's target.
    if (aggressor == nullptr && victim != nullptr) {
        aggressor = victim->target();
    }
    if (aggressor == nullptr || victim == nullptr || aggressor == &hearer) {
        return nullptr;
    }
    const bool victimFriend = victim == &hearer || friendly(hearer, *victim);
    const bool aggressorFriend = friendly(hearer, *aggressor);
    bool aggressorThreat = isThreat(hearer, *aggressor);
    // A stranger hitting a friend: the gangs become enemies (not for a cop) and he is a threat.
    if (victimFriend && !aggressorFriend && !aggressorThreat) {
        if (hearer.type() != BrainType::Cop) {
            makeGangsEnemies(hearer, *aggressor);
        }
        aggressorThreat = true;
    }
    if (aggressorThreat) {
        return aggressor;
    }
    if (aggressorFriend && !victimFriend) {
        return victim;
    }
    return nullptr;
}

void onViolenceSeen(Brain& brain, const BrainEvent& event) {
    // Only a man free to take part: a threat response, no target, nothing held, actions his state does not block (out
    // of health, his death chain's loop holds nothing, so only his state keeps him out), not closing in.
    // stand-in: Coney has no trains, so the original's test for one is not made; a queued action also keeps him out.
    if (brain.threatResponse() == 0 || brain.target() != nullptr || brain.human().animator().flags() != 0 ||
        brain.actionCount() > 0 || actionsBlocked(brain.human())) {
        return;
    }
    if (const Goal* top = brain.topGoal(); top != nullptr && top->type() == GoalType::EngageEnemy) {
        return;
    }
    Brain* side = pickSideInFight(brain, event);
    if (side == nullptr || side == &brain || !Brain::fightable(*side)) {
        return;
    }
    const TargetCauseScope cause(brain, TargetCause::Help);
    if (brain.findGoal(GoalType::Fight) != nullptr) {
        brain.setTarget(side);
    } else {
        static_cast<void>(brain.fight(*side, kNoFightLimit));
    }
    if (brain.findGoalAboveBase(GoalType::HelpRespond) == nullptr) {
        sendHelper(brain, *side);
    }
}

void makeGangsEnemies(const Brain& brain, const Brain& other) {
    Gang* mine = brain.gang();
    const Gang* theirs = other.gang();
    if (mine == nullptr || theirs == nullptr || mine == theirs || Gangs::friends(mine, theirs) ||
        Gangs::enemies(mine, theirs)) {
        return;
    }
    mine->owner().makeEnemies(mine->id(), theirs->id());
}

void sendHelper(Brain& brain, Brain& side) {
    brain.countHelperSent();
    static_cast<void>(brain.pushGoal(std::make_unique<HelpRespondGoal>(side)));
}

void HelpRespondGoal::start(Brain& brain) {
    // He may have left the scene since the call.
    const std::vector<std::unique_ptr<Brain>>* peers = brain.peers();
    if (peers == nullptr ||
        std::ranges::none_of(*peers, [this](const std::unique_ptr<Brain>& peer) { return peer.get() == m_target; })) {
        m_target = nullptr;
        return;
    }
    if (!Brain::fightable(*m_target)) {
        return;
    }
    const anim::Vec3 there = m_target->human().position();
    const float distance = brain.distanceTo(*m_target);
    const float near = kNearShare * brain.meleeFar();
    // Close by with a walkable line: turn to him and watch him for 3 s.
    const RoutePlanner* planner = brain.planner();
    const bool walkable = planner == nullptr || planner->lineClear(brain.human().position(), there);
    if (distance <= near && walkable) {
        brain.queueAction(TurnAction::toPoint(there));
        m_lookUntilMs = brain.nowMs() + kLookMs;
        return;
    }
    // Otherwise go over, running when far or with no enemies listed yet.
    const bool run = distance > kRunBeyond || brain.enemies().empty();
    brain.queueAction(std::make_unique<MoveAction>(
        MoveRequest{.point = there, .radius = near, .gait = run ? kRunGait : kWalkGait, .delayMs = 0}));
}

GoalStatus HelpRespondGoal::process(Brain& brain) {
    // Every 30 updates: a listed enemy means a fight takes over.
    if (++m_updates % kEnemyCheckUpdates == 0 && !brain.enemies().empty()) {
        return GoalStatus::Done;
    }
    if (brain.actionCount() > 0 || brain.nowMs() < m_lookUntilMs) {
        return GoalStatus::Stop;
    }
    return GoalStatus::Done;
}

void HelpRespondGoal::end(Brain& brain) { brain.clearActions(); }

} // namespace coney::ai
