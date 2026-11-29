// SPDX-License-Identifier: GPL-3.0-or-later
#include "hud/hud.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "core/log.h"
#include "gui/text_layout.h"

namespace coney::hud {

namespace {

// Objective slots and modes.
constexpr int kObjectiveSet = 0;
constexpr int kObjectiveClear = 1;
constexpr int kObjectiveMark = 2;
constexpr int kObjectiveSetMarked = 3;
// The announcement kind that shows the script's own text.
constexpr int kAnnounceCustom = 5;
// The stopwatch's seconds form, in the Armies of the Night levels (`0x0050eb34`, `0x0050eb38`).
constexpr GuiPoint kArmiesStopWatchPlace{0.49F, 0.10F};
// The player's arrow: the widget colour (`0x005fd310`, (178, 178, 178, 255) at run time).
constexpr graphics::Rgba kPlayerBlipColour{178, 178, 178, 255};

// Whether the action prompt's base y `base` takes the raise: ActionPrompt_Update adds it only to the bases 0.86, 0.78,
// 1.0 and 0.8 (docs/research/hud-messages.md#action-prompts); the clubhouse's 0.125 takes none.
// @orig 0x0019f528 ActionPrompt_Update (unknown)
bool promptBaseRaised(float base) {
    constexpr std::array<float, 4> kRaisedBases{0.86F, 0.78F, 1.0F, 0.8F};
    return std::ranges::find(kRaisedBases, base) != kRaisedBases.end();
}

// The radars a player argument names: 0 or 1 one, anything else (2, the default) both: the two functions' choice of
// radar. **Coney's choice**: a value other than 0, 1 or 2 means both, where the original hands it on unchecked as an
// index into its two radars, a read past them that Coney does not reproduce.
// @orig 0x001b4328 HUD_RadarOn (unknown)
// @orig 0x001b43a8 HUD_RadarOff (unknown)
std::array<bool, kPlayers> radarsOf(int player) {
    if (player == 0) {
        return {true, false};
    }
    if (player == 1) {
        return {false, true};
    }
    return {true, true};
}

} // namespace

// The arrow's place step: the direction (sin angle, -cos angle) / 20 / frames times the bob's counter, added to its
// base (the counter's stepping is Hud::update's). **Coney's stand-in** (#1018): the frames are fixed at the default
// 10; `HUDSetInstArrowAnimSpeed`'s value is kept but not used.
// @orig 0x001b7330 InstArrow_Update (unknown)
GuiPoint InstructionArrow::offset() const {
    return GuiPoint{step * std::sin(angle) / kArrowBobDivisor, -step * std::cos(angle) / kArrowBobDivisor};
}

void applyPlayerHud(HudFrame& frame, std::size_t slot, const PlayerHudState& state) {
    frame.players.at(slot) = state.panel;
    frame.knockedOut.at(slot) = state.knockedOut;
    frame.cameraIgnoresStick.at(slot) = state.cameraIgnoresStick;
}

Hud::Hud(HudServices services) : m_services(std::move(services)), m_hints(m_services.sound) {}

// @coney-only the lookup through the HUD's string services, which may be absent in a test
std::string Hud::read(const std::function<std::string(std::uint32_t)>& service, std::uint32_t id) {
    return service ? service(id) : std::string{};
}

int Hud::attachPlayer(int slot, int type) {
    if (slot < 0 || static_cast<std::size_t>(slot) >= kPlayers) {
        return -1;
    }
    PlayerPanel& target = m_panels.at(static_cast<std::size_t>(slot));
    if (!target.attach(type)) {
        return -1;
    }
    // The first attach inits the panel (interface `+0x14`), which in an Armies level turns its join message off.
    m_armies.panelAttached(static_cast<std::size_t>(slot));
    if (!m_visible) {
        target.hide();
    }
    return slot;
}

void Hud::levelSetUp() {
    // Not ported, from HUD_InitLevel: the mission item icons, the status column, the HudLabel widget, the six menus'
    // level hook and the virtual pads (#662); the split-screen dividers (#549); in an Armies level the ANHud panels'
    // parts (#662) and the boss picture (#570). The crew list's CrewStatus_Setup is its default layout (kCrewLayout).
    m_radar.scriptOn = true;
    // The Armies of the Night parts: no credits, the GO sign off and placed for the language, both join messages on
    // until their panel's first attach (docs/research/armies.md#the-join-messages).
    m_armies.levelSetUp(m_services.language ? m_services.language() : Language::English);
    // **Coney's stand-in** for HUD_Render's fade branch, which hides the spinner the memory-card screen left on at
    // the level's first fully faded frame (docs/research/hud.md#hud-spinner): a level's set-up hides it.
    m_spinner.set(false);
    // The fixed-camera icons are set up active (HUD_InitLevel); only `HUDEnableFixedCamIcon(false)` turns them off.
    for (FixedCamIcon& icon : m_fixedCam) {
        icon.setEnabled(true);
    }
    hideAll();
}

void Hud::levelShutDown() {
    // HUD_ShutdownLevel runs every part's shutdown (the hint box's clears its text, both lists and the tutorial
    // callback; the panels lose their attachment); a fresh HUD is that, less what is not the level's.
    Hud fresh(std::move(m_services));
    fresh.m_nowMs = m_nowMs;
    fresh.m_levelNumber = m_levelNumber;
    // W_GameState's switches, which Coney keeps here: the game state outlives the level.
    fresh.m_gameTutorialText = m_gameTutorialText;
    fresh.m_ownHintFlags = m_ownHintFlags;
    // Shown or hidden and the spinner are the screen's, not the level's: the next set-up hides both.
    fresh.m_visible = m_visible;
    fresh.m_spinner = m_spinner;
    *this = std::move(fresh);
}

void Hud::hideAll() {
    // **Coney stand-in** (#662): the Armies of the Night exception (game state +0x14c, not ported) is not checked.
    for (PlayerPanel& panel : m_panels) {
        panel.hide();
    }
    // The radars keep their "on" flags; render() draws none of them while the HUD is hidden. Radar 0's dots are
    // hidden until a RestoreHud or a radar turned on shows them again (Radar_HideAllBlips).
    hideAllRadarDots(m_radar);
    m_visible = false;
}

void Hud::showAll() {
    // A panel shows only when attached and allowed to (PlayerPanel::show); a radar that is off stays off.
    for (PlayerPanel& panel : m_panels) {
        panel.show();
    }
    // Radar_Show: radar 0's dots, when it is on.
    showRadarDots(m_radar);
    m_visible = true;
}

void Hud::hidePlayers() {
    for (PlayerPanel& panel : m_panels) {
        panel.setMayShow(false);
        panel.hide();
    }
}

void Hud::showPlayers() {
    for (PlayerPanel& panel : m_panels) {
        panel.setMayShow(true);
        panel.show();
    }
}

// HUD_SetObjective's header step: the slot's icon, the HUD colour and the heading string.
// @orig 0x001dad88 HUD_SetObjective (unknown)
std::string Hud::objectiveHeader(int slot) const {
    // The objective icon (yellow for slot 0 at 0.8, blue for slot 1), the HUD colour, the heading string. The icon
    // tags are rectangles of the money font (<YOBJ> 28, <BOBJ> 22), so each sits inside <MONEYFONT>; outside it the tag
    // is its plain character and the header read "ANew Objective" (issue #235).
    // Stand-in: the page does not say how the original assembles this string. That the icon is drawn from the money
    // font follows from how the tags draw (docs/research/gui.md#moneyfont); wrapping just the icon, with the <SIZE>
    // outside, is Coney's choice (open question in docs/research/hud-messages.md#objectives-hudsetobjective).
    const std::size_t index = slot == 1 ? 1 : 0;
    const std::string icon =
        index == 0 ? "<SIZE 0.8><MONEYFONT><YOBJ></MONEYFONT></SIZE>" : "<MONEYFONT><BOBJ></MONEYFONT>";
    const std::string colour =
        m_services.hudColour ? m_services.hudColour(kObjectiveHeaderColours.at(index)) : std::string{};
    return icon + colour + read(m_services.hudString, kObjectiveHeaderStrings.at(index));
}

// The run log's line for an objective line set, cleared or marked: its slot and the text's length, never the text (a
// line is the game's own words, which a log never holds).
// @coney-only a line for the run log (docs/guides/run-log.md#events)
void Hud::logObjective(int slot, int mode, std::size_t textLength) {
    std::string_view what;
    switch (mode) {
    case kObjectiveSet:
        what = "set";
        break;
    case kObjectiveClear:
        what = "cleared";
        break;
    case kObjectiveMark:
        what = "marked";
        break;
    case kObjectiveSetMarked:
        what = "set and marked";
        break;
    default:
        return; // a mode the checklist ignores
    }
    logging::info(logging::Category::World,
                  std::format("objective: {} line {} ({} characters of text)", what, slot, textLength));
}

// The change, noted in the run log first (a slot the checklist does not have is no change and writes nothing).
// @coney-only the run log's line around the original's call
void Hud::setObjective(int slot, std::string_view text, int mode, bool silent, std::uint32_t ms) {
    if (slot >= 0 && static_cast<std::size_t>(slot) < m_checklist.slots.size()) {
        logObjective(slot, mode, text.size());
    }
    applyObjective(slot, text, mode, silent, ms);
}

void Hud::applyObjective(int slot, std::string_view text, int mode, bool silent, std::uint32_t ms) {
    if (slot < 0 || static_cast<std::size_t>(slot) >= m_checklist.slots.size()) {
        return;
    }
    std::optional<ChecklistLine>& line = m_checklist.slots.at(static_cast<std::size_t>(slot));
    // Not ported (#662): a text that starts with a tag other than <AUTOINDENT takes Objective_GetIconPrefix's prefix
    // instead of the standard header.
    switch (mode) {
    case kObjectiveSet:
        line = ChecklistLine{std::string(text), false};
        if (!silent && slot < 2) {
            m_scrollIn.queue(ScrollInMessage{objectiveHeader(slot) + "<CR>" + std::string(text), kObjectiveMessagePlace,
                                             ms, kCueObjective});
        }
        // The first bonus objective (slot 1, not silent) with the game's hints on queues hint 0x15 once, through bit
        // 18 of the game-hint word; a silent set returns before the test.
        if (slot == 1 && !silent && gameHintsOpen() && hintUnlocked(kFirstObjectiveHint) &&
            (gameHintFlags() & kFirstObjectiveHintFlag) == 0) {
            queueGameHint(kFirstObjectiveHint);
            storeHintFlags(gameHintFlags() | kFirstObjectiveHintFlag);
        }
        break;
    case kObjectiveClear:
        line.reset();
        break;
    case kObjectiveMark:
        if (!line) {
            line = ChecklistLine{std::string(text), false};
        }
        line->marked = true;
        // Two messages: the heading, then the text. Stand-in (#662): the original rebuilds the mode-0 header for slot
        // 0 or 1 and flushes it and the bare text from the scroll-in queue, and for slot 1 shows the Bonus complete
        // announcement once per player.
        m_scrollIn.queue(ScrollInMessage{objectiveHeader(slot), kObjectiveMessagePlace, ms, kCueObjective});
        m_scrollIn.queue(ScrollInMessage{std::string(text), kObjectiveMessagePlace, ms, std::nullopt});
        break;
    case kObjectiveSetMarked:
        line = ChecklistLine{std::string(text), true};
        break;
    default:
        break;
    }
}

void Hud::storeHintFlags(std::uint64_t word) {
    if (m_gameHints.store) {
        m_gameHints.store(word);
    } else {
        m_ownHintFlags = word;
    }
}

void Hud::queueGameHint(std::uint32_t id) { m_hints.queue(read(m_services.tutorialString, id), kGameHintPriority); }

void Hud::tagSprayStarted() {
    // The common gate first, then the count of finished tags (bits 19-20), then the level's number.
    if (!gameHintsOpen() || !hintUnlocked(kTagHint)) {
        return;
    }
    const auto counted = static_cast<unsigned>((gameHintFlags() >> kTagHintCountShift) & kHintCountMask);
    if (counted < kTagHintLimit && m_levelNumber == kTagHintLevel) {
        queueGameHint(kTagHint);
    }
}

void Hud::tagEnded(bool finished) {
    const std::uint64_t word = gameHintFlags();
    const auto counted = static_cast<unsigned>((word >> kTagHintCountShift) & kHintCountMask);
    if (counted >= kTagHintLimit || m_levelNumber != kTagHintLevel) {
        return;
    }
    // HintBox_WithdrawGameHint: the withdraw needs no gate; only a finished tag behind the gate counts.
    m_hints.withdraw(read(m_services.tutorialString, kTagHint));
    if (gameHintsOpen() && hintUnlocked(kTagHint) && finished) {
        const std::uint64_t field = kHintCountMask << kTagHintCountShift;
        storeHintFlags((word & ~field) | ((std::uint64_t{counted + 1} & kHintCountMask) << kTagHintCountShift));
    }
}

void Hud::playerKnockedDown() {
    // The original's order: the count (bits 30-31), the hint box's text (0x006092b8), the switch and the Armies level,
    // then each hint's own unlock.
    const std::uint64_t word = gameHintFlags();
    const auto given = static_cast<unsigned>((word >> kKnockDownCountShift) & kHintCountMask);
    if (given >= kKnockDownHintStop || m_hints.showing().has_value() || !gameHintsOpen()) {
        return;
    }
    std::uint32_t hint = 0;
    if (given < kKnockDownFirstLimit && hintUnlocked(kKnockDownHint)) {
        hint = kKnockDownHint;
    } else if (given == kKnockDownFirstLimit && hintUnlocked(kKnockDownLastHint)) {
        hint = kKnockDownLastHint;
    } else {
        return;
    }
    // The count goes up before the hint is queued.
    const std::uint64_t field = kHintCountMask << kKnockDownCountShift;
    storeHintFlags((word & ~field) | ((std::uint64_t{given + 1} & kHintCountMask) << kKnockDownCountShift));
    queueGameHint(hint);
}

// Clears the current objectives: Coney's checklist slot 0.
// @orig 0x001db248 HUD_RemoveAllGoalText (unknown)
void Hud::removeGoalText() { m_checklist.slots.at(0).reset(); }

void Hud::setAnnouncement(int kind, std::string_view text, bool flag) {
    Announcement announcement;
    announcement.startMs = m_nowMs;
    announcement.flag = flag;
    if (kind == kAnnounceCustom) {
        announcement.text = std::string(text);
        announcement.displayMs = markupTimesOf(announcement.text).displayMs;
        m_centred = std::move(announcement);
        return;
    }
    // The built-in messages: Coney takes them from GSTRING.ANNOUNCE by kind (inferred from the five entries).
    announcement.text = read(m_services.announceString, static_cast<std::uint32_t>(kind));
    announcement.displayMs = markupTimesOf(announcement.text).displayMs;
    m_services.sound.playCue(kCueAnnounce);
    m_announcement = std::move(announcement);
}

void Hud::setWanted(int message, std::string_view crimeText) {
    constexpr int kFirstShow = 7;
    constexpr int kLastShow = 9;
    if (message < kFirstShow || message > kLastShow) {
        // Any other message clears the flag and the frame's text, so the next crime sounds the alarm again; the
        // centred copy stays for its own display time.
        m_wanted = false;
        m_crimeText.clear();
        return;
    }
    // The alarm once per wanted spell.
    if (!m_wanted) {
        m_wanted = true;
        m_services.sound.playCue(kCueWanted);
    }
    // A new text goes to the frame's widget and is copied into the centred announcement; the same text changes nothing.
    if (crimeText != m_crimeText) {
        m_crimeText = std::string(crimeText);
        setAnnouncement(kAnnounceCustom, crimeText, false);
    }
}

void ActionCycle::step() {
    // The word swaps on every multiple of framesPerIcon, the first update included; the blink halves are blinkFrames
    // long.
    if (framesPerIcon > 0 && counter % framesPerIcon == 0) {
        second = !second;
    }
    iconOn = blinkFrames == 0 || (counter / blinkFrames) % 2 == 0;
    ++counter;
}

float Hud::promptRaise(const gui::FontLookup& fonts) const {
    // Over the hint box while it shows (and no scroll-in message does), else over the scroll-in message, if any.
    if (m_hints.showing() && !m_scrollIn.showing()) {
        return kPromptRaiseOverHint - m_hints.boxHeight(fonts);
    }
    return kPromptRaiseOverMessage - m_scrollIn.showingHeight(fonts);
}

void Hud::enableArrow(bool on, float x, float y, float angle) {
    m_arrow.on = on;
    if (on) {
        m_arrow.place = GuiPoint{x, y};
        m_arrow.angle = angle;
        m_arrow.step = 0.0F;
        m_arrow.rising = true;
    }
}

void Hud::radarOn(int player) {
    const std::array<bool, kPlayers> which = radarsOf(player);
    for (std::size_t i = 0; i < kPlayers; ++i) {
        if (which.at(i)) {
            m_radar.on.at(i) = true;
        }
    }
    // HUD_RadarEnable also marks the automatic return as done (+0x177b0), so the next step turns no other radar on.
    m_radarsAutoOn = true;
    // HUD_RadarEnable's Radar_Show, after the on flag: radar 0's dots.
    if (which.at(0)) {
        showRadarDots(m_radar);
        m_radarDotsOn = true;
    }
    m_radar.scriptOn = true;
}

void Hud::radarOff(int player) {
    const std::array<bool, kPlayers> which = radarsOf(player);
    // HUD_RadarDisable's Radar_Hide, before the on flag goes: radar 0's dots.
    if (which.at(0)) {
        hideRadarDots(m_radar, m_radar.on.at(0));
        m_radarDotsOn = false;
    }
    for (std::size_t i = 0; i < kPlayers; ++i) {
        if (which.at(i)) {
            m_radar.on.at(i) = false;
        }
    }
    // HUD_RadarDisable clears the automatic return's mark (+0x177b0).
    m_radarsAutoOn = false;
    m_radar.scriptOn = false;
}

// Radar_Render's colour table (`0x0050e9e8`) read by the disc's state.
// @orig 0x001c60b0 Radar_Render (RadarHUD.cpp)
graphics::Rgba radarTintColour(RadarTint tint) { return tint == RadarTint::Blue ? kRadarBlueColour : kRadarDiscColour; }

void Hud::setRadarTint(std::size_t player, RadarTint tint) {
    if (player >= kPlayers || m_radar.tint.at(player) == tint || (tint == RadarTint::Blue && !m_visible)) {
        return;
    }
    // A change blends from the old tint's colour, as the original keeps only the two states and the time.
    m_radar.previousTint.at(player) = m_radar.tint.at(player);
    m_radar.tint.at(player) = tint;
    m_radar.tintChangedMs.at(player) = m_nowMs;
}

// Radar_Render's disc colour: within 500 ms of a change of state, the blend from the previous state's colour.
// @orig 0x001c60b0 Radar_Render (RadarHUD.cpp)
graphics::Rgba Hud::radarColour(std::size_t player) const {
    const graphics::Rgba from = radarTintColour(m_radar.previousTint.at(player));
    const graphics::Rgba to = radarTintColour(m_radar.tint.at(player));
    const std::uint64_t since = m_nowMs - std::min(m_nowMs, m_radar.tintChangedMs.at(player));
    const float share = std::min(1.0F, static_cast<float>(since) / static_cast<float>(kRadarTintBlendMs));
    // Each channel moved `share` of the way, rounded.
    const auto mix = [share](std::uint8_t a, std::uint8_t b) {
        return static_cast<std::uint8_t>(
            std::lround(static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * share));
    };
    return graphics::Rgba{mix(from.r, to.r), mix(from.g, to.g), mix(from.b, to.b), mix(from.a, to.a)};
}

void Hud::setNumIndicator(int player, bool on, int gang) {
    if (player < 0 || player >= static_cast<int>(kNumIndicators)) {
        return;
    }
    // No gang forces it off.
    NumIndicator& indicator = m_indicators.at(static_cast<std::size_t>(player));
    indicator.on = on && gang != -1;
    indicator.gang = gang;
}

void Hud::enableTextProgress(bool on, std::span<const std::string> labels, std::uint32_t count, std::uint32_t slot) {
    const std::size_t rows = std::min<std::size_t>(count, kTextProgressRows);
    m_progressCounts.at(slot == 1 ? 1 : 0) = static_cast<std::uint32_t>(rows);
    if (!on) {
        m_progress.fill(TextProgressRow{});
        return;
    }
    for (std::size_t i = 0; i < rows; ++i) {
        TextProgressRow& row = m_progress.at(i);
        if (!row.active) {
            row = TextProgressRow{.active = true,
                                  .label = i < labels.size() ? labels[i] : std::string{},
                                  .score = 0,
                                  .colour = graphics::kWhite};
        }
    }
}

void Hud::setTextProgress(std::string_view label, std::uint32_t value, graphics::Rgba colour, std::uint32_t slot) {
    const auto found = std::ranges::find_if(
        m_progress, [label](const TextProgressRow& row) { return row.active && row.label == label; });
    if (found == m_progress.end()) {
        return;
    }
    found->score = value;
    found->colour = colour;
    // A selection sort of the first rows, highest score first; only a strictly higher score moves up.
    const std::size_t rows = std::min<std::size_t>(m_progressCounts.at(slot == 1 ? 1 : 0), kTextProgressRows);
    for (std::size_t i = 0; i < rows; ++i) {
        std::size_t best = i;
        for (std::size_t j = i + 1; j < rows; ++j) {
            if (m_progress.at(j).score > m_progress.at(best).score) {
                best = j;
            }
        }
        if (best != i) {
            std::swap(m_progress.at(i), m_progress.at(best));
        }
    }
}

void Hud::update(const HudFrame& frame) {
    // Not ported, from HUD_Update: two menus' countdown (+0x20ac, #682) and the Rumble intro screen (#661).
    m_nowMs = frame.nowMs;
    m_levelNumber = frame.levelNumber;
    // The crew status list's additions are Humans_Update's, not the HUD step's: HUD_TagAddHuman for each member of
    // player 1's gang every update, whatever the letterbox and the level
    // (docs/research/hud-functions-parts.md#crew-status).
    if (const int gang = frame.crew.playerGangs.at(0); gang >= 0) {
        const CrewTexts texts{.hudString = m_services.hudString, .hudColour = m_services.hudColour};
        for (const CrewMember& member : frame.crew.humans) {
            if (member.gang == gang) {
                m_crew.add(member, frame.crew, texts, frame.nowMs);
            }
        }
    }
    // The credits scroll in the overlay pass, whatever the HUD's visibility and the letterbox.
    m_credits->update();
    // 0. The letterbox's step: a move (in or out) arms the restore, the first step with the bars out stamps it, the
    // next shows both panels and the HUD (docs/research/hud.md#who-shows-the-hud-again).
    m_letterbox = frame.letterbox;
    if (frame.letterbox) {
        m_letterboxRestore = LetterboxRestore::Armed;
    } else if (m_letterboxRestore == LetterboxRestore::Armed) {
        m_letterboxRestore = LetterboxRestore::Stamped;
    } else if (m_letterboxRestore == LetterboxRestore::Stamped) {
        m_letterboxRestore = LetterboxRestore::Idle;
        showAll();
    }
    // While the bars are in or moving (or a fade runs) both radars go off; nothing else steps under the bars
    // (docs/research/hud.md#radars-across-a-scene).
    if (frame.screenFading || frame.letterbox) {
        m_radar.on = {false, false};
        m_radarsAutoOn = false;
    } else if (m_radar.scriptOn && !m_radarsAutoOn) {
        // Their automatic return once the bars and the fade are done, when the last radar call was "on".
        m_radar.on = {true, true};
        m_radarsAutoOn = true;
    }
    if (frame.letterbox) {
        return;
    }
    updateRadar(frame);
    // The Armies of the Night parts (GoSign_Update, the ANHud join messages and the knock-outs that drop a panel), in
    // those levels only.
    m_armies.update(frame.nowMs, frame.levelNumber, {m_panels.at(0).attached(), m_panels.at(1).attached()},
                    frame.knockedOut);
    // 1. The player panels, with their values and pads.
    for (std::size_t i = 0; i < kPlayers; ++i) {
        PanelValues values = frame.players.at(i);
        const PanelOverrides& overrides = m_overrides.at(i);
        values.rage = overrides.rage.value_or(values.rage);
        values.score = overrides.score.value_or(values.score);
        values.money = overrides.money.value_or(values.money);
        values.items = overrides.items.value_or(values.items);
        values.promptWakes = promptWakesPanel(m_prompts.at(i));
        m_panels.at(i).update(values, frame.pads.at(i), frame.nowMs, m_services.sound);
        m_stereo.at(i).update(frame.nowMs);
        m_mug.at(i).update();
        m_fixedCam.at(i).update(frame.cameraIgnoresStick.at(i), frame.pads.at(i), frame.nowMs);
        if (m_cycles.at(i).on) {
            m_cycles.at(i).step();
        }
    }
    // The gang-count indicators recount their gang's living members while on (NumIndicator_Update); players 0 and
    // 1's are their panels' tallies (PlayerHUD_Update).
    for (NumIndicator& indicator : m_indicators) {
        if (indicator.on) {
            indicator.count =
                frame.gangLiving ? static_cast<std::uint32_t>(std::max(0, frame.gangLiving(indicator.gang))) : 0U;
        }
    }
    for (std::size_t i = 0; i < kPlayers; ++i) {
        m_panels.at(i).setTally(m_indicators.at(i).on, m_indicators.at(i).count);
    }
    // Player 0's radar frame follows his gang's two timers (HudCrimePanel_Update).
    {
        const std::array<float, 2> timers =
            m_services.wantedTimers ? m_services.wantedTimers(0, frame.nowMs) : std::array<float, 2>{};
        m_crimePanel.update(timers[0], timers[1]);
    }
    // 2. The messages and the counter panels on their game-time clocks (the hint box steps in updateHints()); an
    // announcement ends when its `<DISPLAYTIME>` has passed.
    m_scrollIn.update(frame.nowMs, m_services.sound);
    m_counters.update(frame.nowMs);
    // The crew status list, below level 100 only (the level record's +0x04, HUD_Update's test at 0x001b02d4).
    if (frame.levelNumber < kArcadeLevelStart) {
        m_crew.update(frame.crew);
    }
    for (std::optional<Announcement>* announcement : {&m_announcement, &m_centred}) {
        if (*announcement && (*announcement)->displayMs &&
            frame.nowMs - (*announcement)->startMs >= *(*announcement)->displayMs) {
            announcement->reset();
        }
    }
    // 3. The arrow's bob: up by 2 a frame to the top, back down by 0.5. **Coney's stand-in** (#1018): the step moves
    // before the draw, so the arrow runs one frame ahead of the original's, which places it and then steps.
    if (m_arrow.on) {
        if (m_arrow.rising) {
            m_arrow.step += kArrowStepUp;
            if (m_arrow.step >= kArrowStepMax) {
                m_arrow.step = kArrowStepMax;
                m_arrow.rising = false;
            }
        } else {
            m_arrow.step -= kArrowStepDown;
            if (m_arrow.step <= 0.0F) {
                m_arrow.step = 0.0F;
                m_arrow.rising = true;
            }
        }
    }
}

void Hud::markRadarBlip(double handle) {
    const auto found = m_radar.blips.find(handle);
    if (found != m_radar.blips.end()) {
        hud::markRadarBlip(found->second);
    }
}

void Hud::setRadarRange(float near, float far) {
    m_radar.rest = near;
    m_radar.fast = far;
    m_radar.zoom = near;
}

// The radar's step: Radar_Update's copy of the player's place and the camera and, while radar 0 is on, its blip loop
// with the police hint and hint 22 it may give; Radar_Render's easing of the zoom, which Coney steps here with the
// rest.
// @orig 0x001c5210 Radar_Update (RadarHUD.cpp)
// @orig 0x001c60b0 Radar_Render (RadarHUD.cpp)
void Hud::updateRadar(const HudFrame& frame) {
    // The view and the zoom's easing by the game time since the last step.
    const std::uint64_t elapsed =
        m_radar.lastMs != 0 && frame.nowMs > m_radar.lastMs ? frame.nowMs - m_radar.lastMs : 0;
    m_radar.lastMs = frame.nowMs;
    if (frame.radar.known) {
        m_radar.view = frame.radar;
        m_radar.zoom = radarZoomStep(m_radar, frame.radar.speed, static_cast<std::uint32_t>(elapsed));
    }
    // HUD_Update's own switching of the radars (HUD_RadarDisable under a fade or the bars, HUD_RadarEnable after
    // them) hides and shows radar 0's dots as well. **Coney's placement**: Hud::update changes only the on flags, so
    // the dots follow here, at the radar's next step; under the bars there is none, so the first step after them
    // (the restore just stamped) does the hide the bars did.
    if (m_letterboxRestore == LetterboxRestore::Stamped && m_radarDotsOn) {
        hideRadarDots(m_radar, true);
        m_radarDotsOn = false;
    }
    if (m_radar.on.at(0) != m_radarDotsOn) {
        if (m_radar.on.at(0)) {
            showRadarDots(m_radar);
        } else {
            hideRadarDots(m_radar, true);
        }
        m_radarDotsOn = m_radar.on.at(0);
    }
    // Coney's blinking clock (radarBlipShown()).
    ++m_radar.updates;
    // Radar_Update's blips, only while the radar is on.
    if (!m_radar.on.at(0) || !m_radar.view.known) {
        return;
    }
    RadarStepContext context;
    context.locate = m_locate;
    context.brainType = m_brainOf;
    context.locateFollowed = m_locateFollowed;
    // The police hint's own conditions: the game's hints on, not an Armies of the Night level, hint 8 unlocked, not
    // given yet (bit 9 of the game-hint word), not levels 80 and 99.
    context.policeHintAllowed =
        gameHintsOpen() && hintUnlocked(kRadarPoliceHint) && (gameHintFlags() & kPoliceHintFlag) == 0 &&
        m_levelNumber != kRadarNoPoliceHintLevels[0] && m_levelNumber != kRadarNoPoliceHintLevels[1];
    // Hint 22's: the common gate with its unlock, not given yet (bit 28).
    context.heightHintAllowed =
        gameHintsOpen() && hintUnlocked(kHeightHint) && (gameHintFlags() & kHeightHintFlag) == 0;
    // Each hint the blips gave, in the order they gave it, with its flag set after it is queued.
    for (const std::uint32_t hint : stepRadarBlips(m_radar, context)) {
        queueGameHint(hint);
        storeHintFlags(gameHintFlags() | (hint == kHeightHint ? kHeightHintFlag : kPoliceHintFlag));
    }
}

// Radar_Render's gate and place: the disc only while the radar is on and the map is there, at the disc's centre.
// @orig 0x001c60b0 Radar_Render (RadarHUD.cpp)
void Hud::renderRadar(const HudCanvas& canvas) const {
    if (!m_radar.on.at(0) || !m_radar.view.known) {
        return;
    }
    // The disc's centre in overlay-camera space at depth 1.0; R = 0.9 × 0.19 × w / 2 of the overlay view's width,
    // stretched by the default video mode. **Coney's choice** (#890): w is the default mode's measured 1.33
    // (kRadarViewWidth), not read from the active camera, and only the default video mode's stretch is laid out (the
    // 16:9 and progressive modes' factors are not ported).
    const graphics::OverlayPoint centre{kRadarX, kRadarY, kRadarDepth};
    if (canvas.radarMap != nullptr && m_radar.map.usable()) {
        addRadarDisc(*canvas.radarMap, centre, kRadarRadius * kRadarStretchX, kRadarRadius * kRadarStretchY, m_radar,
                     radarColour(0));
    }
    renderBlips(canvas, centre);
    renderPlayerArrow(canvas, centre);
}

// @coney-only drawing glue: hands the crime panel's own render the disc's centre and Coney's shape batch
void Hud::renderCrimePanel(const HudCanvas& canvas) const {
    // The arcs share the disc's centre, untextured, among the 2D shapes.
    if (canvas.shapes != nullptr) {
        m_crimePanel.render(*canvas.shapes, graphics::OverlayPoint{kRadarX, kRadarY, kRadarDepth});
    }
}

// Radar_Update's blips as the step left them: each shown dot at its place on the disc, the batches in depth order
// (the top batch of icons 25 and 26 last); Coney draws the dots here, where the original moves its dot widgets for
// the sprite pass.
// @orig 0x001c5210 Radar_Update (RadarHUD.cpp)
void Hud::renderBlips(const HudCanvas& canvas, graphics::OverlayPoint centre) const {
    if (canvas.parts == nullptr) {
        return;
    }
    const graphics::SpriteSheet& sheet = canvas.parts->sheet();
    // Each shown blip with its place copied out, so the draw loop reads no optional.
    struct ShownBlip {
        const RadarBlip* blip;
        anim::Vec3 place;
    };
    std::vector<ShownBlip> shown;
    for (const auto& [handle, blip] : m_radar.blips) {
        if (blip.place.has_value() && blip.dotShown && radarBlipShown(blip, m_radar.updates) && blip.icon >= 0 &&
            static_cast<std::size_t>(blip.icon) < sheet.page.rects.size()) {
            shown.push_back(ShownBlip{&blip, *blip.place});
        }
    }
    // A deeper batch draws over a shallower one; within a batch, in Coney's blip order.
    std::ranges::stable_sort(shown, {}, [](const ShownBlip& entry) { return entry.blip->depth; });
    for (const auto& [blip, place] : shown) {
        const RadarOffset offset = radarBlipOffset(m_radar.view, m_radar.zoom, place);
        const graphics::UvRect uv = sheet.page.rect(static_cast<std::size_t>(blip->icon));
        const float texWidth = sheet.texture ? static_cast<float>(sheet.texture->width()) : 0.0F;
        const float texHeight = sheet.texture ? static_cast<float>(sheet.texture->height()) : 0.0F;
        const std::array<float, 2> size = radarDotSize(uv, texWidth, texHeight, blip->scale);
        canvas.parts->addSprite(
            graphics::Sprite{graphics::OverlayPoint{centre.x + offset.x, centre.y + offset.y, centre.z}, size[0],
                             size[1], uv, blip->colour});
    }
}

// Radar_Update's player arrow (the type-9 blip): at the disc's centre, 0.03 wide, turned by the player's heading
// minus the camera's (icons 25 and 26 0.035 and upright, radarPlayerArrowLook()).
// @orig 0x001c5210 Radar_Update (RadarHUD.cpp)
void Hud::renderPlayerArrow(const HudCanvas& canvas, graphics::OverlayPoint centre) const {
    const auto icon = static_cast<std::size_t>(std::max(0, m_radar.playerIcon));
    if (canvas.parts == nullptr || icon >= canvas.parts->sheet().page.rects.size()) {
        return;
    }
    const RadarArrowLook look = radarPlayerArrowLook(m_radar.playerIcon);
    // The widget, 0.03 overlay units wide and as tall as its rectangle's texels make it (inferred: the size set is the
    // width), at the overlay's depth 1.
    const graphics::SpriteSheet& sheet = canvas.parts->sheet();
    const graphics::UvRect uv = sheet.page.rect(icon);
    const float texWidth = sheet.texture ? static_cast<float>(sheet.texture->width()) : 1.0F;
    const float texHeight = sheet.texture ? static_cast<float>(sheet.texture->height()) : 1.0F;
    const float texelsWide = std::abs(uv.u1 - uv.u0) * texWidth;
    const float halfWidth = look.size / 2.0F;
    const float halfHeight =
        texelsWide > 0.0F ? halfWidth * std::abs(uv.v1 - uv.v0) * texHeight / texelsWide : halfWidth;
    // Turned by the player's heading minus the camera's (a turn to the left turns it counter-clockwise on screen),
    // drawn as two triangles: the rotated sprite format is not built.
    const float angle = look.turned ? m_radar.view.heading - m_radar.view.cameraHeading : 0.0F;
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    const auto corner = [&](float x, float y, float u, float v) {
        return graphics::OverlayVertex{
            graphics::OverlayPoint{centre.x + (x * c) - (y * s), centre.y + (x * s) + (y * c), centre.z}, u, v,
            kPlayerBlipColour};
    };
    const graphics::OverlayVertex topLeft = corner(-halfWidth, halfHeight, uv.u0, uv.v0);
    const graphics::OverlayVertex topRight = corner(halfWidth, halfHeight, uv.u1, uv.v0);
    const graphics::OverlayVertex bottomRight = corner(halfWidth, -halfHeight, uv.u1, uv.v1);
    const graphics::OverlayVertex bottomLeft = corner(-halfWidth, -halfHeight, uv.u0, uv.v1);
    canvas.parts->addTriangle(topLeft, topRight, bottomRight);
    canvas.parts->addTriangle(topLeft, bottomRight, bottomLeft);
}

// @coney-only drawing glue: the instruction arrow widget's sprite, which the original's sprite pass draws
void Hud::renderArrow(const HudCanvas& canvas) const {
    if (!m_arrow.on || canvas.minigames == nullptr || kArrowRect >= canvas.minigames->sheet().page.rects.size()) {
        return;
    }
    const graphics::UvRect uv = canvas.minigames->sheet().page.rect(kArrowRect);
    // A turned sprite (the rotated format 1), bobbing along its direction.
    const GuiPoint bob = m_arrow.offset();
    const float width = squareTexelWidth(canvas.minigames->sheet(), uv, kArrowSize);
    canvas.minigames->addSprite(
        guiSprite(m_arrow.place.x + bob.x, m_arrow.place.y + bob.y, width, kArrowSize, uv, kArrowColour),
        m_arrow.angle);
}

// The scoreboard rows' text and the stopwatch's two forms (minutes:seconds, or the Armies of the Night seconds).
// @orig 0x001ccf10 TextProgressHud_Compose (unknown)
// @orig 0x001cd5e8 StopWatchHud_UpdateMinutes (unknown)
// @orig 0x001cd748 StopWatchHud_UpdateSeconds (unknown)
void Hud::renderScores(const HudCanvas& canvas) const {
    const graphics::FontMetrics metrics = metricsOfHeight(kScoreRowHeight);
    for (std::size_t i = 0; i < kTextProgressRows; ++i) {
        const TextProgressRow& row = m_progress.at(i);
        if (!row.active) {
            continue;
        }
        // **Coney's choice** (#1018): the label and the score are two texts of the text font at Coney's places, where
        // the original composes one `<SIZE 0.8>label: score` markup text: its places and font are not on the
        // research page yet (hud_layout.h, kScoreRowsPlace).
        const float y = kScoreRowsPlace.y + (static_cast<float>(i) * kScoreRowStep);
        drawPlainText(canvas, gui::kTextFontSlot, row.label, kScoreRowsPlace.x, y, metrics, row.colour);
        drawPlainText(canvas, gui::kTextFontSlot, std::to_string(row.score), kScoreRowsPlace.x + kScoreValueOffset, y,
                      metrics, row.colour);
    }
    if (m_stopWatch.shown && m_armies.active()) {
        // An Armies of the Night level: the label (markup) and the whole seconds in two digits, centred at
        // (0.49, 0.10) (StopWatchHud_UpdateSeconds, HUD +0x225d5).
        const std::int32_t ms = m_services.stopWatchTime ? std::max(0, m_services.stopWatchTime()) : 0;
        gui::TextStyle style = messageStyle(kArmiesStopWatchPlace.x);
        style.alignment = gui::TextAlignment::Centre;
        drawMessage(canvas, std::format("{}{:02}", m_stopWatch.label, ms / 1000), style, kArmiesStopWatchPlace.y);
    } else if (m_stopWatch.shown) {
        // Elsewhere: the label (markup) and `%2u:%02u`, the minutes padded to two places and the seconds truncated,
        // right-aligned at (1.0, 0.24) (StopWatchHud_UpdateMinutes, StopWatchHud_ApplyVideoMode's default mode; the
        // other video modes' places are not ported, #890).
        const std::int32_t ms = m_services.stopWatchTime ? std::max(0, m_services.stopWatchTime()) : 0;
        const std::int32_t seconds = ms / 1000;
        gui::TextStyle style = messageStyle(kStopWatchPlace.x);
        style.alignment = gui::TextAlignment::Right;
        drawMessage(canvas, std::format("{}{:2}:{:02}", m_stopWatch.label, seconds / 60, seconds % 60), style,
                    kStopWatchPlace.y);
    }
}

// @coney-only glue: each menu's command names, enabled commands and lock from the HUD's services
void Hud::renderWarCommands(const HudCanvas& canvas) const {
    for (std::size_t player = 0; player < kPlayers; ++player) {
        WarCommandDisplay::Look look;
        if (m_services.commandString) {
            look.name = m_services.commandString;
        }
        if (m_services.commandEnabled) {
            look.enabled = [this, player](int command) { return m_services.commandEnabled(player, command); };
        }
        look.allLocked = m_services.crewOutOfRange && m_services.crewOutOfRange(player);
        m_warCommands.at(player).render(canvas, look, m_nowMs);
    }
}

void Hud::render(const HudCanvas& canvas) const {
    // Not ported, from HUD_Render: the split-screen dividers (#549); the HudLabel and the caption pager drawn even
    // while hidden, the +0x1911c and +0xe050 widgets, the mission item icons, the status column and, under the
    // letterbox, the pending Warrior commands issued (#662).
    m_credits->render(canvas.text);
    if (!m_visible || m_letterbox) {
        return;
    }
    renderRadar(canvas);
    renderCrimePanel(canvas);
    renderArrow(canvas);
    m_spinner.render(canvas);
    renderScores(canvas);
    m_armies.render(canvas, m_services.hudString);
    m_counters.render(canvas);
    // The bars go below the visible counter panels, and lower again while the stopwatch shows.
    const auto panels = static_cast<float>(std::ranges::count_if(
        m_counters.panels(), [](const CounterPanel& panel) { return panel.used && panel.visible; }));
    m_bars.render(canvas, (panels * kCounterPanelRow) + (m_stopWatch.shown ? kStopWatchBarDrop : 0.0F));
    for (const PlayerPanel& panel : m_panels) {
        panel.render(canvas, m_levelNumber);
    }
    // The shared gang-count indicator, only in a Rumble level (GameState_IsRumbleLevel; Coney reads it as a level
    // numbered 100 or more).
    if (m_levelNumber >= kArcadeLevelStart) {
        m_indicators.at(kSharedNumIndicator)
            .render(canvas, m_services.language ? m_services.language() : Language::English);
    }
    // The crew status list, outside the Armies levels and below level 100 (HUD_Render's call at 0x001b1c44, after the
    // announcement and before the Warrior command menus).
    if (!isArmiesLevel(m_levelNumber) && m_levelNumber < kArcadeLevelStart) {
        m_crew.render(canvas, m_nowMs);
    }
    // Per player, the mini-game panels.
    for (std::size_t i = 0; i < kPlayers; ++i) {
        m_lockPick.at(i).render(canvas, i);
        m_tagPanels.at(i).render(canvas, i, m_nowMs);
        m_stereo.at(i).render(canvas, i);
        if (m_mug.at(i).active()) {
            const bool mugged = m_mug.at(i).mode() == MugMeterMode::Mugged || m_mug.at(i).mode() == MugMeterMode::Held;
            const std::uint32_t id = mugged ? kMuggedPromptString : kMugPromptString;
            m_mug.at(i).render(canvas, i, m_services.hudString ? m_services.hudString(id) : std::string{});
        }
    }
    renderWarCommands(canvas);
    // The fixed-camera icon: player 0's place only (Coney has one view; the split-screen places are not used).
    m_fixedCam.at(0).render(canvas, m_nowMs);
    for (std::size_t player = 0; player < kPlayers; ++player) {
        m_mash.at(player).render(canvas, player, m_nowMs);
    }
    // The announcements' own `<DISPLAYTIME>` fades them, timed from when they were set.
    if (m_announcement) {
        gui::TextStyle style = messageStyle(kAnnouncePlace.x);
        style.timeMs = static_cast<std::uint32_t>(m_nowMs - m_announcement->startMs);
        drawMessage(canvas, m_announcement->text, style, kAnnouncePlace.y);
    }
    if (m_centred) {
        gui::TextStyle style = messageStyle(kCentredAnnouncePlace.x);
        style.alignment = gui::TextAlignment::Centre;
        style.timeMs = static_cast<std::uint32_t>(m_nowMs - m_centred->startMs);
        drawMessage(canvas, m_centred->text, style, kCentredAnnouncePlace.y);
    }
    if (!scrollInHidden()) {
        m_scrollIn.render(canvas);
    }
    if (!hintsHidden()) {
        m_hints.render(canvas);
    }
    // The prompts: not while a scroll-in hides them, and never in an Armies level.
    if (!scrollInHidden() && !isArmiesLevel(m_levelNumber)) {
        renderPrompt(canvas);
    }
}

// ActionPrompt_Render's draw of player 0's prompt (the cycle's icon while on, then the text) and ActionPrompt_Update's
// placing of both, which Coney works out at the draw.
// @orig 0x0019f850 ActionPrompt_Render (unknown)
// @orig 0x0019f528 ActionPrompt_Update (unknown)
void Hud::renderPrompt(const HudCanvas& canvas) const {
    // Not ported: the two players' places and prompts (#549); the icon's size in the 16:9 and progressive modes (#890).
    // The cycle's icon, under the text: a `part_page0` button centred on the prompt's anchor (the base y plus the
    // raise, without the multi-line lift), 0.1 high, during the blink's on half.
    const ActionCycle& cycle = m_cycles.at(0);
    if (cycle.on && cycle.iconOn && canvas.parts != nullptr && cycle.icon() < canvas.parts->sheet().page.rects.size() &&
        canvas.text.fonts) {
        const graphics::UvRect uv = canvas.parts->sheet().page.rect(cycle.icon());
        const float base = m_clubActionText ? kClubPromptY : kPromptPlace.y;
        const float y = base + (promptBaseRaised(base) ? promptRaise(canvas.text.fonts) : 0.0F);
        canvas.parts->addSprite(guiSprite(kPromptPlace.x, y,
                                          squareTexelWidth(canvas.parts->sheet(), uv, kCycleIconSize), kCycleIconSize,
                                          uv, kPromptColour));
    }
    const std::string& text = m_prompts.at(0);
    if (text.empty() || m_promptTextHidden.at(0) || !canvas.text.fonts) {
        return;
    }
    gui::TextStyle style;
    style.x = kPromptPlace.x;
    style.scale = metricsOfHeight(kPromptTextHeight).width * 30.0F;
    style.colour = kPromptColour;
    style.alignment = gui::TextAlignment::Centre;
    // Its time since the text was set, which steps the stick tags (the revive prompt's stick picture).
    style.timeMs = static_cast<std::uint32_t>(m_nowMs - std::min(m_promptSinceMs.at(0), m_nowMs));
    // The base y plus the raise, where a prompt of several lines moves up a further step per line (the raise `+0x46c`
    // holds both). The clubhouse puts the text near the top (HUDEnableClubActionText), a base that takes neither.
    const float base = m_clubActionText ? kClubPromptY : kPromptPlace.y;
    float y = base;
    if (promptBaseRaised(base)) {
        const gui::TextLayout measured = gui::layoutText(text, style, canvas.text.fonts);
        y += promptRaise(canvas.text.fonts);
        if (measured.lines > 1) {
            y -= kPromptLineRaise * static_cast<float>(measured.lines);
        }
    }
    style.y = y;
    gui::addTextSprites(gui::layoutText(text, style, canvas.text.fonts), canvas.text.textBatch);
}

} // namespace coney::hud
