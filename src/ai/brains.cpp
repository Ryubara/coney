// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/brains.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "ai/player_brain.h"
#include "combat/meters.h"
#include "core/log.h"

namespace coney::ai {

namespace {

// The health the damage stand-in measures falls in: 0 once it has run out. The death chain then leaves a downed human 1
// (Human_PlayDeathReaction 0x00267a00, docs/research/combat-reactions.md#down-health), which is no health given back,
// so a lethal hit reports all the health it took, never one point less.
// @coney-only bookkeeping for the reportDamage() stand-in
int healthSeen(const human::Human& human) {
    const combat::Health& health = human.fighter().health();
    return health.depleted() ? 0 : health.value();
}

} // namespace

// The gangs' tactic rolls start from their usual seed, 1, moved by the variation.
Brains::Brains(std::uint32_t variation) : m_gangs(variedSeed(1, variation)), m_variation(variation) {}

Brains::~Brains() {
    for (const std::unique_ptr<Brain>& brain : m_brains) {
        human::Human& human = brain->human();
        if (linked(human) && human.brainSlot() == brain->slot()) {
            human.setBrainSlot(std::nullopt);
        }
    }
}

Brain& Brains::add(human::Human& human, BrainType type, const FightSettings& settings, std::uint32_t seed) {
    // The first brain a human was given is the one find() gives, as the scan in slot order did: only a human with no
    // brain here yet is linked to the new slot, or, when another table holds his slot, listed as not linked.
    const bool first = find(human) == nullptr;
    // The flags its brain type gives a human as it is made (Human_Init), on top of what it has.
    human.setFlag(startingFlags(type), true);
    m_brains.push_back(std::make_unique<Brain>(human, type, settings, variedSeed(seed, m_variation), nowMs()));
    m_brains.back()->setSlot(m_brains.size() - 1);
    m_brains.back()->setPlanner(m_planner);
    m_brains.back()->setCollision(m_collision);
    m_brains.back()->setPeers(&m_brains);
    m_brains.back()->setEngineLimits(m_limits);
    m_humanOf.push_back(&human);
    if (first && !human.brainSlot().has_value()) {
        human.setBrainSlot(static_cast<std::uint32_t>(m_brains.size() - 1));
    } else if (first) {
        m_unlinked.push_back(&human);
    }
    return *m_brains.back();
}

void Brains::remove(const human::Human& human) {
    const auto found =
        std::ranges::find_if(m_brains, [&human](const std::unique_ptr<Brain>& b) { return &b->human() == &human; });
    if (found == m_brains.end()) {
        return;
    }
    human::Human& owner = (*found)->human();
    const bool ownerLinked = linked(owner);
    // The run log: who left, and how many brains are left (a script's delete, a hand-over's old body, a layout's
    // fighter taken out).
    // @coney-only a line for the run log (docs/guides/run-log.md#events)
    logging::info(logging::Category::Engine, std::format("remove: {} leaves the brains ({} left)",
                                                         owner.fighter().logName(), m_brains.size() - 1));
    m_gangs.removeMember(**found);
    m_gangs.forget(**found);
    m_formations.forget(**found);
    for (const std::unique_ptr<Brain>& other : m_brains) {
        other->forget(**found);
    }
    // Its objects' hits waiting to be reported go, and so do those it threw (they are about no one now).
    const Brain* leaving = found->get();
    std::erase_if(m_objectHits, [leaving](const ObjectHitReport& report) { return report.victim == leaving; });
    for (ObjectHitReport& report : m_objectHits) {
        if (report.attacker == leaving) {
            report.attacker = nullptr;
        }
    }
    std::erase_if(m_objectHitHealth, [leaving](const ObjectHitHealth& covered) { return covered.victim == leaving; });
    m_humanOf.erase(m_humanOf.begin() + (found - m_brains.begin()));
    m_brains.erase(found);
    // The slots after it close up; a human whose slot was a brain's old one follows it to the new.
    for (std::size_t slot = 0; slot < m_brains.size(); ++slot) {
        Brain& brain = *m_brains[slot];
        human::Human& other = brain.human();
        if (linked(other) && other.brainSlot() == brain.slot()) {
            other.setBrainSlot(static_cast<std::uint32_t>(slot));
        }
        brain.setSlot(slot);
    }
    // The human's next brain in slot order, if he had two, is found from now on.
    const std::optional<std::size_t> next = firstSlotOf(owner);
    if (ownerLinked) {
        owner.setBrainSlot(next.has_value() ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(*next))
                                            : std::nullopt);
    } else if (!next.has_value()) {
        std::erase(m_unlinked, &owner);
    }
}

void Brains::destroy(human::Human& human) {
    Brain* brain = find(human);
    if (brain == nullptr) {
        return;
    }
    // A human not dead is knocked out and credited; a dead one, whose defeat was credited when he went down, is not.
    if (!human.dead()) {
        // Stand-in: the foe is the brain's target he had, for the record's foe (Human_GetFoe, record +0xcc), which
        // Coney does not keep; one knocked out already dropped his target then, so his defeat has no foe.
        Brain* foe = brain->target();
        // Knocked out unless down or dead already (Human_KnockOut does nothing for one knocked out): the bit first, so
        // his gang counts him down when it hears event 18 about his foe (Brain_OnKnockedOut, his brain cleared first).
        // **Coney's choice**: down or dead (Human::downOrDead()) stands for the knock-out's own test.
        if (!human.downOrDead()) {
            human.script().knockedOut = true;
            human.loseBlockHumans();
            human.endSlowMotion();
            brain->setDownReported(true);
            foe = brain->knockOut();
            static_cast<void>(deliverEvent(*brain, BrainEvent{.id = kEventDown, .other = foe}));
        }
        creditDefeat(*brain, foe);
        // Stand-in: no dead bit is set nor the knock-out cleared, and Coney keeps no flag table (0x00715390): he leaves
        // the world at the step's end (ai::AiHumans::destroy()), and nothing reads them before.
    }
    // His overhead icon (+0x360) goes, dead or not (Human_RemoveOverheadIcon).
    human.removeOverheadIcon();
    // Stand-ins: nothing burns in Coney, so no heat effect is stopped; a spawner that made him counts him off at its
    // next update (Spawners::forgetGone()) rather than here. **Not ported** (#1402): his radar blip removed.
}

void Brains::creditDefeat(Brain& beaten, Brain* foe) {
    // His line stopped, his interrogation failed and the foe player's statistics: the game's part.
    if (m_defeatHook) {
        m_defeatHook(beaten, foe);
    }
    // Brain_TearDown: his brain cleared and stopped, then out of his gang, which his brain still names, so event 2
    // about the foe reaches his own message-2 handler, his gang's (with the members left) and its tactic (a member
    // died), then his brain. Stand-in: with no foe the original passes the object that last hit him (record +0xd0),
    // which Coney does not keep. Stand-in too: the event is not followed by the spawner slot test (below).
    beaten.tearDown();
    m_gangs.leave(beaten);
    static_cast<void>(deliverEvent(beaten, BrainEvent{.id = kGangMessageHeadcount, .other = foe}));
    // Stand-in for GangSpawner_OnHumanGone: a spawner counts him off at its next update, once his handle no longer
    // names a living human (Spawners::forgetGone()). **Not ported** (#1402): his radar blip removed.
    beaten.human().removeOverheadIcon();
}

Brain* Brains::find(const human::Human& human) {
    // A human another table holds the slot of is found by the walk; every other one by his slot, checked to be his.
    if (!linked(human)) {
        const std::optional<std::size_t> slot = firstSlotOf(human);
        return slot.has_value() ? m_brains[*slot].get() : nullptr;
    }
    const std::optional<std::uint32_t> slot = human.brainSlot();
    if (slot.has_value() && *slot < m_humanOf.size() && m_humanOf[*slot] == &human) {
        return m_brains[*slot].get();
    }
    return nullptr;
}

bool Brains::linked(const human::Human& human) const {
    return m_unlinked.empty() || std::ranges::find(m_unlinked, &human) == m_unlinked.end();
}

std::optional<std::size_t> Brains::firstSlotOf(const human::Human& human) const {
    const auto found = std::ranges::find(m_humanOf, &human);
    return found == m_humanOf.end() ? std::nullopt
                                    : std::optional<std::size_t>(static_cast<std::size_t>(found - m_humanOf.begin()));
}

void Brains::setPlanner(RoutePlanner* planner) {
    m_planner = planner;
    for (const std::unique_ptr<Brain>& brain : m_brains) {
        brain->setPlanner(planner);
    }
}

void Brains::setCollision(const raycast::CollisionMesh* collision) {
    m_collision = collision;
    for (const std::unique_ptr<Brain>& brain : m_brains) {
        brain->setCollision(collision);
    }
}

void Brains::setEngineLimits(EngineLimits limits) {
    m_limits = limits;
    m_gangs.setEngineLimits(limits);
    for (const std::unique_ptr<Brain>& brain : m_brains) {
        brain->setEngineLimits(limits);
    }
}

void Brains::update() {
    ++m_steps;
    const std::uint64_t now = nowMs();
    noteDamage();
    m_formations.update(now);
    m_gangs.update(now);
    for (std::size_t index = 0; index < m_brains.size(); ++index) {
        Brain& brain = *m_brains[index];
        if (!brain.enabled() || brain.human().outOfWorld()) {
            continue;
        }
        if (index % kThinkPeriod == m_steps % kThinkPeriod) {
            brain.think(now);
        }
        brain.update(now);
    }
    // Each player's own update (PlayerBrain_Update's steps on the brains): after the others', over every human.
    std::vector<Brain*> humans;
    humans.reserve(m_brains.size());
    for (const std::unique_ptr<Brain>& brain : m_brains) {
        humans.push_back(brain.get());
    }
    for (const std::unique_ptr<Brain>& brain : m_brains) {
        if (brain->type() == BrainType::Player && brain->enabled() && !brain->human().outOfWorld() && !brain->dead()) {
            updatePlayerBrain(humans, *brain, now);
        }
    }
    reportDamage();
    reportDowns();
    reportPutDowns();
}

void Brains::noteDamage() {
    for (const std::unique_ptr<Brain>& brain : m_brains) {
        const int health = healthSeen(brain->human());
        const int seen = brain->seenHealth();
        if (seen >= 0 && health < seen) {
            brain->setUnreportedDamage(brain->unreportedDamage() + seen - health);
            brain->setSeenHealth(health);
        }
    }
}

void Brains::objectHit(const human::Human& victim, const human::Human* attacker, int damage, bool hurt) {
    Brain* hit = find(victim);
    if (hit == nullptr) {
        return;
    }
    m_objectHits.push_back(ObjectHitReport{
        .victim = hit, .attacker = attacker != nullptr ? find(*attacker) : nullptr, .damage = damage, .hurt = hurt});
}

void Brains::reportDamage() {
    // The objects' hits first, each about its thrower; the health a hurting one takes is kept so the fall it makes is
    // not sent again, for this report and the next (the victim takes the hit at his own update, before or after this).
    constexpr int kObjectHitReports = 2;
    for (const ObjectHitReport& report : std::exchange(m_objectHits, {})) {
        if (report.damage > 0) {
            m_objectHitHealth.push_back(
                ObjectHitHealth{.victim = report.victim, .health = report.damage, .reportsLeft = kObjectHitReports});
        }
        deliverEvent(
            *report.victim,
            BrainEvent{.id = kEventDamaged, .other = report.attacker, .value = report.damage, .hurt = report.hurt});
    }
    for (const std::unique_ptr<Brain>& brain : m_brains) {
        const int health = healthSeen(brain->human());
        const int seen = brain->seenHealth();
        brain->setSeenHealth(health);
        // What noteDamage() kept from before the tactics ran, and whatever fell since.
        int damage = brain->unreportedDamage() + (seen >= 0 && health < seen ? seen - health : 0);
        brain->setUnreportedDamage(0);
        // What an object's hit already reported.
        for (ObjectHitHealth& covered : m_objectHitHealth) {
            if (covered.victim == brain.get() && damage > 0) {
                const int used = std::min(covered.health, damage);
                covered.health -= used;
                damage -= used;
            }
        }
        // The hit timer as the last look saw it, before any hit since: the original sends event 1 at the strike, before
        // the victim's update writes record +0x108 (Human_DealDamage 0x0021d680), so its busy tests see only an earlier
        // hit's timer.
        human::Fighter& fighter = brain->human().fighter();
        const std::uint64_t timerAtStrike = brain->seenBusyUntilMs();
        brain->setSeenBusyUntilMs(fighter.busyUntilMs());
        if (damage <= 0) {
            continue;
        }
        // The attacker is not passed down with the hit, so the nearest human that can fight stands in for it.
        Brain* nearest = nullptr;
        float best = std::numeric_limits<float>::max();
        for (const std::unique_ptr<Brain>& other : m_brains) {
            if (other.get() == brain.get() || !Brain::fightable(*other)) {
                continue;
            }
            const float distance = brain->distanceTo(*other);
            if (distance < best) {
                best = distance;
                nearest = other.get();
            }
        }
        fighter.readBusyUntilAs(timerAtStrike);
        deliverEvent(*brain, BrainEvent{.id = kEventDamaged, .other = nearest, .value = damage});
        fighter.readBusyUntilAs(std::nullopt);
    }
    // An object's hit's health is kept for two reports at most.
    for (ObjectHitHealth& covered : m_objectHitHealth) {
        --covered.reportsLeft;
    }
    std::erase_if(m_objectHitHealth,
                  [](const ObjectHitHealth& covered) { return covered.health <= 0 || covered.reportsLeft <= 0; });
}

void Brains::reportDowns() {
    for (const std::unique_ptr<Brain>& brain : m_brains) {
        const bool down = brain->human().fighter().health().depleted();
        if (down && !brain->downReported()) {
            brain->setDownReported(true);
            // Knocked out: his brain lets go of everything and stops, then his human hears of it with his foe; a
            // player's slow motion goes off (`Human_KnockOut`).
            brain->human().endSlowMotion();
            Brain* foe = brain->knockOut();
            deliverEvent(*brain, BrainEvent{.id = kEventDown, .other = foe});
        } else if (!down) {
            // Health back: up again, unless a script knocked him out (HuSetConscious), which only its wake ends, or a
            // wound ended his knock-out and left his brain stopped (Brain::knockOut()).
            brain->setDownReported(false);
            if (!brain->human().script().knockedOut && !brain->stoppedPastKnockOut()) {
                brain->wakeUp();
            }
        }
    }
}

void Brains::reportPutDowns() {
    for (const std::unique_ptr<Brain>& brain : m_brains) {
        const human::Human& body = brain->human();
        if (body.state() != human::TargetState::Grounded) {
            brain->setLyingReported(false);
            continue;
        }
        const bool lying =
            !body.fighter().health().depleted() && !body.attached() && !body.animator().drivingClipPlaying();
        if (lying && !brain->lyingReported()) {
            brain->setLyingReported(true);
            deliverEvent(*brain, BrainEvent{.id = kEventPutDown, .other = brain.get()});
        }
    }
}

human::Humans::BrainsHook Brains::hook() {
    return [this](std::span<human::Human* const> /*humans*/) { update(); };
}

std::optional<float> Brains::nearestEnemy(const Brain& brain) {
    std::optional<float> nearest;
    for (const Brain* enemy : brain.enemies()) {
        if (!Brain::fightable(*enemy)) {
            continue;
        }
        const float distance = brain.distanceTo(*enemy);
        nearest = std::min(nearest.value_or(std::numeric_limits<float>::max()), distance);
    }
    return nearest;
}

} // namespace coney::ai
