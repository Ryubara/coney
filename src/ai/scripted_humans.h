// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "ai/spawners.h"
#include "scripting/human_bindings.h"
#include "warriors/character_rules.h"
#include "warriors/player_stats.h"

// The level scripts' hold on the humans, their brains and their gangs for the character bindings
// (scripting/human_bindings.h): the humans the scripts name by handle (ai::ScriptedBrains) get their flags, health,
// rage, arrest, pad lock and commands, and what they carry; the brains their back-off, bum and use-flag goals; the
// gangs their invincibility and targeting. Like the AI bindings, a call on a human not made yet waits until the level
// makes it (ScriptedBrains::hold()). After each characters' step it calls the rage handlers the configuration named.
// Research: docs/references/bindings/character.md, docs/references/bindings/ai.md, docs/references/bindings/gang.md

namespace coney::ai {

class Brain;
class ScriptedBrains;

/// The character bindings' host on the brains a level's scripts drive.
class ScriptedHumans final : public script::HumanBindingHost {
  public:
    /// The hold on `scripted`'s brains (which must outlive it).
    explicit ScriptedHumans(ScriptedBrains& scripted) : m_scripted(&scripted) {}

    // ---- script::HumanBindingHost: each does nothing for a handle with no human or an id with no gang ----

    /// Its human's flags, health, arrest; a player's brain is player 1's; its gang's kind; the object in its hands.
    /// `HuIsAlive`'s answer is Human::aliveAndUp().
    /// @coney-only the getters' shared read of a human; each getter's @orig is at its binding
    [[nodiscard]] std::optional<script::HumanStatus> status(double handle) const override;
    void setFlags(double human, std::uint64_t bits, bool on) override;
    void setLockedRage(double human, bool on) override;
    void fillRage(double human, int holdMs) override;
    void setRageFraction(double human, float fraction) override;
    void setHealthPercent(double human, float percent) override;
    /// `HuRevive` on the handle's human (Human::revive()); a human a script knocked out gets his brain back, as
    /// `Human_WakeUp` enables and resumes it.
    /// @orig 0x002377f8 Human_Revive (unknown)
    void revive(double human) override;
    /// `HuSetNormalMode` on the handle's human (Human::setNormalMode()), every player's rage ended first
    /// (`Humans_EndAllRage`, docs/research/scenes.md#join-reset).
    /// @orig 0x002325e0 Human_ResetForMode (unknown)
    void setNormalMode(double human, bool full) override;
    void setRageMode(double human, bool on) override;
    /// The brain's reachable mark (BrainSenses::reachable).
    void markReachable(double human, bool reachable) override;
    /// What the tagging query set with setTaggingQuery() answers; false without one.
    [[nodiscard]] bool tagging(double human) const override;
    /// Whether a human is spraying a tag now: what the play mode's tagging knows (player 1's stick game, the spots'
    /// AI taggers).
    using TaggingQuery = std::function<bool(double human)>;
    /// Sets the tagging query; an empty one answers false.
    void setTaggingQuery(TaggingQuery query) { m_tagging = std::move(query); }
    /// `HuSetArrested` (docs/research/crimes.md#arrest). Arrest (`Human_Arrest`): the human is cuffed
    /// (Human::setArrested()), its brain reset (`Brain_OnArrested`: the actions cleared, the target dropped, the goals
    /// popped down to and with the topmost FindEnemy goal, none without one), event 17 with value 1 delivered, then the
    /// arrest hook, then a Warrior's harmony tally: event 0 for the first player (setPlayerHuman()) of his gang, in
    /// that player's statistics (setStats()). **Not ported** (#1718): brain `+0x288` zeroed, the claim of a cop guard
    /// Coney does not have. Release (`Human_Unarrest`): the hook first, then the human freed and event 17 with value 0;
    /// **not ported** (#677): a Warrior of a leaderless gang following his leader again. Nothing for a human already in
    /// that state. **Coney's stand-in** (#644): event 17's other human (the grab partner) is none.
    /// @orig 0x0022ec18 Human_Arrest (unknown)
    /// @orig 0x0022ef58 Human_Unarrest (unknown)
    /// @orig 0x0028c5d8 Brain_OnArrested (unknown)
    void setArrested(double human, bool arrested) override;
    /// The cuffed human's release when an uncuff's mash succeeds (docs/research/crimes.md#uncuffing): freed
    /// (setArrested() false) and, knocked out and revivable, healed by half (`Human_Heal(h, 0)`, Human::heal(bool)),
    /// his brain woken there and then, as that heal's `Human_WakeUp(h, 0)` enables it.
    /// @orig 0x002606e8 Uncuff_MashSuccess (unknown)
    void releaseFromUncuff(double human);
    /// What the game does with an arrest or a release beyond the human and its brain (the kind-0 record, the
    /// `arrested` line): called with the brain and whether it is now arrested.
    using ArrestHook = std::function<void(Brain& brain, bool arrested)>;
    /// Sets the arrest hook; an empty one does nothing.
    void setArrestHook(ArrestHook hook) { m_arrestHook = std::move(hook); }
    /// Sets the statistics an arrest counts in (the arrest's harmony tally); null counts nothing.
    void setStats(PlayerStats* stats) { m_stats = stats; }
    /// The handle of player `slot`'s human (0 for player 1, 1 for player 2); nothing when that player has none. The
    /// players' list the arrest's harmony tally walks.
    using PlayerHuman = std::function<std::optional<double>(int slot)>;
    /// Sets the players' list; an empty one has no players, so an arrest counts nothing.
    void setPlayerHuman(PlayerHuman query) { m_playerHuman = std::move(query); }
    /// What the defeat's statistics read beyond the brains: the `CfgChar` category (`+0x11b`) of a character class
    /// (nothing for none) and the game mode (game state `+0x158`, `GetGameMode`: 0 in the story).
    struct DefeatLookups {
        std::function<std::optional<int>(int characterClass)> category;
        std::function<std::uint32_t()> gameMode;
    };
    /// Sets the defeat's lookups; with none, no class has a category and the game mode is 0.
    void setDefeatLookups(DefeatLookups lookups) { m_defeatLookups = std::move(lookups); }
    /// The sound's cut of a beaten human's line, forced (`Human_StopSpeech(h, 1)`).
    using SpeechStop = std::function<void(double human)>;
    /// Sets the defeat's speech cut; with none (no sound), nothing is cut.
    void setSpeechStop(SpeechStop stop) { m_speechStop = std::move(stop); }
    /// The scripts' and statistics' part of `beaten`'s defeat by `foe` (null for none), as `Human_CreditDefeat` runs it
    /// before tearing his brain down: his line is cut, forced (setSpeechStop()), then an interrogable human's
    /// interrogation fails (succeedInterrogation() with no mugger and false), then a foe who is a player
    /// (setPlayerHuman()) is credited the events ai::defeatStats() gives for the beaten human's brain type and class
    /// (setStats(), setDefeatLookups()). Research: docs/research/characters/index.md#credit-defeat
    /// @orig 0x00230740 Human_CreditDefeat (unknown)
    void creditDefeat(Brain& beaten, const Brain* foe);
    /// The interrogation of `victim` ends (`Interrogation_Succeed`): while it is his overhead icon, the interrogation's
    /// icon goes (Human::removeOverheadIcon()); his callback, when he has one, is called with him, the `mugger`'s
    /// handle (NilHandle for none) and `ok` (Lua 4's false is nil, so a failure passes two arguments); then the
    /// callback and the four lines are cleared, so it ends once. Research: docs/research/crimes.md#interrogation
    /// @orig 0x00226168 Interrogation_Succeed (unknown)
    void succeedInterrogation(Brain& victim, const Brain* mugger, bool ok);
    void setPushable(double human, bool pushable) override;
    void setMoney(double human, int dollars) override;
    /// Kept with a 100 % chance (`+0x278` = 100).
    void setCarriedItem(double human, std::string_view object) override;
    void setMugCallback(double human, std::string_view callback) override;
    /// `HuSetConscious`. The knock-out (`Human_KnockOut`, nothing for a human knocked out already): a pair broken,
    /// BLOCKHUMANS and a player's slow motion gone, and for a human not down or dead his brain stopped
    /// (Brain::knockOut(), `Brain_OnKnockedOut`) with event 18 about his foe; the knocked-out mark
    /// (human::ScriptState::knockedOut) is set whatever the state. The wake (`Human_WakeUp`): the mark cleared and the
    /// brain resumed (Brain::wakeUp()). **Stand-ins**: the rest of `Human_ReleaseAll`, the speech stop, the 14 s wake
    /// time (#1584), the cross icon and harmony statistic, and state `0x20000000`. Research:
    /// docs/research/characters-script.md#set-conscious
    /// @orig 0x00237778 Human_SetConscious (unknown)
    void setConscious(double human, bool conscious) override;
    void setSoundCommands(double human, bool on) override;
    void setPocket(double human, int item, int count) override;
    /// Kept while both humans (or the target object) exist.
    void setLookTarget(const script::LookTargetCall& call) override;
    /// The brain's noise range (`+0x134`) or help-call range (`+0x138`), as given (BrainSenses).
    void setHearRange(double human, bool help, float range) override;
    /// `HuTeleportNearHuman`: a human at least 3.6 m from `near` in plan goes to the first free point 3.6 m from him of
    /// 32 headings π/16 apart, from the one the game time's low five bits name: a heading a nav edge crosses is
    /// refused, and one a human of the list stands near is refused or moved in before him; the point is dropped onto
    /// the collision mesh and the human placed there keeping his facing. Any brain, a player's too. **Stand-ins**: the
    /// nav test's fraction (ai::RoutePlanner::lineClear() gives none) and the ray meeting the mesh only. Research:
    /// docs/research/characters-script.md#teleport-near
    /// @orig 0x0023b138 Human_TeleportNear (unknown)
    void teleportNear(double human, double near) override;
    void lockPad(double human, bool locked) override;
    /// `HuEnableController`: the human's per-player record `+0x1b` set to `enable`, through what his brain calls to
    /// give up or take back the pad (Brain::setPadControl(); a player's brain's hands it to human::Player). **Coney's
    /// stand-in**: a human no pad drives (an AI brain's, which has no such call) is left as it is, as Coney keeps the
    /// pad flag only for the player's human (docs/research/armies.md#coney).
    /// @orig 0x002384f8 Human_EnableController (unknown)
    void enableController(double human, bool enable) override;
    /// Only for a human a pad drives (player 1's brain, not dead): a command's bit, or every one with `command` 0.
    void enableCommand(double human, int command, bool enabled) override;
    void setIcon(double human, std::string_view object, int param) override;
    /// Drops what the human holds when its type has a kind (`+0x86`, the held kind query; Human_DropHeld): the hand is
    /// emptied, and an AI's held object's move style comes off (human::Human::letGoOfHeld()) and the object falls into
    /// the world (the held drop). **Coney's choice**: with no held kind query every object counts as having a kind.
    /// Research: docs/research/objects.md#drop-weapon
    /// @orig 0x002994b8 Human_DropWeapon (unknown)
    void dropWeapon(double human) override;
    /// The kind (`+0x86`) of the object type named `type` (world_objects::ObjectType::objectKind): 0 for an unknown
    /// type.
    using HeldKind = std::function<int(std::string_view type)>;
    /// Sets the held kind query. With none set (no object database), dropWeapon() takes every held object as having a
    /// kind.
    void setHeldKind(HeldKind kind) { m_heldKind = std::move(kind); }
    /// What drops an AI's object `held` into the world after dropWeapon() let go of it (the play mode's drop).
    using HeldDrop = std::function<void(Brain& brain, double held)>;
    /// Sets the held drop.
    void setHeldDrop(HeldDrop drop) { m_heldDrop = std::move(drop); }
    /// Whoever holds `object` lets go of it, as at dropWeapon(), for `ObjDestroy`.
    /// @coney-only stand-in for Obj_Destroy's release of a held object by its class (objects.md#q-objdestroy-held)
    void releaseObject(double object) override;
    /// NilHandle for a human with something in hand or in the middle of a pick-up (Human::pickingUp(), the stand-in for
    /// held flag `0x4000`). While calls are held the handle is given at once and the object put in the hand when the
    /// human is made. Research: docs/research/objects.md#held
    /// @orig 0x00238540 Human_PlaceItemInHand (unknown)
    double placeItemInHand(double human, std::string_view object, const std::function<double()>& nextHandle) override;
    void placeHatOnHead(double human, std::string_view hat, const std::function<double()>& nextHandle) override;
    /// Keeps the clip in the slot when `loaded`; slot 0 makes the human unpushable while it is set. While calls are
    /// held it answers `loaded` and sets the slot when the human is made.
    bool useAnim(double human, int slot, std::string_view anim, bool loaded) override;
    bool useAnyAnim(double human, std::uint32_t animId, std::string_view anim, bool loaded) override;
    /// Nothing when player 1 is in that gang already; otherwise the gang is noted (playerGang()) and player 1 handed
    /// to its next player (ScriptedBrains::changePlayerGang()). Coney has one player, so there is no second to hand
    /// over. Research: docs/research/characters-players.md#players
    void changePlayerGang(int gang, bool stamp) override;
    /// 0 for player 1's human.
    [[nodiscard]] std::optional<int> playerIndex(double handle) const override;
    /// Pops the top goal when it is a back-off.
    /// @orig 0x00292cf0 Brain_ClearBackoff (unknown)
    void clearBackoff(double human) override;
    void setWantsWeapon(double human, bool wants) override;
    void setDamageResponse(double human, int response) override;
    void goalBackoff(const script::BackoffCall& call) override;
    void goalBumLogic(const script::BumLogicCall& call) override;
    /// Reserves the flag for the human and pushes the goal, which frees it at its end.
    void goalMoveToUseFlag(const script::MoveToUseFlagCall& call) override;
    /// Claims the flag for the human and pushes a TagGoal, which frees it at its end; the spray starts through the
    /// tag start set with setTagStart().
    void goalTag(const script::TagCall& call) override;
    /// What the tag goal starts a spray with (`Human_Tag`) and how it makes a tag object blank.
    using TagStart = std::function<void(double human, double tag, double flag)>;
    using TagBlank = std::function<void(double tag)>;
    void setTagStart(TagStart start, TagBlank blank) {
        m_tagStart = std::move(start);
        m_tagBlank = std::move(blank);
    }
    /// Adds the spawner to its gang's (at most 4), which spawners() runs.
    void addSpawner(const script::SpawnerCall& call) override;
    /// The gangs made to respond (named `Responder<n>`) that are not the police's are deleted; the police's are left.
    /// Coney's crimes send none yet, so a level has none unless its scripts made them.
    void clearResponders() override;
    /// **Coney stand-in**: Coney keeps no wanted state yet, so nothing is wanted to clear.
    void clearWanted(int gang) override;
    void setInvincible(int gang, bool on) override;
    void setTargetable(int gang, bool on) override;
    void setGangDamageResponse(int gang, int response) override;
    void setGangIcon(int gang, std::string_view object, int param) override;
    /// Takes the rage handlers, and the formations' default slots for the formations made later (Formations::
    /// keepDefaults()): a configuration call never rewrites the slots of a formation in use.
    void applyRules(const CharacterRules& rules) override;
    /// `CfgSetDefaultFollowSlotSet`: set `set`'s slots written into every formation (Formations::setDefaults()).
    void setDefaultFollowSlots(int set, std::span<const std::pair<float, float>> slots) override;

    /// Calls the rage handlers for what changed since the last call on each bound human's rage meter: `onFull` when
    /// it filled, with `(human, true)` (`Human_AddRage`); `onEnter` when rage started and `onExit` when it ended, with
    /// `(human, flag)`, the flag true when no other human rages (the original's count of ragers below 1; counted
    /// before the starter and after the ender, **Coney's reading**). docs/research/combat-rage.md#rage-decay. **Coney
    /// choice** of when: after the characters' step, as the animation callbacks run.
    void runRageHandlers();

    /// The gangs' spawners (`GangAddSpawner`, `GangStartSpawner`); the play mode updates them.
    [[nodiscard]] Spawners& spawners() { return m_spawners; }
    [[nodiscard]] const Spawners& spawners() const { return m_spawners; }
    /// Who holds the flag with `handle` (0 for no one).
    [[nodiscard]] double reservation(double flag) const;
    /// reservation(), for `FlagGetOwner`.
    [[nodiscard]] double flagUser(double flag) const override { return reservation(flag); }
    /// The gang `HuChangePlayerGang` last named (-1 for none), and the game time of the last stamped change.
    [[nodiscard]] int playerGang() const { return m_playerGang; }
    [[nodiscard]] std::uint64_t gangChangeMs() const { return m_gangChangeMs; }

  private:
    // Runs `body` on the brain named by `handle` now, or when the level makes it while calls are held; nothing when
    // no brain has the handle.
    void onBrain(double handle, const std::function<void(Brain&)>& body);
    // The arrest's harmony tally for a cuffed `brain` (Human_Arrest's last step).
    // @coney-only setArrested()'s last step split out (Human_Arrest); its tag is at setArrested()
    void countArrestHarmony(const Brain& brain) const;
    // The rage meter as runRageHandlers() last saw it on one human.
    struct RageSeen {
        bool full = false;
        bool raging = false;
    };

    ScriptedBrains* m_scripted;
    RageHandlers m_rage;
    std::map<double, RageSeen> m_rageSeen;
    Spawners m_spawners;
    std::map<double, double> m_reservations; // flag -> the human using it
    int m_playerGang = -1;
    std::uint64_t m_gangChangeMs = 0;
    TaggingQuery m_tagging;
    ArrestHook m_arrestHook;
    PlayerStats* m_stats = nullptr; // setStats()
    PlayerHuman m_playerHuman;      // setPlayerHuman()
    TagStart m_tagStart;
    TagBlank m_tagBlank;
    HeldKind m_heldKind;           // setHeldKind()
    HeldDrop m_heldDrop;           // setHeldDrop()
    DefeatLookups m_defeatLookups; // setDefeatLookups()
    SpeechStop m_speechStop;       // setSpeechStop()
};

} // namespace coney::ai
