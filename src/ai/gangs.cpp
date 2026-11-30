// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/gangs.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "ai/attack_kinds.h"
#include "ai/script_services.h"
#include "ai/targeting.h"
#include "animation/anim_math.h"
#include "characters/character_class.h"
#include "core/bsd_qsort.h"
#include "core/crowd_limits.h"
#include "human/human.h"
#include "human/human_flags.h"

namespace coney::ai {

namespace {

// The bit gang `id` has in other gangs' masks.
std::uint32_t bitOf(int id) { return std::uint32_t{1} << static_cast<unsigned>(id); }

// Whether `kind` counts as police for friendship.
bool policeLike(int kind) { return kind == kPoliceKind || kind == kPoliceLikeKind; }

// The pursue tactic's type, which a calm gang may run and still be joined in a fight (Gang_CanJoinFightAgainst).
constexpr int kPursueTactic = 0x14;
// How many turns the gangs' bounds take: one gang in five each update.
constexpr int kBoundsTurns = 5;
// The empty box's corners (1e9 and -1e9), from which the members' positions narrow it.
constexpr float kNoBounds = 1.0e9F;

// The handle of `brain`, or the null handle (0) for none.
double handleOf(const Brain* brain) { return brain != nullptr ? brain->handle() : 0.0; }

// Whether `brain`'s human is dead (Human_HasStateFlag100000000, 0x00227eb0, state 0x100000000): human::Human::dead(),
// set by the characters' step (docs/research/characters-ground.md#taken-away). **Coney stand-in**: his health run out
// counts too, as Coney gives a human whose health runs out none of the original's states (dying, wounded or dead)
// until his dying reaction ends (human::Human::knockedOut()).
// @coney-only a named test of the dead state the original reads through 0x00227eb0, with Coney's health-out stand-in
bool dead(const Brain& brain) { return brain.human().dead() || brain.human().fighter().health().depleted(); }

// Whether `brain`'s human is cuffed (Human_IsCuffed, 0x00223b70): the script's arrested state.
// @coney-only stand-in for the cuffed flag, which Coney reads from the script's arrested state
bool cuffed(const Brain& brain) { return brain.human().script().arrested; }

// The class roles Gang_PickLeader takes before any other member: 12 and 13, the police (CharClass +0x11b).
constexpr int kFirstLeaderRole = 12;
constexpr int kLastLeaderRole = 13;

// The character type that brings its gang its own cower clips (Gang_AddMember, 0x00166308), and those clips
// (0x0050cb30).
constexpr int kGunmanType = 0xed;
constexpr std::array<std::string_view, 4> kGunmanCower{"l55_gun_aim", "l55_gun_fire", "l55_gun_warn", "l55_gun_wave"};

// The clip groups Gang_Create (0x0016cdf0) gives a new gang of the police kind (0x0050cbb0), of the police-like kind
// (0x0050cb80, 0x0050cb90, 0x0050cba0) and of the dealers' kind (0x0050cbc0, 0x0050cbe0).
constexpr std::array<std::string_view, 4> kPoliceCower{"cop_lost_target_search", "cop_spotting_trouble",
                                                       "cop_fidget_idle", "cop_radio"};
constexpr std::array<std::string_view, 4> kBumCower{"gen_cower_plead", "cop_lost_target_search", "gen_cower_point",
                                                    "hurry_up"};
constexpr std::array<std::string_view, 4> kBumFidgets{"fidget_crossarms", "fidget_head_scratch", "fidget_nose_wipe",
                                                      "fidget_tie_shoe"};
constexpr std::array<std::string_view, 4> kBumAdvance{"taunt1_adv", "taunt2_adv", "taunt3_adv", "taunt4_adv"};
constexpr std::array<std::string_view, 8> kDealerFidgets{"dlr_offer_flash", "money_give",   "dlr_refuse_1",
                                                         "dlr_refuse_2",    "dlr_goodbye1", "dlr_thanks_1",
                                                         "dlr_thanks_2",    "dlr_nearfight"};
constexpr std::array<std::string_view, 3> kDealerCower{"dlr_becken_1", "dlr_becken_2", "money_take"};

// What GangSetRespondPercent holds after a gang's reset (+0xd7, Gang_Reset 0x00164808).
constexpr int kResetRespondPercent = 30;

} // namespace

// The count Gang_AddMember tests a gang's members against (and then ignores), which the fighter sides' rollover to a
// new gang reads.
// @coney-only a named accessor for the member limit Gang_AddMember tests inline
std::size_t Gang::capacity() const { return policeLike(m_kind) ? kGangMemberSlots : kGangMembers; }

std::string_view Gang::handler(int message) const {
    const auto found = m_handlers.find(message);
    return found == m_handlers.end() ? std::string_view{} : std::string_view(found->second);
}

bool downOrDead(const Brain& brain) {
    return brain.human().fighter().health().depleted() || brain.human().state() == human::TargetState::Grounded;
}

bool humanIsDownOrDead(const Brain& brain) {
    // The mask 0x180050000 as Coney models it (Human::downOrDead()): knocked down alive and arrested members stand.
    return brain.human().downOrDead();
}

bool takesTacticGoals(const Brain& brain) {
    // The player byte the GiveGoals read beside it: a pad-driven human is never given a tactic's goal. Coney stand-in
    // for the state word: every Coney human has its record, and the states 0x180050000 are read as
    // Human::downOrDead() reads them (health, the held-back death, the script's flags).
    return brain.type() != BrainType::Player && !humanIsDownOrDead(brain);
}

int Gang::countLiving(bool standingOnly) const {
    if (!standingOnly) {
        return static_cast<int>(m_members.size());
    }
    return static_cast<int>(
        std::ranges::count_if(m_members, [](const Brain* member) { return !humanIsDownOrDead(*member); }));
}

int Gang::standing() const {
    // The original's three tests, in its order: not knocked out (Human_IsKnockedOut 0x00227dd8: a fight's, a script's
    // or a destroy's knock-out), not dead (0x00227eb0, state 0x100000000) and not wounded (0x00227d98, state
    // 0x10000). Knocked down alive is none of them: he stands.
    return static_cast<int>(std::ranges::count_if(m_members, [](const Brain* member) {
        const human::Human& human = member->human();
        // Not dead: human::Human::dead(), and (Coney stand-in, as in dead() above) not out of health.
        return !human.knockedOut() && !dead(*member) && !human.script().wounded;
    }));
}

void Gang::setAlertState(int state) {
    if (state == m_alertState) {
        return;
    }
    m_alertState = state;
    // The clips by state, each under its kind's exception; the turf limit off only while fighting, for the AI only.
    if (state == kGangFighting) {
        if (m_kind != kNoAlertClipsKind) {
            if (m_kind != kNoFidgetsKind) {
                addCombatFidgetClips();
            }
            if (m_kind != kPoliceLikeKind) {
                addFightTauntClips();
            }
        }
    } else if (state == kGangCalm && m_kind != kNoAlertClipsKind) {
        if (m_kind != kNoFidgetsKind) {
            removeCombatFidgetClips();
        }
        if (m_kind != kPoliceLikeKind) {
            removeFightTauntClips();
        }
    }
    for (Brain* member : m_members) {
        if (member->type() != BrainType::Player) {
            member->setKeepsToTurf(state != kGangFighting);
        }
    }
}

int clipGroupSlots(int group) {
    switch (group) {
    case kCombatFidgetClips:
        return 8;
    case kTauntAdvanceClips:
        return 5;
    case kIdleFidgetClips:
    case kCowerClips:
        return 4;
    case kTauntClips:
    case kCheerClips:
        return 3;
    default:
        return 0;
    }
}

int Gang::clipGroup(int group) const {
    const auto found = m_clipGroups.find(group);
    if (found == m_clipGroups.end()) {
        return 0;
    }
    return static_cast<int>(std::ranges::count_if(found->second, [](std::string_view name) { return !name.empty(); }));
}

std::string_view Gang::clip(int group, int slot) const {
    const auto found = m_clipGroups.find(group);
    if (found == m_clipGroups.end() || slot < 0 || static_cast<std::size_t>(slot) >= found->second.size()) {
        return {};
    }
    return found->second[static_cast<std::size_t>(slot)];
}

void Gang::setClipGroup(int group, std::span<const std::string_view> names) {
    const auto slots = static_cast<std::size_t>(clipGroupSlots(group));
    if (slots == 0) {
        return;
    }
    std::vector<std::string_view>& filled = m_clipGroups[group];
    filled.assign(slots, std::string_view{});
    // All of them in order when they fit; else each kept on a 1-in-2 draw while more are left than free slots.
    std::size_t next = 0;
    for (std::size_t i = 0; i < names.size() && next < slots; ++i) {
        const bool take = slots - next >= names.size() - i || rollRange(m_owner->random(), 0, 1) == 1;
        if (take) {
            filled[next++] = names[i];
        }
    }
}

std::string_view Gang::randomClip(int group) {
    const int slots = clipGroupSlots(group);
    if (slots == 0) {
        return {};
    }
    return clip(group, rollRange(m_owner->random(), 0, slots));
}

void Gang::releaseClipGroup(int group) { m_clipGroups.erase(group); }

// The four combat fidgets (table `0x0050cab8`).
void Gang::addCombatFidgetClips() {
    static constexpr std::array<std::string_view, 4> kClips{"combat_fidget_call_front", "combat_fidget_shift",
                                                            "combat_fidget_boxersdance", "combat_fidget_shuffle"};
    setClipGroup(kCombatFidgetClips, kClips);
}

void Gang::removeCombatFidgetClips() { releaseClipGroup(kCombatFidgetClips); }

// Five advancing taunts, a random three of five taunts and three cheers (tables `0x0050caf0`, `0x0050cb08`,
// `0x0050cb20`).
void Gang::addFightTauntClips() {
    static constexpr std::array<std::string_view, 5> kAdvance{"taunt1_adv", "taunt2_adv", "taunt3_adv", "taunt4_adv",
                                                              "taunt5_adv"};
    static constexpr std::array<std::string_view, 5> kTaunts{"gen_tnt_point", "gen_tnt_cheer", "gen_tnt_spit",
                                                             "gen_tnt_wave", "gen_tnt_pointdwn"};
    static constexpr std::array<std::string_view, 3> kCheers{"gen_tnt_cheer1", "gen_tnt_cheer2", "gen_tnt_cheer3"};
    setClipGroup(kTauntAdvanceClips, kAdvance);
    setClipGroup(kTauntClips, kTaunts);
    setClipGroup(kCheerClips, kCheers);
}

void Gang::removeFightTauntClips() {
    releaseClipGroup(kTauntAdvanceClips);
    releaseClipGroup(kTauntClips);
    releaseClipGroup(kCheerClips);
}

bool Gang::onEvent(Brain& member, const BrainEvent& event) {
    // The scripts' message handler, while scripts run.
    ScriptServices* scripts = m_owner->scripts();
    if (const std::string_view function = handler(event.id); scripts != nullptr && !function.empty()) {
        const double other = handleOf(event.other);
        switch (event.id) {
        case kGangMessageDown: {
            const std::array<double, 3> args{member.handle(), other, static_cast<double>(standing())};
            scripts->call(function, args);
            break;
        }
        case kGangMessageHeadcount: {
            const std::array<double, 3> args{member.handle(), other, static_cast<double>(m_members.size())};
            scripts->call(function, args);
            break;
        }
        case kGangMessageArrest: {
            const std::array<double, 3> args{member.handle(), other, static_cast<double>(event.value)};
            scripts->call(function, args);
            break;
        }
        default: {
            const std::array<double, 3> args{member.handle(), other, static_cast<double>(event.value)};
            if (scripts->call(function, args)) {
                return true;
            }
            break;
        }
        }
    }
    // Then the tactic: while the gang has members, or for a member leaving the last place (0x16 with 0). One not yet
    // started is first run once, as the gang's update would (0x00165144): its start marks the members' goal bases and
    // gives its goals, so an event that gives them again (a follow tactic's 0x16 with 1) pops those, not stacks on.
    if (m_tactic == nullptr || (m_members.empty() && (event.id != kGangMessageMembers || event.value != 0))) {
        return false;
    }
    if (!m_tactic->started()) {
        processTactic();
        if (m_tactic == nullptr) {
            return false;
        }
    }
    return m_tactic->event(*this, member, event);
}

void Gang::update() {
    // The tactic's process needs members (the handle list not empty) and a tactic.
    if (!m_members.empty() && m_tactic != nullptr) {
        processTactic();
    }
}

void Gang::processTactic() {
    if (const int result = m_tactic->process(*this); result != 0) {
        m_tactic->fireCallback(*this, result);
    }
}

Gangs::Gangs(std::uint32_t seed) : m_random(seed) {
    for (std::size_t slot = 0; slot < m_gangs.size(); ++slot) {
        m_gangs[slot].m_owner = this;
        m_gangs[slot].m_id = static_cast<int>(slot);
    }
    // A level's gangs start with every order record free, as the game's subsystems do when made.
    m_subTactics.clear();
}

int Gangs::create(int kind, std::string_view name) {
    const bool taken = std::ranges::any_of(m_gangs, [name](const Gang& g) { return g.m_inUse && g.m_name == name; });
    if (taken) {
        return -1;
    }
    // Coney's choice: with every record in use the original goes on with record -1 (Gangs_FindFreeSlot's miss) and
    // writes outside its table; Coney makes no gang.
    const auto free = std::ranges::find_if(m_gangs, [](const Gang& g) { return !g.m_inUse; });
    if (free == m_gangs.end()) {
        return -1;
    }
    // The record reset (Gang_Reset 0x00164808), in use, calm, its kind and name. Not kept on the record: the music
    // track names, the bytes +0xd0 and +0xda (their readers not traced), the
    // wanted timers (the crime reports keep them) and the spawners' reset (their active bytes and the wave counts
    // +0xb00 to +0xb04, Spawners', #645): Coney's stand-in.
    Gang& gang = *free;
    gang.m_inUse = true;
    gang.m_storedId = gang.m_id;
    gang.m_kind = kind;
    gang.m_name = std::string(name);
    gang.m_enemies = 0;
    gang.m_friends = 0;
    gang.m_suspended = false;
    gang.m_invincible = false;
    gang.m_alwaysSeen = false;
    // No spot yet, and the spot line armed (+0xd1 0, +0xd2 1).
    gang.m_spottedPlayer = false;
    gang.m_spotLineArmed = true;
    gang.m_slots.fill(nullptr);
    gang.m_members.clear();
    gang.m_tactic.reset();
    gang.m_handlers.clear();
    gang.m_clipGroups.clear();
    gang.m_orders = GangOrders{};
    gang.m_orders.respondPercent = kResetRespondPercent;
    gang.m_chosenTarget = nullptr;
    gang.m_alertState = kGangCalm;
    gang.m_fleeCount = -1;
    gang.m_canFlee = true;
    // The kind's own clip groups: the police's cower clips; the police-like kind's cower clips, idle fidgets and
    // advancing taunts; the dealers' fidgets and cower clips.
    if (kind == kPoliceKind) {
        gang.setClipGroup(kCowerClips, kPoliceCower);
    } else if (kind == kPoliceLikeKind) {
        gang.setClipGroup(kCowerClips, kBumCower);
        gang.setClipGroup(kIdleFidgetClips, kBumFidgets);
        gang.setClipGroup(kTauntAdvanceClips, kBumAdvance);
    } else if (kind == kNoFidgetsKind) {
        gang.setClipGroup(kCombatFidgetClips, kDealerFidgets);
        gang.setClipGroup(kCowerClips, kDealerCower);
    }
    // A new police gang: every other wanted gang is made hostile to the police, both ways unless the crime level is
    // forced (game state +0x28c).
    if (kind == kPoliceKind) {
        const bool mutual = !m_lookups.crimeLevelForced || !m_lookups.crimeLevelForced();
        for (const Gang& other : m_gangs) {
            if (other.m_inUse && &other != &gang && m_lookups.wanted && m_lookups.wanted(other.m_id)) {
                setHostileToKind(other.m_id, kPoliceKind, mutual);
            }
        }
    }
    return gang.m_id;
}

void Gangs::remove(int id) {
    Gang* gang = find(id);
    if (gang == nullptr) {
        return;
    }
    setTactic(id, nullptr);
    for (Brain* member : gang->m_members) {
        member->setGang(nullptr);
    }
    gang->m_members.clear();
    gang->m_inUse = false;
    // No other gang keeps it as an enemy or a friend.
    for (Gang& other : m_gangs) {
        other.m_enemies &= ~bitOf(id);
        other.m_friends &= ~bitOf(id);
    }
}

// @coney-only bookkeeping: counts the brains that may ask for a scan token, which Coney's crowd rule reads
std::size_t Gangs::scanningBrains() const {
    std::size_t count = 0;
    for (const Gang& gang : m_gangs) {
        if (gang.m_inUse) {
            count += gang.m_members.size();
        }
    }
    return count;
}

Gang* Gangs::find(int id) {
    if (id < 0 || id >= static_cast<int>(kGangSlots)) {
        return nullptr;
    }
    Gang& gang = m_gangs[static_cast<std::size_t>(id)];
    return gang.m_inUse ? &gang : nullptr;
}

const Gang* Gangs::find(int id) const { return const_cast<Gangs*>(this)->find(id); }

int Gangs::countLiving(int id, bool standingOnly) const {
    const Gang* gang = find(id);
    return gang != nullptr ? gang->countLiving(standingOnly) : 0;
}

std::function<int(int gang)> hudGangCount(const Gangs& gangs) {
    // Every HUD count of a gang passes 1: the standing members (docs/research/hud-functions-lua.md#gang-count-what).
    return [&gangs](int gang) { return gangs.countLiving(gang, true); };
}

void Gangs::addMember(int id, Brain& brain) {
    Gang* gang = find(id);
    if (gang == nullptr) {
        return;
    }
    // Leaving the old gang, the same one included: the actions and target cleared, then out of its list under event
    // 0x16 with 0 (a tactic's member popped to his goal base first; a leader no longer leads).
    if (Gang* old = brain.gang(); old != nullptr) {
        static_cast<void>(brain.clearActions());
        brain.setTarget(nullptr);
        // His enemy list emptied: the hostile counts the original lowers first (Brain_UncountAllEnemies) are read
        // from the lists in Coney (ai::huntersOf()), so emptying the list lowers them too.
        brain.clearEnemies();
        if (old->m_tactic != nullptr) {
            brain.popToGoalBase();
        }
        if (old->m_orders.leader == brain.handle()) {
            old->m_orders.leader = 0;
        }
        removeMember(brain);
        static_cast<void>(old->onEvent(brain, BrainEvent{.id = kGangMessageMembers, .other = &brain, .value = 0}));
    }
    // Joining: the gang's count against its cap (capacity()) only calls Gangs_ResolveAllMembers, which changes
    // nothing, so a full gang takes him all the same. Coney's stand-in: Brain_LoadAttackWeights is not run again, so
    // his weights stay those he was made with (or a script set since).
    brain.setGang(gang);
    // An invincible gang's new member is invincible too; he takes the first free of the 16 slots (none free: he is in
    // the gang but no slot holds him); a player joining leads it (the war chief).
    if (gang->m_invincible) {
        brain.human().setFlag(human::flag::kGod, true);
    }
    gang->putInFreeSlot(brain);
    // Coney's choice: any player joining leads, where the original makes only a war chief (human +0x3ac, set by
    // HuSetWarChief) the leader; Coney keeps no war chief flag (player 1 is read as the war chief).
    if (brain.type() == BrainType::Player) {
        gang->m_orders.leader = brain.handle();
    }
    // A human of type 0xed brings the gang his own cower clips; then event 0x16 with 1, on which a follow tactic gives
    // every member his goal again.
    if (characters::characterClassOf(brain.characterClass()).id == kGunmanType) {
        gang->setClipGroup(kCowerClips, kGunmanCower);
    }
    // Coney's stand-in: the event's second word, the member count before he joined plus one, is not carried
    // (BrainEvent has no field for it; no handler Coney ports reads it).
    static_cast<void>(gang->onEvent(brain, BrainEvent{.id = kGangMessageMembers, .other = &brain, .value = 1}));
}

void Gangs::leave(Brain& brain) {
    Gang* gang = brain.gang();
    if (gang == nullptr || std::ranges::find(gang->m_slots, &brain) == gang->m_slots.end()) {
        return;
    }
    // The spawner's count is not touched here: the defeat passes 0 for it (the tear-down tells the spawner itself).
    if (gang->leader() == &brain) {
        gang->m_orders.leader = 0;
    }
    gang->clearSlot(brain);
    if (gang->m_tactic != nullptr) {
        brain.popToGoalBase();
    }
    // Event 0x16 about him with 0. Stand-in: the count of members left is not carried, as at addMember().
    static_cast<void>(gang->onEvent(brain, BrainEvent{.id = kGangMessageMembers, .other = &brain, .value = 0}));
}

void Gangs::removeMember(Brain& brain) {
    Gang* gang = brain.gang();
    if (gang == nullptr) {
        return;
    }
    gang->clearSlot(brain);
    brain.setGang(nullptr);
}

Gang* Gangs::record(int id) {
    if (id < 0 || id >= static_cast<int>(kGangSlots)) {
        return nullptr;
    }
    return &m_gangs[static_cast<std::size_t>(id)];
}

void Gangs::makeEnemies(int a, int b) {
    // Only -1 is refused: a record not in use is written too, with the bit of the other record's stored id (+0x30),
    // so a record never made gives bit 0. Coney's choice: an id outside the records does nothing.
    Gang* first = record(a);
    Gang* second = record(b);
    if (first == nullptr || second == nullptr) {
        return;
    }
    first->m_friends &= ~bitOf(second->m_storedId);
    first->m_enemies |= bitOf(second->m_storedId);
    second->m_friends &= ~bitOf(first->m_storedId);
    second->m_enemies |= bitOf(first->m_storedId);
}

void Gangs::makeFriends(int a, int b) {
    // As makeEnemies(): any record, in use or not, by the stored ids.
    // Coney's choice: an id outside the records does nothing.
    Gang* first = record(a);
    Gang* second = record(b);
    if (first == nullptr || second == nullptr) {
        return;
    }
    first->m_enemies &= ~bitOf(second->m_storedId);
    first->m_friends |= bitOf(second->m_storedId);
    second->m_enemies &= ~bitOf(first->m_storedId);
    second->m_friends |= bitOf(first->m_storedId);
}

bool Gangs::friends(const Gang* a, const Gang* b) {
    if (a == nullptr || b == nullptr) {
        return false;
    }
    if (a == b || a->m_kind == b->m_kind || (policeLike(a->m_kind) && policeLike(b->m_kind)) || a->owner().truce()) {
        return true;
    }
    return (a->m_friends & bitOf(b->m_id)) != 0;
}

void Gangs::makeNeutralOfType(int id, int kind) {
    Gang* gang = find(id);
    if (gang == nullptr) {
        return;
    }
    // Coney's stand-in: the members' brain byte +0x290 the original clears for kind 0 is not modelled (its meaning is
    // not traced). Only mode 0 is ported: the calm mode (both sides calmed, a 3 s truce, the crime report cancelled)
    // waits for Gang_ClearWanted's police hostility (#81). Skipping the gang itself changes nothing: it is its own
    // friend.
    for (int other = 0; other < static_cast<int>(kGangSlots); ++other) {
        Gang* second = find(other);
        if (second == nullptr || second == gang || second->m_kind != kind || friends(gang, second) ||
            friends(second, gang)) {
            continue;
        }
        gang->m_enemies &= ~bitOf(other);
        gang->m_friends &= ~bitOf(other);
        second->m_enemies &= ~bitOf(id);
        second->m_friends &= ~bitOf(id);
    }
}

void Gangs::makeEnemiesOfType(int id, int kind) { setHostileToKind(id, kind, true); }

void Gangs::setHostileToKind(int id, int kind, bool mutual) {
    Gang* gang = find(id);
    if (gang == nullptr) {
        return;
    }
    for (int other = 0; other < static_cast<int>(kGangSlots); ++other) {
        Gang* second = find(other);
        if (second == nullptr || second->m_kind != kind) {
            continue;
        }
        if (mutual) {
            gang->m_friends &= ~bitOf(other);
            gang->m_enemies |= bitOf(other);
        }
        second->m_friends &= ~bitOf(id);
        second->m_enemies |= bitOf(id);
    }
}

void Gangs::setAlwaysSeen(int id, bool on) {
    if (Gang* gang = find(id); gang != nullptr) {
        gang->m_alwaysSeen = on;
    }
}

bool Gangs::enemies(const Gang* a, const Gang* b) {
    if (a == nullptr || b == nullptr) {
        return false;
    }
    // 1. The police and the police-like kind are never enemies.
    if ((a->m_kind == kPoliceKind && b->m_kind == kPoliceLikeKind) ||
        (a->m_kind == kPoliceLikeKind && b->m_kind == kPoliceKind)) {
        return false;
    }
    // 2. Nobody during a truce.
    if (a->owner().truce()) {
        return false;
    }
    // 3. The bit of b's id in a's mask.
    return (a->m_enemies & bitOf(b->m_id)) != 0;
}

std::optional<int> Gangs::roleOf(const Brain& brain) const {
    return m_lookups.role ? m_lookups.role(brain) : std::nullopt;
}

int Gangs::fleeShare(int kind) const { return m_lookups.fleeShare ? m_lookups.fleeShare(kind) : 0; }

void Gangs::setTruce(std::uint64_t ms) { m_truceEndMs = ms == 0 ? 0 : m_nowMs + ms; }

void Gangs::setThreatResponse(int id, int response) {
    if (Gang* gang = find(id); gang != nullptr) {
        for (Brain* member : gang->m_members) {
            member->setThreatResponse(response);
        }
    }
}

void Gangs::setDead(int id, bool dead) {
    if (Gang* gang = find(id); gang != nullptr) {
        for (Brain* member : gang->m_members) {
            member->setDead(dead);
        }
    }
}

void Gangs::flush(int id) {
    if (Gang* gang = find(id); gang != nullptr) {
        for (Brain* member : gang->m_members) {
            member->flush();
        }
    }
}

void Gangs::suspend(int id, bool suspended) {
    if (Gang* gang = find(id); gang != nullptr) {
        gang->m_suspended = suspended;
    }
}

void Gangs::setInvincible(int id, bool on) {
    Gang* gang = find(id);
    if (gang == nullptr) {
        return;
    }
    gang->m_invincible = on;
    for (Brain* member : gang->m_members) {
        member->human().setFlag(human::flag::kGod, on);
    }
}

void Gangs::setTargetable(int id, bool on) {
    if (const Gang* gang = find(id); gang != nullptr) {
        for (Brain* member : gang->m_members) {
            member->human().script().targetable = on;
        }
    }
}

void Gangs::setAttackable(int id, bool on) {
    if (const Gang* gang = find(id); gang != nullptr) {
        for (Brain* member : gang->m_members) {
            member->setAttackable(on);
        }
    }
}

void Gangs::forget(const Brain& brain) {
    m_scans.forget(brain);
    for (int id = 0; id < static_cast<int>(kGangSlots); ++id) {
        if (Gang* gang = find(id); gang != nullptr && gang->m_chosenTarget == &brain) {
            gang->m_chosenTarget = nullptr;
        }
    }
}

void Gangs::setMessageHandler(int id, int message, std::string function) {
    Gang* gang = find(id);
    if (gang == nullptr) {
        return;
    }
    if (function.empty()) {
        gang->m_handlers.erase(message);
    } else {
        gang->m_handlers[message] = std::move(function);
    }
}

void Gangs::setTactic(int id, std::unique_ptr<Tactic> tactic) {
    Gang* gang = find(id);
    if (gang == nullptr) {
        return;
    }
    if (gang->m_tactic != nullptr) {
        gang->m_tactic->finish(*gang);
        // Freed at the end of the next update, as the original queues it: a tactic may be replaced from its own
        // callback.
        m_retired.push_back(std::move(gang->m_tactic));
    }
    gang->m_tactic = std::move(tactic);
    ++gang->m_tacticsSet;
}

void Gangs::setEngineLimits(EngineLimits limits) { m_limits = limits; }

void Gangs::update(std::uint64_t nowMs) {
    // Coney stand-in: the debug build's check that player 1 stands on the path data, with its warning text, is left
    // out.
    m_nowMs = nowMs;
    // A new update: the brains that follow may scan again. The original refills its tokens in Brains_Update
    // 0x00293b28, not in Gangs_Update. Stand-in (limit): the tokens are crowd::scanTokens(), the original's five up
    // to 60 scanning brains (docs/engine/crowd-rules.md#scans).
    m_scans.beginUpdate(crowd::scanTokens(scanningBrains(), engineLimits()));
    // The turn moves on: this update's fifth of the gangs updates its bounds.
    m_boundsTurn = m_boundsTurn + 1 >= kBoundsTurns ? 0 : m_boundsTurn + 1;
    for (Gang& gang : m_gangs) {
        // Coney stand-in: an exiting gang with no living member is freed by ScriptedStory (its exit callback), not
        // here.
        if (!gang.m_inUse) {
            continue;
        }
        // Each gang's tactic, then its bounds when its turn has come. Coney stand-in: of Gang_CachePlayerInfo only the
        // tactic's update is built (the player cache, crime level, wanted state and spawners are not; #645).
        if (!gang.m_members.empty() && gang.m_tactic != nullptr) {
            gang.processTactic();
        }
        if (gang.m_id % kBoundsTurns == m_boundsTurn) {
            gang.updateBounds();
            // Not built here: the return to calm, the neutral rule and the idle flag of this step (#1442).
        }
    }
    // Coney's choice: the tactics replaced since the last update are freed once after the loop, where the original
    // calls the same freeing (`0x00306630`) at each gang. The truce ends when read past its end (Gangs::truce()).
    m_retired.clear();
}

void Gang::updateBounds() {
    // The box round the members who are neither cuffed nor knocked out, from an empty one.
    anim::Vec3 low{kNoBounds, kNoBounds, kNoBounds};
    anim::Vec3 high{-kNoBounds, -kNoBounds, -kNoBounds};
    for (const Brain* member : m_members) {
        const human::Human& body = member->human();
        if (body.script().arrested || body.knockedOut()) {
            continue;
        }
        const anim::Vec3 at = body.position();
        low = {std::min(low.x, at.x), std::min(low.y, at.y), std::min(low.z, at.z)};
        high = {std::max(high.x, at.x), std::max(high.y, at.y), std::max(high.z, at.z)};
    }
    // Its centre, and the larger half-width across the ground (x or y) as the radius; height is left out.
    const anim::Vec3 half{(high.x - low.x) * 0.5F, (high.y - low.y) * 0.5F, (high.z - low.z) * 0.5F};
    m_centre = {low.x + half.x, low.y + half.y, low.z + half.z};
    m_radius = std::max(half.x, half.y);
}

bool Gang::noneAbleToHelp(const Brain* except) const {
    if (m_members.empty()) {
        return false;
    }
    // Free: not cuffed, not knocked out and not wounded. The original reads no dead flag here, and its dead step clears
    // the knock-out (knockedOut() is false for the dead), so a dead member counts as free until he is deleted.
    return std::ranges::none_of(m_members, [except](const Brain* member) {
        const human::Human& body = member->human();
        return member != except && !body.script().arrested && !body.knockedOut() && !body.script().wounded;
    });
}

bool canJoinFightAgainst(const Gang& self, const Gang& other) {
    if (!Gangs::enemies(&other, &self)) {
        return false;
    }
    // Not fighting: only a pursuit counts. Coney stand-in: the pursue tactic's +0x4c is not modelled and reads as 0.
    if (other.alertState() != kGangFighting) {
        const Tactic* tactic = other.tactic();
        if (tactic == nullptr || tactic->type() != kPursueTactic) {
            return false;
        }
    }
    return other.living() != 0 && !other.noneAbleToHelp(nullptr);
}

int Gangs::strategyWeight(int kind, std::size_t order) const {
    // Coney's choice: outside the table reads 0, where the original would read past the records.
    if (kind < 0 || kind >= static_cast<int>(m_strategies.size()) || order >= kStrategyOrders) {
        return 0;
    }
    return m_strategies[static_cast<std::size_t>(kind)][order];
}

Gang* Gangs::findWithinRadius(float radius, const Gang& from, GangFilter filter) {
    const float reach = radius * radius;
    // By id: the first that qualifies, not the nearest.
    for (Gang& other : m_gangs) {
        if (!other.m_inUse || &other == &from) {
            continue;
        }
        const float dx = other.m_centre.x - from.m_centre.x;
        const float dy = other.m_centre.y - from.m_centre.y;
        const float dz = other.m_centre.z - from.m_centre.z;
        if ((dx * dx) + (dy * dy) + (dz * dz) > reach || other.m_radius > radius) {
            continue;
        }
        if (filter == nullptr || filter(from, other)) {
            return &other;
        }
    }
    return nullptr;
}

std::size_t Gang::turfCount() const {
    return static_cast<std::size_t>(std::ranges::count_if(m_orders.turf, [](double box) { return box != 0.0; }));
}

void Gang::setSharedTarget(Brain* target) {
    // 1. The null target: stored, and nothing else.
    if (target == nullptr) {
        m_chosenTarget = nullptr;
        return;
    }
    // 2. Checked through the leader: none, or one who may not take him, and the old target stays.
    const Brain* lead = leader();
    if (lead == nullptr || !validEnemy(*lead, *target)) {
        return;
    }
    // 3. Never a friend's member.
    if (Gangs::friends(this, target->gang())) {
        return;
    }
    // 4. The target, listed by every AI member; the players are skipped.
    m_chosenTarget = target;
    const std::vector<Brain*> members = m_members; // addEnemy() may tell a tactic, which may change the members
    for (Brain* member : members) {
        if (member->type() != BrainType::Player) {
            member->addEnemy(*target);
        }
    }
}

Brain* Gang::leader() const {
    // The stored leader stays unless he is gone or dead, or is an AI cuffed or down: a player leader keeps the lead
    // while arrested or down. Coney's stand-in: cuffed is the script's arrested state, as Coney keeps no
    // human state word (docs/research/gang-records.md#q-state-flags); dead is dead() above.
    Brain* stored = resolve(m_orders.leader);
    if (stored != nullptr && !dead(*stored) &&
        (stored->type() == BrainType::Player || (!cuffed(*stored) && !humanIsDownOrDead(*stored)))) {
        return stored;
    }
    // Gang_PickLeader: the leader cleared, then three passes over the slots, the first hit stored.
    m_orders.leader = 0;
    const ScriptServices* scripts = m_owner != nullptr ? m_owner->scripts() : nullptr;
    const Brain* playerOne = scripts != nullptr ? scripts->player() : nullptr;
    const bool playerOneDead = playerOne != nullptr && dead(*playerOne);
    // 1. Player 1 (any player while player 1 is dead), or a member of a police role who is not cuffed (dead and
    // cuffed as in the stand-in above).
    const auto leadsFirst = [&](const Brain& member) {
        if (member.type() == BrainType::Player && (&member == playerOne || playerOneDead)) {
            return true;
        }
        const std::optional<int> role = m_owner != nullptr ? m_owner->roleOf(member) : std::nullopt;
        return role && *role >= kFirstLeaderRole && *role <= kLastLeaderRole && !cuffed(member);
    };
    // 2. A member neither down nor cuffed (cuffed as in the stand-in above); 3. any member.
    const auto free = [](const Brain& member) { return !humanIsDownOrDead(member) && !cuffed(member); };
    const auto pick = [this](const auto& test) -> Brain* {
        const auto found = std::ranges::find_if(m_members, [&test](const Brain* member) { return test(*member); });
        return found != m_members.end() ? *found : nullptr;
    };
    Brain* chosen = pick(leadsFirst);
    if (chosen == nullptr) {
        chosen = pick(free);
    }
    if (chosen == nullptr && !m_members.empty()) {
        chosen = m_members.front();
    }
    m_orders.leader = handleOf(chosen);
    return chosen;
}

Brain* Gang::resolve(double handle) const {
    if (handle == 0.0) {
        return nullptr;
    }
    const auto member = std::ranges::find_if(m_members, [handle](const Brain* m) { return m->handle() == handle; });
    if (member != m_members.end()) {
        return *member;
    }
    const ScriptServices* scripts = m_owner != nullptr ? m_owner->scripts() : nullptr;
    return scripts != nullptr ? scripts->brain(handle) : nullptr;
}

void Gang::putInFreeSlot(Brain& brain) {
    const auto free = std::ranges::find(m_slots, nullptr);
    if (free == m_slots.end()) {
        return;
    }
    *free = &brain;
    relistMembers();
}

void Gang::clearSlot(const Brain& brain) {
    std::ranges::replace(m_slots, &brain, nullptr);
    relistMembers();
}

void Gang::sortMembersNearest(anim::Vec3 point) {
    // The live slots keyed by squared distance, in slot order (the original packs them into a list of pairs first),
    // then sorted with the library's qsort and the comparator 0x0028a328 (1 for a greater key, -1 for a smaller, else
    // 0) and written back from slot 0.
    std::vector<std::pair<float, Brain*>> keyed;
    keyed.reserve(m_slots.size());
    for (Brain* slot : m_slots) {
        if (slot != nullptr) {
            const anim::Vec3 offset = anim::subtract(slot->human().position(), point);
            keyed.emplace_back(anim::dot(offset, offset), slot);
        }
    }
    bsdQsort(std::span<std::pair<float, Brain*>>(keyed),
             [](const std::pair<float, Brain*>& a, const std::pair<float, Brain*>& b) {
                 if (b.first < a.first) {
                     return 1;
                 }
                 return a.first < b.first ? -1 : 0;
             });
    m_slots.fill(nullptr);
    std::ranges::transform(keyed, m_slots.begin(), &std::pair<float, Brain*>::second);
    relistMembers();
}

void Gang::relistMembers() {
    m_members.clear();
    std::ranges::copy_if(m_slots, std::back_inserter(m_members), [](const Brain* slot) { return slot != nullptr; });
}

} // namespace coney::ai
