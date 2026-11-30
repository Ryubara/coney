// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include "ai/brain.h"
#include "ai/gangs.h"
#include "ai/scan_schedule.h"

// How an AI finds enemies on its own: a periodic scan of the enemy gangs' members it can see, which rebuilds its
// enemy list and tells it of each new one (event 0xb, a script's "seen the player"). The scan is a free function over
// the gangs, so whatever runs the brains (or a tactic, for its own members) can call it.
// Research: docs/research/ai-fights.md#enemy-scan, docs/research/stealth.md#seen

namespace coney::ai {

/// The largest enemy list a scan leaves (`+0x164`, 16 slots).
inline constexpr std::size_t kScanMaxEnemies = 16;
/// The scan's near radius, and its value for a member walking or standing, metres: within it only the line of sight
/// counts, all round. The scan compares squared distances (9 and 2.25).
inline constexpr float kScanNearRadius = 3.0F;
inline constexpr float kScanNearWalking = 1.5F;
/// The near radius for a cop looking at a running member, squared (27, about 5.2 m), as the scan compares it.
inline constexpr float kScanNearCopRunningSq = 27.0F;
/// How much higher than the scanner a member may stand to be listed by an AI scanner, metres.
inline constexpr float kScanHeightLimit = 1.9F;
/// The Warriors' filter: a cop is a threat only within this, metres.
inline constexpr float kScanWarriorCopRange = 10.0F;

/// Whether `scanner`'s scan would list `member` now, one of the members of an enemy gang (steps 1.1 to 1.4 of the
/// scan, every distance measured in three dimensions): within its sight range; the shadow's rule (shadowAllowsSight());
/// unless `member`'s gang is always seen (Gang::alwaysSeen(), `+0xdc`), the spectate test (`Human_MaySpectate`: for an
/// AI scanner not a Warrior, `member` less than 1.9 m above it); the filter (validEnemy(), and for a Warrior a cop only
/// within 10 m and no civilian); then, unless the gang is always seen, sight: within the near radius (1.5 m when
/// `member` walks or stands, about 5.2 m for a cop and a running member, else 3 m) only the line of sight counts,
/// unless `member` is hidden off shadow ground (the grace), when he must also be in the view cone; beyond it, the view
/// cone (the direction to him along the scanner's facing more than the cosine of half the field of view) and the line
/// of sight. **Coney stand-ins** (#1011): the spectate test's pass for a scanner who may not start a fight, its
/// investigation count and vertical sight modifier, and the Warriors' filter's civilians (warriorThreat()).
[[nodiscard]] bool scanSees(const Brain& scanner, const Brain& member);

/// Whether `scanner` may watch `member` (`Human_MaySpectate`, the scan's step 1.2 and the spot test's,
/// Brain::spotPlayers()): always for a Warrior; for a brain that may not start a fight unless his class role is 10;
/// else only when he is a pad player or `member` stands less than 1.9 m above him (kScanHeightLimit). **Coney
/// stand-ins** (#1011): an unknown class role, the investigation count and the vertical sight modifier.
/// @orig 0x002225d8 Human_MaySpectate (unknown)
[[nodiscard]] bool maySpectate(const Brain& scanner, const Brain& member);

/// One member of an enemy gang that a scan's step 1 has tested up to his line of sight (scanSees() less its ray).
struct SightCandidate {
    float distance = 0.0F; ///< From the scanner: the scan passes the squared distance, its sort key (any measure in
                           ///< the same order serves).
    bool needsRay = false; ///< Only the line of sight is left to decide him; false when his gang is always seen.
    bool referred = false; ///< The scanner refers to him (Brain::refersTo()), so it must know whether he is found.
};

/// Which of `candidates` a scan's step 1 finds, one flag per candidate in their order. A candidate is found when he
/// needs no ray or `clearLine(k)` (his line of sight, by his index) says it is clear; the lines are cast nearest first,
/// and once `keep` are found no line is cast to a candidate farther than the `keep`-th found, unless the scanner
/// refers to him: such a one is not found. The scan passes 17 (kScanMaxEnemies + 1): with 17 found it sorts and keeps
/// 16, so a member farther than 17 found ones would not be listed, which changes nothing when the scanner does not list
/// him already (it tests every human it refers to, a wider set); with fewer every line is cast, so the scan knows
/// whether it sorts.
/// The sort's order of equal keys depends on the whole list, so when two of the 17 smallest keys are equal the scan
/// casts the skipped lines after all. **Coney's order** (#1555): the original casts every candidate's line, in the
/// gangs' order (at most 59 other humans there; Coney's 32 gangs of 16 slots allow up to 512 a scan), with the same
/// result.
/// @orig 0x0028b358 Brain_ScanEnemies (unknown)
[[nodiscard]] std::vector<bool> nearestSeen(std::span<const SightCandidate> candidates, std::size_t keep,
                                            const std::function<bool(std::size_t)>& clearLine);

/// `scanner`'s scan (`Brain_ScanEnemies`): a human who is down empties his list. Otherwise every member of a gang in
/// use that is an enemy of his (Gangs::enemies()) that scanSees() is found, in the gangs' order and keyed by his
/// squared distance; then his gang's shared target (Gang::setSharedTarget()) when validEnemy() allows him and he is
/// not found already, keyed 0; then the old entries not found again that are within the sight range, still valid and
/// within 3 m or in line of sight, with their keys, the others dropped. More than 16: the list is sorted by key with
/// the original's sort (coney::sortByKeyAscending()), so the shared target comes first, and the first 16 kept, the
/// rest dropped; 16 or fewer stay in that order. Each one new to the list, in its order, is sent to the scanner as
/// event `0xb` through deliverEvent(), as the original's human event entry: its script's handler
/// (`HuSetMessageHandler`, a level's "seen the player"), then its gang's (the gang's script handler, then its tactic),
/// then its type's. No one is listed before these events (the original never calls `Brain_AddEnemy` here), and one a
/// handler lists meanwhile leaves the list again after his event (`Brain_UncountEnemy`); then the list is rewritten in
/// that order, every entry again whatever the handlers did to the list, except a human a handler deleted. A dropped one
/// only loses his place in the list (an old entry dropped in the third step at once, one past the 16 at the rewrite):
/// the scanner's target, attack slots, sectors and detour on him stay, and a down scanner's emptied list leaves them
/// too. Returns how many were new. **Coney stand-ins**: the hostile counts (`Brain_CountHostile`,
/// `Brain_UncountHostile`) and the radar's enemy marks are not built (#1011).
/// @orig 0x0028b358 Brain_ScanEnemies (unknown)
int scanEnemies(const Gangs& gangs, Brain& scanner);

} // namespace coney::ai
