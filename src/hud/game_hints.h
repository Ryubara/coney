// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>

// The game's own hints that keep from repeating through the game-hint flag word (`W_GameState + 0x00`, 64 bits): its
// one-shot flags and two-bit counters, the hint ids they guard and the link from the HUD to the word in the game
// state. The rules that read and write the word are the HUD's (Hud::tagSprayStarted(), tagEnded(),
// playerKnockedDown(), the radar's step and setObjective()).
// Research: docs/research/hud-messages.md#hint-flags, docs/research/scripting.md#level87-hints

namespace coney::hud {

/// The game hints these rules queue (`CfgTutorialMessage` ids, `TSTRING[id]`); hint 0x15 is kFirstObjectiveHint and
/// hint 8 kRadarPoliceHint.
inline constexpr std::uint32_t kTagHint = 16;           ///< Tagging, while spraying in `level87`.
inline constexpr std::uint32_t kHeightHint = 22;        ///< An objective well above or below the player.
inline constexpr std::uint32_t kKnockDownHint = 24;     ///< The first two times a player is knocked down.
inline constexpr std::uint32_t kKnockDownLastHint = 25; ///< The third time.

/// The word's one-shot flags: hint 8 (`Radar_Update`), hint 0x15 (`HUD_SetObjective`) and hint 22 (`Radar_Update`).
inline constexpr std::uint64_t kPoliceHintFlag = 0x200;
inline constexpr std::uint64_t kFirstObjectiveHintFlag = 0x40000;
inline constexpr std::uint64_t kHeightHintFlag = 0x10000000;
/// The word's two-bit counters: the finished tags hint 16 has counted (bits 19-20) and the knock-down hints given
/// (bits 30-31).
inline constexpr unsigned kTagHintCountShift = 19;
inline constexpr unsigned kKnockDownCountShift = 30;
inline constexpr std::uint64_t kHintCountMask = 3;
/// Hint 16 shows while fewer tags than this are counted; hint 24 while fewer knock-downs, hint 25 at exactly this
/// many; none from kKnockDownHintStop on.
inline constexpr unsigned kTagHintLimit = 2;
inline constexpr unsigned kKnockDownFirstLimit = 2;
inline constexpr unsigned kKnockDownHintStop = 3;
/// The level whose sprays show hint 16 (the level record's `+0x04`).
inline constexpr int kTagHintLevel = 87;
/// The unlock records of the game's hints: type 11, data the hint's id (`Tutorial_IsHintUnlocked`).
inline constexpr std::uint8_t kHintUnlockType = 11;

/// The game state's side of the game hints, which the level's start hands the HUD (Hud::setGameHints()): the word
/// (`W_GameState + 0x00`, GameState::hintFlags()) read and written whole, and the unlock test. A HUD without them
/// (a network guest's, a test's) keeps a word of its own for the session and finds every hint unlocked.
struct GameHintHost {
    std::function<std::uint64_t()> load;            ///< The word now.
    std::function<void(std::uint64_t word)> store;  ///< Writes the word back.
    std::function<bool(std::uint32_t id)> unlocked; ///< `Tutorial_IsHintUnlocked(id)`.
};

} // namespace coney::hud
