// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ai/brain.h"
#include "ai/fight_book.h"
#include "ai/scan_schedule.h"
#include "ai/sub_tactics.h"
#include "ai/tactic.h"
#include "combat/stick.h"
#include "core/engine_limits.h"
#include "core/game_random.h"

// The gangs: 32 records that group humans, say which gangs are enemies or friends of which, hold a tactic, the
// scripts' message handlers, and a suspended flag that stops the members' brains. A human's events reach its gang
// before its brain (Gang_OnEvent before Brain_OnEvent); the level scripts end their fights on a gang's event 18,
// which passes how many members are still standing. The gangs also own the pool of team-up orders their tactics run.
// Research: docs/research/ai-gangs.md#gang-record, docs/research/ai-gangs.md#gang-events,
// docs/research/ai-gangs.md#gang-update, docs/research/ai-reimpl.md#unit-3

namespace coney::ai {

class Gangs;
class ScriptServices;

/// The gang records (`0x005e6e30`, 32 of 0xb10), and the size of a gang's member list (`+0x48`).
inline constexpr std::size_t kGangSlots = 32;
inline constexpr std::size_t kGangMemberSlots = 16;
/// The member count `Gang_AddMember` (`0x00166308`) tests a gang against, kGangMemberSlots for the police kind and kind
/// `0x17`; reaching it changes nothing there (a member joins while one of the 16 slots is free).
inline constexpr std::size_t kGangMembers = 10;
/// The gang kinds the research names: the Warriors (0), the police (1) and the kind that counts as police for
/// friendship (`0x17`).
inline constexpr int kWarriorsKind = 0;
inline constexpr int kPoliceKind = 1;
inline constexpr int kPoliceLikeKind = 0x17;
/// The message ids `Gang_OnEvent` passes its own arguments to: a member down (18: the attacker and the members still
/// standing), a member's headcount event (2) and an arrest (`0x11`: the event's value).
inline constexpr int kGangMessageDown = 18;
inline constexpr int kGangMessageHeadcount = 2;
/// A member left (value 0) or joined (value 1) the gang (event `0x16`, from `Gang_RemoveMember` and `Gang_AddMember`).
inline constexpr int kGangMessageMembers = 0x16;
inline constexpr int kGangMessageArrest = 0x11;
/// The event on which a tactic gives its members their goals again (`0x13`; the attack tactic's Melee).
inline constexpr int kGangMessageRegive = 0x13;

/// The gang's alert states (`+0x32`): calm, and fighting (docs/research/ai-reimpl.md#alert-state).
inline constexpr int kGangCalm = 0;
inline constexpr int kGangFighting = 1;
/// The clip groups of the gang's clip table (`+0x1b0`) the attack tactic and the alert state fill: the cower clips,
/// the combat fidgets, the advancing taunts (`taunt*_adv`), the taunts (`gen_tnt_*`) and the cheers (`gen_tnt_cheer*`).
inline constexpr int kCowerClips = 0x29c;
inline constexpr int kCombatFidgetClips = 0x25b;
inline constexpr int kIdleFidgetClips = 0x25c;
inline constexpr int kTauntAdvanceClips = 0x253;
inline constexpr int kTauntClips = 0x257;
inline constexpr int kCheerClips = 0x256;
/// How many slots group `group` has in a gang's clip table (`GangClips_GetGroup`): 8 for the combat fidgets, 5 for the
/// advancing taunts, 4 for the idle fidgets (`0x25c`) and the cower clips, 3 for the taunts and the cheers; 0 for any
/// other anim id.
/// @orig 0x00163f10 GangClips_GetGroup (unknown)
[[nodiscard]] int clipGroupSlots(int group);

/// The gang kinds the alert state special-cases: 5 takes no clips, `0x18` no combat fidgets (and kPoliceLikeKind no
/// taunts); and the kind whose team-ups (GangOrders::attackStrategies) take the two cower clips.
inline constexpr int kNoAlertClipsKind = 5;
inline constexpr int kNoFidgetsKind = 0x18;
inline constexpr int kTeamUpCowerKind = 6;
/// The class role (`CharClass` `+0x11b`) a beaten gang sends running.
inline constexpr int kFleeRole = 11;

/// What the gangs read from the level's configuration, each empty (null) for none.
struct GangLookups {
    /// A member's class role (`CharClass` `+0x11b`, the `CfgChar` category); nothing when not known.
    std::function<std::optional<int>(const Brain&)> role{};
    /// A gang kind's flee share (`CfgGang` v9, `GangConfig_GetField72`), percent of its count; 0 never flees.
    std::function<int(int kind)> fleeShare{};
    /// Whether gang `gang` is wanted (its wanted timer, gang `+0x5e8`, runs); none is without it.
    std::function<bool(int gang)> wanted{};
    /// Whether `ForceCrimeLevel` holds the wanted gangs (game state `+0x28c`); false without it.
    std::function<bool()> crimeLevelForced{};
};

/// Whether `brain`'s human is down or dead in Coney's attack tactic's and standing count's reading: out of health, or
/// on the ground. **Coney's reading**, wider than the original's `Human_IsDownOrDead` (humanIsDownOrDead(), which
/// forwards to human::Human::downOrDead(), the narrow reading), which a member knocked down alive does not meet; kept
/// for those callers until their call sites are checked against the research. Not the same test as
/// Human::downOrDead(): pick by which reading the caller ports.
[[nodiscard]] bool downOrDead(const Brain& brain);

/// Whether `brain`'s human meets `Human_IsDownOrDead` (`0x00227e60`): no state record (never, a Coney human has one),
/// or in one of the states `0x180050000`: dead, dying, knocked out or wounded (`0x10000`; the research pages call it
/// tackled). Health is never read, but dead and dying are Coney's "no health left"; a member knocked down alive or
/// arrested is not in the mask, so he is not down. What Gang::countLiving(true) tests. Research:
/// docs/research/hud-functions-lua.md#gang-count-what
/// @orig 0x00227e60 Human_IsDownOrDead (unknown)
[[nodiscard]] bool humanIsDownOrDead(const Brain& brain);

/// Whether a tactic gives `brain` its goal: the member test every tactic's GiveGoals makes before it pops a member to
/// his goal base and pushes the tactic's goal. A human no pad drives (human `+0x1b0` = -1, Coney's brain type not
/// Player) who is not down or dead (humanIsDownOrDead(): dying, dead, knocked out or wounded). A member knocked down
/// alive passes, so he gets the goal from the floor. Read by the Warrior tactics (follow `0x00310f38`, attack
/// `0x00320618`, hold `0x00313508`, steal `0x00320d30` with `0x00320df8`) and the story tactics (MoveToFlag
/// `0x003174e8`, HanginOut `0x00311d98`, Idle `0x00314aa8`, HoldTheLine `0x00314038`, Pursue `0x00317d38`, Defend
/// `0x00310288`, Scout `0x0031a660`). Coney stand-in: the hold and steal tactics' events that give a goal again read
/// it too, which HoldTactic_OnEvent (`0x00313d18`) and WarriorStealTactic_OnEvent (`0x00321328`, the player byte only)
/// do not, and so do the scout tactic's update and event, where ScoutTactic_Process (`0x0031b030`) makes no member
/// test and ScoutTactic_OnEvent (`0x0031a818`) skips only the cuffed; HoldTheLine's Start (`0x00314038`) reads no
/// player byte. The group move and scout GiveGoals also skip the cuffed, which their callers test beside it (cuffed()).
/// Research: docs/research/ai-gangs.md#warrior-follow
/// @orig 0x00227e60 Human_IsDownOrDead (unknown)
[[nodiscard]] bool canAct(const Brain& brain);

/// Whether `brain`'s human is cuffed (`Human_IsCuffed`, `0x00223b70`: state `0x20000`, with a record), a member the
/// group move and scout tactics' GiveGoals skip beside canAct(). **Coney stand-in**: the script's arrested state stands
/// for the state bit.
/// Research: docs/research/ai-gangs.md#warrior-follow
[[nodiscard]] bool cuffed(const Brain& brain);

/// A gang's turf holds at most this many volume boxes (`+0x15c`, count `+0x17c`).
inline constexpr std::size_t kTurfBoxes = 8;

/// What the story scripts set on a gang beyond its members, masks and tactic (docs/references/bindings/gang.md).
struct GangOrders {
    double leader = 0;                     ///< `+0x44`: the leader's handle (`GangSetLeader`); 0 for none.
    std::array<double, kTurfBoxes> turf{}; ///< `+0x15c`: the turf's volume boxes; 0 for an empty slot.
    int respondPercent = 0;                ///< `+0xd7`: members that may help at once, percent.
    /// `+0xd9`: the team-ups: the attack tactic's draw of an order (TacticAttack::startSubTactic()), its cower clips
    /// and its flight read it.
    bool attackStrategies = false;
    /// `GangExitWorld`: the members are leaving; the callback runs once the last has gone, and the gang is then
    /// deleted unless `keepWhenEmpty`.
    bool exiting = false;
    std::string exitCallback;
    bool keepWhenEmpty = false;
};

/// One gang.
class Gang {
  public:
    /// Its id (`+0x30`): its slot, and its bit in other gangs' masks.
    [[nodiscard]] int id() const { return m_id; }
    /// Its kind (`+0x2c`, `GangCreate`'s type).
    [[nodiscard]] int kind() const { return m_kind; }
    /// Its name, as `GangCreate` gave it.
    [[nodiscard]] const std::string& name() const { return m_name; }
    /// In use (`+0x18`).
    [[nodiscard]] bool inUse() const { return m_inUse; }
    /// The enemy mask (`+0x38`): a bit per gang id.
    [[nodiscard]] std::uint32_t enemyMask() const { return m_enemies; }
    /// The friend mask (`+0x3c`): a bit per gang id.
    [[nodiscard]] std::uint32_t friendMask() const { return m_friends; }
    /// Suspended (`+0xd4`): its members' brains skip their update.
    [[nodiscard]] bool suspended() const { return m_suspended; }
    /// Invincible (`+0xd8`, `GangInvincible`): its members, and those who join later, are gods (human flag `0x10`).
    [[nodiscard]] bool invincible() const { return m_invincible; }
    /// Always seen (`+0xdc`, `GangSetAlwaysSeen`): an enemy's scan notices its members anywhere in sight range, and its
    /// own members' fight and spectate goals skip the line-of-sight test. The scan reads it (ai::scanSees()).
    /// **Coney stand-in**: the fight and spectate goals' skip is not built.
    [[nodiscard]] bool alwaysSeen() const { return m_alwaysSeen; }
    /// Whether a member has spotted a player since the gang was made or a scripted tactic of type `0x16`-`0x18` or
    /// `0x21` started (`+0xd1`, Brain::spotPlayers()): only the first spot may say the spot line.
    [[nodiscard]] bool spottedPlayer() const { return m_spottedPlayer; }
    /// Marks the gang's first spot (`+0xd1`), or clears it for a new tactic.
    void setSpottedPlayer(bool spotted) { m_spottedPlayer = spotted; }
    /// Whether the gang's spot line may still be said (`+0xd2`): set when the gang is made and by a scripted tactic of
    /// type `0x16`-`0x18` or `0x21`, cleared by the first spot (Brain::spotPlayers()).
    [[nodiscard]] bool spotLineArmed() const { return m_spotLineArmed; }
    /// Arms (true) or spends the spot line (`+0xd2`).
    void setSpotLineArmed(bool armed) { m_spotLineArmed = armed; }
    /// The members (`+0x48`), in the order of the 16 slots they hold: a member joining takes the first free slot.
    [[nodiscard]] const std::vector<Brain*>& members() const { return m_members; }
    /// Sorts the member slots in place by squared distance to `point`, nearest first, packed at the front with the free
    /// slots after them (`HandleArray16_SortNearest`, run by Gang_FindNearestOtherMember `0x0016c078`), with the
    /// original's own sort (coney::bsdQsort()): of equal distances the earlier slot stays first below 7 members, and
    /// from 7 the sort's partition decides (docs/research/ai-code.md#library-sort).
    /// @orig 0x004edba8 HandleArray16_SortByDistance (unknown)
    void sortMembersNearest(anim::Vec3 point);
    /// The member count `Gang_AddMember` tests: kGangMemberSlots for the police kinds, else kGangMembers. The original
    /// does nothing when a gang reaches it (Gangs::addMember()); the fighter sides roll over to a new gang there.
    [[nodiscard]] std::size_t capacity() const;
    /// The tactic (`+0x40`); null for none.
    [[nodiscard]] Tactic* tactic() const { return m_tactic.get(); }
    /// How many times a tactic was set on it (Gangs::setTactic()): a change says a newer order came.
    [[nodiscard]] std::uint32_t tacticsSet() const { return m_tacticsSet; }
    /// The Lua handler of message `message` (`+0xe4 + message × 4`); empty for none.
    [[nodiscard]] std::string_view handler(int message) const;
    /// `Gang_CountLiving(gang, standingOnly)`: the member slots whose handle still resolves, the downed and the dead
    /// included until they are deleted; with `standingOnly` (the original's second argument 1, the only value that
    /// selects it) only the members for whom humanIsDownOrDead() is false. Every Coney member resolves (a deleted
    /// human leaves its gang, Gangs::removeMember()), so the first form is the member count. The one count behind the
    /// HUD's gang counter (hudGangCount(), which passes 1) and the scripts' `GangGetHeadCount`. It is **not**
    /// `Gang_CountStanding` (`0x00166220`, the scripts' `GangGetStandingCount`: standing()), a stricter count with
    /// its own three state tests that the HUD does not use. Research:
    /// docs/research/hud-functions-lua.md#gang-count-what
    /// @orig 0x00166158 Gang_CountLiving (unknown)
    [[nodiscard]] int countLiving(bool standingOnly) const;
    /// The living members (`Gang_CountLiving(gang, 0)`, countLiving(false)): every member, the dead included.
    [[nodiscard]] int living() const { return countLiving(false); }
    /// The members still standing (`Gang_CountStanding`, the scripts' `GangGetStandingCount`): not knocked out
    /// (human::Human::knockedOut(), `0x00227dd8`, so a member knocked out with health left, by a script or a fall out
    /// of the world, is not standing), not dead (`0x00227eb0`, state `0x100000000`: human::Human::dead(), or, a Coney
    /// stand-in, out of health) and not wounded (`0x00227d98`, state `0x10000`: the script state's wounded). A member
    /// knocked down alive stands. Research: docs/research/characters-ground.md#out-of-world
    /// @orig 0x00166220 Gang_CountStanding (unknown)
    [[nodiscard]] int standing() const;
    /// The gangs it belongs to.
    [[nodiscard]] Gangs& owner() const { return *m_owner; }
    /// What the story scripts set on it.
    [[nodiscard]] GangOrders& orders() { return m_orders; }
    [[nodiscard]] const GangOrders& orders() const { return m_orders; }
    /// The turf boxes in use (`+0x17c`).
    [[nodiscard]] std::size_t turfCount() const;
    /// The centre of the box round its members (`+0x00`), as the last updateBounds() left it.
    [[nodiscard]] anim::Vec3 centre() const { return m_centre; }
    /// Its radius (`+0x14`): the larger half-extent of that box across x and y; negative while no member counted.
    [[nodiscard]] float radius() const { return m_radius; }
    /// The bounds (`Gang_UpdateBounds`, one gang in five per Gangs::update()): the box round the members who are not
    /// cuffed and not knocked out; its centre, and the larger of its half-widths in x and y as the radius. With none
    /// counted the box is empty (from 1e9 to -1e9), so the centre is the origin and the radius -1e9. **Coney's
    /// reading**: cuffed is the script's arrested state, knocked out human::Human::knockedOut().
    /// Research: docs/research/ai-gangs.md#gang-record
    /// @orig 0x00166b60 Gang_UpdateBounds (unknown)
    void updateBounds();
    /// Whether no member but `except` (null for none) is free to help (`Gang_NoneAbleToHelp`): false for a gang with
    /// no members; else true unless a member other than `except` is not cuffed, not knocked out and not wounded.
    /// **Coney's reading**: cuffed is the script's arrested state.
    /// Research: docs/research/combat-reactions.md#defeat-helpers
    /// @orig 0x00169dd8 Gang_NoneAbleToHelp (unknown)
    [[nodiscard]] bool noneAbleToHelp(const Brain* except) const;

    /// The gang's leader (`Gang_GetLeader`): the stored one (GangOrders::leader) unless he is gone or dead, or is no
    /// player and is cuffed or down (humanIsDownOrDead()), so a player leader stays one while arrested or down. Else a
    /// new leader is picked and stored (`Gang_PickLeader`): the first member who is player 1 (any player while player
    /// 1 is dead) or whose class role is 12 or 13 (the police) and is not cuffed; else the first neither down nor
    /// cuffed; else the first member. Null for a gang with no members. **Coney's reading**: dead is out of health,
    /// cuffed the script's arrested state, the stored handle is found among the members, then through the scripts.
    /// Research: docs/research/gang-records.md#leader
    /// @orig 0x00165678 Gang_GetLeader (unknown)
    /// @orig 0x00165738 Gang_PickLeader (unknown)
    [[nodiscard]] Brain* leader() const;
    /// The gang's shared target (`+0x10`): the enemy its members score 400 points more, their scans keep listing and
    /// the Warriors may hit when a street civilian (ai::attackableBy()); null for none.
    [[nodiscard]] Brain* chosenTarget() const { return m_chosenTarget; }
    /// Stores the shared target as it is, without the checks of setSharedTarget().
    void setChosenTarget(Brain* target) { m_chosenTarget = target; }
    /// `Gang_SetSharedTarget`: null only clears the shared target. Otherwise nothing happens with no leader (leader()),
    /// when the leader may not take `target` (validEnemy()) or when `target`'s gang is a friend (Gangs::friends());
    /// else `target` becomes the shared target and every AI member (not a player) adds him to its enemy list
    /// (Brain::addEnemy()). Research: docs/research/ai-reimpl.md#gang-set-shared-target
    /// @orig 0x00165b70 Gang_SetSharedTarget (unknown)
    void setSharedTarget(Brain* target);

    /// The alert state (`+0x32`): kGangCalm when made.
    [[nodiscard]] int alertState() const { return m_alertState; }
    /// `Gang_SetAlertState`: nothing unless `state` differs from the alert state. Fighting (kGangFighting) installs the
    /// combat fidgets and the fight taunts (each unless the kind leaves them out; none for kind 5) and clears every AI
    /// member's turf limit (Brain::setKeepsToTurf()); calm removes the same groups and sets the limit; any other state
    /// changes no clip and sets the limit. **Coney stand-in**: the music mood the fighting state updates is not built.
    /// Research: docs/research/ai-reimpl.md#alert-state
    /// @orig 0x00164a28 Gang_SetAlertState (unknown)
    void setAlertState(int state);
    /// How many clips group `group` of the gang's clip table (`+0x1b0`) holds; 0 when it is not installed.
    [[nodiscard]] int clipGroup(int group) const;
    /// The clip name in slot `slot` of group `group`; empty for a free slot or a group not installed.
    /// @orig 0x00163fc0 GangClips_Get (unknown)
    [[nodiscard]] std::string_view clip(int group, int slot) const;
    /// Fills group `group` from `names` (`GangClips_Set`): in order when they fit its slots (clipGroupSlots()), else a
    /// random subset in order, each name taken on a 1-in-2 draw while more names are left than free slots.
    /// @orig 0x00164178 GangClips_Set (unknown)
    void setClipGroup(int group, std::span<const std::string_view> names);
    /// The clip for anim `group` at a random variant (`GangClips_Get` with variant −1): a draw from 0 to the group's
    /// slot count inclusive, the clip in that slot; empty for the last draw, a free slot or a group not installed (the
    /// human then plays the character's own clip for the id). **Coney stand-in**: group `0x29c`'s draw among the
    /// entries made for that anim id is the same plain draw.
    /// @orig 0x00163fc0 GangClips_Get (unknown)
    [[nodiscard]] std::string_view randomClip(int group);
    /// Releases group `group` (`GangClips_ReleaseGroup`); nothing when it is not installed.
    void releaseClipGroup(int group);

    /// Whether the gang may flee once beaten (`+0xdf`, `GangCanFlee`): true when made, as after the original's reset.
    [[nodiscard]] bool canFlee() const { return m_canFlee; }
    /// @orig 0x0016bcf0 Gang_SetCanFlee (unknown)
    void setCanFlee(bool on) { m_canFlee = on; }
    /// The living count the attack tactic's start noted for its flight (`+0xe0`); −1 until then.
    [[nodiscard]] int fleeCount() const { return m_fleeCount; }
    /// Notes the living count for the flight (fleeCount()).
    void setFleeCount(int count) { m_fleeCount = count; }

    /// `member`'s event, before its brain has it (`Gang_OnEvent`): while scripts run, the message handler for the
    /// event's id is called: for 18 with (member, other, standing()), for 2 with (member, other, the headcount), for
    /// `0x11` with (member, other, the event's value), none of which uses the event; for any other id with (member,
    /// other, the event's value), which uses it when the function returns true (**Coney choice** of the arguments: the
    /// generic marshaller `0x00384ce0` is not traced). Then the tactic has it, when the gang has members (with none,
    /// only a member leaving: kGangMessageMembers with 0); a tactic not yet started is first processed once, as the
    /// gang's update would, so its start's goals are on the members before the event gives any again. Returns whether
    /// it was used.
    /// @orig 0x00164c20 Gang_OnEvent (unknown)
    bool onEvent(Brain& member, const BrainEvent& event);
    /// The gang's update (`0x00166708`) as far as Coney has it: its tactic processed (and so started on the first)
    /// when it has one and members. A scene's end runs it with 0, without the spawners (docs/research/scenes.md#gang).
    /// Coney stand-in: the player cache, the gang's handle at +0x614 cleared once it resolves, the crime level, the
    /// wanted state, the leader's nearby humans listed every 4 to 7 s and the downed count are not built (#645), nor
    /// the spawner step of the call with 1 (Spawners::update() runs them).
    /// Research: docs/research/ai-gangs.md#gang-update
    /// @orig 0x00166708 Gang_CachePlayerInfo (unknown)
    void update();

  private:
    friend class Gangs;

    // The tactic's update (`Tactic_Process`, from the gang's update `0x00166708`), its callback fired on a non-zero
    // result. The tactic must be set.
    void processTactic();
    // The brain with script handle `handle`: a member, else through the scripts; null for 0 or none.
    // @coney-only Coney's handle lookup (the original resolves handles through Handle_ResolveThunk)
    [[nodiscard]] Brain* resolve(double handle) const;
    // Puts `brain` in the first free member slot (`HandleArray16_PutInFree`); nothing when all 16 are taken.
    // @coney-only the 16 member slots as Coney stores them
    void putInFreeSlot(Brain& brain);
    // Takes `brain` out of its member slot, if it holds one.
    // @coney-only the 16 member slots as Coney stores them
    void clearSlot(const Brain& brain);
    // Rebuilds the member list from the slots, in slot order.
    // @coney-only Coney's member list, kept beside the slots
    void relistMembers();
    // The fighting state's clip groups, and their removal when calm. Research: docs/research/ai-reimpl.md#alert-state
    // @orig 0x001694b8 Gang_AddCombatFidgetClips (unknown)
    void addCombatFidgetClips();
    // @orig 0x001694e8 Gang_RemoveCombatFidgetClips (unknown)
    void removeCombatFidgetClips();
    // @orig 0x00169508 Gang_AddFightTauntClips (unknown)
    void addFightTauntClips();
    // @orig 0x00169570 Gang_RemoveFightTauntClips (unknown)
    void removeFightTauntClips();

    Gangs* m_owner = nullptr;
    int m_id = -1;
    // +0x30: the id Gangs::create last stored, which makeEnemies() and makeFriends() write the bit of; 0 in a record
    // never made. Coney's stand-in: the original keeps it from boot, across levels, and Coney's gangs last a level, so
    // a record made only in an earlier level reads 0 here (gang-records.md#q-stored-id).
    int m_storedId = 0;
    int m_kind = 0;
    std::string m_name;
    bool m_inUse = false;
    std::uint32_t m_enemies = 0;
    std::uint32_t m_friends = 0;
    bool m_suspended = false;
    bool m_invincible = false;
    bool m_alwaysSeen = false;
    bool m_spottedPlayer = false;                   // +0xd1
    bool m_spotLineArmed = true;                    // +0xd2
    std::array<Brain*, kGangMemberSlots> m_slots{}; // +0x48: null for a free slot
    std::vector<Brain*> m_members;                  // the slots' brains, in slot order
    anim::Vec3 m_centre{};                          // +0x00
    float m_radius = 0.0F;                          // +0x14
    Brain* m_chosenTarget = nullptr;
    std::unique_ptr<Tactic> m_tactic;
    std::uint32_t m_tacticsSet = 0; // tactics set so far
    std::map<int, std::string> m_handlers;
    mutable GangOrders m_orders; // mutable: leader() stores the leader it picks, as Gang_GetLeader does
    std::map<int, std::vector<std::string_view>> m_clipGroups; // +0x1b0: group → its slots' clip names
    int m_alertState = kGangCalm;                              // +0x32
    int m_fleeCount = -1;                                      // +0xe0
    bool m_canFlee = true;                                     // +0xdf
};

/// Whether gang `self` may join a fight against `other` (`Gang_CanJoinFightAgainst`, the team-up's filter): `other`
/// treats `self` as an enemy (Gangs::enemies(other, self)), is fighting (alert state kGangFighting) or runs a pursue
/// tactic (type `0x14`) whose `+0x4c` is 0, has living members and not all of them are unable to help
/// (Gang::noneAbleToHelp()). **Coney stand-in**: the pursue tactic's `+0x4c` is not modelled and reads as 0.
/// Research: docs/research/ai-reimpl.md#start-sub-tactic
/// @orig 0x0016bfc8 Gang_CanJoinFightAgainst (unknown)
[[nodiscard]] bool canJoinFightAgainst(const Gang& self, const Gang& other);

/// A test of another gang for Gangs::findWithinRadius(): (the gang searching, the candidate).
using GangFilter = bool (*)(const Gang& self, const Gang& other);

/// The gangs of a level, by id.
class Gangs {
  public:
    /// No gangs in use; a tactic's rolls are drawn from a generator seeded with `seed`.
    /// @coney-only the level owns its gangs; the original's gang array is a static the subsystems clear
    explicit Gangs(std::uint32_t seed = 1);
    Gangs(const Gangs&) = delete;
    Gangs& operator=(const Gangs&) = delete;
    Gangs(Gangs&&) = delete;
    Gangs& operator=(Gangs&&) = delete;
    ~Gangs() = default;

    /// The script services the message handlers and tactics call through (null for none: no handler is called).
    void setScripts(ScriptServices* scripts) { m_scripts = scripts; }
    /// The script services setScripts() gave; null for none.
    [[nodiscard]] ScriptServices* scripts() const { return m_scripts; }
    /// What the gangs read from the level's configuration.
    void setLookups(GangLookups lookups) { m_lookups = std::move(lookups); }
    /// `brain`'s class role; nothing when not known.
    [[nodiscard]] std::optional<int> roleOf(const Brain& brain) const;
    /// Gang kind `kind`'s flee share, percent; 0 when not known.
    [[nodiscard]] int fleeShare(int kind) const;

    /// `GangCreate(kind, name)`: takes the first free slot for a gang of `kind` named `name`, its record reset (no
    /// members, tactic, handlers, clips, leader, turf or shared target; respondPercent 30), calm. Kinds 1, `0x17` and
    /// `0x18` get their own clip groups; a police gang (kind 1) makes every other wanted gang (GangLookups::wanted)
    /// hostile to the police kind, both ways unless the crime level is forced (setHostileToKind()). Returns its id, or
    /// -1 when the name is in use or every slot is taken. **Coney stand-ins**: the music track names, the spot-line
    /// flag and the spawners' reset are not kept here (the spawners are Spawners', #645).
    /// Research: docs/research/gang-records.md#create
    /// @orig 0x0016cdf0 Gang_Create (unknown)
    [[nodiscard]] int create(int kind, std::string_view name);
    /// `GangDelete`: the members leave, the tactic ends and the slot is free again. Nothing for an id not in use.
    void remove(int id);
    /// The gang with `id`, when it is in use; null otherwise (and for -1).
    [[nodiscard]] Gang* find(int id);
    [[nodiscard]] const Gang* find(int id) const;
    /// Gang `id`'s Gang::countLiving(`standingOnly`); 0 for a gang not in use (and for -1). What the HUD's gang
    /// counter and the scripts' head count read (`Gang_GetHeadCountById`, `0x0016a458`, which passes `standingOnly`
    /// on).
    /// @orig 0x0016a458 Gang_GetHeadCountById (unknown)
    [[nodiscard]] int countLiving(int id, bool standingOnly) const;

    /// `GangAddMember`: `brain` leaves its gang, even when it is gang `id` (its actions and target cleared, under a
    /// tactic popped to its goal base, no longer the leader, event kGangMessageMembers with 0), then joins gang `id`:
    /// its gang set, god mode under an invincible gang, the first free of the 16 member slots (none free: in the gang
    /// but in no slot), a player becomes its leader (the war chief), a human of character type `0xed` gives the gang
    /// his own cower clips; then event kGangMessageMembers with 1, so a follow tactic gives the members their goals
    /// again (docs/research/ai-gangs.md#warrior-follow). A full gang (capacity()) keeps every member: the original's
    /// test only calls a function with no effect (`Gangs_ResolveAllMembers` `0x0016d0e0`). Nothing for an id not in
    /// use. Leaving a gang empties the brain's enemy list. **Coney choices**: any player joining leads, where the
    /// original makes only a war chief (`+0x3ac`) the leader; the attack weights are not loaded again (stand-in).
    /// Research: docs/research/gang-records.md#join
    /// @orig 0x00166308 Gang_AddMember (unknown)
    void addMember(int id, Brain& brain);
    /// `brain` leaves its gang, if it has one: out of its slot, its gang cleared.
    /// @coney-only the slot and gang bookkeeping; Gang_RemoveMember's other steps (0x001664d8) are its callers'
    void removeMember(Brain& brain);
    /// `brain` leaves its gang as a defeat takes him out (`Gang_RemoveMember(gang, him, 0)`, from `Brain_TearDown`):
    /// when one of the 16 slots holds him, he no longer leads it (Gang::leader(), as `Gang_GetLeader` picks one), his
    /// slot is cleared, a tactic's member is popped to his goal base, and the gang hears event kGangMessageMembers
    /// with 0 about him. His brain still names the gang (`+0x20c` is not cleared) until removeMember(), so the
    /// event 2 the tear-down sends next reaches the gang. Nothing for a brain with no gang or in no slot. **Coney's
    /// stand-in**: event `0x16`'s second word (the count left) is not carried, as at addMember(). Research:
    /// docs/research/characters/index.md#credit-defeat
    /// @orig 0x001664d8 Gang_RemoveMember (unknown)
    void leave(Brain& brain);

    /// Gangs `a` and `b` become enemies both ways: the friend bit cleared, the enemy bit set, in use or not. The bit is
    /// the other record's stored id (Gang_Create's), so a gang made later in a slot made and deleted before keeps the
    /// bit the other holds, and a slot never made gives bit 0. Nothing for -1. **Coney's choice**: nothing for an id
    /// outside 0 to 31 (the original reads past its records).
    /// Research: docs/research/gang-records.md#relations
    /// @orig 0x0016acf0 Gang_MakeEnemies (unknown)
    void makeEnemies(int a, int b);
    /// Gangs `a` and `b` become friends both ways: the enemy bit cleared, the friend bit set; as makeEnemies(), in
    /// use or not, and nothing for -1 or an id outside 0 to 31.
    /// @orig 0x0016ad80 Gang_MakeFriends (unknown)
    void makeFriends(int a, int b);
    /// Whether `a` and `b` are friends (`0x00168f58`): the same gang or kind, both kinds police-like (1 or `0x17`), a
    /// truce (setTruce()) or the friend bit. **Coney choice**: a human with no gang is no one's friend.
    /// @orig 0x00168f58 Gang_AreFriends (unknown)
    [[nodiscard]] static bool friends(const Gang* a, const Gang* b);
    /// `GangMakeNeutralOfType(id, kind)`: gang `id` and every other gang in use of kind `kind` lose each other's
    /// enemy and friend bits, both ways, unless the two are friends already (friends()). Nothing for a gang not in use.
    /// **Coney's**: the members' brain byte `+0x290` the original clears for kind 0 is not modelled (its meaning is not
    /// traced). Only the worker's mode 0 is ported; its calm mode (third argument 1: both sides calmed, a 3 s truce,
    /// the crime report cancelled) comes only from `Gang_ClearWanted` (`0x00169a20`), whose police hostility Coney's
    /// crime reports do not wire yet (CrimeServices::clearPoliceHostility(); not ported, #81).
    /// @orig 0x0016ae90 Gang_MakeNeutralOfTypeById (unknown)
    /// @orig 0x0016c470 Gang_MakeNeutralWithType (unknown)
    void makeNeutralOfType(int id, int kind);
    /// `GangMakeEnemiesOfType(id, kind)`: gang `id` and every gang in use of kind `kind` become enemies both ways (the
    /// friend bit cleared, the enemy bit set), the gang itself too when it is of that kind: setHostileToKind() both
    /// ways. Gangs made later are not affected. Nothing for a gang not in use.
    /// @orig 0x0016ae60 Gang_MakeEnemiesOfType (unknown)
    void makeEnemiesOfType(int id, int kind);
    /// `Gang_SetHostileToKind(id, kind, mutual)`: every gang in use of kind `kind` treats gang `id` as an enemy (the
    /// friend bit cleared, the enemy bit set), and with `mutual` gang `id` treats each of them so too. Nothing for a
    /// gang not in use. Research: docs/research/gang-records.md#create
    /// @orig 0x0016c3a8 Gang_SetHostileToKind (unknown)
    void setHostileToKind(int id, int kind, bool mutual);
    /// `GangSetAlwaysSeen`: the always-seen byte. Nothing for a gang not in use.
    /// @orig 0x0016bde8 Gang_SetAlwaysSeen (unknown)
    void setAlwaysSeen(int id, bool on);
    /// A truce for `ms` from now (the global end time `0x0050cb7c`): until then no gang is anyone's enemy and every
    /// gang is every other's friend; 0 ends it at once.
    /// @orig 0x0016c358 Gangs_SetTruce (unknown)
    void setTruce(std::uint64_t ms);
    /// The truce's end, game time ms; 0 for none.
    [[nodiscard]] std::uint64_t truceEndMs() const { return m_truceEndMs; }
    /// Whether a truce holds now.
    [[nodiscard]] bool truce() const { return m_truceEndMs != 0 && m_nowMs < m_truceEndMs; }
    /// Whether gang `a` treats `b` as an enemy (`Gang_IsEnemyOf`): never between kinds 1 and `0x17`, either way round,
    /// nor during a truce (setTruce()); else the bit of `b`'s id in `a`'s enemy mask (only `a`'s: makeEnemies() sets
    /// both). False when either is null. Research: docs/research/ai-reimpl.md#gang-is-enemy-of
    /// @orig 0x00168fe0 Gang_IsEnemyOf (unknown)
    [[nodiscard]] static bool enemies(const Gang* a, const Gang* b);

    /// `GangSetThreatResponse`: every current member's brain takes `response` (later members keep their own).
    /// @orig 0x0016b3d0 Gang_SetThreatResponse (unknown)
    void setThreatResponse(int id, int response);
    /// `GangBrDead`: every member's brain set dead or alive (Brain::setDead()).
    /// @orig 0x0016aa98 Gang_SetBrainsDead (unknown)
    void setDead(int id, bool dead);
    /// `GangBrFlush`: every member's brain flushed (Brain::flush()).
    void flush(int id);
    /// `GangSuspend`: the suspended flag.
    /// @orig 0x0016a220 Gang_Suspend (unknown)
    void suspend(int id, bool suspended);
    /// `GangInvincible`: every current member made invincible or mortal, and the setting kept for those who join
    /// later. **Coney's reading**: invincible is god mode (human flag `0x10`); what the original sets on each member
    /// (`0x0016a000`) is not described.
    /// @orig 0x0016a260 Gang_SetInvincible (unknown)
    void setInvincible(int id, bool on);
    /// `GangSetTargetable`: whether the current members can be targeted (brain `+0x120`, kept on the human:
    /// human::ScriptState::targetable). Later members keep their own.
    /// @orig 0x0016bac0 Gang_SetTargetable (unknown)
    void setTargetable(int id, bool on);
    /// `GangSetAttackable`: the attackable byte (brain `+0x11f`) of every current member; later members keep their own.
    /// @orig 0x0016bb58 Gang_SetAttackable (unknown)
    void setAttackable(int id, bool on);
    /// Forgets `brain` as any gang's shared target and in the scan schedule: it is going away.
    void forget(const Brain& brain);
    /// `GangSetMsgHandler`: the Lua function `function` handles message `message` (empty clears it).
    /// @orig 0x00164bb8 Gang_SetMessageHandler (unknown)
    void setMessageHandler(int id, int message, std::string function);
    /// Gives gang `id` `tactic` (null clears it): the old one ends, and is freed at the end of the next
    /// update(). Nothing for an id not in use.
    /// @orig 0x00165640 Gang_SetTactic (unknown)
    void setTactic(int id, std::unique_ptr<Tactic> tactic);

    /// One step of the gangs at game time `nowMs` (`Gangs_Update`'s tactic part): the turn counter moves on (0 to 4);
    /// then, gang by gang in id order, each gang in use with members runs its tactic (Tactic::process(), from the
    /// original's `Gang_CachePlayerInfo`), whose non-zero result fires its callback with that result, and a gang in use
    /// whose id modulo 5 is the turn has its bounds updated (Gang::updateBounds()). **Coney choices**: the return to
    /// calm, the neutral rule, the spawners and the alert state's anim substitutions are not built; what the callback
    /// is given besides the gang is not traced; the turn starts at 5 with each level's gangs, where the original's
    /// counter keeps its place from the last level.
    /// @orig 0x0016d170 Gangs_Update (unknown)
    void update(std::uint64_t nowMs);

    /// The game time of the last update, ms; the tactics' clock.
    [[nodiscard]] std::uint64_t nowMs() const { return m_nowMs; }
    /// The generator the tactics roll with.
    [[nodiscard]] combat::CombatRandom& random() { return m_random; }
    /// The game's random numbers the team-up draw takes from (its tactics stream): the one setGameRandom() gave, else
    /// the gangs' own (Coney's stand-in generator, as in a test).
    [[nodiscard]] GameRandom& gameRandom() { return *m_gameRandom; }
    /// Draws from `random` (the game state's, which must outlive the gangs) from now on; null goes back to the gangs'
    /// own.
    void setGameRandom(GameRandom* random) { m_gameRandom = random != nullptr ? random : &m_ownRandom; }
    /// The pool of team-up orders the tactics' strategy slots name.
    [[nodiscard]] SubTacticPool& subTactics() { return m_subTactics; }

    /// The gang kinds' team-up strategies (ai::gangStrategiesFrom()); all weights 0 until set.
    void setStrategies(const GangStrategyTable& strategies) { m_strategies = strategies; }
    /// The weight of draw `order` (0 to kStrategyOrders - 1) in gang kind `kind`'s strategy; 0 for a kind or order
    /// outside the table.
    /// @orig 0x00164610 GangConfig_GetStrategyEntry (unknown)
    [[nodiscard]] int strategyWeight(int kind, std::size_t order) const;
    /// The first gang by id (`Gangs_FindWithinRadius`) that is in use, is not `from`, has its centre within `radius` of
    /// `from`'s (3-D, the squared distances compared), its own radius no larger than `radius`, and passes `filter`
    /// (none: any); null when none does. The original takes a buffer of 32 but never writes more than this one.
    /// Research: docs/research/ai-reimpl.md#start-sub-tactic
    /// @orig 0x0016ca50 Gangs_FindWithinRadius (unknown)
    [[nodiscard]] Gang* findWithinRadius(float radius, const Gang& from, GangFilter filter);
    /// The scene's enemy-scan schedule, whose tokens each update() refills; every brain's update asks it.
    [[nodiscard]] ScanSchedule& scans() { return m_scans; }
    /// How many brains may ask for an enemy scan: the members of every gang in use (a brain with no gang never asks).
    /// Each update's scan tokens are crowd::scanTokens() of it (docs/engine/crowd-rules.md#scans).
    [[nodiscard]] std::size_t scanningBrains() const;
    /// Gives the engine limits preset the scan tokens of each update() follow (core/engine_limits.h); Brains gives
    /// its own. Coney's own rule until set.
    /// @coney-only the engine limits preset, a test-mode switch
    void setEngineLimits(EngineLimits limits);
    /// The engine limits preset setEngineLimits() gave.
    [[nodiscard]] EngineLimits engineLimits() const { return m_limits; }

  private:
    // The record of slot `id`, in use or not; null outside 0 to 31.
    // @coney-only a bounds-checked record lookup (the original indexes its table directly)
    [[nodiscard]] Gang* record(int id);

    std::array<Gang, kGangSlots> m_gangs{};
    std::vector<std::unique_ptr<Tactic>> m_retired; // tactics replaced, freed by the next update
    ScriptServices* m_scripts = nullptr;
    GangLookups m_lookups;
    std::uint64_t m_nowMs = 0;
    combat::CombatRandom m_random;
    ScanSchedule m_scans;
    // The rule of the scan tokens (setEngineLimits()).
    EngineLimits m_limits = EngineLimits::Coney;
    std::uint64_t m_truceEndMs = 0; // 0x0050cb7c
    int m_boundsTurn = 5;           // 0x0050cbec: which fifth of the gangs updates its bounds; 5 at start-up
    GameRandom m_ownRandom;
    GameRandom* m_gameRandom = &m_ownRandom;
    SubTacticPool m_subTactics;
    GangStrategyTable m_strategies{};
};

/// The source of the HUD's gang counts (hud::HudFrame::gangLiving), for the shared indicator and the players 0 and 1
/// panel tally (`NumIndicator_Set` `0x001b6798`, `NumIndicator_Update` `0x001b68a4`, `PlayerHUD_Update` `0x00214310`):
/// every HUD count of a gang passes 1 to `Gang_CountLiving`, so a member who is knocked out, wounded or dead loses
/// his mark even with health left, and one who is only knocked down keeps it (Gangs::countLiving(id, true)). The
/// returned function reads `gangs`, which must outlive it.
/// @coney-only glue between the AI and the HUD; the original's HUD calls `Gang_CountLiving(gang, 1)` itself
/// Research: docs/research/hud-functions-lua.md#gang-count-what
[[nodiscard]] std::function<int(int gang)> hudGangCount(const Gangs& gangs);

} // namespace coney::ai
