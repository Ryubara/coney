// SPDX-License-Identifier: GPL-3.0-or-later
// The gameplay mode's tagging (docs/research/crimes.md#tagging): HuTag's start, the tag spots' update and player 1's
// stick game on pad 1, and its end.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "ai/brain.h"
#include "ai/gangs.h"
#include "ai/scripted_story.h"
#include "animation/anim_math.h"
#include "characters/character_class.h"
#include "gamemodes/gameplay_mode.h"
#include "gamemodes/tag_lines.h"
#include "hud/hud.h"
#include "human/tag_colour.h"
#include "scripting/object_bindings.h"
#include "scripting/sound_bindings.h"
#include "scripting/story_bindings.h"
#include "warriors/tag_game.h"

namespace coney {

namespace {

// The speech commands of the tag (docs/research/crimes.md#tagging): no paint, a crew mate's cheer, and the tag done.
constexpr std::uint32_t kNoPaintCommand = 37;
constexpr std::uint32_t kTagCheerCommand = 80;
constexpr std::uint32_t kTagDoneCommand = 83;
// The Warrior command a crew mate's tag lines need: defend.
constexpr int kDefendCommand = 2;
// The event the tagger gets at the end: the tag's handle and whether it was finished (`GangTagComplete`).
constexpr int kTagEndEvent = 0xe;
// The tag spots update every second 60 Hz tick.
constexpr double kTicksPerSecond = 60.0;
constexpr double kTicksPerSpotUpdate = 2.0;
// The stick game's elapsed time is whole milliseconds.
constexpr double kMillisecondsPerSecond = 1000.0;

} // namespace

void GameplayMode::startTag(double human, double tag, double flag) {
    const HumanCreation* player = m_humans.player(1);
    if (player == nullptr || player->handle != human) {
        // Another human: the spot takes him as its tagger and fades in, and his spray starts (Coney's stand-in: no
        // walk to the flag and no spray animation first).
        m_log(std::format("tag: human {:.0f} sprays tag {:.0f} from flag {:.0f}\n", human, tag, flag));
        m_tagSpots.setTagger(tag, human);
        callTagStart(human, tag, flag);
        return;
    }
    if (m_tagSession || m_tagIntro) {
        return;
    }
    // A player with no paint says so, and he himself gets event 14 with the tag, not finished.
    if (!TagSession::hasPaint(m_state.player.inventory, 0)) {
        m_log(std::format("tag: no paint for tag {:.0f}\n", tag));
        if (m_context.sound != nullptr) {
            static_cast<void>(m_context.sound->sayCommand(
                script::CommandCall{.human = human, .command = kNoPaintCommand, .interrupt = true}, {}));
        }
        if (m_context.messages != nullptr) {
            m_context.messages->deliver(m_scripts, human, kTagEndEvent, 0.0, tag, 0.0);
        }
        return;
    }
    // The player stays where he pressed triangle, held still by the game, and his spray clips start: 334, turning to
    // face the tag, then the loop 335. The stick game goes live when the intro ends (beginTagSpray()).
    m_scripted->storyHost().lockMovement(human, true);
    m_tagIntro = TagIntro{.human = human, .tag = tag, .flag = flag};
    auto* scripted = dynamic_cast<ScriptedPlayer*>(m_level.get());
    // Tag_StartSprayClips drops a held object of anim set 4 (overhead) or 6 (ghetto) first; a club (set 3: a pipe, a
    // bat, a crowbar) stays in the hand.
    if (scripted != nullptr && m_pickups) {
        const std::string held = scripted->heldObjectType();
        if (!held.empty() && tagDropsHeld(m_pickups->animSetOf(held))) {
            m_log(std::format("tag: player drops his {} to spray\n", held));
            scripted->dropHeldObject();
        }
    }
    const std::optional<anim::Vec3> at = promptObjectPosition(tag);
    const bool clips =
        scripted != nullptr && at.has_value() && scripted->startTagSpray(std::array<float, 3>{at->x, at->y, at->z});
    m_log(std::format("tag: player starts spraying tag {:.0f}{}\n", tag, clips ? "" : " (no spray clips)"));
    if (!clips) {
        beginTagSpray();
    }
}

void GameplayMode::beginTagSpray() {
    if (!m_tagIntro) {
        return;
    }
    const TagIntro intro = *m_tagIntro;
    m_tagIntro.reset();
    const HumanCreation* player = m_humans.player(1);
    if (player == nullptr || player->handle != intro.human) {
        return;
    }
    // The spray (0x0022e610): the stick game, the tag told its tagger (message 0, which starts its own fade in), and
    // last the start callback.
    const std::span<const float> pattern(m_state.story.tagPattern);
    const int difficulty = script::tagDifficulty(&m_recorded, characters::warriorClassOf(player->type));
    m_tagSession.emplace(m_tagSpots, m_state.player.inventory, 0, intro.human, intro.tag,
                         tagPath(pattern, m_state.story.tagPatternCount), tagTuning(difficulty));
    m_log(std::format("tag: player sprays tag {:.0f}, {} path points, difficulty {}\n", intro.tag,
                      m_tagSession->game().path().size(), difficulty));
    // Hint 16 in level87 until two tags are finished, before the tag is told
    // (docs/research/scripting.md#level87-hints).
    if (m_context.hud != nullptr) {
        m_context.hud->tagSprayStarted();
    }
    m_tagSpots.setTagger(intro.tag, intro.human);
    // Not ported (#70): Tag_StartSpray's spray mist particle, its voice line and its hashed-name call on the human.
    callTagStart(intro.human, intro.tag, intro.flag);
}

void GameplayMode::callTagStart(double human, double tag, double flag) {
    if (m_state.story.tagStartCallback.empty()) {
        return;
    }
    // Three handles and no result asked: whatever the function returns is dropped.
    static_cast<void>(
        m_scripts.call(m_state.story.tagStartCallback,
                       std::vector<script::Value>{script::Value(human), script::Value(tag), script::Value(flag)}));
}

void GameplayMode::updateTagging(const Pads& pads, double seconds) {
    // The spots' fades, every second tick.
    m_tagTicks += seconds * kTicksPerSecond;
    while (m_tagTicks >= kTicksPerSpotUpdate) {
        m_tagTicks -= kTicksPerSpotUpdate;
        m_tagSpots.update();
    }
    // The spray's intro: the stick game goes live when its loop starts; a body something else took ends it unsprayed,
    // and the tagger still gets event 14 with the tag and 0, so the script gives the spot its prompt back
    // (docs/research/scripting.md#level87-fixes, fix 1): `Tag_UpdatePlayer` (`0x00273c60`) ends a spray whose action
    // was taken over through `Tag_End` (`0x0022e848`), which always sends the event.
    if (m_tagIntro) {
        const auto* scripted = dynamic_cast<const ScriptedPlayer*>(m_level.get());
        if (scripted == nullptr || scripted->tagSprayLooping()) {
            beginTagSpray();
        } else if (!scripted->tagSprayPlaying()) {
            const TagIntro intro = *m_tagIntro;
            m_tagIntro.reset();
            m_log(std::format("tag: the spray of tag {:.0f} was cut short\n", intro.tag));
            // Tag_End's first step, hint 16's: withdrawn, nothing counted.
            if (m_context.hud != nullptr) {
                m_context.hud->tagEnded(false);
            }
            m_scripted->storyHost().lockMovement(intro.human, false);
            if (m_context.messages != nullptr) {
                m_context.messages->deliver(m_scripts, intro.human, kTagEndEvent, 0.0, intro.tag, 0.0);
            }
        }
    }
    if (!m_tagSession) {
        return;
    }
    // Player 1's stick game on pad 1's left stick.
    const Pad& pad = pads.port(0);
    const auto elapsedMs = static_cast<std::uint32_t>(std::lround(seconds * kMillisecondsPerSecond));
    if (!m_tagSession->ended()) {
        m_tagSession->update(pad.leftX(), pad.leftY(), elapsedMs);
        const TagGame::Events& events = m_tagSession->game().events();
        // A pause began: the spray clips restart (Tag_RestartSprayClips).
        if ((events.slipped || events.chargeSpent) && !m_tagSession->ended()) {
            if (auto* scripted = dynamic_cast<ScriptedPlayer*>(m_level.get())) {
                scripted->restartTagSpray();
            }
        }
        if (events.slipped) {
            m_log("tag: slipped off the pattern\n");
            const HumanCreation* tagger = m_humans.find(m_tagSession->human());
            if (tagger != nullptr && tagger->tagCheer) {
                sayTagLine(m_tagSession->human(), kTagCheerCommand);
            }
        }
    }
    if (!m_tagSession->ended()) {
        return;
    }
    // The end (Tag_End): the pad freed, the tag-done line on a finish, the tagger's event. **Coney's stand-in**: the
    // tag's side of the end (TagSpots::endSpray) ran when the game ended, so before this event; Tag_End sends it after.
    const double human = m_tagSession->human();
    const double tag = m_tagSession->tag();
    const bool finished = m_tagSession->end().finished;
    m_log(std::format("tag: tag {:.0f} {}\n", tag, finished ? "finished" : "left unfinished"));
    m_tagSession.reset();
    // Tag_End's first step: hint 16 withdrawn, and a finished tag counted toward its two.
    if (m_context.hud != nullptr) {
        m_context.hud->tagEnded(finished);
    }
    m_scripted->storyHost().lockMovement(human, false);
    if (auto* scripted = dynamic_cast<ScriptedPlayer*>(m_level.get())) {
        scripted->endTagSpray();
    }
    if (finished) {
        sayTagLine(human, kTagDoneCommand);
    }
    // Not ported (#70): Tag_End's bonus for a finished tag (Stats_AddBonus), the release of a flag the tagger stands
    // on, the clearing of the player record's two bytes at +0x1c and +0x1d, and the stop of the tagger's voice.
    if (m_context.messages != nullptr) {
        m_context.messages->deliver(m_scripts, human, kTagEndEvent, 0.0, tag, finished ? 1.0 : 0.0);
    }
}

void GameplayMode::sayTagLine(double tagger, std::uint32_t command) {
    // Only a war chief whose player last ordered defend. Coney's choice: player 1 is the war chief (one player).
    const HumanCreation* player = m_humans.player(1);
    if (!m_scripted || m_context.sound == nullptr || player == nullptr || player->handle != tagger ||
        m_state.characters.lastWarriorCommand.at(0) != kDefendCommand) {
        return;
    }
    const ai::Brain* chief = m_scripted->brain(tagger);
    ai::Gang* gang = chief != nullptr ? chief->gang() : nullptr;
    if (gang == nullptr) {
        return;
    }
    // The candidates in slot order: not the leader, not a player, free to act, no actions queued, and within the
    // tagger's far melee range; one of them is picked on the tactics stream (pickTagSpeaker()).
    // **Coney's stand-in**: the busy test (`Human_IsBusy`'s state flags, not kept) is the actions-blocked test's.
    const script::StoryBindingHost* story = m_scripted->story();
    const ai::Brain* leader = gang->leader();
    const anim::Vec3 at = chief->human().position();
    const float range = chief->meleeFar();
    std::vector<const ai::Brain*> candidates;
    for (const ai::Brain* member : gang->members()) {
        if (member == nullptr || member == leader || member->type() == ai::BrainType::Player ||
            member->actionCount() > 0 || (story != nullptr && story->actionsBlocked(member->handle()))) {
            continue;
        }
        const anim::Vec3 there = member->human().position();
        if (std::hypot(there.x - at.x, there.y - at.y, there.z - at.z) > range) {
            continue;
        }
        candidates.push_back(member);
    }
    const std::optional<std::size_t> pick = pickTagSpeaker(candidates.size(), m_state.random);
    if (!pick) {
        return;
    }
    const ai::Brain* picked = candidates.at(*pick);
    // Only the pick is asked whether he may comment; nobody else is tried. **Coney's stand-in**: the gesture slots
    // (`Ambient_MayGesture`) are not kept, so any pick may gesture.
    const HumanCreation* made = m_humans.find(picked->handle());
    if (made != nullptr && !made->tagDoneSpeech) {
        return;
    }
    m_log(std::format("tag: human {:.0f} says {}\n", picked->handle(), command));
    static_cast<void>(m_context.sound->sayCommand(
        script::CommandCall{.human = picked->handle(), .command = command, .interrupt = false}, {}));
}

void GameplayMode::updateTagPanel() {
    if (m_context.hud == nullptr) {
        return;
    }
    hud::TagHud& panel = m_context.hud->tagPanel(0);
    if (!m_tagSession || m_tagSession->ended()) {
        panel.set(std::nullopt);
        return;
    }
    const TagGame& game = m_tagSession->game();
    hud::TagPanelState state;
    const auto cells = [](const std::vector<TagCell>& from) {
        std::vector<hud::TagPanelCell> to;
        to.reserve(from.size());
        for (const TagCell& cell : from) {
            to.push_back(hud::TagPanelCell{cell.x, cell.y});
        }
        return to;
    };
    state.path = cells(game.path());
    state.painted = cells(game.painted());
    state.cursorX = game.cursorX();
    state.cursorY = game.cursorY();
    // Tag_GetChargeLeft: the share of the current charge left (it drains through pauses too).
    state.chargeLeft = game.chargeLeft();
    state.onTrack = game.onTrack();
    // The paint's colour: bytes 0-2 of the tagger's +0x640 (by default the dark maroon (80, 7, 5)).
    const human::TagColour colour = m_scripted != nullptr && m_scripted->player() != nullptr
                                        ? m_scripted->player()->human().script().tagColour
                                        : human::kDefaultTagColour;
    const std::array<std::uint8_t, 3> rgb = human::tagHudRgb(colour);
    state.colour = graphics::Rgba{rgb[0], rgb[1], rgb[2], 255};
    panel.set(std::move(state));
}

} // namespace coney
