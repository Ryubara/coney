// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// The player's own brain update (type 0, `PlayerBrain_Update`): it pushes no goals of its own on him and only keeps
// books. Here are its steps that read and write the brains alone: a target no longer up dropped, the list of the
// hostiles near him every 2 s, his heading noted; and the war chief's crew range check, which the menu's dispatcher
// asks too. The rest of the update lives where its state does: the hostile count every 300 updates in
// ai::ScriptedHub, the automatic commands and the range flag's game state in GameplayMode::stepCrew.
// Research: docs/research/ai-brain-types.md#think-player, docs/research/ai-gangs.md#warrior-range-flag

namespace coney::ai {

class Brain;

/// How far round the player his near-enemy scan looks, m (`PlayerBrain_ScanNearEnemies(7.5, …)`).
inline constexpr float kNearEnemyRadius = 7.5F;
/// How often the scan runs, ms of game time (brain `+0x160`).
inline constexpr std::uint64_t kNearEnemyScanMs = 2000;
/// Within this a hostile is in view whatever the field of view, m (`Humans_ListSeen`'s 9.0, a squared distance).
inline constexpr float kNearEnemyAllRound = 3.0F;
/// The most each pass of the scan takes, and the most the list holds (16 slots).
inline constexpr std::size_t kNearEnemyMax = 16;
/// How often a war chief's update checks whether his crew is in range, in his brain's updates (brain `+0x34` % 40).
inline constexpr std::uint64_t kCrewRangeUpdates = 40;
/// How far the crew's nearest other member may be for the crew to be in range, m (a squared distance of 2500).
inline constexpr float kCrewRange = 50.0F;
/// The chief's lines for a crew out of range: 18 `range`, 92 `range2` when a member is cuffed or knocked out.
inline constexpr int kCrewRangeLine = 18;
inline constexpr int kCrewRangeDownLine = 92;

/// The player's target dropped when it is no longer up (`Human_IsUp`: present and not dead). **Coney's reading** of
/// dead, as Gang::standing() reads it: a brain made dead (`BrDead`) or its human's health run out.
/// @orig 0x003035d8 PlayerBrain_Update (unknown)
void dropLostTarget(Brain& player);

/// `PlayerBrain_ScanNearEnemies(7.5, player)`: the hostiles near `player` among `humans` become his enemy list (the
/// counts the original raises on their brains, `+0x152`, are read from the lists in Coney, ai::huntersOf()). Two
/// passes, each over the nearest kNearEnemyMax humans within kNearEnemyRadius that are alive, not knocked out and a
/// threat to him (`Brain_CanSeeLiving`, isThreat()): first those in view (within kNearEnemyAllRound or in his field of
/// view) and in line of sight, then any other in line of sight. Each pass keeps a hostile only where the shadow lets
/// him be seen (shadowAllowsSight()). Each one of the first pass not on his old list is told to his human
/// (deliverEvent(), event `0xb`). The list keeps the first pass's order, the second's filling its free slots. Returns
/// how many were told. **Coney stand-ins**: the radar's enemy marks (`HUD_RadarMarkEnemies`) are not built (#1011),
/// and the distances are in plan, as humansAround() measures them (#1594).
/// @orig 0x0028af88 PlayerBrain_ScanNearEnemies (unknown)
int scanNearEnemies(std::span<Brain* const> humans, Brain& player);

/// The steps of `player`'s update at game time `nowMs` that need only the brains: the lost target dropped
/// (dropLostTarget()), the near-enemy scan once kNearEnemyScanMs have passed since the last (scanNearEnemies()), and
/// his heading noted (Brain::playerHeading()). Not built: the TauntPlayer ring while a Warrior hits back at him
/// (brain `+0x2e4`, which nothing in Coney sets yet; #1520).
/// @orig 0x003035d8 PlayerBrain_Update (unknown)
void updatePlayerBrain(std::span<Brain* const> humans, Brain& player, std::uint64_t nowMs);

/// What a crew range check found.
enum class CrewRange : std::uint8_t {
    Unchecked,  ///< No war chief, or a crew with no other member: the flag is left as it was.
    InRange,    ///< The nearest other member is within kCrewRange: the flag clears.
    OutOfRange, ///< He is farther: the flag is set, and an order is refused.
};

/// `WarChief_CheckCrewInRange(state, chief, quiet, forced)`: whether the nearest other member of `chief`'s gang is
/// within kCrewRange (3D). Out of range, unless `quiet` or `forced`, the chief says kCrewRangeLine, or
/// kCrewRangeDownLine when any member is cuffed or knocked out (through his brain's services). **Coney's choice** for
/// the war-chief test (human `+0x3ac`), as the dispatcher's: every player's brain leads his crew.
/// @orig 0x0041c338 WarChief_CheckCrewInRange (unknown)
[[nodiscard]] CrewRange checkCrewInRange(Brain& chief, bool quiet, bool forced);

/// The war chief's step of his update: every kCrewRangeUpdates of `chief`'s brain updates, the check quiet and
/// forced, so no line is spoken, and `outOfRange` (game state `+0x414` + player) follows its result.
/// @orig 0x003035d8 PlayerBrain_Update (unknown)
void refreshCrewRange(Brain& chief, bool& outOfRange);

} // namespace coney::ai
