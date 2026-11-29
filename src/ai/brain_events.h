// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

#include "ai/goal.h"

// How a brain answers its human's events once the gang has passed on them (handler C of `Brain_OnEvent`): its type's
// handler (players, gang soldiers and Warriors), then the shared one every type falls back on. A hit, a new enemy or an
// attack warning sends a help call: violence (`0x14`) to every human in reach, which a gang soldier or a Warrior
// answers by taking a side, fighting him and walking over (HelpRespondGoal). Research:
// docs/research/ai-brain-types.md#shared-events, docs/research/ai-brain-types.md#think-gang,
// docs/research/ai-brain-types.md#help-calls, docs/research/ai-goals.md#goal-help-respond

namespace coney::ai {

class Brain;
struct BrainEvent;

/// The help calls' reaches, metres (docs/research/ai-brain-types.md#help-calls).
inline constexpr float kHelpCallShared = 20.0F; ///< The shared handler's, the Big* goals' and the mugging's.
inline constexpr float kHelpCallBusy = 30.0F;   ///< A busy gang soldier hit by a player.

/// The gloating over `downed`, just put on the ground (event kEventPutDown, the shared handler's `0x15`): every human
/// holding an attack slot on him whose top goal is Fight, of a class other than `0x77`, `0x6a` and `0xb2`, whose gang
/// does not pile on a downed man (CfgGang v3, the downed spacing, not 4) and who is not a Warrior under a Defend
/// tactic, draws a line (`0x10` under 50, else `0x8f`), then: the one the downed man was fighting (his target) taunts
/// him (kind 4, no line); any other farther than the middle of the downed man's melee ranges cheers (kind 3, the
/// line) and puts his next attack off by twice the cheer's length. Each clears his actions and, with none left,
/// stands, turns to the downed man (after 50-100 ms) and taunts (after 0-500 ms). **Coney stand-ins**: the BigFighter
/// goals' branch (`0x85`, kind 4 with line `0xf`, the boss Moe's tactic told) and class `0x80`'s hat test are not
/// built, as Coney has no BigFighter goal; the downed man's target is his brain's (a Grounded goal on top of his
/// stack, which keeps the target he had going down, is the same here). Research: docs/research/gang-fights.md#waiting
/// @orig 0x00292d80 Brain_DefaultOnEvent (unknown)
void gloatOver(Brain& downed);

/// `brain`'s answer to `event` (dead brains are left out by the caller): the type's handler (a player's, a gang
/// soldier's, a Warrior's, a civilian's, a dealer's or a shopkeeper's, ai::civilianEvent() and its neighbours; the
/// cop's is not built, #1749, and takes the shared one), then the shared one for the ids the type did not take.
/// Returns whether it was used.
/// @orig 0x00303e90 PlayerBrain_OnEvent (unknown)
/// @orig 0x00304fa8 GangBrain_OnEvent (unknown)
/// @orig 0x003063b0 WarriorBrain_OnEvent (unknown)
/// @orig 0x00292d80 Brain_DefaultOnEvent (unknown)
[[nodiscard]] bool answerEvent(Brain& brain, const BrainEvent& event);

/// A help call by `caller` (`Gang_BroadcastHelpCall`): violence (`0x14`) with `aggressor` as its cause, `caller` as
/// the victim, `value` at `+0x08` and the new-enemy flag, to every other human within `range` of the caller that hears
/// that far (his help hearing range, `+0x138`), players included, up to crowd::humanListCap() of them in the scene's
/// order (60 up to 60 humans, as the original). Distances are in 3D, as the original's (x, y and z squared summed).
/// @orig 0x00293640 Gang_BroadcastHelpCall (unknown)
/// @orig 0x00293768 AI_AlertNearby (unknown)
/// @orig 0x002935d8 Brain_IsInHearRange (unknown)
void broadcastHelpCall(Brain& caller, float range, Brain* aggressor, int value = 0, bool newEnemy = false);

/// The side `hearer` takes in the violence `event` reports (`Brain_PickSideInFight`): the aggressor (the victim's
/// target when none is named) when he is a threat to the hearer; a stranger hitting the hearer's friend is made one,
/// the gangs made enemies (not by a cop); else the victim when only the aggressor is a friend; else none. A threat
/// is one ai::isThreat() names (`Human_IsThreatTo`).
/// @orig 0x002912b0 Brain_PickSideInFight (unknown)
Brain* pickSideInFight(Brain& hearer, const BrainEvent& event);

/// Violence seen by a gang soldier or a Warrior (`Brain_OnViolenceSeen`): with a threat response, no target, nothing
/// held, actions his state does not block (actionsBlocked(): not knocked out, which a dying human already is, arrested
/// or wounded) and a top goal other than EngageEnemy, he takes a side, fights him (or takes him as the target
/// when already fighting) and, with no HelpRespond goal above his base, walks over to help. **Coney stand-ins**: the
/// Mark goal's noise reaction, a Warrior's look at a busy side and the top goals GetItem and `0x3f` keeping him out
/// are not built (#636); no trains; a queued action also keeps him out.
/// @orig 0x00291960 Brain_OnViolenceSeen (unknown)
void onViolenceSeen(Brain& brain, const BrainEvent& event);

/// The gangs of `brain` and `other` made enemies, unless they are already (`Brain_MakeGangsEnemies`). **Coney
/// choice**: nothing for friends or a human with no gang.
/// @orig 0x00290328 Brain_MakeGangsEnemies (unknown)
void makeGangsEnemies(const Brain& brain, const Brain& other);

/// The help-respond goal (type `0x1d`, `Gang_SendHelper` pushes it on the hearer himself): at Start, a target within
/// 1.1 × far with a walkable line is turned to and watched for 3 s; otherwise he goes to him (gait 2, 4 beyond 10 m
/// or with no enemies listed). Every 30 updates it ends once the brain lists enemies (a fight takes over); it ends
/// when its actions are done. **Coney stand-ins**: the gang's wanted timer is not refreshed; the 60 % look-around (goal
/// 10, clip `0x29e`) before going to a near target with no walkable line is not built; level `0x53`'s gait 5 is not
/// kept.
/// @orig 0x002b7670 HelpRespondGoal_Init (unknown)
class HelpRespondGoal final : public Goal {
  public:
    /// Helping against `target` (its `+0x14` is always 0: listed enemies end it).
    explicit HelpRespondGoal(Brain& target) : Goal(GoalType::HelpRespond), m_target(&target) {}

    /// @orig 0x002b76a0 HelpRespondGoal_Start (unknown)
    void start(Brain& brain) override;
    /// @orig 0x002b7900 HelpRespondGoal_Process (unknown)
    [[nodiscard]] GoalStatus process(Brain& brain) override;
    /// Clears the actions.
    /// @orig 0x002b78e0 HelpRespondGoal_End (unknown)
    void end(Brain& brain) override;

    /// The human he helps against (`+0x10`).
    [[nodiscard]] const Brain* target() const { return m_target; }

  private:
    Brain* m_target;
    int m_updates = 0;
    std::uint64_t m_lookUntilMs = 0; // the look at a near target
};

/// `Gang_SendHelper(brain, side, 0, −1)`: a HelpRespond goal against `side` pushed on `brain` himself.
/// @orig 0x002b75b8 Gang_SendHelper (unknown)
void sendHelper(Brain& brain, Brain& side);

} // namespace coney::ai
