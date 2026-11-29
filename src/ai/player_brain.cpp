// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/player_brain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "ai/brain.h"
#include "ai/gangs.h"
#include "ai/perception.h"
#include "ai/script_services.h"
#include "ai/steering.h"
#include "ai/threats.h"
#include "human/human.h"

namespace coney::ai {

namespace {

// The plan distance between two brains' humans, as humansAround() measures (#1594).
// @coney-only a plan distance, the stand-in for the squared 3D distances the original's lists keep (#1594)
float planDistance(const Brain& a, const Brain& b) {
    const anim::Vec3 offset = anim::subtract(b.human().position(), a.human().position());
    return std::hypot(offset.x, offset.y);
}

// Whether `brain`'s human is dead (state 0x100000000, Human_HasStateFlag100000000): human::Human::dead(), set by the
// characters' step (docs/research/characters-ground.md#taken-away); the brain's own dead flag (+0x09) is not read.
// **Coney stand-in**: his health run out counts too, as for Gang::standing(), since Coney gives a human whose health
// runs out no state of the original's until his dying reaction ends.
// @coney-only a named test of the dead state the original reads through 0x00227eb0, with Coney's health-out stand-in
bool deadHuman(const Brain& brain) { return brain.human().dead() || brain.human().fighter().health().depleted(); }

// `Brain_CanSeeLiving`, the scan's filter: not dead, not knocked out and a threat to `player` (`Human_IsThreatTo`).
// @orig 0x0029be58 Brain_CanSeeLiving (unknown)
bool canSeeLiving(const Brain& player, const Brain& other) {
    return !deadHuman(other) && !other.human().knockedOut() && isThreat(player, other);
}

// The humans one pass of the scan looks at: those of `humans` within the radius (Humans_FindAhead), the nearest
// kNearEnemyMax when there are more (in the order found otherwise), that pass canSeeLiving(). Both lists start the
// same way; what each then asks of a human is scanNearEnemies()'s.
// @orig 0x0029ca28 Humans_ListSeen (unknown)
// @orig 0x0029c7e8 Humans_ListNearVisible (unknown)
std::vector<Brain*> livingThreatsNear(std::span<Brain* const> humans, const Brain& player) {
    std::vector<Brain*> found = humansAround(player, humans, kNearEnemyRadius);
    if (found.size() > kNearEnemyMax) {
        std::ranges::stable_sort(found, [&player](const Brain* a, const Brain* b) {
            return planDistance(player, *a) < planDistance(player, *b);
        });
        found.resize(kNearEnemyMax);
    }
    std::erase_if(found, [&player](const Brain* other) { return !canSeeLiving(player, *other); });
    return found;
}

} // namespace

int scanNearEnemies(std::span<Brain* const> humans, Brain& player) {
    // The hostile counts on the old list's brains (+0x152) are Coney's to read from the lists (ai::huntersOf()), so
    // Brain_UncountAllEnemies has nothing to undo here.
    // The new list's sixteen slots, empty (nullptr) until filled.
    std::array<Brain*, kNearEnemyMax> slots{};
    // 1. Humans_ListSeen: the living threats in his view (within 3 m, or in his field of view) and in line of sight,
    // into the slots in order.
    std::size_t filled = 0;
    for (Brain* other : livingThreatsNear(humans, player)) {
        const bool inView = planDistance(player, *other) <= kNearEnemyAllRound ||
                            inFieldOfView(player.fieldOfView(), player.human(), other->human().position());
        if (inView && player.hasLineOfSight(*other)) {
            slots.at(filled++) = other;
        }
    }
    // Each one the shadow lets him see is kept, and one not on his old list is told to his human (event 0xb: his
    // script's handlers, his gang, his brain); the others leave their slot. What the event does to his list is undone
    // by the copy below, as the original removes him again (Brain_UncountEnemy).
    int told = 0;
    for (Brain*& other : slots) {
        if (other == nullptr) {
            continue;
        }
        if (!shadowAllowsSight(player.human(), other->human())) {
            other = nullptr;
            continue;
        }
        if (!std::ranges::contains(player.enemies(), other)) {
            static_cast<void>(deliverEvent(player, BrainEvent{.id = kEventEnemyAdded, .other = other}));
            ++told;
        }
    }
    // 2. Humans_ListNearVisible: any other living threat in line of sight that the shadow lets him see, into the
    // first free slot (none when all sixteen are taken).
    for (Brain* other : livingThreatsNear(humans, player)) {
        if (std::ranges::contains(slots, other) || !player.hasLineOfSight(*other) ||
            !shadowAllowsSight(player.human(), other->human())) {
            continue;
        }
        if (const auto free = std::ranges::find(slots, nullptr); free != slots.end()) {
            *free = other;
        }
    }
    // 3. The slots become his enemy list (empty when none was kept). **Coney stand-in** (#1011): the radar's enemy
    // marks (HUD_RadarMarkEnemies) are not built.
    std::vector<Brain*> enemies;
    for (Brain* other : slots) {
        if (other != nullptr) {
            enemies.push_back(other);
        }
    }
    player.setEnemies(std::move(enemies));
    return told;
}

void updatePlayerBrain(std::span<Brain* const> humans, Brain& player, std::uint64_t nowMs) {
    // A target no longer up dropped (the face's mood before it is Brain::update()'s, the hostile count every 300
    // updates after it ScriptedHub::update()'s).
    if (const Brain* target = player.target(); target != nullptr && deadHuman(*target)) {
        player.setTarget(nullptr);
    }
    // Every 2 s of game time (+0x160), the near-enemy scan. (The automatic commands and the crew range check every 40
    // updates are GameplayMode::stepCrew()'s, where the game state they read and write is.)
    if (player.nearScanMs() + kNearEnemyScanMs <= nowMs) {
        static_cast<void>(scanNearEnemies(humans, player));
        player.setNearScanMs(nowMs);
    }
    // His heading noted (+0x110).
    player.setPlayerHeading(player.human().heading());
    // Not built (#1520): every 13 updates while a Warrior hits back at him (brain +0x2e4), TauntPlayer pushed on each
    // free AI member of his gang within 15 m without one. Nothing in Coney sets +0x2e4 yet (WarriorBrain_OnHitByChief
    // is not built), and Coney has no TauntPlayer goal.
}

CrewRange checkCrewInRange(Brain& chief, bool quiet, bool forced) {
    // Only a war chief (Coney's choice: a player's brain) with a gang.
    Gang* crew = chief.gang();
    if (chief.type() != BrainType::Player || crew == nullptr) {
        return CrewRange::Unchecked;
    }
    // Gang_FindNearestOtherMember: the member slots sorted in place nearest him first, then the first that is not him;
    // none, and the flag is left alone.
    crew->sortMembersNearest(chief.human().position());
    const auto other =
        std::ranges::find_if(crew->members(), [&chief](const Brain* member) { return member != &chief; });
    const Brain* nearest = other == crew->members().end() ? nullptr : *other;
    if (nearest == nullptr) {
        return CrewRange::Unchecked;
    }
    const anim::Vec3 offset = anim::subtract(nearest->human().position(), chief.human().position());
    if (anim::dot(offset, offset) <= kCrewRange * kCrewRange) {
        return CrewRange::InRange;
    }
    // Out of range: his line unless quiet or forced, `range2` when any member (him included) is cuffed or knocked
    // out.
    if (!quiet && !forced && chief.services() != nullptr) {
        const bool anyDown = std::ranges::any_of(crew->members(), [](const Brain* member) {
            return member->human().script().arrested || member->human().knockedOut();
        });
        chief.services()->say(chief, anyDown ? kCrewRangeDownLine : kCrewRangeLine, false, 0.0);
    }
    return CrewRange::OutOfRange;
}

void refreshCrewRange(Brain& chief, bool& outOfRange) {
    if (chief.updates() % kCrewRangeUpdates != 0) {
        return;
    }
    // Quiet and forced: the flag follows the crew, and no line is said.
    switch (checkCrewInRange(chief, true, true)) {
    case CrewRange::InRange:
        outOfRange = false;
        break;
    case CrewRange::OutOfRange:
        outOfRange = true;
        break;
    case CrewRange::Unchecked:
        break;
    }
}

} // namespace coney::ai
