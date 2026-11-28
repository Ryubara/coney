// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>

#include "ai/attack_choice.h"
#include "ai/goal.h"
#include "human/human.h"

// The fight goal (type `0xf`): while it is on top, each update it checks its target, tries a tackle, tries to block an
// attack announced on its human, waits for its actions, picks an attack kind, asks whether it may attack now
// (Brain_CheckAttack), and then holds a ring round the target, walks into the kind's reach, or presses the attack.
// Research: docs/research/ai-fights.md#fight

namespace coney::ai {

/// The fight goal ends when the target is farther than the far melee range × this.
inline constexpr float kFightRangeScale = 1.1F;
/// The move-to-human action's limit into the kind's reach: 2000 ms, 1000 for a class-13 fighter.
inline constexpr int kShortMoveMs = 1000;
inline constexpr int kLongMoveMs = 2000;
/// The share of the far melee range the Melee goal's and the tactics' stand-in runs close to (**Coney choice**; the
/// fight goal itself walks into each kind's reach, ai::kindReach()).
inline constexpr float kInReachShare = 0.9F;

/// The fight goal.
/// @orig 0x002b2c20 FightGoal_Init (unknown)
class FightGoal final : public Goal {
  public:
    /// A fight goal whose deadline is `durationMs` after its start (kNoFightLimit: already past, as `GoalFight`'s);
    /// `bossStays` is Init's last argument (`+0x29`), which keeps a class-13 fighter past the deadline (every caller
    /// Coney builds passes 0).
    explicit FightGoal(int durationMs = kNoFightLimit, bool bossStays = false)
        : Goal(GoalType::Fight), m_durationMs(durationMs), m_bossStays(bossStays) {}

    /// Sets the deadline (`+0x24`, now + the duration) and the first taunt time (`+0x20`, now + 750-1000 ms), Init's
    /// work in the original (`0x002b2c20`), then resumes (all that `FightGoal_Start` does).
    /// @orig 0x002b2cd8 FightGoal_Start (unknown)
    void start(Brain& brain) override;
    /// With a valid target (validEnemy()), picks a kind for him (`Human_CanUseAttackKind`, ai::pickAttackFor()) and
    /// makes the re-target due at once (`+0x14` = now), so it runs on the next update; without one, both are left.
    /// @orig 0x002b2d00 FightGoal_Resume (unknown)
    void resume(Brain& brain) override;
    /// One update, in the original's order (`FightGoal_Process`):
    /// 1. done when the target is not a valid enemy or holds no attack slot for this brain;
    /// 2. the tackle try (tryTackle());
    /// 3. done beyond the far melee range × 1.1 (it never closes a distance: the Melee goal beneath does);
    /// 4. every 30 updates, done without a walkable straight line to the target (the route planner's, when it has one);
    /// 5. once a second (the first on the update after a start or a resume), the re-target to the nearest human
    ///    straight ahead in the sector record when he is a threat
    ///    (ai::isThreat()), his slot forced; a re-target ends the update there, the kind kept;
    /// 6. the block try, giving up the active-attacker place;
    /// 7. while actions are queued, wait; once they end, give up the place;
    /// 8. past the deadline, done for a class-13 fighter without `bossStays`, or once it holds none of T's active
    ///    places (it gave its place up after the press), T is attackable by no one, or a FollowAndDefend goal (`0x35`)
    ///    is on the stack;
    /// 9. pick a kind when none is chosen (ai::pickAttackFor(), `Human_CanUseAttackKind`), then the fight stance
    ///    (Brain::setFightStance()): left for a charge or a dive (19, 20) and for a class with no stance
    ///    (ai::fightsWithoutStance()), else taken (**Coney stand-in**: only while it waits, in the reposition);
    /// 10. may it attack now (ai::checkAttack())? If not, the reposition: once its taunt timer (first 750-1000 ms
    ///     after the start, then every 1000-2000 ms) has run, a taunt (a FidgetAction on anim `0x25b` saying `cheer2`)
    ///     when ai::repositionTaunts() allows, and then the band-keeping move (ai::MoveToHumanAction) between the
    ///     ring's radii (ai::repositionRing()); out of the kind's reach, move in;
    ///     in reach, the grab and snap try (tryGrab()), the start test (picking again with `Human_CanStartAttack` when
    ///     it refuses), and the press (queueAttack(), with the stick angle the try set).
    ///
    /// **Coney stand-ins**: the fight stance is kept on the brain (Brain::fightStance()); the rows of
    /// Brain_CheckAttack about held objects (4, 6, 8) never apply, as an AI holds none; the police row applies when
    /// the target's own target is a cop.
    /// @orig 0x002b3ab0 FightGoal_Process (unknown)
    [[nodiscard]] GoalStatus process(Brain& brain) override;
    /// Gives up the active-attacker place (the goal's suspend, docs/research/ai-fights.md#attack-places).
    void suspend(Brain& brain) override;
    /// Gives up the active-attacker place, clears the actions it queued and leaves the fight stance
    /// (Brain::setFightStance()).
    /// @orig 0x002b2dd8 FightGoal_End (unknown)
    void end(Brain& brain) override;

    /// The kind chosen and not yet pressed (`+0x10`; kNoAttackKind for none).
    [[nodiscard]] int kind() const { return m_kind; }
    /// Whether it holds an active-attacker place on its target (`+0x28`).
    [[nodiscard]] bool holdsPlace() const { return m_place; }
    /// The updates it has processed (`+0x18`).
    [[nodiscard]] std::uint32_t updates() const { return m_updates; }

  private:
    // The tackle try (`FightGoal_TryTackle`): when the tackle meter has passed the gang's threshold, a tackle (a cop's
    // X1 75 % of the time) that can start on a target it may attack, with a place on him; true when it queued it.
    // @orig 0x002b2e28 FightGoal_TryTackle (unknown)
    bool tryTackle(Brain& brain, Brain& target);
    // The grab and snap try (`FightGoal_TryGrab`), once A may attack and is in reach: the snap becomes square with the
    // stick to the side or back; a rear grab when the gang's chance comes up behind T; a man held from behind by a
    // mate is grabbed in front; at the side of a man a mate holds from behind, a grab steps in with the band-keeping
    // move. True when the goal waits this update (the kind may have changed). Stand-ins in the body.
    // @orig 0x002b3360 FightGoal_TryGrab (unknown)
    bool tryGrab(Brain& brain, Brain& target);
    // Gives up the active-attacker place on the brain's target.
    void releasePlace(Brain& brain);

    int m_durationMs;
    int m_kind = kNoAttackKind;       // +0x10
    std::optional<float> m_angle;     // the stick angle the grab try set
    std::uint32_t m_updates = 0;      // +0x18
    std::uint64_t m_deadlineMs = 0;   // +0x24
    bool m_bossStays = false;         // +0x29
    std::uint64_t m_retargetAtMs = 0; // +0x14
    std::uint64_t m_tauntAtMs = 0;    // +0x20
    bool m_place = false;             // +0x28
};

/// Queues attack kind `kind` as its chain of attack actions (ai::chainOf()), each later press delayed by the chain
/// delay of the press before (ai::chainDelayMs() in the human's anims); the first press carries `stickHeading`.
/// @orig 0x0028e248 Brain_QueueAttack (unknown)
void queueAttack(Brain& brain, int kind, std::optional<float> stickHeading = std::nullopt);

} // namespace coney::ai
