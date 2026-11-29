// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/enemy_scan.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "ai/fidget_action.h"
#include "ai/gangs.h"
#include "ai/goal.h"
#include "ai/perception.h"
#include "ai/script_services.h"
#include "ai/targeting.h"
#include "ai/threats.h"
#include "animation/anim_math.h"
#include "core/bsd_qsort.h"
#include "human/human.h"
#include "human/locomotion.h"

namespace coney::ai {

namespace {

// The Warriors' filter (`Filter_IsThreatTo`): a cop only within 10 m and a threat; a civilian (type 4) not at all; any
// other when he is a threat (isThreat()) and a valid enemy (validEnemy(), which scanSees() tests right after it). The
// civilian who would pass (ped type 3 with `+0x21c` set, not held from the rear) is not modelled, the `civl_co_di`
// kind (type 6), which the original filters as any other, is refused, and a cop at exactly 10 m passes (the original
// needs under 10 m): each a **Coney stand-in** (#1011).
// @orig 0x0029bf98 Filter_IsThreatTo (unknown)
bool warriorThreat(const Brain& scanner, const Brain& member) {
    if (member.type() == BrainType::Cop) {
        return scanner.distanceTo(member) <= kScanWarriorCopRange && isThreat(scanner, member);
    }
    return member.type() != BrainType::Civilian && member.type() != BrainType::CivilianDi && isThreat(scanner, member);
}

// The squared distance between two brains' humans, in three dimensions (Vec_DistSq): the scan's measure, in its range
// tests and as its sort key.
// @orig 0x0028b358 Brain_ScanEnemies (unknown)
float scanDistanceSq(const Brain& scanner, const Brain& member) {
    const anim::Vec3 to = anim::subtract(member.human().position(), scanner.human().position());
    return anim::dot(to, to);
}

// The near radius for `member` as `scanner` sees him, squared: 27 (about 5.2 m) for a cop and a running member, else
// 2.25 (1.5 m) walking or standing, else 9 (3 m).
// @orig 0x0028b358 Brain_ScanEnemies (unknown)
float nearRadiusSq(const Brain& scanner, const Brain& member) {
    const human::Gait gait = member.human().gait();
    if (scanner.type() == BrainType::Cop && gait >= human::Gait::Run) {
        return kScanNearCopRunningSq;
    }
    return gait < human::Gait::Jog ? kScanNearWalking * kScanNearWalking : kScanNearRadius * kScanNearRadius;
}

// Whether `member` is in `scanner`'s view cone: the direction to him (in three dimensions, of length 1) along the
// scanner's facing more than the cosine of half his field of view. Two humans on one spot give the direction 0, as the
// vector unit's reciprocal square root of 0 (its largest number, no infinity) times 0 does.
// @orig 0x0028b358 Brain_ScanEnemies (unknown)
bool inScanCone(const Brain& scanner, const Brain& member) {
    const anim::Vec3 to = anim::subtract(member.human().position(), scanner.human().position());
    const float lengthSq = anim::dot(to, to);
    const anim::Vec3 facing = human::facing(scanner.human().heading());
    const float along = lengthSq > 0.0F ? (facing.x * to.x + facing.y * to.y) / std::sqrt(lengthSq) : 0.0F;
    return along > std::cos(scanner.fieldOfView() * 0.5F);
}

// Whether `brain`'s human is down or dead (`Human_IsDownOrDead`: dead, dying, knocked out or wounded): its list is
// emptied. An arrested human is none of these and scans on.
// @orig 0x0028b358 Brain_ScanEnemies (unknown)
bool down(const Brain& brain) { return brain.human().downOrDead(); }

// Whether `brain` may start a fight: no Chase goal (`0x0c`) on his stack, his top goal not the balcony boss's
// (`0x8a`), his gang not fighting (alert state `+0x32` not 1, as `Gang_SetAlertState` `0x00164a28` sets it) and no
// fight goal (Melee or LeftTurf, the goals Brain::hasFightGoal() looks for, read here on a const brain). A brain with
// no gang counts as calm (the original always has one).
// @orig 0x002904e0 Brain_MayStartFight (unknown)
bool mayStartFight(const Brain& brain) {
    constexpr auto kChase = static_cast<GoalType>(0x0c);
    bool chase = false;
    bool fight = false;
    for (std::size_t k = 0; k < brain.goalCount(); ++k) {
        const GoalType type = brain.goalAt(k)->type();
        chase = chase || type == kChase;
        fight = fight || type == GoalType::Melee || type == GoalType::LeftTurf;
    }
    // **Coney stand-in** (#1011): Coney builds no Chase goal, so this test never refuses.
    if (chase) {
        return false;
    }
    if (const Goal* top = brain.topGoal(); top != nullptr && top->type() == GoalType::BigLedgeThrower) {
        return false;
    }
    const Gang* gang = brain.gang();
    return (gang == nullptr || gang->alertState() != kGangFighting) && !fight;
}

} // namespace

// Whether `scanner` may list `member` before the filter and sight (step 1.2): always for a Warrior; for a brain that
// may not start a fight unless his class role is 10; else only when he is a pad player or `member` stands less than
// 1.9 m above him.
// @orig 0x002225d8 Human_MaySpectate (unknown)
bool maySpectate(const Brain& scanner, const Brain& member) {
    constexpr int kAlwaysLimitedRole = 10;
    if (scanner.type() == BrainType::Warrior) {
        return true;
    }
    // **Coney stand-in** (#1011): a class role Coney does not know (no lookup) is not counted as "not 10"; the height
    // limit applies to him as before.
    const std::optional<int> role = classRole(scanner);
    if (!mayStartFight(scanner) && role.has_value() && *role != kAlwaysLimitedRole) {
        return true;
    }
    // **Coney stand-in** (#1011): 3 or more investigations (`+0x2d0`) also pass, but Coney builds no investigate goal,
    // so the count is taken as 0; and the limit is not scaled by `CfgVerticalSightModifier` (`0x00510ad4`).
    return scanner.type() == BrainType::Player ||
           member.human().position().z < scanner.human().position().z + kScanHeightLimit;
}

namespace {

// Whether `member` is in a gang `scanner`'s gang has as an enemy, both in use.
// @orig 0x0028b358 Brain_ScanEnemies (unknown)
bool enemyGang(const Brain& scanner, const Brain& member) {
    const Gang* mine = scanner.gang();
    const Gang* theirs = member.gang();
    return mine != nullptr && theirs != nullptr && theirs->inUse() && Gangs::enemies(mine, theirs);
}

// What scanSees()' tests before its line of sight say of a member.
enum class BeforeRay : std::uint8_t {
    NotSeen,    // a test refused him
    Seen,       // his gang is always seen: no ray
    RayDecides, // only the line of sight is left
};

// scanSees() up to its line of sight: the range, the shadow, the spectate test, the filter, the near radius and the
// cone. The scan casts the rays itself, nearest first (nearestSeen()).
// @orig 0x0028b358 Brain_ScanEnemies (unknown)
BeforeRay scanSeesBeforeRay(const Brain& scanner, const Brain& member) {
    const human::Human& eye = scanner.human();
    const human::Human& them = member.human();
    const float range = sightRangeOf(scanner);
    const float distanceSq = scanDistanceSq(scanner, member);
    if (&scanner == &member || distanceSq > range * range) {
        return BeforeRay::NotSeen;
    }
    // 1. Hidden in shadow: beyond 2 m never, within it only from shadow ground.
    if (!shadowAllowsSight(eye, them)) {
        return BeforeRay::NotSeen;
    }
    // 2. Unless his gang is always seen, the spectate test (the height limit).
    const bool alwaysSeen = member.gang() != nullptr && member.gang()->alwaysSeen();
    if (!alwaysSeen && !maySpectate(scanner, member)) {
        return BeforeRay::NotSeen;
    }
    // 3. The filter.
    if (scanner.type() == BrainType::Warrior && !warriorThreat(scanner, member)) {
        return BeforeRay::NotSeen;
    }
    if (!validEnemy(scanner, member)) {
        return BeforeRay::NotSeen;
    }
    // 4. Sight, unless his gang is always seen: the near radius all round, unless he hides off shadow ground (the
    // grace); else the cone too; then the line of sight.
    if (alwaysSeen) {
        return BeforeRay::Seen;
    }
    const bool sneaking = them.hidden() && !them.onShadowGround();
    if ((distanceSq > nearRadiusSq(scanner, member) || sneaking) && !inScanCone(scanner, member)) {
        return BeforeRay::NotSeen;
    }
    return BeforeRay::RayDecides;
}

// The line of sight from `scanner`'s human to `member`'s (scanSees()' last test).
// @orig 0x0028b358 Brain_ScanEnemies (unknown)
bool scanLineClear(const Brain& scanner, const Brain& member) {
    return lineOfSight(scanner.collision(), scanner.human().position(), member.human().position()).clear;
}

// Whether `listed` holds `brain` (`KeyList_Contains`: any pair whose item is he).
// @orig 0x00386950 KeyList_Contains (unknown)
bool holds(const std::vector<KeyedItem<Brain*>>& listed, const Brain& brain) {
    return std::ranges::find(listed, &brain, &KeyedItem<Brain*>::item) != listed.end();
}

// Whether two of the 17 smallest keys of `listed` are equal: the sort's order among them, and so which 16 it keeps
// first, then depends on every entry, the members whose rays were skipped too.
// @coney-only the ray skipping's check (#1555): the original casts every ray, so it never asks
bool equalKeysDecide(const std::vector<KeyedItem<Brain*>>& listed) {
    if (listed.size() <= kScanMaxEnemies) {
        return false;
    }
    std::vector<float> keys;
    keys.reserve(listed.size());
    for (const KeyedItem<Brain*>& entry : listed) {
        keys.push_back(entry.key);
    }
    std::ranges::sort(keys);
    for (std::size_t k = 1; k <= kScanMaxEnemies; ++k) {
        if (keys[k - 1] == keys[k]) {
            return true;
        }
    }
    return false;
}

// Whether `brain` is still one of the scene's brains: a handler the scan's new-enemy events reach may delete a human,
// and the scan then neither tells of him nor lists him.
// @coney-only guard the original lacks: its keyed list holds raw human pointers and it reads each one's handle through
// them after the events, so a human a handler deleted means reading freed memory there. Coney looks the pointer up
// among the brains; a new brain made at a freed brain's address during the events passes this check (a scanner outside
// a Brains table, in a test, has nothing deleted under it)
bool stillExists(const Brain& scanner, const Brain* brain) {
    const std::vector<std::unique_ptr<Brain>>* peers = scanner.peers();
    return peers == nullptr ||
           std::ranges::any_of(*peers, [brain](const std::unique_ptr<Brain>& peer) { return peer.get() == brain; });
}

} // namespace

// @orig 0x0028b358 Brain_ScanEnemies (unknown)
bool scanSees(const Brain& scanner, const Brain& member) {
    switch (scanSeesBeforeRay(scanner, member)) {
    case BeforeRay::NotSeen:
        return false;
    case BeforeRay::Seen:
        return true;
    case BeforeRay::RayDecides:
        break;
    }
    return scanLineClear(scanner, member);
}

std::vector<bool> nearestSeen(std::span<const SightCandidate> candidates, std::size_t keep,
                              const std::function<bool(std::size_t)>& clearLine) {
    // The candidates nearest first; equal distances in their own order.
    std::vector<std::size_t> order(candidates.size());
    for (std::size_t k = 0; k < order.size(); ++k) {
        order[k] = k;
    }
    std::ranges::stable_sort(
        order, [candidates](std::size_t a, std::size_t b) { return candidates[a].distance < candidates[b].distance; });
    // Cast until `keep` are found; past them only the referred-to, and any as near as the last of the `keep`.
    std::vector<bool> found(candidates.size(), false);
    std::size_t seen = 0;
    float last = 0.0F;
    for (const std::size_t k : order) {
        const SightCandidate& candidate = candidates[k];
        if (seen >= keep && candidate.distance > last && !candidate.referred) {
            continue;
        }
        found[k] = !candidate.needsRay || clearLine(k);
        if (found[k] && ++seen == keep) {
            last = candidate.distance;
        }
    }
    return found;
}

int scanEnemies(const Gangs& gangs, Brain& scanner) {
    // Down or out: the list goes. **Coney stand-in** (#1743): forget() also clears the target, attack slot, sectors
    // and detour on each, where the original only empties the list.
    if (down(scanner)) {
        const std::vector<Brain*> old = scanner.enemies();
        for (const Brain* enemy : old) {
            scanner.forget(*enemy);
        }
        return 0;
    }
    const Gang* own = scanner.gang();
    Brain* shared = own != nullptr ? own->chosenTarget() : nullptr;
    // 1. The enemy gangs' members it sees, gang by gang, keyed by squared distance: each member's tests before the line
    // of sight, then the lines nearest first (nearestSeen()) until 17 are found, leaving out the farther ones, which
    // cannot change the list unless equal keys make the sort's order depend on them (below). The shared target and
    // the ones the scanner refers to are always cast: a shared target found here keeps his own key.
    std::vector<Brain*> members;
    std::vector<SightCandidate> candidates;
    for (int id = 0; id < static_cast<int>(kGangSlots); ++id) {
        const Gang* gang = gangs.find(id);
        if (gang == nullptr) {
            continue;
        }
        for (Brain* member : gang->members()) {
            if (!enemyGang(scanner, *member)) {
                continue;
            }
            const BeforeRay before = scanSeesBeforeRay(scanner, *member);
            if (before != BeforeRay::NotSeen) {
                members.push_back(member);
                candidates.push_back(SightCandidate{.distance = scanDistanceSq(scanner, *member),
                                                    .needsRay = before == BeforeRay::RayDecides,
                                                    .referred = member == shared || scanner.refersTo(*member)});
            }
        }
    }
    std::vector<bool> cast(members.size(), false);
    std::vector<bool> sighted =
        nearestSeen(candidates, kScanMaxEnemies + 1, [&scanner, &members, &cast](std::size_t k) {
            cast[k] = true;
            return scanLineClear(scanner, *members[k]);
        });
    const auto foundInOrder = [&members, &candidates, &sighted] {
        std::vector<KeyedItem<Brain*>> found;
        for (std::size_t k = 0; k < members.size(); ++k) {
            if (sighted[k]) {
                found.push_back(KeyedItem<Brain*>{.item = members[k], .key = candidates[k].distance});
            }
        }
        return found;
    };
    std::vector<KeyedItem<Brain*>> listed = foundInOrder();
    // 2. The gang's shared target, when valid and not found: filed at key 0, so a sort puts him first.
    std::vector<KeyedItem<Brain*>> later;
    if (shared != nullptr && shared != &scanner && validEnemy(scanner, *shared) && !holds(listed, *shared)) {
        later.push_back(KeyedItem<Brain*>{.item = shared, .key = 0.0F});
    }
    // 3. Old entries not listed: kept while in range, valid, and near or in sight, with their key; the rest dropped.
    const float range = sightRangeOf(scanner);
    std::vector<Brain*> dropped;
    for (Brain* enemy : scanner.enemies()) {
        if (holds(listed, *enemy) || holds(later, *enemy)) {
            continue;
        }
        const float distanceSq = scanDistanceSq(scanner, *enemy);
        const bool keep = distanceSq <= range * range && validEnemy(scanner, *enemy) &&
                          (distanceSq <= kScanNearRadius * kScanNearRadius || scanner.hasLineOfSight(*enemy));
        if (keep) {
            later.push_back(KeyedItem<Brain*>{.item = enemy, .key = distanceSq});
        } else {
            dropped.push_back(enemy);
        }
    }
    // Rays skipped and two of the 17 smallest keys equal: which of them the sort keeps first depends on every entry,
    // so the skipped lines are cast after all, as the original casts every one. (Skipped members are none of the
    // above: the shared target and the old entries are always cast.)
    listed.insert(listed.end(), later.begin(), later.end());
    if (std::ranges::find(cast, false) != cast.end() && equalKeysDecide(listed)) {
        for (std::size_t k = 0; k < members.size(); ++k) {
            if (candidates[k].needsRay && !cast[k]) {
                sighted[k] = scanLineClear(scanner, *members[k]);
            }
        }
        listed = foundInOrder();
        listed.insert(listed.end(), later.begin(), later.end());
    }
    // 4. More than 16: sorted by key with the library's sort (sortByKeyAscending()), the first 16 kept; 16 or fewer
    // stay in the order filed.
    if (listed.size() > kScanMaxEnemies) {
        sortByKeyAscending(std::span<KeyedItem<Brain*>>(listed));
        for (std::size_t k = kScanMaxEnemies; k < listed.size(); ++k) {
            dropped.push_back(listed[k].item);
        }
        listed.resize(kScanMaxEnemies);
    }
    // The dropped leave the list. **Coney stand-in** (#1743): forget() also clears the scanner's target, attack slot,
    // sectors and detour for each, where the original only clears his slot of the list.
    for (const Brain* enemy : dropped) {
        scanner.forget(*enemy);
    }
    // Each new one, in the list's order, is added and told to the scanner (event 0xb); one a handler deleted
    // meanwhile is passed over.
    int added = 0;
    for (const KeyedItem<Brain*>& entry : listed) {
        Brain* enemy = entry.item;
        if (!stillExists(scanner, enemy) || std::ranges::find(scanner.enemies(), enemy) != scanner.enemies().end()) {
            continue;
        }
        scanner.addEnemy(*enemy);
        // The scanner's own handlers: his script's, then his type's (the tactic heard through addEnemy()).
        const BrainEvent seen{.id = kEventEnemyAdded, .other = enemy};
        if (scanner.services() == nullptr || !scanner.services()->humanEvent(scanner, seen)) {
            static_cast<void>(scanner.onEvent(seen));
        }
        ++added;
    }
    // The list rewritten in that order, every entry again: one a handler took off meanwhile (a move to another gang or
    // a reset empties the list) is listed again, and whatever a handler listed beside them goes. Only a human a handler
    // deleted is left off.
    std::vector<Brain*> rewritten;
    rewritten.reserve(listed.size());
    for (const KeyedItem<Brain*>& entry : listed) {
        if (stillExists(scanner, entry.item)) {
            rewritten.push_back(entry.item);
        }
    }
    scanner.setEnemies(std::move(rewritten));
    return added;
}

// @coney-only setter: the brain's scan interval (`+0x144`), a field the original's goals write directly
void ScanSchedule::setInterval(const Brain& brain, std::uint64_t ms) { m_entries[&brain].intervalMs = ms; }

// @orig 0x0028fa18 Brain_MaybeScanEnemies (unknown)
std::uint64_t ScanSchedule::interval(const Brain& brain) const {
    std::uint64_t ms = brain.type() == BrainType::Cop ? kScanIntervalCopMs : kScanIntervalMs;
    if (const auto found = m_entries.find(&brain); found != m_entries.end() && found->second.intervalMs != 0) {
        ms = found->second.intervalMs;
    }
    // Slower while it fights in the stance.
    if (brain.human().fighter().inFightStance()) {
        ms *= kScanSlowFactor;
    }
    return ms;
}

bool ScanSchedule::maybeScan(const Gangs& gangs, Brain& brain, std::uint64_t nowMs) {
    Entry& entry = m_entries[&brain];
    if (entry.scanned && nowMs < entry.lastMs + interval(brain)) {
        return false;
    }
    if (m_tokens <= 0) {
        return false;
    }
    --m_tokens;
    entry.scanned = true;
    entry.lastMs = nowMs;
    scanEnemies(gangs, brain);
    return true;
}

// @coney-only bookkeeping: drops a removed brain from Coney's schedule map
void ScanSchedule::forget(const Brain& brain) { m_entries.erase(&brain); }

} // namespace coney::ai
