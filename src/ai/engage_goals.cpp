// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/engage_goals.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

#include "ai/attack_action.h"
#include "ai/attack_kinds.h"
#include "ai/attack_views.h"
#include "ai/brain.h"
#include "ai/fidget_action.h"
#include "ai/fight_goal.h"
#include "ai/move_action.h"
#include "ai/route_planner.h"
#include "ai/script_services.h"
#include "ai/sectors.h"
#include "ai/targeting.h"
#include "animation/anim_math.h"
#include "combat/reactions.h"
#include "human/human.h"
#include "human/locomotion.h"

namespace coney::ai {

namespace {

// Whether `brain`'s human is down: out of health or on the ground.
bool down(const Brain& brain) {
    return brain.human().fighter().health().depleted() || brain.human().state() == human::TargetState::Grounded;
}

// Below this speed a stopping human stands, m/s.
constexpr float kStoppedSpeed = 0.05F;
// The stop's turn to the target, seconds (the 0.3 passed to `0x00221cd8`).
constexpr float kStopTurnSeconds = 0.3F;
// A turn of the target beyond this re-plans the run, radians (45 degrees).
constexpr float kReplanTurn = std::numbers::pi_v<float> / 4.0F;
// Degrees to radians.
constexpr float kDegrees = std::numbers::pi_v<float> / 180.0F;
// The run's gaits.
constexpr int kRunGait = 4;
constexpr int kSprintGait = 5;
// The charge's kinds for a cop: X1 50 % of the time (80 % when he is himself of class role 10), else the tackle.
constexpr int kChargeX1 = 0;
constexpr int kChargeTackle = 21;
constexpr int kCopX1Percent = 50;
constexpr int kCopX1ToughPercent = 80;
constexpr int kToughCopRole = 10; // the class role of the tougher cops
constexpr int kPercentDraw = 100; // Random_Int(100)'s top

} // namespace

GoalStatus MoveToHumanGoal::process(Brain& brain) {
    const Brain* target = m_services->brain(m_target);
    if (down(brain) || target == nullptr || target->human().outOfWorld() || !target->human().alive()) {
        return GoalStatus::Done;
    }
    if (anim::distance(brain.human().position(), target->human().position()) <= m_radius) {
        brain.clearActions();
        return GoalStatus::Done;
    }
    // A failed route is waited out before the next try.
    if (brain.moveFailure() != MoveFailure::None) {
        if (++m_failedUpdates < kMoveToHumanRetryUpdates) {
            return GoalStatus::Stop;
        }
        brain.setMoveFailure(MoveFailure::None);
        m_failedUpdates = 0;
        m_nextMoveMs = 0;
    }
    if (brain.nowMs() >= m_nextMoveMs || brain.actionCount() == 0) {
        brain.clearActions();
        brain.queueAction(std::make_unique<MoveAction>(MoveRequest{.point = target->human().position(),
                                                                   .radius = m_radius,
                                                                   .gait = m_gait,
                                                                   .option = false,
                                                                   .delayMs = 0,
                                                                   .flagKind = false}));
        m_nextMoveMs = brain.nowMs() + kMoveToHumanReissueMs;
    }
    return GoalStatus::Stop;
}

Brain* EngageEnemyGoal::targetOf(Brain& brain) const {
    return m_services != nullptr ? m_services->brain(m_enemy) : brain.target();
}

void EngageEnemyGoal::start(Brain& brain) {
    m_stopping = false;
    m_moved = false;
    m_nextPlanMs = 0;
    m_nextRetargetMs = brain.nowMs() + kEngageRetargetMs;
    m_startSlowly = brain.human().gait() < human::Gait::Jog;
    m_chargeKind = kNoAttackKind;
    const Brain* target = targetOf(brain);
    m_charge = target != nullptr && brain.distanceTo(*target) >= brain.meleeFar();
    brain.setTurnBoost(brain.turnBoost() + 1);
    m_boosted = true;
}

void EngageEnemyGoal::end(Brain& brain) {
    brain.clearActions();
    if (std::exchange(m_boosted, false)) {
        brain.setTurnBoost(brain.turnBoost() - 1);
    }
}

GoalStatus EngageEnemyGoal::beginStop(Brain& brain) {
    m_stopping = true;
    brain.clearActions();
    brain.stopMove();
    return GoalStatus::Stop;
}

GoalStatus EngageEnemyGoal::arrive(Brain& brain, const Brain& target) {
    if (m_services == nullptr) {
        return GoalStatus::Done;
    }
    m_stopping = false;
    m_charge = brain.distanceTo(target) >= brain.meleeFar();
    brain.pushGoal(std::make_unique<FightGoal>(kMeleeFightMs));
    return GoalStatus::Again;
}

int copX1Percent(std::optional<int> runnerRole) {
    return runnerRole == kToughCopRole ? kCopX1ToughPercent : kCopX1Percent;
}

int copChargeDraw(Brain& brain) { return rollRange(brain.random(), 0, kPercentDraw); }

// One update of the run-in; the steps are the research page's (docs/research/ai-fights.md#engage-enemy).
// @orig 0x002afa48 EngageEnemyGoal_Process (unknown)
GoalStatus EngageEnemyGoal::process(Brain& brain) {
    Brain* target = targetOf(brain);
    // A target no longer valid ends the goal at once (the original stops first and ends the next update), tested here,
    // before the re-target of step 4, where the original tests it after (0x002afd14-0x002afd2c) so that there an
    // invalid target beyond the far range can be replaced: both are stand-ins, and fightable() stands for the shadow
    // test (brain +0x2d4) and 0x00290588.
    if (target == nullptr || target == &brain || target->human().outOfWorld() || !Brain::fightable(*target)) {
        return GoalStatus::Done;
    }
    // Stand-in: blocked actions (0x00228228) and 0x00228428 end or hold nothing here, a human down waits; Coney has
    // no fight stance to leave (0x0022fef0).
    if (down(brain)) {
        return GoalStatus::Stop;
    }
    if (m_services != nullptr) {
        brain.addEnemy(*target);
        if (brain.target() != target) {
            brain.setTarget(target);
        }
    }
    const human::Human& human = brain.human();
    // 2. The stop: once standing, turn to him and end.
    if (m_stopping) {
        // Stand-in: standing is a speed below kStoppedSpeed, where the original waits for the gait word +0x1a8 at 0.
        if (human.speed() > kStoppedSpeed) {
            return GoalStatus::Stop;
        }
        // A timed body turn over 0.3 s, not the brain's move, which the next update clears
        // (docs/research/ai-fights.md#fight-facing).
        // @orig 0x00221cd8 Human_TurnToFaceObject (unknown)
        brain.human().turnToFace(target->human().position(), kStopTurnSeconds);
        return arrive(brain, *target);
    }
    // 4. Every 2 s, the nearest enemy instead of a target beyond the far range: only the nearest of the list is
    // looked at (sorted by distance, 0x002afbd4), and he is taken only when valid and seen within 9 m; otherwise the
    // target stays. A switch re-plans this update (+0x37, 0x002afcd4). It runs once its due time is past (0x002afb94).
    // Stand-in: class 13 is not left out, and the binding's goal never re-targets.
    bool retargeted = false;
    if (m_services == nullptr && brain.nowMs() > m_nextRetargetMs) {
        m_nextRetargetMs = brain.nowMs() + kEngageRetargetMs;
        const std::vector<Brain*>& enemies = brain.enemies();
        const auto nearest =
            std::ranges::min_element(enemies, {}, [&](const Brain* enemy) { return brain.distanceTo(*enemy); });
        Brain* const pick = nearest == enemies.end() ? nullptr : *nearest;
        // Stand-in: fightable() and the world check stand for Brain_ValidateEnemy, as for the target above.
        if (pick != nullptr && pick != target && Brain::fightable(*pick) && !pick->human().outOfWorld() &&
            brain.distanceTo(*target) > brain.meleeFar() && brain.canSee(*pick, kEngageSeeRange)) {
            const TargetCauseScope cause(brain, TargetCause::Engage);
            brain.setTarget(pick);
            target = pick;
            retargeted = true;
            // The new target's gait is kept as his last (+0x24), so he has not slowed at once.
            m_lastGait = pick->human().gait();
        }
    }
    const human::Human& them = target->human();
    // 5. He may be attacked at once. Stand-in: the wanted, spotter and last-seen notes (0x0028ff78, 0x0028c0c8,
    // 0x0028c140) are not kept here.
    target->setAttackableAtMs(0);
    // 6. A new plan every 250 ms, or at once on a new target (step 4), when he turned more than 45 degrees since the
    // last update (his heading kept every update, +0x28), came close or slowed from a run: a run (gait above 3) at the
    // last update and below a jog now, his gait kept every update (0x002afe04). The timed plan, too, waits until its
    // due time is past (0x002afe30). Stand-in: the shout every 4-4.5 s (0x002af928) is not built.
    const float distance = brain.distanceTo(*target);
    const human::Gait gait = them.gait();
    const bool slowed = m_lastGait > human::Gait::Jog && gait < human::Gait::Jog;
    m_lastGait = gait;
    const bool turned = std::fabs(human::wrapAngle(them.heading() - m_lastHeading)) > kReplanTurn;
    m_lastHeading = them.heading();
    const bool replan = retargeted || brain.nowMs() > m_nextPlanMs || distance <= m_runIn || turned || slowed;
    // The due time is renewed only on a re-plan (0x002afe4c); with no action queued the run goes on without one.
    if (replan) {
        m_nextPlanMs = brain.nowMs() + kEngageReplanMs;
    } else if (brain.actionCount() > 0) {
        return GoalStatus::Stop;
    }
    // 7. A failed move ends the run.
    if (brain.moveFailure() != MoveFailure::None) {
        return beginStop(brain);
    }
    // 8. Run; sprint after a runner while the stamina is above half (`Human_GetStaminaPercent`).
    const human::Stamina& stamina = human.stamina();
    const bool fresh = stamina.percent() > kEngageSprintStamina;
    const int moveGait = gait > human::Gait::Jog && fresh ? kSprintGait : kRunGait;
    // 9. Stop for a target this human may not attack now, at any distance; close by, for a busy target, or for one who
    // walks or stands (below gait 3) when the charge is not armed, where a jog or more arms it, busy or not
    // (0x002aff38). Either reason stops only in sight: both end in one line-of-sight test (0x002aff60).
    const bool jogs = gait >= human::Gait::Jog;
    const bool inSight = brain.hasLineOfSight(*target);
    bool stop = !attackableBy(*target, &brain);
    if (distance < kEngageStopShare * brain.meleeFar()) {
        // Stand-in: busy is not standing or an attack's flags, for HumanRecord_AreActionsBlocked (0x00228228).
        const bool busy =
            them.state() != human::TargetState::Standing || (them.animator().flags() & kAttackWaitFlags) != 0;
        stop = stop || busy;
        if (!m_charge) {
            m_charge = jogs;
            stop = stop || !jogs;
        }
    }
    if (stop && inSight) {
        return beginStop(brain);
    }
    // 10. Give up when he is out of sight and far off (**Coney's choice**: brain `+0x28d` and the gang's `+0xdc` are
    // taken as clear, so 20 m).
    if (!inSight && distance >= kEngageGiveUpRange) {
        return GoalStatus::Done;
    }
    // 11. The charge: an attack out of the run, when armed or he jogs or runs (gait 3 and up, 0x002b0048).
    if (distance <= m_runIn && (m_charge || jogs)) {
        // 11.1 Another man the near one in the sector A comes from disarms the charge (A only moves); with nobody
        // there, or A himself (the lone charger once the record holds him), A goes on to the kind: the branch at
        // 0x002b0090 falls through to 0x002b009c (docs/research/ai-fights.md#engage-charge).
        const Brain* nearest = target->sectors(kSectorAgeMs)[sectorOf(them, human.position())].nearest;
        if (nearest != nullptr && nearest != &brain) {
            m_charge = false;
        } else {
            // 11.2 The kind, once: a cop's X1 or tackle; anyone else's pick, which must be a charge kind.
            if (m_chargeKind == kNoAttackKind) {
                // Stand-in: an ungrabbable target (+0xe0 0x40) does not force the cop's X1.
                if (brain.type() == BrainType::Cop) {
                    m_chargeKind = copChargeDraw(brain) < copX1Percent(classRole(brain)) ? kChargeX1 : kChargeTackle;
                } else {
                    const std::optional<int> kind = pickAttackFor(brain, *target, PickFilter::CanUse);
                    if (!kind.has_value() || !isChargeKind(*kind)) {
                        return beginStop(brain);
                    }
                    m_chargeKind = *kind;
                }
            }
            // 11.3 The start test: one attack action, the X1 along A's heading.
            if (canStartAttack(startGuardOf(brain, *target, m_chargeKind), attackerViewOf(brain, target),
                               targetViewOf(*target, brain), m_chargeKind)) {
                brain.clearActions();
                if (brain.actionCount() > 0) {
                    return GoalStatus::Stop;
                }
                const std::optional<float> heading =
                    m_chargeKind == kChargeX1 ? std::optional<float>(human.heading()) : std::nullopt;
                brain.queueAction(std::make_unique<AttackAction>(m_chargeKind, std::int16_t{0}, heading));
                m_charge = false;
                m_chargeKind = kNoAttackKind;
                return GoalStatus::Stop;
            }
        }
    }
    // 12. The move: at him, led by his facing and speed while he faces away, fanned out by attack slot. Stand-in: the
    // original leads from any sector (fanned only from 3-5) unless A is in sector 0 within his speed, and its fan is
    // (index - 1) x 9 degrees from the fifth slot on, where Coney's pairs the slots.
    anim::Vec3 aim = them.position();
    const int behindHim = sectorOf(them, human.position());
    if (them.speed() > 0.0F && behindHim >= 3 && behindHim <= 5) {
        const std::vector<Brain*>& slots = target->attackSlots();
        const auto index = static_cast<int>(std::ranges::find(slots, &brain) - slots.begin());
        const float side = index % 2 == 0 ? -1.0F : 1.0F;
        const int pair = (index + 1) / 2; // whole pairs: 0, 1, 1, 2, 2, ... (stand-in, above)
        const float fan = side * static_cast<float>(pair) * kEngageFanDegrees * kDegrees;
        const anim::Vec3 led =
            anim::add(them.position(), anim::scale(human::facing(them.heading() + fan), them.speed()));
        const RoutePlanner* planner = brain.planner();
        if (planner == nullptr || planner->lineClear(human.position(), led)) {
            aim = led;
        }
    }
    const bool slowStart = !m_moved && m_startSlowly;
    // Stand-in: the move is queued again, not re-aimed in place (0x002fbbe8), and carries no class-13 flag; a clear
    // the actions refuse does not wait here (0x002b0428-0x002b043c).
    brain.clearActions();
    brain.queueAction(std::make_unique<MoveAction>(MoveRequest{.point = aim,
                                                               .radius = kEngageMoveRadius,
                                                               .gait = moveGait,
                                                               .delayMs = slowStart ? kRandomDelay : std::int16_t{0}}));
    m_moved = true;
    return GoalStatus::Stop;
}

} // namespace coney::ai
