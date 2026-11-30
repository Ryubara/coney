// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/brain.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

#include "ai/attack_views.h"
#include "ai/brain_events.h"
#include "ai/enemy_scan.h"
#include "ai/face_mood.h"
#include "ai/fight_goal.h"
#include "ai/gangs.h"
#include "ai/hub_goals.h"
#include "ai/melee_goal.h"
#include "ai/move_action.h"
#include "ai/perception.h"
#include "ai/reaction_goals.h"
#include "ai/script_services.h"
#include "ai/story_goals.h"
#include "ai/swap_prompt.h"
#include "ai/tactic.h"
#include "ai/tactic_confront.h"
#include "core/log.h"
#include "human/human.h"
#include "human/human_flags.h"
#include "human/locomotion.h"

namespace coney::ai {

namespace {

// How many times one update processes the goal stack at most: a pop per goal plus a run again each.
constexpr int kMaxGoalPasses = 2 * static_cast<int>(kGoalStackSize);
// A random action delay is 0-500 ms.
constexpr int kRandomDelayMaxMs = 500;

} // namespace

// @coney-only trace naming; the original keeps no such count
const char* targetCauseName(TargetCause cause) {
    switch (cause) {
    case TargetCause::Pick:
        return "pick";
    case TargetCause::Front:
        return "front";
    case TargetCause::HitBack:
        return "hit_back";
    case TargetCause::Help:
        return "help";
    case TargetCause::Engage:
        return "engage";
    case TargetCause::Displaced:
        return "displaced";
    case TargetCause::Reaction:
        return "reaction";
    case TargetCause::Order:
        return "order";
    case TargetCause::Other:
        break;
    }
    return "other";
}

// @coney-only the class byte as Coney's enum; Human_Init (0x00218008) stores the byte as the type unchanged
BrainType brainTypeOf(int behaviour) {
    if (behaviour < 0 || behaviour > static_cast<int>(BrainType::CivilianDi)) {
        return BrainType::Gang;
    }
    return static_cast<BrainType>(behaviour);
}

BrainType createdBrainType(BrainType classType, bool gangFlag) {
    return gangFlag && classType != BrainType::Warrior ? BrainType::Gang : classType;
}

namespace {

// Human_Init's and Human_ReleasePlayer's bits (docs/research/combat/index.md#human-flags): a cop's and a dealer's two
// have no name in Coney yet.
constexpr std::uint64_t kCopFlag2000 = 0x2000;
constexpr std::uint64_t kCopFlag40000 = 0x40000;
constexpr std::uint64_t kRevivableFlags = human::flag::kFastClimber | human::flag::kRevivable;

} // namespace

std::uint64_t startingFlags(BrainType type) {
    switch (type) {
    case BrainType::Player:
        return human::flag::kRageAllowed | kRevivableFlags;
    case BrainType::Warrior:
        return kRevivableFlags;
    case BrainType::Cop:
    case BrainType::Dealer:
        return kCopFlag2000 | kCopFlag40000;
    default:
        return 0;
    }
}

std::uint64_t releasedFlags(std::uint64_t flags, BrainType leftAs) {
    flags &= ~(kRevivableFlags | human::flag::kRageAllowed);
    if (leftAs == BrainType::Player || leftAs == BrainType::Warrior) {
        flags |= kRevivableFlags;
    } else if (leftAs == BrainType::Cop) {
        flags |= kCopFlag2000;
    }
    return flags;
}

Brain::Brain(human::Human& human, BrainType type, const FightSettings& settings, std::uint32_t seed,
             std::uint64_t nowMs)
    : m_human(&human), m_nowMs(nowMs), m_lastUpdateMs(nowMs), m_settings(settings), m_random(seed), m_type(type) {
    // The last update time starts at the clock (Brain_Init 0x0028a570 sets +0x30), so the first update's 16-bit
    // elapsed time, which an action's delay counts down by, is one step and not the whole match
    // (docs/research/ai/index.md#actions).
    // The human's damage reads whether its brain is a Warrior's (`Human_AddPendingDamage` 0x00264bd8).
    human.fighter().setWarriorBrain(type == BrainType::Warrior);
}

Brain::~Brain() = default;

// The brain whose human stands at `position` (the announced attacker); null when none does. **Coney reading**: the
// announcement carries the attacker's position, so the attacker is the peer standing there (the boss counters answer
// him, docs/research/ai-gangs.md#boss-diego-vargas).
// @coney-only the announcement carries a position, so the attacker is found by where he stands
Brain* Brain::announcer(anim::Vec3 position) const {
    if (m_peers == nullptr) {
        return nullptr;
    }
    constexpr float kSamePlace = 1e-3F;
    for (const std::unique_ptr<Brain>& peer : *m_peers) {
        if (peer.get() != this && anim::distance(peer->human().position(), position) <= kSamePlace) {
            return peer.get();
        }
    }
    return nullptr;
}

// Brain_Update's count and handler call, with Brain_UpdateGoals as an AI brain's handler (the declaration says the
// rest; Brain_StopMove's tag stands at its call below).
// @orig 0x0028f8b8 Brain_Update (unknown)
// @orig 0x0028fbb0 Brain_UpdateGoals (unknown)
void Brain::update(std::uint64_t nowMs) {
    m_nowMs = nowMs;
    // Brain_Update counts first (+0x34): the mood and the goals read this update's number (docs/research/face.md#mood).
    ++m_updates;
    // The attacks announced since the last update that this brain's range and field of view take in: events 0x10,
    // which count the warnings (+0x200) unless the gang's tactic takes them or the brain is dead.
    m_attackWarnings = 0;
    for (const anim::Vec3 attacker : m_human->takeAttackAnnouncements()) {
        const anim::Vec3 to = anim::subtract(attacker, m_human->position());
        const float distance = std::hypot(to.x, to.y);
        const float off =
            distance > 1e-4F ? std::fabs(human::wrapAngle(human::headingOf(to) - m_human->heading())) : 0.0F;
        if (distance <= m_sightRange && off <= m_fieldOfView &&
            lineOfSight(m_collision, m_human->position(), attacker).clear) {
            deliverEvent(*this, BrainEvent{.id = kEventAttackWarning, .other = announcer(attacker)});
        }
    }
    // The player's brain only keeps books (Brains does them for every player brain at once), unless it is dead; a
    // suspended brain or gang keeps only the time.
    const bool runsGoals = m_type != BrainType::Player || m_dead;
    const bool held = m_suspended || (m_gang != nullptr && m_gang->suspended());
    // The move is asked for again every update (Brain_StopMove, the first call of Brain_UpdateGoals, even when the
    // rest is skipped): the human stands along its facing unless a goal or an action writes it below
    // (docs/research/characters-locomotion.md#ai-locomotion). Nothing a finished goal or action wrote outlives its
    // update.
    // @orig 0x0028ac18 Brain_StopMove (unknown)
    if (runsGoals) {
        stopMove();
    }
    // Every fifth update the face shows the mood of what the brain is doing: the player's brain first thing, an AI's
    // after its move is stopped, whether or not its goals run (Brain_UpdateAlertness, docs/research/face.md#mood).
    if (m_updates % kFaceMoodUpdates == 0) {
        m_human->setFaceMood(faceMoodOf(faceMoodFacts(*this)));
    }
    // Coney's choice: a human out of health skips the goals too, and a suspended brain skips them in a scene as well
    // (the original goes on there); #635 lists both.
    if (runsGoals && !held && !m_knockedOut && !m_human->airborne() && !m_human->fighter().health().depleted()) {
        // The enemy scan on this brain's own schedule, before the goals that pick from the list
        // (docs/research/ai-reimpl.md#unit-1). **Coney's reading**: a brain with no gang has no enemy gang to find and
        // takes no scan token.
        if (m_gang != nullptr) {
            static_cast<void>(m_gang->owner().scans().maybeScan(m_gang->owner(), *this, nowMs));
        }
        // The reaction goal, else the goal stack; then the actions.
        if (!updateReactionGoal()) {
            processGoals();
        }
        runActions();
    }
    m_attackWarnings = 0;
    m_lastUpdateMs = nowMs;
    m_retired.clear();
}

void Brain::think(std::uint64_t nowMs) {
    m_nowMs = nowMs;
    // Every think counts, a dead brain's too (only its handler is a stub).
    ++m_thinks;
    // The cop's, the gang soldier's and the Warrior's think handlers run the spot test, start a fight on an enemy
    // listed, then keep the tackle meter.
    if (!m_dead && (m_type == BrainType::Cop || m_type == BrainType::Gang || m_type == BrainType::Warrior)) {
        maybeSpotPlayers();
        thinkFightOnSight();
        thinkTackle(*this);
    }
    // A Warrior's step 7: the swap prompt beside a player. The original's Warrior still thinks while knocked out and
    // clears it then, as here: a knocked-out brain is not dead, so thinkSwapPrompt() runs and finds him blocked. A
    // brain a script made dead (BrDead) and also knocked out clears it here. Coney's choice: another dead brain keeps
    // whatever the script set.
    if (m_type == BrainType::Warrior) {
        if (m_dead) {
            if (m_human->script().knockedOut) {
                m_human->script().talkable = false;
            }
        } else {
            thinkSwapPrompt(*this);
        }
    }
}

void Brain::thinkFightOnSight() {
    // Coney's stand-in: a cop also needs no Chase goal (0xc) and sets his flag +0x28f; Coney has no Chase goal, so that
    // test always passes, and the flag has no reader yet (docs/research/ai-brain-types.md#q-event-senders).
    if (m_threatResponse != 0 && !hasFightGoal() && !m_enemies.empty()) {
        pushFightGoals(kNoFightLimit);
    }
}

namespace {

// Whether `human`'s own state drops his target at the spot test (the state mask 0x1f80874000): wounded (0x10000),
// cuffed (0x20000), knocked out (0x40000), his health run out (dying 0x80000000, dead 0x100000000) and in the air
// (0x1c00000000); the bits 0x4000, 0x800000 and taken away (0x200000000) are not modelled.
// Coney stand-in: these Coney states stand in for the original's state word.
// @orig 0x0028fae8 Brain_MaybeSpotPlayers (unknown)
bool ownStateDropsTarget(const human::Human& human) {
    return human.script().wounded || human.script().arrested || human.knockedOut() ||
           human.fighter().health().depleted() || human.airborne();
}

} // namespace

void Brain::maybeSpotPlayers() {
    // 1. A state that drops the target drops it, at every think.
    if (ownStateDropsTarget(*m_human)) {
        const TargetCauseScope cause(*this, TargetCause::Reaction);
        setTarget(nullptr);
    }
    // 2. The test's interval: four times as long in the fight stance. Coney stand-in: out of the stance the original
    // also slows it for a detail level (+0x333) above 0, which Coney does not keep (taken as 0).
    const std::uint64_t interval =
        m_human->fighter().inFightStance() ? kSpotIntervalMs * kSpotStanceFactor : kSpotIntervalMs;
    if (m_lastSpotMs + interval < m_nowMs) {
        spotPlayers();
        m_lastSpotMs = m_nowMs;
    }
}

void Brain::spotPlayers() {
    if (m_peers == nullptr) {
        return;
    }
    // Coney stand-in: a player's slot (+0x380) is his order among the scene's player brains.
    std::size_t slot = 0;
    for (const std::unique_ptr<Brain>& peer : *m_peers) {
        if (peer->type() != BrainType::Player) {
            continue;
        }
        const std::size_t playerSlot = slot++;
        if (playerSlot >= kSpotPlayers) {
            break;
        }
        if (peer.get() == this) {
            continue;
        }
        const human::Human& player = peer->human();
        bool sees = canSeeHumanWithin(m_collision, *m_human, player,
                                      SightRules{.fieldOfView = m_fieldOfView,
                                                 .range = sightRangeOf(*this),
                                                 .nearSquared = kSpotNearSquared,
                                                 .shadowSquared = kSpotShadowSquared});
        // A player not seen at the last test is spotted only past the spectate test and the shadow's own rules.
        if (sees && !m_seesPlayer.at(playerSlot)) {
            if (!maySpectate(*this, *peer)) {
                sees = false;
            }
            // Hidden in shadow: within 2 m, and only when both stand on shadow ground or neither does.
            const anim::Vec3 between = anim::subtract(player.position(), m_human->position());
            if (player.hidden() && (anim::dot(between, between) > kSpotShadowSquared ||
                                    m_human->onShadowGround() != player.onShadowGround())) {
                sees = false;
            }
            // Hidden but off shadow ground (the grace, Human_IsHiddenFromBrain): only in the field of view.
            if (player.hidden() && !player.onShadowGround() &&
                !inFieldOfView(m_fieldOfView, *m_human, player.position())) {
                sees = false;
            }
            if (sees) {
                saySpotLine(*peer);
                deliverEvent(*this, BrainEvent{.id = kEventSpottedPlayer, .victim = this});
            }
        }
        m_seesPlayer.at(playerSlot) = sees;
        m_seenPlayer.at(playerSlot) = m_seenPlayer.at(playerSlot) || sees;
    }
}

void Brain::saySpotLine(const Brain& player) {
    // Coney stand-in: a brain with no gang has no flags to keep and says nothing.
    if (m_gang == nullptr || m_gang->spottedPlayer()) {
        return;
    }
    // The gang's first spot is marked. The line needs no tactic on the gang, the switch on, the line armed and the
    // player's gang an enemy; when all four hold it is spent, said or not.
    m_gang->setSpottedPlayer(true);
    const bool spotting = m_services == nullptr || m_services->enemySpotting();
    if (m_gang->tactic() != nullptr || !spotting || !m_gang->spotLineArmed() ||
        !Gangs::enemies(m_gang, player.gang())) {
        return;
    }
    // A cop, or a human busy or with his actions blocked, keeps quiet. Coney stand-in: the line's volume (1.5) and
    // its cutting are the sound's.
    if (m_type != BrainType::Cop && !humanBusy(*m_human) && !actionsBlocked(*m_human) && m_services != nullptr) {
        m_services->say(*this, kSpotLine, true, player.handle());
    }
    m_gang->setSpotLineArmed(false);
}

void Brain::setDead(bool dead) {
    clearActions();
    m_dead = dead;
    // A player's brain gives up the pad while dead.
    if (m_type == BrainType::Player && m_padControl) {
        m_padControl(!dead);
    }
}

Brain* Brain::knockOut(bool humanKnockedOut) {
    Brain* foe = m_target;
    endReactionGoal();
    clearGoals();
    clearActions();
    {
        // Human_DropTarget from Brain_OnKnockedOut (docs/research/gang-fights.md#set-target-causes).
        const TargetCauseScope cause(*this, TargetCause::Reaction);
        setTarget(nullptr);
    }
    if (humanKnockedOut) {
        // Brain_ClearEnemies: the enemies go and the brain stops.
        m_enemies.clear();
        m_knockedOut = true;
        m_stoppedPastKnockOut = false;
    } else if (m_knockedOut) {
        // Coney's choice: the wound leaves the enabled byte cleared; Coney marks it so that the health back, which
        // stands in for the wake of a health knock-out, does not run the brain again.
        m_stoppedPastKnockOut = true;
    }
    return foe;
}

void Brain::tearDown() {
    endReactionGoal();
    clearGoals();
    // Popped while any is left (Brain_PopAction with 0): through Action_AbortAndDestroy (0x002f9de0), so a started
    // action is asked to abort first (its abort() undoes its start: a move's stop, a stick released); one never started
    // is freed unasked.
    // Stand-in (Coney's choice): an action that refuses is freed all the same; the original's Brain_PopAction then
    // returns 0 without popping, and its loop would ask the same action again for ever.
    while (m_actionCount > 0) {
        static_cast<void>(finishAction(*m_actions[m_actionFront]));
        popAction();
    }
    // Brain_ClearEnemies: the enemies go and the brain stops (its enabled byte +0x08 cleared).
    m_enemies.clear();
    m_knockedOut = true;
    m_stoppedPastKnockOut = false;
    // Human_DropTarget, from the tear-down (one of the callers TargetCause::Other counts).
    setTarget(nullptr);
}

// @orig 0x0028ceb8 Brain_StoreType (unknown)
void Brain::setType(BrainType type) {
    // Coney's choice: the same type again changes nothing, where the original installs the handlers again.
    if (type == m_type) {
        return;
    }
    // Coney's choice: no handlers to install, as the update, think and event calls pick by m_type each time.
    m_type = type;
    // Coney's choice: the fighter keeps its own Warrior mark, which the original reads off the brain type.
    m_human->fighter().setWarriorBrain(type == BrainType::Warrior);
    // An AI brain has no pad to hand back while dead (the scripts flush the goals of a new player themselves).
    if (type != BrainType::Player) {
        m_padControl = {};
    }
}

void Brain::setCharacterClass(int characterClass) {
    m_characterClass = characterClass;
    m_human->setCharacterClass(characterClass);
}

bool Brain::onEvent(const BrainEvent& event) {
    // A dead brain's handler C is a stub.
    if (m_dead) {
        return false;
    }
    return answerEvent(*this, event);
}

// The run log's line for a goal pushed or popped: who, which goal and at whom, and how deep the stack is after it.
// @coney-only a line for the run log (docs/guides/run-log.md#events)
void Brain::logGoal(std::string_view what, const Goal& goal, std::size_t depth) const {
    const std::optional<double> target = goal.targetHandle();
    logging::detail(logging::Category::Ai,
                    std::format("goal: {}: {} {}{} ({} on the stack)", m_human->fighter().logName(), what,
                                goalTypeName(goal.type()),
                                target ? std::format(" at human {:.0f}", *target) : std::string(), depth));
}

// Pushes `goal` and notes it in the run log.
// @coney-only the run log's line for a goal pushed
void Brain::GoalStack::push_back(std::unique_ptr<Goal> goal) {
    Base::push_back(std::move(goal));
    m_owner->logGoal("push", *back(), size());
}

// The pop, noted in the run log before the goal ends, so what its end sets going follows it in the log.
// @coney-only the run log's line around the original's pop
void Brain::popGoal() {
    if (m_goals.empty()) {
        return;
    }
    logGoal("pop", *m_goals.back(), m_goals.size() - 1);
    popOffStack();
}

bool Brain::pushGoal(std::unique_ptr<Goal> goal) {
    if (goal == nullptr || m_goals.size() >= kGoalStackSize) {
        return false;
    }
    if (Goal* top = topGoal(); top != nullptr) {
        top->suspend(*this);
    }
    clearActions();
    m_goals.push_back(std::move(goal));
    return true;
}

void Brain::popOffStack() {
    if (m_goals.empty()) {
        return;
    }
    // Off the stack before its End: an End can reach Lua (a flag's message 8), whose handler may push the next goal
    // (level99's `P1.ReachCenter` pushes GoalAddressPerson), which must stay above, not be popped in its place.
    std::unique_ptr<Goal> ended = std::move(m_goals.back());
    m_goals.pop_back();
    retireGoal(ended);
    // The new top is taken up at once: started or resumed now when the queue is empty, else marked.
    if (Goal* top = topGoal(); top != nullptr) {
        static_cast<void>(resumeGoal(*top));
    }
    // The goals ran out: the human hears of it, about himself (the record's +0x24).
    if (m_goals.empty()) {
        ++m_goalsRanOut;
        static_cast<void>(deliverEvent(*this, BrainEvent{.id = kEventGoalsRanOut, .victim = this}));
    }
}

void Brain::clearGoals() {
    while (!m_goals.empty()) {
        popGoal();
    }
    m_goalBase = -1;
}

bool Brain::startGoal(Goal& goal) {
    if (m_actionCount > 0) {
        return false;
    }
    // The time limit becomes a deadline from now; none stays none.
    if (goal.m_timeLimitMs != kNoGoalTimeLimit) {
        const auto deadline = static_cast<std::int64_t>(m_nowMs) + goal.m_timeLimitMs;
        goal.m_deadlineMs = static_cast<std::uint64_t>(std::max<std::int64_t>(deadline, 0));
    }
    goal.start(*this);
    goal.m_started = true;
    return true;
}

bool Brain::resumeGoal(Goal& goal) {
    if (!goal.m_started) {
        return startGoal(goal);
    }
    goal.m_resumePending = true;
    if (m_actionCount > 0) {
        return false;
    }
    goal.resume(*this);
    goal.m_resumePending = false;
    return true;
}

GoalStatus Brain::runGoal(Goal& goal) {
    // Started, or taken up again, only with the action queue empty.
    if (!goal.m_started && !startGoal(goal)) {
        return GoalStatus::Stop;
    }
    if (goal.m_resumePending && !resumeGoal(goal)) {
        return GoalStatus::Stop;
    }
    if (m_nowMs > goal.m_deadlineMs) {
        return GoalStatus::Done;
    }
    // Coney's stand-in: the original runs no process while the human has no character instance (human +0xd8); every
    // Coney human with a brain has its body, so the process always runs (#635).
    return goal.process(*this);
}

void Brain::retireGoal(std::unique_ptr<Goal>& slot) {
    if (slot->m_started) {
        slot->end(*this);
    }
    slot->destroy(*this);
    // Freed once the update is over: its own process may be what popped it.
    m_retired.push_back(std::move(slot));
}

// Brain_FindGoal's search down from the top, stopped at the goal base as its callers test the index against `+0x2d`
// (docs/research/ai-reimpl.md, the help response).
// @orig 0x0028d960 Brain_FindGoal (unknown)
Goal* Brain::findGoalAboveBase(GoalType type) {
    for (auto k = static_cast<int>(m_goals.size()) - 1; k > m_goalBase; --k) {
        if (m_goals.at(static_cast<std::size_t>(k))->type() == type) {
            return m_goals.at(static_cast<std::size_t>(k)).get();
        }
    }
    return nullptr;
}

// @orig 0x00419ee0 GameState_FindNearestPlayer (unknown)
Brain* Brain::nearestPlayer() const {
    Brain* best = nullptr;
    float bestDistance = 0.0F;
    if (m_peers == nullptr) {
        return nullptr;
    }
    for (const std::unique_ptr<Brain>& peer : *m_peers) {
        // Coney's choice: the players are the scene's player brains but this one, where the original walks the game
        // state's player list (`+0x224`, `+0x228`) from a point.
        if (peer.get() == this || peer->type() != BrainType::Player) {
            continue;
        }
        // Coney's choice: the horizontal distance, where the original compares squared distances in 3D (Vec_DistSq).
        const float d = distanceTo(*peer);
        if (best == nullptr || d < bestDistance) {
            best = peer.get();
            bestDistance = d;
        }
    }
    return best;
}

void Brain::markGoalBase() {
    if (!m_goals.empty()) {
        m_goalBase = static_cast<int>(m_goals.size()) - 1;
    }
}

void Brain::popToGoalBase() {
    while (static_cast<int>(m_goals.size()) - 1 > m_goalBase) {
        popGoal();
    }
    m_goalBase = -1;
}

// What a tactic's GiveGoals does before each push (docs/research/ai-gangs.md#tactics).
// @orig 0x0028d8c0 Brain_PopToGoalBase (unknown)
// @orig 0x0028d8a0 Brain_MarkGoalBase (unknown)
bool Brain::pushTacticGoal(std::unique_ptr<Goal> goal) {
    popToGoalBase();
    markGoalBase();
    return pushGoal(std::move(goal));
}

Goal* Brain::findGoal(GoalType type) {
    for (auto it = m_goals.rbegin(); it != m_goals.rend(); ++it) {
        if ((*it)->type() == type) {
            return it->get();
        }
    }
    return nullptr;
}

bool Brain::hasFightGoal() { return findGoal(GoalType::Melee) != nullptr || findGoal(GoalType::LeftTurf) != nullptr; }

bool Brain::queueAction(std::unique_ptr<Action> action) {
    if (action == nullptr || m_actionCount >= kActionQueueSize) {
        return false;
    }
    m_actions[(m_actionFront + m_actionCount) % kActionQueueSize] = std::move(action);
    ++m_actionCount;
    return true;
}

void Brain::popAction() {
    if (m_actionCount == 0) {
        return;
    }
    m_actions[m_actionFront].reset();
    m_actionFront = (m_actionFront + 1) % kActionQueueSize;
    --m_actionCount;
}

void Brain::placed() {
    // The brain's facing (+0x110) is set to the new heading too: Coney's brain keeps no facing of its own (a move
    // writes setMoveHeading() each update, and it lasts that update only), so there is none to set.
    // The pop is made only when brain +0xec is not 4; no store of 4 to +0xec was found (every `sw` to +0xec in the
    // program belongs to another object), Coney's brain has no such state, so it pops whenever the front is a move.
    // Brain_PopAction aborts a started action first (Action_AbortAndDestroy, 0x002f9de0); a move never refuses.
    auto* move = dynamic_cast<MoveAction*>(frontAction());
    if (move == nullptr) {
        return;
    }
    if (!move->started() || move->abort(*this)) {
        popAction();
    }
}

bool Brain::finishAction(Action& action) {
    // A started action is asked to stop even when it finished, so its Abort undoes what its Start did however it ends.
    // Coney's choice: the original passes Abort whether this is a normal end (0) or a clear (1); each Coney action
    // tells the two apart by its own state.
    return !action.m_started || action.abort(*this);
}

bool Brain::clearActions() {
    while (m_actionCount > 0) {
        if (!finishAction(*m_actions[m_actionFront])) {
            return false;
        }
        popAction();
    }
    return true;
}

// @coney-only a reader of Coney's queue; the original reads its head in place
Action* Brain::frontAction() { return m_actionCount == 0 ? nullptr : m_actions[m_actionFront].get(); }

// @coney-only a reader of Coney's queue; the original reads its head in place
const Action* Brain::frontAction() const { return m_actionCount == 0 ? nullptr : m_actions[m_actionFront].get(); }

void Brain::flush() {
    clearGoals();
    clearActions();
}

void Brain::processGoals() {
    // Coney's choice: the passes are bounded (twice the stack's size) where the original loops until a goal stops
    // (#635).
    for (int pass = 0; pass < kMaxGoalPasses; ++pass) {
        Goal* top = topGoal();
        if (top == nullptr) {
            return;
        }
        switch (runGoal(*top)) {
        case GoalStatus::Done:
            // Coney's choice: a goal that changed the stack under itself (a new fight pops the old one's goals) is not
            // popped again, where the original pops whatever is on top.
            if (topGoal() == top) {
                popGoal();
            }
            break;
        case GoalStatus::Stop:
            return;
        case GoalStatus::Again:
            break;
        }
    }
}

bool Brain::updateReactionGoal() {
    // 1. The active one runs; done, it ends (the stack's top taken up again) and the tests below run at once.
    if (m_reaction != nullptr) {
        if (runGoal(*m_reaction) != GoalStatus::Done) {
            return true;
        }
        endReactionGoal();
    }
    // Coney's stand-ins: no Coney human burns (the on-fire state and goal are not built), and brain +0x2d7 (set while
    // leaving through an exit flag, #647) is not kept, so both read clear.
    constexpr bool kOnFire = false;
    constexpr bool kLeaving = false;
    const bool fighting = hasFightGoal();
    const bool fleeing = findGoal(GoalType::PedestrianReaction) != nullptr ||
                         findGoal(GoalType::DealerReaction) != nullptr || findGoal(GoalType::LeftTurf) != nullptr;
    // 2. A calm civilian or dealer reacts to nothing.
    if ((m_type == BrainType::Civilian || m_type == BrainType::Dealer) && !fighting && !kOnFire && !kLeaving &&
        !fleeing && !m_human->downOrDead()) {
        return false;
    }
    // 3. Goals that hold reactions off: a grab goal not yet holding its target. The Grabber (0x92) and BigBull (0x89)
    // goals' tests are not built, as Coney has neither goal.
    if (const auto* grab = dynamic_cast<const GrabTargetGoal*>(findGoal(GoalType::GrabTarget));
        grab != nullptr && !grab->holding()) {
        return false;
    }
    // A bum keeps to his BumLogic goal unless he fights or flees (stand-in: leaving reads clear, see above).
    if (findGoal(GoalType::BumLogic) != nullptr && !fighting && !kLeaving && !fleeing) {
        return false;
    }
    // 4. The character classes that never react, and those that do not while stunned. Coney's stand-in: game state
    // +0x158 (co-op) is not read; the AI takes the player as alone, as reactionKind() does (#550).
    switch (m_characterClass) {
    case 0x77:
    case 0x78:
    case 0x4f:
        return false;
    case 0x80:
    case 0xb2:
    case 0x87:
    case 0x62:
        if (reactionHolds(GoalType::ReactStunned, *m_human)) {
            return false;
        }
        break;
    default:
        break;
    }
    // 5. The goal the human's state calls for. Not built: the arrested goal (tested first), the on-fire and the
    // wounded goals.
    m_reaction = reactionGoalFor(*m_human);
    if (m_reaction == nullptr) {
        return false;
    }
    // The stack's top suspended (Goal_Suspend: only one that has started) and the actions cleared; the new goal runs
    // from the next update.
    if (Goal* top = topGoal(); top != nullptr && top->m_started) {
        top->suspend(*this);
    }
    clearActions();
    return true;
}

void Brain::endReactionGoal() {
    if (m_reaction == nullptr) {
        return;
    }
    retireGoal(m_reaction);
    if (Goal* top = topGoal(); top != nullptr) {
        static_cast<void>(resumeGoal(*top));
    }
}

ActionStatus Brain::stepAction(Action& action) {
    // The time since the last update and the delay left are 16-bit, as the action's delay field is.
    const auto elapsed = static_cast<std::int16_t>(m_nowMs - m_lastUpdateMs);
    if (!action.m_started) {
        // The delay counts down; a random delay is drawn once. Started only once it has run out. Coney's stand-in: the
        // roll is the brain's generator, not the original's shared stream 0x006eb880 (#689).
        if (action.m_delayMs == kRandomDelay) {
            action.m_delayMs = static_cast<std::int16_t>(rollRange(m_random, 0, kRandomDelayMaxMs));
        }
        const auto left = static_cast<std::int16_t>(action.m_delayMs - elapsed);
        if (left > 0) {
            action.m_delayMs = left;
            return ActionStatus::Running;
        }
        action.m_delayMs = 0;
        // A start that says done leaves it unstarted: it is freed without being asked to stop.
        if (action.start(*this) == ActionStatus::Done) {
            return ActionStatus::Done;
        }
        action.m_started = true;
    } else {
        // A started action's delay counts down too (a restart may have set one); it updates once it is 0.
        action.m_delayMs = std::max<std::int16_t>(0, static_cast<std::int16_t>(action.m_delayMs - elapsed));
        if (action.m_delayMs > 0) {
            return ActionStatus::Running;
        }
    }
    return action.update(*this);
}

void Brain::runActions() {
    while (Action* action = frontAction()) {
        if (stepAction(*action) != ActionStatus::Done || !finishAction(*action)) {
            return;
        }
        popAction();
    }
}

void Brain::startFight(Brain& target) {
    clearActions();
    static_cast<void>(fight(target, kNoFightLimit));
}

bool Brain::fight(Brain& target, int durationMs, bool force) {
    if (m_threatResponse == 0 || &target == this) {
        return false;
    }
    addEnemy(target);
    setTarget(&target, force);
    pushFightGoals(durationMs);
    return true;
}

void Brain::pushFightGoals(int durationMs) {
    // Not under a tactic, which fights for the gang, nor for a human down or out of health.
    if (m_gang != nullptr && m_gang->tactic() != nullptr) {
        return;
    }
    if (m_human->fighter().health().depleted() || m_human->state() == human::TargetState::Grounded) {
        return;
    }
    // The last fight's Melee and FindEnemy go, with everything above them.
    const auto oldest = std::ranges::find_if(m_goals, [](const std::unique_ptr<Goal>& goal) {
        return goal->type() == GoalType::Melee || goal->type() == GoalType::FindEnemy;
    });
    const auto keep = static_cast<std::size_t>(oldest - m_goals.begin());
    // Coney's searching FindEnemy (GoalMelee's stand-in) stays a searching one.
    const bool searches = std::any_of(oldest, m_goals.end(), [](const std::unique_ptr<Goal>& goal) {
        return goal->type() == GoalType::FindEnemy && static_cast<const FindEnemyGoal&>(*goal).searches();
    });
    while (m_goals.size() > keep) {
        popGoal();
    }
    // Goal_Melee's two, then the fight goal on top.
    pushGoal(std::make_unique<FindEnemyGoal>(durationMs, m_nowMs, searches));
    pushGoal(std::make_unique<MeleeGoal>(durationMs));
    pushGoal(std::make_unique<FightGoal>(durationMs));
}

// @orig 0x0028d538 Brain_AddEnemy (unknown)
void Brain::addEnemy(Brain& enemy) {
    // Nothing while this human is down or dead, for himself, or when he is listed already.
    if (humanIsDownOrDead(*this) || &enemy == this || std::ranges::find(m_enemies, &enemy) != m_enemies.end()) {
        return;
    }
    // Listed on this side only, and only while the list has room: a full list stores nothing, but the rest still
    // happens. The original raises the enemy's hostile count (Brain_CountHostile, unless both are players) and leaves
    // his own list alone (docs/research/ai-gangs.md#tactic-base). **Coney stand-in** (#649): no count is kept;
    // ai::huntersOf() reads the listers' lists for it.
    if (m_enemies.size() < kMaxEnemies) {
        m_enemies.push_back(&enemy);
    }
    // A tactic that runs its members hears of the new enemy.
    if (m_gang != nullptr && m_gang->tactic() != nullptr && !m_gang->tactic()->alertsGang()) {
        // A target the tactic sets here is its own answer, not the caller's cause (a hit back or a help call that
        // listed the enemy): docs/research/gang-fights.md#set-target-causes.
        const TargetCauseScope cause(*this, TargetCause::Other);
        m_gang->tactic()->event(*m_gang, *this, BrainEvent{.id = kEventEnemyAdded, .other = &enemy});
    }
}

void Brain::setTarget(Brain* target, bool force) {
    // Not ported (#649, research/functions/ai.toml): the original takes the target only when its slot claim succeeds
    // and keeps the wanted state, spotter and last seen place; so here a target can be a man with no slot for him.
    if (m_target == target) {
        if (m_target != nullptr) {
            m_target->claimSlot(*this, force);
        }
        return;
    }
    if (m_target != nullptr) {
        m_target->releaseSlot(*this);
    }
    ++m_targetChanges.at(static_cast<std::size_t>(m_targetCause));
    m_target = target;
    if (m_target != nullptr) {
        m_target->claimSlot(*this, force);
    }
    handFightStance();
}

bool Brain::hasAttackSlot() const {
    return m_target != nullptr && std::ranges::find(m_target->m_slots, this) != m_target->m_slots.end();
}

// @coney-only an early stand-in for the fight goal's re-target (0x002b3c30, now FightGoal's); nothing calls it
void Brain::retarget() {
    Brain* nearest = nullptr;
    float best = std::numeric_limits<float>::max();
    for (Brain* enemy : m_enemies) {
        if (!fightable(*enemy) || enemy->human().state() != human::TargetState::Standing) {
            continue;
        }
        if (const float distance = distanceTo(*enemy); distance < best) {
            best = distance;
            nearest = enemy;
        }
    }
    if (nearest != nullptr && nearest != m_target) {
        setTarget(nearest);
    }
}

bool Brain::claimSlot(Brain& attacker, bool force) {
    // Not ported (#649, research/functions/ai.toml): the spacing rules, a Warrior's spacing of 1 and the displaced
    // holder's full Brain_SetTarget; he only loses the target and the stance it held.
    if (std::ranges::find(m_slots, &attacker) != m_slots.end()) {
        raiseSpacing(attacker);
        return true;
    }
    if (m_slots.size() < m_slotCount) {
        m_slots.push_back(&attacker);
        raiseSpacing(attacker);
        return true;
    }
    // Full: a closer attacker, or one forced in, takes the farthest one's slot, and the farthest loses his target.
    const auto farthest = std::ranges::max_element(m_slots, {}, [this](const Brain* b) { return distanceTo(*b); });
    if (farthest == m_slots.end() || (!force && distanceTo(attacker) >= distanceTo(**farthest))) {
        return false;
    }
    m_fight.places.release(*farthest);
    if ((*farthest)->m_target == this) {
        (*farthest)->m_target = nullptr;
        ++(*farthest)->m_targetChanges.at(static_cast<std::size_t>(TargetCause::Displaced));
        (*farthest)->handFightStance();
    }
    *farthest = &attacker;
    raiseSpacing(attacker);
    return true;
}

// @orig 0x0028cfe0 Brain_SetTarget (unknown)
void Brain::releaseSlot(const Brain& attacker) {
    std::erase(m_slots, &attacker);
    m_fight.places.release(&attacker);
    // The spacing returns to 1 once nobody targets this human (`Brain_SetTarget`).
    if (m_slots.empty()) {
        m_fight.spacing.reset();
    }
}

// @orig 0x0028df30 Brain_ClaimAttackSlot (unknown)
void Brain::raiseSpacing(const Brain& attacker) {
    const GangFightValues values = attacker.gangFight();
    m_fight.spacing.raise(values.standingSpacing, values.downSpacing, m_type == BrainType::Warrior);
}

// @coney-only one lookup of the gang kind's CfgGang values, which the original reads byte by byte through its getters
// (GangConfig_GetField6C to GangConfig_GetField71, 0x00164498-0x00164588)
GangFightValues Brain::gangFight() const {
    if (m_gang == nullptr || m_gang->kind() < 0 || m_gang->kind() >= static_cast<int>(kGangKinds)) {
        return {};
    }
    return m_settings.gangFight[static_cast<std::size_t>(m_gang->kind())];
}

// Sets how many attackers may hold a slot (`+0x1e4`, at most kMaxAttackSlots); the holders past it lose theirs.
// @orig 0x0028db88 Brain_SetAttackSlotCountRaw (unknown)
void Brain::setAttackSlotCount(std::size_t count) {
    // Coney's choice: the count is kept to the list's size, where the original stores it as given.
    m_slotCount = std::min(count, kMaxAttackSlots);
    if (m_slots.size() > m_slotCount) {
        // Coney stand-in: the first holders stay, where the original sorts them by distance and keeps the nearest.
        m_slots.resize(m_slotCount);
    }
}

// @orig 0x00292938 Brain_SetMeleeRange (unknown)
void Brain::setMeleeRange(float nearRange, float farRange) {
    // Coney's choice: a member of the brain, so the handle the original's worker resolves to a human is its caller's
    // (no script calls BrSetMeleeRange, and Coney registers no binding for it).
    m_meleeNear = nearRange;
    m_meleeFar = farRange;
}

// @coney-only a setter of the sight range and field of view (`+0x130`, `+0x12c`), which the original writes in place
void Brain::setSight(float range, float fieldOfView) {
    m_sightRange = range;
    m_fieldOfView = fieldOfView;
}

// @orig 0x002911e8 Brain_StoreAttackWeight (unknown)
void Brain::setAttackWeight(int kind, std::uint8_t weight) {
    // Coney's choice: a kind outside the table is ignored, where the original writes past it unchecked.
    if (kind >= 0 && kind < static_cast<int>(kAttackKinds)) {
        m_settings.attackWeights[static_cast<std::size_t>(kind)] = weight;
    }
}

int Brain::attackDelayMs(int kind, bool targetDown, bool halved) const {
    if (kind < 0 || kind >= static_cast<int>(kAttackKinds)) {
        return 0;
    }
    const combat::PowerClass& power = m_human->fighterProfile().powerClass;
    const float factor = targetDown ? power.attackDelayDownFactor : power.attackDelayFactor;
    const float delay = static_cast<float>(m_settings.attackDelaysMs[static_cast<std::size_t>(kind)]) * factor;
    return static_cast<int>(halved ? delay * 0.5F : delay);
}

float Brain::blockChance() const {
    const combat::PowerClass& power = m_human->fighterProfile().powerClass;
    const float chance = m_human->fighter().hurt() ? power.hurtBlockChance : power.blockChance;
    return chance * static_cast<float>(m_settings.baseBlockChance);
}

float Brain::counterChance() const { return m_human->fighterProfile().powerClass.counterChance * 100.0F; }

void Brain::press(combat::CommandId command) { m_human->record().command = command; }

// The speed as Brain_SetMoveSpeed stores it (`+0x114`), with the heading (`+0x110`) its callers write in place.
// @orig 0x0028ab28 Brain_SetMoveSpeed (unknown)
void Brain::setMove(anim::Vec3 way, float speed) {
    const float length = std::hypot(way.x, way.y);
    const float heading = length > 1e-4F ? human::headingOf(way) : m_human->heading();
    m_human->record().move =
        human::BrainMove{.heading = heading, .speed = speed, .turnBoost = m_turnBoost, .aim = m_moveAim};
}

// The same as setMove() with the heading given.
// @orig 0x0028ab28 Brain_SetMoveSpeed (unknown)
void Brain::setMoveHeading(float heading, float speed) {
    m_human->record().move = human::BrainMove{
        .heading = human::wrapAngle(heading), .speed = speed, .turnBoost = m_turnBoost, .aim = m_moveAim};
}

void Brain::setTurnBoost(int boost) {
    m_turnBoost = boost;
    if (std::optional<human::BrainMove>& move = m_human->record().move) {
        move->turnBoost = boost;
    }
}

// Sets the point a move aims at and its radius (moveAim(), moveAimRadius()).
// @coney-only a setter of `+0x90` and `+0x118`, which the original's move actions write in place
void Brain::setMoveAim(anim::Vec3 point, float radius) {
    m_moveAim = point;
    m_moveAimRadius = radius;
    // A move already written this update aims there too, whichever of the two its writer set first.
    if (std::optional<human::BrainMove>& move = m_human->record().move) {
        move->aim = point;
    }
}

// Enters or leaves the fight stance round the brain's target, handed to its fighter, whose lock-on movement the
// human's control walks.
// @coney-only the stance kept as a flag (Brain::fightStance()); the original sets the human's state bits
void Brain::setFightStance(bool on) {
    m_fightStance = on;
    handFightStance();
}

// The fighter's stance is the brain's current target, handed again at every change of either, so it never walks
// round a man the brain no longer targets.
// @coney-only the stance kept on the fighter as the brain's target (Brain::fightStance())
void Brain::handFightStance() {
    m_human->fighter().setAiStance(m_fightStance && m_target != nullptr ? &m_target->human() : nullptr);
}

void Brain::stopMove() { m_human->record().move.reset(); }

// Coney's choice: a route leg's climb is handed to the human, who tries it in its update (the original, at once).
// @orig 0x0029b848 Route_ClimbLeg (unknown)
// @orig 0x0029b9b0 Route_TryClimbNear (unknown)
void Brain::requestClimb(anim::Vec3 direction) { m_human->record().climbToward = direction; }

// The stick AttackAction_Start writes for an attack's snap.
// @orig 0x002fa9a8 AttackAction_Start (unknown)
void Brain::writeStick(anim::Vec3 way, float magnitude) {
    const float length = std::hypot(way.x, way.y);
    human::PlayerRecord& record = m_human->record();
    record.cameraForward = anim::Vec3{0.0F, 1.0F, 0.0F};
    record.stickX = length > 1e-4F ? way.x / length * magnitude : 0.0F;
    record.stickY = length > 1e-4F ? way.y / length * magnitude : 0.0F;
}

// Lets go the stick writeStick() wrote, when Coney's attack action ends.
// @coney-only the original's AttackAction_Update (0x002fad70) and AttackAction_Abort (0x002fad30) write no stick;
// it zeroes the stick's magnitude when the next attack starts (AttackAction_Start 0x002fa9a8)
void Brain::releaseStick() {
    m_human->record().stickX = 0.0F;
    m_human->record().stickY = 0.0F;
}

// @coney-only a distance helper; the original measures each distance in place (Vec_DistSq and the like)
float Brain::distanceTo(const Brain& other) const {
    const anim::Vec3 to = anim::subtract(other.human().position(), m_human->position());
    return std::hypot(to.x, to.y);
}

// @orig 0x002223e8 Human_CanSeeHuman (unknown)
bool Brain::canSee(const Brain& other, float range) const {
    return canSeeHuman(m_collision, *m_human, other.human(), range);
}

// @orig 0x00222288 Human_HasLineOfSight (unknown)
bool Brain::hasLineOfSight(const Brain& other) const {
    return lineOfSight(m_collision, m_human->position(), other.human().position()).clear;
}

// @coney-only a shorthand for Coney's health-left test, which the original makes in place
bool Brain::fightable(const Brain& other) { return !other.human().fighter().health().depleted(); }

bool deliverEvent(Brain& brain, const BrainEvent& event) {
    if (brain.services() != nullptr && brain.services()->humanEvent(brain, event)) {
        return true;
    }
    if (brain.gang() != nullptr && brain.gang()->onEvent(brain, event)) {
        return true;
    }
    return brain.onEvent(event);
}

// @coney-only Coney's brains hold pointers; the original's handles stop resolving on their own. Every field it
// clears is one refersTo() reads.
void Brain::forget(const Brain& other) {
    if (m_target == &other) {
        m_target = nullptr;
        ++m_targetChanges.at(static_cast<std::size_t>(TargetCause::Other)); // the target left the scene
        handFightStance();
    }
    std::erase(m_enemies, &other);
    std::erase(m_slots, &other);
    m_sectors.forget(other);
    // A detour round him ends.
    if (m_steering.avoiding == &other) {
        setAvoiding(*this, nullptr);
    }
}

// The fields forget() clears, read: keep the two in step.
bool Brain::refersTo(const Brain& other) const {
    return m_target == &other || std::ranges::find(m_enemies, &other) != m_enemies.end() ||
           std::ranges::find(m_slots, &other) != m_slots.end() || m_sectors.heldBy(other) ||
           m_steering.avoiding == &other;
}

Sectors& Brain::sectors(std::uint64_t maxAgeMs) {
    // Rebuilt from every brain of the scene when due.
    if (m_peers != nullptr && m_sectors.due(m_nowMs, maxAgeMs)) {
        std::vector<const Brain*> others;
        others.reserve(m_peers->size());
        for (const std::unique_ptr<Brain>& peer : *m_peers) {
            others.push_back(peer.get());
        }
        m_sectors.rebuild(*this, others, m_nowMs);
    }
    return m_sectors;
}

void releaseToAi(Brain& brain, BrainType leftAs) {
    // Its class's type first: an AI brain has no pad to hand back (Brain::setType()), so no later BrDead gives the pad
    // to the human again.
    brain.setType(leftAs);
    brain.clearGoals();
    static_cast<void>(brain.clearActions());
    // The flags Human_ReleasePlayer leaves for that type: rage gone, revivable again for a Warrior.
    human::Human& human = brain.human();
    const std::uint64_t released = releasedFlags(human.flags(), leftAs);
    human.setFlag(~released, false);
    human.setFlag(released, true);
}

int reactionKind(const Brain& brain) {
    constexpr int kBossRole = 13;
    if (brain.type() == BrainType::Player) {
        return static_cast<int>(BrainType::Warrior);
    }
    if (brain.type() == BrainType::Gang) {
        const Gang* gang = brain.gang();
        if (gang != nullptr && gang->owner().roleOf(brain) == kBossRole) {
            return 0;
        }
    }
    return static_cast<int>(brain.type());
}

int helpLevel(const Brain& brain) {
    constexpr int kSoloRole = 6;
    switch (brain.type()) {
    case BrainType::Cop:
    case BrainType::Warrior:
        return 1;
    case BrainType::Gang:
    case BrainType::Civilian: {
        // The class role and the gang's tactic each bring it down to one.
        const Gang* gang = brain.gang();
        if (gang == nullptr) {
            return 2;
        }
        const Tactic* tactic = gang->tactic();
        const bool confront = tactic != nullptr && tactic->type() == kConfrontTactic;
        return gang->owner().roleOf(brain) == kSoloRole || confront ? 1 : 2;
    }
    default:
        return 2;
    }
}

void placeAfterScene(human::Human& human, Brain* brain, const raycast::CollisionMesh* ground, anim::Vec3 feet,
                     float headingDegrees, bool skipped) {
    human.place(ground, feet, headingDegrees);
    human.resetMotion();
    if (skipped && brain != nullptr) {
        brain->placed();
    }
}

} // namespace coney::ai
