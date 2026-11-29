// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The event handlers of the civilian (type 4), the dealer (type 5) and the shopkeeper (type 6) brains: which events
// each takes before the shared handler (Brain_DefaultOnEvent) and what it does with them. Each takes a new enemy
// (`0xb`) with no work, so their enemy scans call no one; an attack or a hurting hit sends a 30 m help call in place
// of the shared 20 m one. ai::answerEvent() reaches them. Research: docs/research/ai-brain-types.md#think-civilian,
// docs/research/ai-brain-types.md#think-dealer, docs/research/ai-brain-types.md#think-shopkeeper

namespace coney::ai {

class Brain;
struct BrainEvent;

/// The reach of the civilian's, dealer's and shopkeeper's help calls, metres
/// (docs/research/ai-brain-types.md#help-calls).
inline constexpr float kHelpCallBystander = 30.0F;

/// The civilian's handler (`CivilianBrain_OnEvent`): event 0 to a bum's BumLogic goal; a hit (1, a bum's BumLogic goal
/// given the hitter first) and the attack warning (`0x10`) are the attack warning answer; a theft (7), a new enemy
/// (`0xb`) and violence (`0x14`, a help call among them) are taken; a crime seen (`0x17`) within 15 m of its object.
/// Violence from strangers within 15 m of the victim, or a side picked within 15 m of the offender, makes a civilian
/// free to react flee (the pedestrian reaction); one of ped type 3 stands. **Coney stand-ins**: no crime is reported
/// (Coney has no crime state), so a side picked always ends in the flight; the bum's money and item, the thief's
/// police call, the crime seen and the ped type 3 fight in a kind-`0x17` gang are not built (#1749, #640). Returns
/// whether the id was taken (the shared handler is then skipped).
/// @orig 0x002ffb30 CivilianBrain_OnEvent (unknown)
[[nodiscard]] bool civilianEvent(Brain& brain, const BrainEvent& event);

/// The dealer's handler (`DealerBrain_OnEvent`): event 0 (the buyer's triangle) under the dealer goal; a hurting hit
/// (1) and the attack warning (`0x10`) are the hit answer (`DealerBrain_OnHit`); a new enemy (`0xb`) and violence
/// (`0x14`) are taken with no work. **Coney stand-in**: Coney's triangle reaches DealerGoal::deal() from the play mode,
/// not as event 0, so event 0 is taken with no work. Returns whether the id was taken.
/// @orig 0x00303178 DealerBrain_OnEvent (unknown)
[[nodiscard]] bool dealerEvent(Brain& brain, const BrainEvent& event);

/// The shopkeeper's handler (`CivlCoDiBrain_OnEvent`): a hurting hit (1) and the attack warning (`0x10`) disturb him
/// with a help call, violence (`0x14`) without one, by the side he picks; a player spotted (10) within half his
/// store's range (at least 4 m) sends him back to minding it; a new enemy (`0xb`) is taken. **Not built** (#640): the
/// player's action on him (0) and the store thefts (6, 7), which Coney does not send. Returns whether the id was
/// taken.
/// @orig 0x00304228 CivlCoDiBrain_OnEvent (unknown)
[[nodiscard]] bool shopkeeperEvent(Brain& brain, const BrainEvent& event);

} // namespace coney::ai
