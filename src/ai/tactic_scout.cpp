// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactic_scout.h"

#include <cmath>
#include <memory>

#include "ai/brain.h"
#include "ai/brain_events.h"
#include "ai/gangs.h"
#include "ai/move_action.h"
#include "ai/script_services.h"
#include "ai/tactic_attack.h"
#include "ai/turn_action.h"
#include "human/human.h"
#include "human/locomotion.h"

namespace coney::ai {

namespace {

// Plan distance between two points.
float planDistance(anim::Vec3 a, anim::Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y); }

} // namespace

// ---- ScoutGoal ----

void ScoutGoal::start(Brain& brain) { apply(brain); }

void ScoutGoal::resume(Brain& brain) { apply(brain); }

void ScoutGoal::suspend(Brain& brain) { restore(brain); }

void ScoutGoal::end(Brain& brain) { restore(brain); }

void ScoutGoal::apply(Brain& brain) {
    if (m_applied) {
        return;
    }
    // Threat response 0 and the 500 ms scan while he keeps his post.
    m_oldThreatResponse = brain.threatResponse();
    brain.setThreatResponse(0);
    m_schedule->setInterval(brain, kScoutScanMs);
    m_applied = true;
}

void ScoutGoal::restore(Brain& brain) {
    if (!m_applied) {
        return;
    }
    brain.setThreatResponse(m_oldThreatResponse);
    m_schedule->setInterval(brain, 0);
    m_applied = false;
}

GoalStatus ScoutGoal::process(Brain& brain) {
    apply(brain);
    if (brain.actionCount() > 0) {
        return GoalStatus::Stop;
    }
    const human::Human& body = brain.human();
    // Off his post: back to it, at a walk within the roam radius or near a hidden player, else at a jog.
    const float off = planDistance(body.position(), m_post);
    if (off > kScoutPostSlack) {
        const bool hiddenNear = m_player != nullptr && m_player->human().hidden() &&
                                planDistance(m_player->human().position(), body.position()) <= kScoutHiddenNear;
        const int gait = off <= m_roamRadius || hiddenNear ? 2 : 3;
        brain.queueAction(
            std::make_unique<MoveAction>(MoveRequest{.point = m_post, .radius = kScoutPostSlack, .gait = gait}));
        return GoalStatus::Stop;
    }
    // At his post: facing his heading.
    if (std::fabs(human::wrapAngle(m_heading - body.heading())) > kScoutHeadingSlack) {
        brain.queueAction(TurnAction::toHeading(m_heading));
    }
    return GoalStatus::Stop;
}

// ---- CallGangGoal ----

void CallGangGoal::start(Brain& brain) {
    m_phone = brain.human().position();
    if (m_services->phone) {
        if (const std::optional<anim::Vec3> phone = m_services->phone(m_phone, m_order.radius); phone) {
            m_phone = *phone;
        }
    }
    m_services->callerActive = true;
}

void CallGangGoal::end(Brain& /*brain*/) { m_services->callerActive = false; }

GoalStatus CallGangGoal::process(Brain& brain) {
    if (brain.actionCount() > 0) {
        return GoalStatus::Stop;
    }
    // The run to the phone.
    if (!m_arrived) {
        if (planDistance(brain.human().position(), m_phone) > kCallReach) {
            brain.queueAction(
                std::make_unique<MoveAction>(MoveRequest{.point = m_phone, .radius = kCallReach, .gait = kCallGait}));
            return GoalStatus::Stop;
        }
        m_arrived = true;
        m_arrivedMs = brain.nowMs();
    }
    // The call, once its length has passed: the responders and the enemy's second wanted timer.
    if (brain.nowMs() < m_arrivedMs + kCallMs) {
        return GoalStatus::Stop;
    }
    if (m_services->queueGangCall) {
        m_services->queueGangCall(m_order.count, m_order.delaySeconds, m_phone);
    }
    if (m_services->setSecondWanted && m_order.gang >= 0) {
        m_services->setSecondWanted(m_order.gang);
    }
    m_called = true;
    return GoalStatus::Done;
}

// ---- ScoutTactic ----

void ScoutTactic::start(Gang& gang) {
    const Brain* player = services().scripts != nullptr ? services().scripts->player() : nullptr;
    // Each member who can act and is not cuffed (ScoutTactic_GiveGoals 0x0031a660; its knocked-out test is canAct's,
    // and a gang with members always has the leader it asks for). Coney stand-in (#643): always the Scout goal; the
    // PathScout goal (0x70) ScoutTactic_GiveMemberGoal (0x0031a728) gives on a tactic with a path is not built.
    for (Brain* member : gang.members()) {
        if (canAct(*member) && !cuffed(*member)) {
            const human::Human& body = member->human();
            member->pushGoal(std::make_unique<ScoutGoal>(body.position(), body.heading(), call().range2,
                                                         gang.owner().scans(), player));
        }
    }
    // Not ported (#643): the gang's idle fidget clips and its clips for 0x29c, and the first 200 ms check counted from
    // here (update() checks at once).
}

int ScoutTactic::update(Gang& gang) {
    const std::uint64_t now = gang.owner().nowMs();
    // Every 200 ms: a member with an enemy and no fight is given one.
    if (now >= m_nextCheckMs) {
        m_nextCheckMs = now + kScoutTacticCheckMs;
        for (Brain* member : gang.members()) {
            if (canAct(*member) && member->findGoal(kMeleeGoal) == nullptr &&
                member->findGoal(GoalType::CallGang) == nullptr &&
                std::ranges::any_of(member->enemies(), [](const Brain* e) { return Brain::fightable(*e); })) {
                giveMelee(*member);
            }
        }
    }
    return 0;
}

bool ScoutTactic::event(Gang& gang, Brain& member, const BrainEvent& event) {
    if (event.id != kEventDamaged && event.id != kEventEnemyAdded && event.id != kEventAttackWarning) {
        return StoryTactic::event(gang, member, event);
    }
    // The new-enemy event the stand-in listing below sends back here (Brain::addEnemy()) is not answered: the original
    // lists no one in that step, so it sends no such event.
    if (m_standInListing && event.id == kEventEnemyAdded) {
        return true;
    }
    // 1. A cuffed member does nothing (Human_IsCuffed). **Coney stand-in**: cuffed is the script's arrested state.
    if (member.human().script().arrested) {
        return true;
    }
    // Who: the human in the event. A hit names the hitter when it hurts (`+0x11`), with no sight test; one that does
    // not hurt names him only when he is a threat in sight. **Coney stand-in**: only the line of sight is tested
    // (Brain_IsThreat is not built).
    Brain* who = event.other;
    if (event.id == kEventDamaged && !event.hurt && who != nullptr && !member.hasLineOfSight(*who)) {
        // No one: the original would investigate the hit (InvestigateGoal, 5 m at the hitter) when he has no goal,
        // his post or 0x5e or 0x1d on top, and do nothing else. **Coney stand-in** (#643): the investigation is not
        // built, so nothing.
        return true;
    }
    // Nothing for a member who cannot act, a friend or no one. **Not ported** (#643): Brain_MayEngage, a member who
    // may not engage him doing nothing.
    if (who == nullptr || !canAct(member) || !Brain::fightable(*who) || Gangs::friends(member.gang(), who->gang())) {
        return true;
    }
    // 2. A member with no goal goes straight to the fight and the call (step 4): no help call, no goal tests.
    if (member.topGoal() != nullptr) {
        // A sighting or a warning: a help call within 15 m. **Not ported** (#643): a hit from one throwing at him first
        // calls for help (Human_IsThrowingAt, Brain_CallForHelp) and ends there when answered.
        if (event.id != kEventDamaged) {
            broadcastHelpCall(member, kScoutHelpCall, who);
        }
        // 3. Already fighting: a hit or an attack lists the human and makes him his target.
        if (member.findGoal(kMeleeGoal) != nullptr) {
            if (event.id != kEventEnemyAdded) {
                member.addEnemy(*who);
                member.setTarget(who);
            }
            return true;
        }
        // Busy with anything but his post: nothing. **Coney stand-in** (#643): only the Scout goal goes on; the
        // original also goes on from PathScout (0x70), and from goals 0x5e and 0x1d after popping them; with a chase
        // goal it pops back down to his Scout or PathScout goal and stops there.
        if (member.topGoal()->type() != GoalType::Scout) {
            return true;
        }
    }
    // 4. He fights, then may run to call the gang. A sighting's enemy (0xb) is not listed here, as in the original: the
    // scan's rewrite lists him after the event (docs/research/ai-fights.md#enemy-scan), and listing him here would
    // offer him to this tactic again (Brain::addEnemy()). **Coney stand-in**: the original lists no one and sets no
    // target here (its melee goal, Goal_Melee, picks one); Coney lists a hitter or an attacker and sets the target.
    if (event.id != kEventEnemyAdded) {
        m_standInListing = true;
        member.addEnemy(*who);
        m_standInListing = false;
    }
    member.setTarget(who);
    giveMelee(member);
    // The call, only while a responder spawner is ready, the enemy's gang has no call on it yet and no one else is
    // calling.
    ScoutServices* scout = services().scout;
    const int enemyGang = who->gang() != nullptr ? who->gang()->id() : -1;
    if (scout != nullptr && scout->responderReady && scout->responderReady() && !scout->callerActive &&
        enemyGang >= 0 && !(scout->secondWanted && scout->secondWanted(enemyGang))) {
        // The radius: the call's range, else twice his melee reach. **Coney stand-in** (#643): the original also
        // passes the phone option only with the range (off for a negative range or the tactic's +0x54 byte), and with
        // it off the CallGang goal looks for no phone (CallGang_FindPhone, 0x002d6130) and he calls where he stands;
        // Coney's goal always looks within the radius.
        const float radius = call().range < 0.0F ? 2.0F * member.meleeFar() : call().range;
        member.pushGoal(std::make_unique<CallGangGoal>(CallOrder{.gang = enemyGang,
                                                                 .radius = radius,
                                                                 .count = static_cast<int>(call().count),
                                                                 .delaySeconds = static_cast<int>(call().count2)},
                                                       *scout));
    }
    // **Not ported** (#643): Brain_NoteSpotter, the spotter noted in brain +0x260/+0x264.
    return true;
}

} // namespace coney::ai
