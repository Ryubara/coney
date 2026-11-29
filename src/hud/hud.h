// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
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

#include "core/pad.h"
#include "hud/armies_hud.h"
#include "hud/counter_panels.h"
#include "hud/credits.h"
#include "hud/crew_status.h"
#include "hud/crime_panel.h"
#include "hud/fixed_cam_icon.h"
#include "hud/game_hints.h"
#include "hud/hint_box.h"
#include "hud/hud_audio.h"
#include "hud/hud_canvas.h"
#include "hud/hud_layout.h"
#include "hud/lock_pick_hud.h"
#include "hud/mash_meter.h"
#include "hud/messages.h"
#include "hud/mug_meter.h"
#include "hud/num_indicator.h"
#include "hud/player_panel.h"
#include "hud/radar.h"
#include "hud/scripted_bars.h"
#include "hud/spinner.h"
#include "hud/stereo_hud.h"
#include "hud/tag_hud.h"
#include "hud/war_command_display.h"

namespace coney::hud {

/// What one HUD step is given: the game time, both players' pads and values, whether a screen fade runs, and the
/// level's number.
struct HudFrame {
    std::uint64_t nowMs = 0;
    std::array<const Pad*, kPlayers> pads{};
    std::array<PanelValues, kPlayers> players{};
    bool screenFading = false; ///< A screen fade turns both radars off.
    bool letterbox = false;    ///< Player 1's letterbox is in or moving: nothing is drawn and the radars go off.
    int levelNumber = 0;       ///< The level record's `+0x04` (99 for the first mission).
    RadarView radar;           ///< Player 0's radar: where he is, his speed and the camera's facing.
    /// Whether each player's camera ignores the right stick: a fixed, locked, transition or rail camera, or camera
    /// switch 0 off (the fixed-camera icon, docs/research/hud.md#hud-fixed-cam-icon).
    std::array<bool, kPlayers> cameraIgnoresStick{};
    /// Whether each player's human is knocked out (`Human_IsKnockedOut`, state `0x40000`): an Armies panel then stops
    /// being wanted (docs/research/armies.md#the-join-messages).
    std::array<bool, kPlayers> knockedOut{};
    /// How many of gang `gang`'s members are standing (`Gang_CountLiving(gang, 1)`), which the gang-count
    /// indicators show; empty counts none.
    std::function<int(int gang)> gangLiving;
    /// The humans the crew status list reads and each player slot's gang (CrewStatusList): the step adds each member of
    /// slot 0's gang (`Humans_Update`'s `HUD_TagAddHuman`) and, below level 100, updates the list. Empty: none.
    CrewFrame crew;
};

/// One player slot's standing HUD state: what the HUD's step is given for that player, read from his human, the stats
/// object and the inventory (docs/research/hud.md#the-player-panel). The game mode owns one per player slot as
/// simulation state and builds each step's HudFrame from them (applyPlayerHud()), so panel 1 is driven from slot 1's
/// state as panel 0 is from slot 0's; network play carries each slot's in the session's snapshots
/// (docs/guides/snapshots.md#hud-state). Plain data: copied and compared.
/// @coney-only Coney's split of the HUD's per-player inputs by player slot, for network play
struct PlayerHudState {
    PanelValues panel;               ///< What his panel shows; `promptWakes` is the HUD's own (Hud::update()).
    bool knockedOut = false;         ///< HudFrame::knockedOut.
    bool cameraIgnoresStick = false; ///< HudFrame::cameraIgnoresStick.

    friend bool operator==(const PlayerHudState&, const PlayerHudState&) = default;
};

/// Puts slot `slot`'s (0 or 1) state in `frame`: his panel's values, whether he is knocked out and whether his camera
/// ignores the right stick. The pads, the radar and the rest of the frame are left as they are.
/// @coney-only Coney's split of the HUD's per-player inputs by player slot, for network play
void applyPlayerHud(HudFrame& frame, std::size_t slot, const PlayerHudState& state);

/// Values the debug menus put in place of a player's own (Coney's tool, not the original's): each set field replaces
/// the value the step is given.
struct PanelOverrides {
    std::optional<int> rage;
    std::optional<int> score;
    std::optional<int> money;
    std::optional<std::array<int, 4>> items;
};

/// What the HUD reads from the rest of the game: the UI strings, the HUD colours scripts configured, and the sound.
/// Every field may be empty (null), which reads as an empty string or plays nothing.
struct HudServices {
    std::function<std::string(std::uint32_t id)> hudString;      ///< `GSTRING.HUD[id]`.
    std::function<std::string(std::uint32_t id)> tutorialString; ///< `TSTRING[id]`.
    std::function<std::string(std::uint32_t id)> announceString; ///< `GSTRING.ANNOUNCE[id]`.
    std::function<std::string(int slot)> hudColour;              ///< `CfgHUDColor(slot, colour)`'s colour markup.
    HudSound sound;                                              ///< The sound output and the interface cue table.
    std::function<std::int32_t()> stopWatchTime; ///< The mission stopwatch's time, ms (`W_GetStopWatchTime`).
    std::function<std::string(std::size_t entry)> commandString; ///< `GSTRING.COMMAND[entry]` (`CfgWarriorCommand`).
    /// Whether player `player` may give Warrior command `command` (`WCEnableCommand`); empty: every one.
    std::function<bool(std::size_t player, int command)> commandEnabled;
    /// Whether player `player`'s crew was out of range at its last check (game state `+0x414` + player); empty: never.
    std::function<bool(std::size_t player)> crewOutOfRange;
    /// Player `player`'s gang's wanted time (gang `+0x5e8`) and second timer (`+0x5f0`) left at `nowMs`, as fractions
    /// of 10 s (0 for none); the radar frame's arcs show them. Empty: none.
    std::function<std::array<float, 2>(std::size_t player, std::uint64_t nowMs)> wantedTimers;
    /// The game's language (`W_GameState + 0x120`), which picks the gang-count header's sheet and layout; empty:
    /// English.
    std::function<Language()> language;
};

/// The instruction arrow (`HUDEnableInstArrow`, HUD `+0x134a0`): a sprite pointing at something on screen, bobbing
/// along its direction.
struct InstructionArrow {
    bool on = false;
    GuiPoint place;
    float angle = 0.0F; ///< Radians.
    float step = 0.0F;  ///< The bob's step, 0 to kArrowStepMax.
    bool rising = true;
    std::uint32_t speed = 0; ///< `HUDSetInstArrowAnimSpeed`'s value, kept (`+0x100`).

    /// The bob's offset now: step × (sin angle, −cos angle) / 200.
    [[nodiscard]] GuiPoint offset() const;
};

/// One row of the text scoreboard (`HUDEnableTextProgress`, widgets at `0x00615320`): a label, its score and the
/// text's colour.
struct TextProgressRow {
    bool active = false;                      ///< `+0x434`.
    std::string label;                        ///< `+0x540`.
    std::uint32_t score = 0;                  ///< `+0x558`.
    graphics::Rgba colour = graphics::kWhite; ///< **Coney choice** until set (not on the page): white.

    friend bool operator==(const TextProgressRow&, const TextProgressRow&) = default;
};

/// The text scoreboard's rows.
inline constexpr std::size_t kTextProgressRows = 6;

/// The stopwatch's display (`W_ShowStopWatch`): shown or not, and the text before the time.
struct StopWatchDisplay {
    bool shown = false; ///< Stopwatch `+0x18`.
    std::string label;  ///< `+0x1c`.

    friend bool operator==(const StopWatchDisplay&, const StopWatchDisplay&) = default;
};

/// A player's action-prompt icon cycle (`HUDTurnOnActionCycleAnim`, prompt `+0x440`-`+0x45c`): two button sprites, each
/// shown `framesPerIcon` HUD updates, blinking every `blinkFrames` updates (0: no blink).
struct ActionCycle {
    bool on = false;                 ///< `+0x45c`.
    std::uint32_t framesPerIcon = 0; ///< `+0x448`.
    std::uint32_t blinkFrames = 0;   ///< `+0x458`.
    std::uint32_t iconA = 0;         ///< `+0x440`.
    std::uint32_t iconB = 0;         ///< `+0x444`.
    std::uint32_t counter = 0;       ///< `+0x44c`: updates since the start.
    bool second = false;             ///< `+0x450`: iconB showing rather than iconA.
    bool iconOn = true;              ///< `+0x488`: the blink's on half.
    /// One update (`ActionPrompt_UpdateCycle`): the word swaps whenever the counter is a multiple of framesPerIcon (the
    /// first update too); with blinkFrames the icon is on for that many updates, then off for as many.
    /// @orig 0x0019f328 ActionPrompt_UpdateCycle (unknown)
    void step();
    /// The `part_page0` rectangle showing now.
    [[nodiscard]] std::uint32_t icon() const { return second ? iconB : iconA; }

    friend bool operator==(const ActionCycle&, const ActionCycle&) = default;
};

/// One player slot's standing HUD state: what the HUD holds for him between steps, set by the scripts and the game
/// rather than handed to each step (PlayerHudState): his panel's flags, his action prompt and its icon cycle, and his
/// radar's switch and tint. Network play carries it (docs/guides/snapshots.md#hud-standing). Plain data: copied and
/// compared.
/// @coney-only Coney's split of the HUD's standing state by player slot, for network play
struct PlayerHudStanding {
    PanelFlags panel;
    std::string prompt;        ///< His action prompt's text; empty for none.
    bool promptHidden = false; ///< The cycle's start hid the text, until it changes.
    /// The prompt's icon cycle: its switch, timing and icons. The running part (`counter`, `second`, `iconOn`) is
    /// each HUD's own: Hud::standing() leaves it at its start, and Hud::applyStanding() restarts it only when the rest
    /// changes, so a guest's cycle steps as the host's does from the same start.
    ActionCycle cycle;
    bool radarOn = true;
    RadarTint radarTint = RadarTint::Grey;

    friend bool operator==(const PlayerHudStanding&, const PlayerHudStanding&) = default;
};

/// The HUD's standing state that belongs to no one player: one of each on the screen in the original, which both
/// players see (docs/guides/snapshots.md#hud-standing). Plain data: copied and compared.
/// @coney-only Coney's view of the HUD's shared standing state, for network play
struct SharedHudStanding {
    bool visible = true;         ///< `HideHud` / `RestoreHud` (`+0x177a0`).
    bool clubActionText = false; ///< `HUDEnableClubActionText`.
    bool radarScriptOn = true;   ///< RadarState::scriptOn.
    float radarRest = 50.0F;     ///< RadarState::rest.
    float radarFast = 75.0F;     ///< RadarState::fast.
    float radarZoomScale = 1.0F; ///< RadarState::zoomScale.
    /// The radar's blips (RadarState::blips), which both radars hold in the original (every radar binding acts on
    /// both), so they are the HUD's, not a player's. From Hud::standing(): the HUD's own, by the script handle each
    /// follows. In what a guest's HUD takes: keyed by the blip's slot in the snapshot (net::BlipSlots), each with the
    /// type, icon, size, colour, flashing, mark and place it carries and RadarBlip::follows
    /// (docs/guides/snapshots.md#hud-blips). Applied by Hud::applyStanding(); the rest of a blip (its settled state,
    /// its depth, its counters) is each HUD's own.
    std::map<double, RadarBlip> blips;
    /// The counter panels. A panel's hide time does not travel (Hud::standing() leaves it empty): its `visible` does,
    /// so a guest hides it when the host does.
    std::array<CounterPanel, kCounterPanels> counters{};
    std::array<GenericBar, kGenericBars> bars{};
    ChaseGauge gauge;
    std::array<TextProgressRow, kTextProgressRows> scores{};
    StopWatchDisplay stopWatch;
    /// The mission stopwatch's time, ms, while it is shown (HudServices::stopWatchTime; 0 without one): a guest's HUD
    /// services read it from here.
    std::int32_t stopWatchMs = 0;

    friend bool operator==(const SharedHudStanding&, const SharedHudStanding&) = default;
};

/// The HUD's whole standing state: each player's and the shared part.
/// @coney-only Coney's view of the HUD's standing state, for network play
struct HudStanding {
    std::array<PlayerHudStanding, kPlayers> players{};
    SharedHudStanding shared;

    friend bool operator==(const HudStanding&, const HudStanding&) = default;
};

/// The whole in-game HUD: the original's one static object at `0x00600840`. It holds the two player panels, the hint
/// box, the objective checklist and its scroll-in messages, the announcement, the counter panels, the instruction
/// arrow and the radars' state, and takes the HUD bindings' calls.
///
/// update() is the HUD's step (`HUD_Update`, once per mode-1 frame, on the fixed step with the game time); render()
/// adds the newest step's sprites (`HUD_Render`, the overlay pass). A mode that does not update the HUD while drawing
/// it (mission complete, mode 0xb) shows it as it was left.
///
/// A level starts with the HUD hidden (levelSetUp()); a script's `RestoreHud`, a letterbox going out or play resuming
/// shows it. Coney's choices: a HUD no level has set up yet (the debug pages, the tests) starts shown; with one player
/// only player 0's panel and radar draw.
///
/// Research: docs/research/hud.md
/// @orig 0x001acee0 HUD::HUD (unknown)
class Hud {
  public:
    explicit Hud(HudServices services = {});

    /// Replaces the services (strings, colours, sound).
    void setServices(HudServices services) { m_services = std::move(services); }
    /// The services.
    [[nodiscard]] const HudServices& services() const { return m_services; }
    /// Connects the sound output: `play` plays a sound by name and returns its handle (audio::SoundPlayer::play),
    /// `stop` stops one and `playing` says whether one still plays (HudSound); empty for silence.
    /// @coney-only glue between coney_core's HUD and coney_audio's player
    void setSoundOutput(std::function<HudSoundHandle(std::string_view name)> play,
                        std::function<void(HudSoundHandle sound)> stop = {},
                        std::function<bool(HudSoundHandle sound)> playing = {}) {
        m_services.sound.play = std::move(play);
        m_services.sound.stop = std::move(stop);
        m_services.sound.playing = std::move(playing);
    }

    /// `HUD_AttachPlayer(slot, type)`: attaches panel `slot` (0 or 1) to a player of character type `type` once,
    /// hidden again while the HUD is hidden. Returns the slot, or -1 for a bad or taken slot.
    /// @orig 0x001b2200 HUD_AttachPlayer (unknown)
    int attachPlayer(int slot, int type);
    /// Panel `player` (0 or 1).
    [[nodiscard]] PlayerPanel& panel(std::size_t player) { return m_panels.at(player); }
    [[nodiscard]] const PlayerPanel& panel(std::size_t player) const { return m_panels.at(player); }

    /// The HUD's per-level set-up, before the level's script runs: the radars come back on their own again
    /// (RadarState::scriptOn), and it ends with hideAll(), so a level starts with the HUD hidden.
    /// @orig 0x001ad588 HUD_InitLevel (HUDInterface.cpp)
    void levelSetUp();
    /// The HUD's per-level shut-down, from the level's unload: every part a level set up or a script filled goes
    /// (the hints queued and showing, the tutorial callback, the objectives and their messages, the announcements,
    /// the prompts, the counter panels and bars, the stopwatch, the mini-game panels, the radar's blips and map), so
    /// whichever way the next level starts (the story, a direct start, a debug jump, a restart) it starts clean. What
    /// outlives a level stays: the services, the game clock, the game-state switches it holds (the game's tutorial
    /// hints, its own game-hint word), whether the HUD is shown and the spinner; the game state's hint link goes, and
    /// the next level's start gives it again (setGameHints()). Research: docs/research/hud.md#hud-object
    /// @orig 0x001ae980 HUD_ShutdownLevel (HUDInterface.cpp)
    void levelShutDown();
    /// `HideHud`: hides both panels and the HUD (`+0x177a0` = 0). Nothing is saved: each part keeps its own flags (a
    /// radar keeps its "on" flag, and is simply not drawn while the HUD is hidden).
    /// @orig 0x001b1f38 HUD_HideAll (unknown)
    void hideAll();
    /// `RestoreHud`: shows the HUD and each part its own flags allow: a panel when attached and allowed to show
    /// (HidePlayerHud), a radar only when it is on. Called by the scripts and by the letterbox going out.
    /// @orig 0x001b20f8 HUD_ShowAll (unknown)
    void showAll();
    /// Whether the HUD is shown (`+0x177a0`).
    [[nodiscard]] bool visible() const { return m_visible; }
    /// `HidePlayerHud` / `ShowPlayerHud`: both panels' "may show" flag, and hide or show them.
    /// @orig 0x001b2030 HUD_HidePlayers (unknown)
    void hidePlayers();
    /// @orig 0x001b2088 HUD_ShowPlayers (unknown)
    void showPlayers();

    /// `HUDSetObjective(slot, text, mode, silent, ms)`: sets (0), clears (1), marks (2) or sets and marks (3) a line of
    /// the checklist, with the messages and the first bonus objective's hint the page describes. The run log notes it
    /// by slot and the text's length (docs/guides/run-log.md#events).
    /// @coney-only the run log's line around the original's call
    void setObjective(int slot, std::string_view text, int mode, bool silent, std::uint32_t ms);
    /// `HUDRemoveAllGoalText`: clears objective slot 0.
    void removeGoalText();
    /// The checklist.
    [[nodiscard]] const Checklist& checklist() const { return m_checklist; }
    /// The objectives' messages.
    [[nodiscard]] ScrollInQueue& scrollIn() { return m_scrollIn; }
    [[nodiscard]] const ScrollInQueue& scrollIn() const { return m_scrollIn; }

    /// The hint box's one step a frame (HintBox::update) at game time `nowMs`, unless the letterbox held the HUD's last
    /// step. update() leaves it out: gameplay calls this after the step's script callbacks and before the scheduled
    /// calls, where the original's `HUD_Update` runs in its frame (after the simulation, whose animation and tutorial
    /// callbacks set texts, and before `ScriptSystem::Update`; docs/research/level-loading.md#a-frame-of-play), since
    /// Coney's own HUD step comes before those callbacks. One step only: an expired hint's successor then shows one
    /// update after it ends, as in the original (docs/research/hud-messages.md#hint-queue-runtime).
    /// @coney-only Coney's place for the HUD step's hint-box update, called apart from update() (the step itself is
    /// HintBox::update)
    void updateHints(std::uint64_t nowMs) {
        if (!m_letterbox) {
            m_hints.update(nowMs);
        }
    }
    /// The hint box.
    [[nodiscard]] HintBox& hints() { return m_hints; }
    [[nodiscard]] const HintBox& hints() const { return m_hints; }
    /// The end credits (HUD `+0xea30`, docs/research/frontend.md#fn-credits): stepped by update() and drawn by
    /// render() even while the HUD is hidden or letterboxed, as the overlay pass draws them.
    [[nodiscard]] Credits& credits() { return *m_credits; }
    [[nodiscard]] const Credits& credits() const { return *m_credits; }
    /// `HUDSetTutorialCallback(name)`: the Lua function the combat tutorial wants called, with the attacker's anim id,
    /// for every hit player 1 lands or has blocked (`Tutorial_CallCallback`, `0x001ce9a8`, called from combat, which
    /// reads it here); empty for none. Only nil (and unloading the level) clears it.
    /// @orig 0x001b5e90 Tutorial_SetCallback (unknown)
    void setTutorialCallback(std::string name) { m_tutorialCallback = std::move(name); }
    /// The tutorial callback's name; empty for none.
    [[nodiscard]] const std::string& tutorialCallback() const { return m_tutorialCallback; }
    /// `HUDEnableGameTutorialText(on)`: the game's tutorial hints (`W_GameState + 0x56e2`).
    void setGameTutorialText(bool on) { m_gameTutorialText = on; }
    /// Whether the game's tutorial hints are on.
    [[nodiscard]] bool gameTutorialText() const { return m_gameTutorialText; }
    /// The game state's hint word and unlock test (game_hints.h), which the level's start hands over; levelShutDown()
    /// lets them go, so the HUD never keeps a game state that is gone. Without them the HUD keeps a word of its own and
    /// finds every hint unlocked.
    void setGameHints(GameHintHost host) { m_gameHints = std::move(host); }
    /// The game-hint flag word in force: the game state's, else the HUD's own.
    [[nodiscard]] std::uint64_t gameHintFlags() const { return m_gameHints.load ? m_gameHints.load() : m_ownHintFlags; }
    /// A player's spray starts (`Tag_StartSpray`'s hint step): hint 16, in level 87 only, while fewer than two finished
    /// tags are counted (bits 19-20 of the word), behind the game hints' common gate
    /// (docs/research/scripting.md#level87-hints).
    /// @orig 0x0022e610 Tag_StartSpray (unknown)
    void tagSprayStarted();
    /// A player's spray ends (`Tag_End`'s hint step): in level 87 while fewer than two finished tags are counted, hint
    /// 16 is withdrawn, and a `finished` tag behind the common gate is counted.
    /// @orig 0x0022e848 Tag_End (unknown)
    void tagEnded(bool finished);
    /// A player is knocked down from his feet (`Human_KnockDown`'s hint step): with the knock-down count (bits 30-31)
    /// below 3, nothing showing in the hint box, the hints on and no Armies level, hint 24 while the count is below 2
    /// and hint 24 is unlocked, else hint 25 at exactly 2 if it is unlocked; the hint queued counts.
    /// @orig 0x0022f100 Human_KnockDown (unknown)
    void playerKnockedDown();

    /// `HUDSetAnnounceMsg(kind, text, flag)`: kind 5 shows `text` centred at (0.5, 0.25), any other the built-in
    /// announcement `kind` at the bottom left with cue 0x14. Each call replaces that widget's text at once; it lasts
    /// as its `<DISPLAYTIME>` says, else until replaced.
    /// @orig 0x001b5b08 HUD_SetAnnounceMessage (unknown)
    void setAnnouncement(int kind, std::string_view text, bool flag);
    /// The bottom-left announcement showing, if any (it hides the texts below it).
    [[nodiscard]] const std::optional<Announcement>& announcement() const { return m_announcement; }
    /// The centred custom announcement showing, if any (it hides nothing).
    [[nodiscard]] const std::optional<Announcement>& centredAnnouncement() const { return m_centred; }

    /// Sets player `player`'s action prompt (`ActionPrompt_SetText`); empty for none. In the original `HUD_Update`
    /// picks it each frame from what the player can act on; Coney's game code (or the debug menu) sets it.
    /// A new or changed text restarts the prompt: shown again even while its cycle hid it, and its time (the stick
    /// tags' alternation, the widget's stick timer `+0x1dc` in the original) counts again from now.
    /// @orig 0x0019f1b0 ActionPrompt_SetText (unknown)
    void setActionPrompt(std::size_t player, std::string text) {
        if (text != m_prompts.at(player)) {
            m_promptTextHidden.at(player) = false;
            m_promptSinceMs.at(player) = m_nowMs;
        }
        m_prompts.at(player) = std::move(text);
    }
    /// Player `player`'s prompt text; empty for none.
    [[nodiscard]] const std::string& actionPrompt(std::size_t player) const { return m_prompts.at(player); }
    /// `HUDEnableClubActionText(on)`: the prompt's text near the top of the screen (kClubPromptY, the clubhouse's
    /// place) or back at its normal place (kPromptPlace).
    /// @orig 0x001b5ea8 HUD_SetActionTextHigh (unknown)
    void setClubActionText(bool on) { m_clubActionText = on; }
    /// Whether the prompt's text is at the clubhouse's place.
    [[nodiscard]] bool clubActionText() const { return m_clubActionText; }
    /// `HUDTurnOnActionCycleAnim`: player `player`'s prompt icon cycles between two button sprites as `cycle` says,
    /// until stopActionCycle(). Starting it hides the prompt's text until the text changes.
    /// @orig 0x0019f270 ActionPrompt_StartCycle (unknown)
    void startActionCycle(std::size_t player, const ActionCycle& cycle) {
        m_cycles.at(player) = cycle;
        m_promptTextHidden.at(player) = true;
    }
    /// `HUDTurnOffActionCycleAnim`: only the cycle flag is cleared.
    /// @orig 0x0019f320 ActionPrompt_StopCycle (unknown)
    void stopActionCycle(std::size_t player) { m_cycles.at(player).on = false; }
    /// Player `player`'s prompt icon cycle.
    [[nodiscard]] const ActionCycle& actionCycle(std::size_t player) const { return m_cycles.at(player); }

    /// Player `player`'s mash meter (HUD `+0xebc0` + player × `0x430`,
    /// docs/research/hud-functions-parts.md#mash-meter-layout).
    [[nodiscard]] MashMeter& mashMeter(std::size_t player) { return m_mash.at(player); }
    [[nodiscard]] const MashMeter& mashMeter(std::size_t player) const { return m_mash.at(player); }
    /// Player `player`'s stereo-theft panel (HUD `+0xfea0` + player × `0xb10`,
    /// docs/research/hud-functions-panels.md#stereo-layout).
    [[nodiscard]] StereoHud& stereo(std::size_t player) { return m_stereo.at(player); }
    [[nodiscard]] const StereoHud& stereo(std::size_t player) const { return m_stereo.at(player); }
    /// Player `player`'s mug meter (player panel `+0x3480`, docs/research/hud-functions-panels.md#mug-meter-layout).
    [[nodiscard]] MugMeter& mug(std::size_t player) { return m_mug.at(player); }
    [[nodiscard]] const MugMeter& mug(std::size_t player) const { return m_mug.at(player); }
    /// Player `player`'s lock-pick dial (HUD `+0xf420` + player × `0x540`,
    /// docs/research/hud-functions-lua.md#lock-pick-dial-layout).
    [[nodiscard]] LockPickHud& lockPick(std::size_t player) { return m_lockPick.at(player); }
    [[nodiscard]] const LockPickHud& lockPick(std::size_t player) const { return m_lockPick.at(player); }
    /// The Armies of the Night parts: the credits line, the GO sign (HUD `+0xe650`) and the join messages.
    [[nodiscard]] ArmiesHud& armies() { return m_armies; }
    [[nodiscard]] const ArmiesHud& armies() const { return m_armies; }
    /// Player `player`'s fixed-camera icon (HUD `+0x135e0` + player × `0x100`).
    [[nodiscard]] FixedCamIcon& fixedCamIcon(std::size_t player) { return m_fixedCam.at(player); }
    [[nodiscard]] const FixedCamIcon& fixedCamIcon(std::size_t player) const { return m_fixedCam.at(player); }
    /// Player `player`'s tagging panel (docs/research/hud-functions-panels.md#fn-after-subtitle).
    [[nodiscard]] TagHud& tagPanel(std::size_t player) { return m_tagPanels.at(player); }
    [[nodiscard]] const TagHud& tagPanel(std::size_t player) const { return m_tagPanels.at(player); }
    /// Player `player`'s Warrior command menu (panel `+0x1ef0`, docs/research/hud.md#warrior-command-menu).
    [[nodiscard]] WarCommandDisplay& warCommands(std::size_t player) { return m_warCommands.at(player); }
    [[nodiscard]] const WarCommandDisplay& warCommands(std::size_t player) const { return m_warCommands.at(player); }
    /// How far player 0's prompt is raised from its base y, from the hint box or scroll-in message showing below it,
    /// with `fonts` to measure them.
    /// @orig 0x0019f430 ActionPrompt_SetRaise (unknown)
    [[nodiscard]] float promptRaise(const gui::FontLookup& fonts) const;

    /// The counter panels.
    [[nodiscard]] CounterPanels& counterPanels() { return m_counters; }
    /// The scripts' bars (`HUDEnableBar`), below the counter panels in the right column.
    [[nodiscard]] ScriptedBars& bars() { return m_bars; }
    [[nodiscard]] const ScriptedBars& bars() const { return m_bars; }
    [[nodiscard]] const CounterPanels& counterPanels() const { return m_counters; }

    /// `HUDEnableInstArrow(on, x, y, angle)`: the place and angle apply only when turning it on.
    /// @orig 0x001b5c30 HUD_EnableInstructionArrow (unknown)
    void enableArrow(bool on, float x, float y, float angle);
    /// The instruction arrow.
    [[nodiscard]] InstructionArrow& arrow() { return m_arrow; }
    /// The instruction arrow, read-only.
    [[nodiscard]] const InstructionArrow& arrow() const { return m_arrow; }

    /// `HUDTurnOnRadar(player)` / `HUDTurnOffRadar(player)`: 0 or 1 one player's radar, 2 both.
    /// @orig 0x001b4328 HUD_RadarOn (unknown)
    void radarOn(int player);
    /// @orig 0x001b43a8 HUD_RadarOff (unknown)
    void radarOff(int player);
    /// The level's map on the radars (`Radar_Setup`, from the level record); an unusable map draws no disc.
    /// @orig 0x001c3de0 Radar_Setup (RadarHUD.cpp)
    void setRadarMap(RadarMap map) { m_radar.map = std::move(map); }
    /// `HUDRadarSetRange(near, far)`: the radius shown at rest and at full speed; the shown radius jumps to `near`.
    /// @orig 0x001b2e10 HudManager_SetRadarRange (unknown)
    void setRadarRange(float near, float far);
    /// `HUDSetRadarZoomScale(scale)`: the factor on the radius shown; the zoom eases toward it.
    /// @orig 0x001b40e0 HUD_SetRadarZoomScale (unknown)
    void setRadarZoomScale(float scale) { m_radar.zoomScale = scale; }
    /// Finds where a blip's object is now (game axes) by its handle; nothing for a handle that names nothing placed.
    /// Empty: no blip is drawn. Its owner clears it before it goes.
    void setRadarLocator(std::function<std::optional<anim::Vec3>(double handle)> locate) {
        m_locate = std::move(locate);
    }
    /// A guest's: finds where the human a blip follows is now (RadarBlip::follows, a network id's number) in the
    /// guest's world; nothing for one that is not there. Empty: such blips are not drawn. Its owner clears it before it
    /// goes.
    /// @coney-only network play; the original has none
    void setRadarFollowLocator(std::function<std::optional<anim::Vec3>(std::uint32_t id)> locate) {
        m_locateFollowed = std::move(locate);
    }
    /// Finds the brain type (Human_GetBrain `+0x04`) of the human a blip follows, for the police hint; nothing for a
    /// handle that is not a human. Empty: the hint is never given.
    void setRadarBrainLookup(std::function<std::optional<int>(double handle)> brainType) {
        m_brainOf = std::move(brainType);
    }
    /// The enemy scanner's mark on the blip of `handle` (`HUD_RadarMarkEnemies` marks both radars; Coney's blips are
    /// radar 0's): it shows for 300 radar updates where marks count (RadarState::keepShown clear). Nothing in Coney
    /// calls it yet: the enemy scan's marks are #1402's.
    /// @orig 0x001c4be0 Radar_MarkBlip (RadarHUD.cpp)
    void markRadarBlip(double handle);
    /// The radars' state.
    [[nodiscard]] RadarState& radar() { return m_radar; }
    /// The radars' state, read-only.
    [[nodiscard]] const RadarState& radar() const { return m_radar; }
    /// Sets player `player`'s radar disc to `tint`, blending from the colour it shows now over kRadarTintBlendMs.
    /// Blue only while the HUD is shown (a blue asked for while it is hidden is ignored); nothing for the tint it has.
    /// @orig 0x001b26a8 HUD_RadarSetTintBlue (unknown)
    /// @orig 0x001b2790 HUD_RadarSetTintGrey (unknown)
    void setRadarTint(std::size_t player, RadarTint tint);
    /// Player `player`'s radar disc colour now: the blend from the previous tint to the current one.
    [[nodiscard]] graphics::Rgba radarColour(std::size_t player) const;

    /// `HUDEnableTextProgress(on, labels, count, slot)`: on, rows 0 to `count` - 1 (at most 6) not shown yet show
    /// label i with score 0; off, every row goes. Either way `count` is recorded as row count `slot` (1 the main, 0
    /// the second).
    /// @orig 0x001b5590 HUD_EnableTextProgress (unknown)
    void enableTextProgress(bool on, std::span<const std::string> labels, std::uint32_t count, std::uint32_t slot);
    /// `HUDSetTextProgress(label, value, colour, slot)`: the shown row labelled `label` takes the score and colour,
    /// then the first rows (row count `slot`) are sorted by score, highest first, ties keeping their order. A label no
    /// shown row has does nothing.
    /// @orig 0x001b57c8 HUD_SetTextProgress (unknown)
    void setTextProgress(std::string_view label, std::uint32_t value, graphics::Rgba colour, std::uint32_t slot);
    /// The scoreboard's rows, top first.
    [[nodiscard]] const std::array<TextProgressRow, kTextProgressRows>& textProgress() const { return m_progress; }

    /// `W_ShowStopWatch(show, label, ...)`: the stopwatch's time shown after `label`, as minutes:seconds.
    /// @orig 0x004235e0 StopWatch_SetDisplay (unknown)
    void showStopWatch(bool show, std::string label) {
        m_stopWatch = StopWatchDisplay{.shown = show, .label = std::move(label)};
    }
    /// The stopwatch's display.
    [[nodiscard]] const StopWatchDisplay& stopWatch() const { return m_stopWatch; }

    /// The number indicators: player 0's, player 1's and the shared one.
    static constexpr std::size_t kNumIndicators = 3;
    /// The shared indicator's index (HUD `+0x16b30`), the only one drawn.
    static constexpr std::size_t kSharedNumIndicator = 2;
    /// `HUDSetNumIndicator(player, on, gang)`: indicator `player` (0-2) shows gang `gang`'s living members as tally
    /// marks, recounted each update; gang -1 turns it off. A bad index does nothing. Only the shared indicator is
    /// drawn, and only in a Rumble level; players 0 and 1's go to their panels' own tallies (**Coney: not drawn**,
    /// the panel tally's numbers are not worked out).
    /// @orig 0x001b4438 HUD_SetNumIndicator (unknown)
    void setNumIndicator(int player, bool on, int gang);
    /// Number indicator `index`.
    [[nodiscard]] const NumIndicator& numIndicator(std::size_t index) const { return m_indicators.at(index); }

    /// The spinner (HUD `+0xe050`): the loading screens' blinking element, drawn after the arrow while shown.
    [[nodiscard]] Spinner& spinner() { return m_spinner; }
    [[nodiscard]] const Spinner& spinner() const { return m_spinner; }

    /// `HUD_SetWanted(hud, message, player)`: messages 7-9 show the crime message `crimeText` (`CfgCrimeMessage` of the
    /// game state's last crime type), any other clears it. The first show of a wanted spell plays the alarm (interface
    /// cue 2); a text that differs from the one held is copied into the centred announcement, a repeat is not (so the
    /// copy is not restarted). The radar's own wanted flag is never read, so nothing else changes on screen.
    /// @orig 0x001b2520 HUD_SetWanted (unknown)
    /// @orig 0x001aa720 HudCrimePanel_OnMessage (unknown)
    void setWanted(int message, std::string_view crimeText);
    /// Whether the radar's wanted flag is set (radar `+0x1c`): from a show until a clear.
    [[nodiscard]] bool wanted() const { return m_wanted; }

    /// Player 0's radar frame: the wanted and second-timer arcs round the radar disc.
    [[nodiscard]] const CrimePanel& crimePanel() const { return m_crimePanel; }

    /// The crew status list (HUD `+0x10`, docs/research/hud-functions-parts.md#crew-status).
    [[nodiscard]] const CrewStatusList& crewStatus() const { return m_crew; }

    /// The debug menus' values for player `player`'s panel.
    [[nodiscard]] PanelOverrides& overrides(std::size_t player) { return m_overrides.at(player); }
    [[nodiscard]] const PanelOverrides& overrides(std::size_t player) const { return m_overrides.at(player); }

    /// The HUD's standing state now (HudStanding): what network play carries besides each player's PlayerHudState.
    /// @coney-only network play's view of the HUD; the original has none
    [[nodiscard]] HudStanding standing() const;
    /// Takes `standing` as the HUD's own: a guest's HUD taking the host's. A prompt whose text changes restarts as
    /// setActionPrompt() does, a cycle whose switch, timing or icons change restarts from its start, and a radar's tint
    /// that changes blends as setRadarTint() does; the rest is set as it is.
    /// @coney-only network play; the original has none
    void applyStanding(const HudStanding& standing);

    /// The HUD's step at `frame.nowMs`. First the letterbox's own step: a letterbox move arms a restore, and the
    /// second step with the bars out shows the HUD again (RestoreHud), so a cinematic scene's end shows it.
    /// While the letterbox is in or moving both radars are turned off and nothing else steps; otherwise the panels
    /// with their values and pads, the hint box, the messages, the counter panels, the arrow's bob and the radars'
    /// rule (off during a fade, back on after it when `RadarState::scriptOn`).
    /// **Coney's placement**: the letterbox step is the view's screen effects' (`0x0018d910`), run here from
    /// `HudFrame::letterbox`.
    /// @orig 0x001af010 HUD_Update (HUDInterface.cpp)
    void update(const HudFrame& frame);
    /// The game time of the last step.
    [[nodiscard]] std::uint64_t nowMs() const { return m_nowMs; }
    /// The level number of the last step.
    [[nodiscard]] int levelNumber() const { return m_levelNumber; }

    /// Whether a mini-game panel is up for any player: the one place that lists the panels that hide the bottom-left
    /// text (a mash meter or a mug meter).
    /// @coney-only Coney's one list of the panels that hide the text
    [[nodiscard]] bool miniGamePanelShown() const {
        return std::ranges::any_of(m_mash, [](const MashMeter& meter) { return meter.shown(); }) ||
               std::ranges::any_of(m_mug, [](const MugMeter& mug) { return mug.active(); });
    }
    /// Whether the hint box, the prompts and the scroll-in messages are hidden now: a bottom-left announcement or a
    /// mini-game panel shows (and, for the hint box, a scroll-in message).
    [[nodiscard]] bool scrollInHidden() const { return m_announcement.has_value() || miniGamePanelShown(); }
    /// Whether the hint box is hidden now: as scrollInHidden(), or a scroll-in message shows.
    [[nodiscard]] bool hintsHidden() const { return scrollInHidden() || m_scrollIn.showing(); }

    /// Adds the newest step's sprites: nothing while hidden or letterboxed; else the radar, the arrow, the counter
    /// panels, the player panels, the announcements, the scroll-in messages, the hint box and last the action prompt,
    /// each unless hidden by another.
    /// @orig 0x001b1688 HUD_Render (unknown)
    void render(const HudCanvas& canvas) const;

  private:
    // The string a service gives, or an empty one.
    [[nodiscard]] static std::string read(const std::function<std::string(std::uint32_t)>& service, std::uint32_t id);
    // The objective message's header for `slot`: the icon, the HUD colour and the heading string.
    [[nodiscard]] std::string objectiveHeader(int slot) const;
    // Writes the run log's line for an objective line set, cleared or marked: its slot and the text's length.
    static void logObjective(int slot, int mode, std::size_t textLength);
    // The checklist change of setObjective(): the line set, cleared or marked, with the messages and the hint.
    // @orig 0x001dad88 HUD_SetObjective (unknown)
    void applyObjective(int slot, std::string_view text, int mode, bool silent, std::uint32_t ms);
    // The game hints' common gate, less each hint's unlock: the game's hints on and not an Armies of the Night level.
    [[nodiscard]] bool gameHintsOpen() const { return m_gameTutorialText && !isArmiesLevel(m_levelNumber); }
    // `Tutorial_IsHintUnlocked(id)`: the game state's unlock test. **Coney's choice**: with none linked (a network
    // guest's HUD, a test's) every hint reads unlocked.
    [[nodiscard]] bool hintUnlocked(std::uint32_t id) const {
        return !m_gameHints.unlocked || m_gameHints.unlocked(id);
    }
    // Writes the game-hint word back: to the game state when linked, else the HUD's own.
    // @coney-only Coney's link from the HUD to the game state's word, or a word of its own without one
    void storeHintFlags(std::uint64_t word);
    // `HintBox_QueueGameHint(box, id)`: hint `id`'s text (`TSTRING[id]`) queued at priority 2.
    // @orig 0x001ce1e8 HintBox_QueueGameHint (TutorialHUD.cpp)
    void queueGameHint(std::uint32_t id);
    // The radar's step: the view, the zoom's easing, the blips' blinking.
    void updateRadar(const HudFrame& frame);
    // The radar's map disc, its blips and the player's arrow.
    void renderRadar(const HudCanvas& canvas) const;
    // The blips over the disc centred at `centre`.
    void renderBlips(const HudCanvas& canvas, graphics::OverlayPoint centre) const;
    // A guest's HUD takes the radar's blips the host holds (applyStanding()).
    void applyBlips(const std::map<double, RadarBlip>& theirs);
    // The player's arrow at `centre`, turned by his facing from the camera's.
    void renderPlayerArrow(const HudCanvas& canvas, graphics::OverlayPoint centre) const;
    // Player 0's radar frame's arcs round the disc.
    void renderCrimePanel(const HudCanvas& canvas) const;
    // The arrow sprite.
    void renderArrow(const HudCanvas& canvas) const;
    // The scoreboard's rows and the stopwatch (Coney's places and sizes, hud_layout.h).
    void renderScores(const HudCanvas& canvas) const;
    // The players' Warrior command menus, at the centre x the default layout gives one player.
    void renderWarCommands(const HudCanvas& canvas) const;
    // Player 0's action prompt, centred and raised clear of the text below.
    void renderPrompt(const HudCanvas& canvas) const;

    HudServices m_services;
    std::array<PlayerPanel, kPlayers> m_panels{PlayerPanel(0), PlayerPanel(1)};
    Checklist m_checklist;
    ScrollInQueue m_scrollIn;
    HintBox m_hints;
    // On the heap: its widgets cannot move, and the HUD is moved whole when a level resets it.
    std::unique_ptr<Credits> m_credits = std::make_unique<Credits>();
    std::string m_tutorialCallback;
    std::optional<Announcement> m_announcement; // HUD +0xe340
    std::optional<Announcement> m_centred;      // HUD +0xe150
    std::array<std::string, kPlayers> m_prompts;
    std::array<ActionCycle, kPlayers> m_cycles{};
    std::array<WarCommandDisplay, kPlayers> m_warCommands{};
    std::array<MashMeter, kPlayers> m_mash{};
    std::array<StereoHud, kPlayers> m_stereo{};
    std::array<MugMeter, kPlayers> m_mug{};
    std::array<LockPickHud, kPlayers> m_lockPick{};
    std::array<FixedCamIcon, kPlayers> m_fixedCam{};
    ArmiesHud m_armies;
    std::array<TagHud, kPlayers> m_tagPanels{};
    CounterPanels m_counters;
    ScriptedBars m_bars;
    InstructionArrow m_arrow;
    RadarState m_radar;
    GameHintHost m_gameHints; // the game state's word and unlocks (setGameHints())
    std::function<std::optional<anim::Vec3>(double)> m_locate;
    std::function<std::optional<int>(double)> m_brainOf;
    std::function<std::optional<anim::Vec3>(std::uint32_t)> m_locateFollowed;
    std::array<NumIndicator, kNumIndicators> m_indicators{};
    CrewStatusList m_crew;   // HUD +0x10
    CrimePanel m_crimePanel; // HUD +0x177d0: player 0's radar frame
    std::string m_crimeText; // the radar frame's widget +0x450: the crime message it last took
    std::array<TextProgressRow, kTextProgressRows> m_progress{};
    std::array<std::uint32_t, 2> m_progressCounts{}; // 0x00622e44 (slot 0) and 0x00622e40 (slot 1)
    StopWatchDisplay m_stopWatch;
    std::array<PanelOverrides, kPlayers> m_overrides{};
    std::uint64_t m_nowMs = 0;
    std::uint64_t m_ownHintFlags = 0; // the game-hint word when no game state is linked (gameHintFlags())
    std::array<std::uint64_t, kPlayers> m_promptSinceMs{}; // when each prompt's text last changed (game ms)
    int m_levelNumber = 0;
    // The flags and the one-byte fields last, so the fields above pack without padding.
    bool m_visible = true;
    bool m_gameTutorialText = false;
    bool m_clubActionText = false;
    std::array<bool, kPlayers> m_promptTextHidden{}; // the cycle's start hid the text, until it changes
    bool m_letterbox = false;
    // The letterbox's "restore pending" mark (screen effects +0x1f4): armed by a letterbox move, stamped as the bars
    // reach 0, and the next step with the bars out shows the HUD.
    enum class LetterboxRestore : std::uint8_t { Idle, Armed, Stamped };
    LetterboxRestore m_letterboxRestore = LetterboxRestore::Idle;
    bool m_radarsAutoOn = false; // HUD +0x177b0: the radars' automatic return has turned them on
    bool m_radarDotsOn = true;   // radar 0's on flag as its dots last followed it (updateRadar())
    bool m_wanted = false;       // radar +0x1c (HUD +0x15ec)
    Spinner m_spinner;           // HUD +0xe050
};

} // namespace coney::hud
