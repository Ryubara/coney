// SPDX-License-Identifier: GPL-3.0-or-later
#include "human/fighter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>

#include "animation/anim_task.h"
#include "combat/anim_ids.h"
#include "combat/being_hit.h"
#include "combat/combat_tuning.h"
#include "combat/rage_awards.h"
#include "combat/reactions.h"
#include "combat/tackled.h"
#include "combat/tandem.h"
#include "core/log.h"
#include "human/fighter_clips.h"

// The fighter's victim side: the player hit (a duck, a block, the health floor, the hit armour, the reaction, the stun,
// the ground and the mash), warned by an attacker's clip, and held in another human's grab (the counter at the
// catch, the struggle, the strike back, the escape and the reversal), or held by a grab that drives it (enterHold(), a
// human with a brain the player grabs or tackles). Another human's strikes and warnings reach it
// through Human (a Combatant); the tests use the same entry points (Fighter::takeHit(), warn(), catchInGrab()).
// Research: docs/research/combat-reactions.md#damage, docs/research/combat/index.md#block,
// docs/research/combat-grabs.md#grabbed, docs/research/combat-reactions.md#being-hit-runtime

namespace coney::human {

namespace {

namespace id = combat::anim_id;

// The share of its power a grabber loses when a third human hits it (`0x00510274`).
constexpr float kThirdHitPower = 0.6F;
// A rise played this far or more is not cut by a mount (`Human_CanBeGrabbed`: held 0x48000 and the top clip's
// progress).
constexpr float kRiseMountableShare = 0.5F;
// The death chain's loop (docs/research/combat-reactions.md#knockout-timing).
constexpr std::uint32_t kDeathLoopClip = 349;

} // namespace

VictimFrame Fighter::frame(const FighterInput& input) const {
    // A player has human flag 0x400: combo hits keep their strength on it.
    return VictimFrame{.position = input.position,
                       .heading = input.heading,
                       .hurt = hurt(),
                       .flag400 = hasFlag(flag::kComboStrength),
                       .flag200 = hasFlag(flag::kReducedReact),
                       .flag80 = hasFlag(flag::kUngroundable),
                       .unstunnable = hasFlag(flag::kUnstunnable)};
}

DyingState Fighter::dyingState(const FighterInput& input) const {
    std::uint64_t state = 0;
    const auto set = [&state](bool on, std::uint64_t bits) { state |= on ? bits : 0; };
    // Its script's states and the ground.
    set(input.cuffed, human_state::kCuffed);
    set(input.wounded, human_state::kWounded);
    set(input.knockedOut, human_state::kKnockedOut);
    set(m_victim.grounded(), human_state::kKnockedDown);
    // Holding a victim in a grab or a tackle.
    const combat::CombatMode mode = m_combat.mode();
    if (m_held != nullptr && mode == combat::CombatMode::Grabbing) {
        set(true, m_rear ? human_state::kGrabbingRear : human_state::kGrabbingFront);
    }
    set(m_held != nullptr && mode == combat::CombatMode::Tackling, human_state::kTackling);
    // Held: in a grab it plays from its grabber's set, or in a hold its grabber drives. **Coney's reading**: mounted in
    // a hold counts as tackled, Coney not telling a tackle's mount from a grab's.
    if (m_grabbed.has_value()) {
        set(true, m_grabbed->fromRear ? human_state::kGrabbedRear : human_state::kGrabbedFront);
    }
    if (m_holdState == TargetState::Held) {
        set(true, m_rearHeld ? human_state::kGrabbedRear : human_state::kGrabbedFront);
    }
    set(m_holdState == TargetState::Mounted, human_state::kTackled);
    // **Stand-in**: Coney keeps no burning (0x4000) and no state 0x8000000, so neither is ever set.
    return DyingState{.state = state, .woundable = hasFlag(flag::kWoundable)};
}

bool Fighter::helpless(const HumanAnimator& animator) const {
    if (m_health.depleted() || m_victim.grounded() || m_victim.stunned()) {
        return true;
    }
    // A reaction, a rise, the stun's exit or an escape still playing.
    return m_reacting && animator.drivingClipPlaying();
}

void Fighter::takeNotice(const FighterInput& input, HumanAnimator& animator) {
    if (!m_notice.has_value()) {
        return;
    }
    const AttackNotice notice = *m_notice;
    m_notice.reset();
    // Only a blocking player answers (**Coney's stand-in** for Human_IsFreeToReact: neither grabbed nor helpless).
    if (!m_combat.blocking() || grabbed() || helpless(animator)) {
        return;
    }
    if (notice.warning == combat::AttackWarning::Duck) {
        // The duck (record +0x14 = 0xd): 616, then the block again; the attack passes over it. Its attacker, the foe
        // (Human_GetFoe 0x002267a0), is kept for the duck's counter. **Coney's stand-in** (#683): only the duck's
        // warning sets this foe. The original's foe is also rewritten by a later hit (Human_SetFoe in
        // Human_AddPendingDamage 0x00264bd8) and by an early block's warning (0xa6), whose action 0xc also drops a
        // counter request still waiting.
        m_duckFoe = notice.from;
        m_counterAsked = false;
        animator.playCombat(clips::one(clips::clipOf(combat::kBlockDodge)), clips::kBlockSustain, AnimState::Hold,
                            kCombatFade, clips::kDuckHolds);
        return;
    }
    // The early block reaction (+0x14 = 0xc), by the warned attack's code and side.
    const IncomingHit preview{.attackAnim = notice.attackAnim, .code = notice.code, .attacker = notice.attacker};
    const combat::BlockResult block = combat::blockHit(Victim::reactionInput(preview, frame(input)));
    if (block.holds) {
        animator.playCombat(clips::one(clips::clipOf(block.reaction)), clips::kBlockSustain, AnimState::Hold);
    }
}

void Fighter::takePending(const FighterInput& input, HumanAnimator& animator) {
    if (!m_victim.pending()) {
        return;
    }
    const combat::CombatTuning& tuning = combat::combatTuning();
    const IncomingHit hit = m_victim.takePending();
    // The hit sound's struck material, before the hit changes anything (Hit_ResolveBlock): down or dead, then a block
    // or a duck, then a boss-class body, then the shape struck.
    const bool down = m_victim.grounded();
    const std::uint32_t struck = [&] {
        if (down) {
            return material::kDead;
        }
        if (m_combat.blocking()) {
            return material::kBlock;
        }
        // **Coney's stand-in** for the shape struck (Coney's strikes do not test bones): a high hit strikes the head.
        constexpr int kHighHit = 2;
        return m_bossClass || combat::decodeHitCode(hit.code).height == kHighHit ? material::kHead : material::kTorso;
    }();
    // 1. A duck lets the attack pass over the body.
    if (animator.animId() == clips::clipOf(combat::kBlockDodge) && animator.drivingClipPlaying()) {
        reportHitSound(hit, material::kBlock);
        ++m_hitsDucked;
        return;
    }
    reportHitSound(hit, struck);
    const VictimFrame here = frame(input);
    // 2. A held block cancels the hit with its block reaction, unless the hit breaks it.
    if (m_combat.blocking() && hit.react) {
        const combat::BlockResult block = combat::blockHit(Victim::reactionInput(hit, here));
        if (block.holds) {
            ++m_hitsBlocked;
            animator.playCombat(clips::one(clips::clipOf(block.reaction)), clips::kBlockSustain, AnimState::Hold);
            return;
        }
        m_combat.interrupt();
    }
    // 3. The damage, the attacker's as it is: none for a god (flag 0x10); held at a demi-god's health floor (flag
    // 0x20000000000), which, reached, makes it a god (0x00265f70). **Coney's reading**: god mode drops the damage only;
    // the reaction still plays (where the original tests 0x10 is not traced).
    int damage = hasFlag(flag::kGod) ? 0 : hit.damage;
    if (damage > 0 && hasFlag(flag::kDemiGod)) {
        const int floored = combat::flooredDamage(m_health.value(), m_health.maximum(), damage, tuning.healthFloor);
        if (floored < damage) {
            setFlag(flag::kGod, true);
        }
        damage = floored;
    }
    m_health.apply(damage);
    ++m_hitsTaken;
    // The run log: who hit whom, for how much, and what is left (a detail line: `--log-verbose combat` shows them).
    const std::string_view attacker = hit.attackerName.empty() ? std::string_view("no one") : hit.attackerName;
    logging::detail(logging::Category::Combat,
                    std::format("damage: {} hit {} with anim {} for {}, health {} of {} left", attacker, logName(),
                                hit.attackAnim, damage, m_health.value(), m_health.maximum()));
    // 4. A grabber hit by a third human loses power.
    const combat::CombatMode mode = m_combat.mode();
    if (mode == combat::CombatMode::Grabbing || mode == combat::CombatMode::Tackling) {
        m_combat.power().spend(kThirdHitPower);
    }
    // An AI the hit does not kill is busy for his class's +0x32 ms (record +0x108, which Human_IsBusy reads). The
    // original writes it after its block test, so a blocked or ducked hit, which has returned above, sets nothing.
    // Coney stand-in: not being a player stands for the brain kind not 0, and a lethal hit sets nothing even while
    // falling (states 0x1c00000000). The original's branch for that is left out because it can hardly run: the
    // function returns at entry for a falling human (0x00266020), so only a state set during the update reaches it.
    if (!m_player && hit.damage != 0 && !m_health.depleted()) {
        m_busyUntilMs = input.nowMs + static_cast<std::uint64_t>(std::max(0, m_victim.powerClass().busyAfterHitMs));
    }
    if (m_health.depleted()) {
        // A lethal hit waits while the clip playing holds any of 0xc12200 (a dive, a paired move's or a tandem's
        // victim): the health is gone, no reaction plays, and the death plays once the flags drop (update(), step 1).
        // The charge's 0x1000000 is not in the mask, so a charger dies at once
        // (docs/research/combat-reactions.md#protected-moves, item 4).
        if ((animator.flags() & combat::kTandemRefusingHeld) != 0) {
            m_deathPending = hit;
            return;
        }
        dieNow(hit, input, animator);
        return;
    }
    // A move holding any of 0x1c16a40 (the charge, the dive, a paired move's victim) takes the health and plays on:
    // the pending damage is cleared with no reaction (`Human_ApplyPendingDamage`,
    // docs/research/combat-reactions.md#protected-moves). So a victim the charge flings into the charger, whose extreme
    // reaction strikes with every shape, cannot knock him down.
    // @orig 0x00265f70 Human_ApplyPendingDamage (unknown)
    if (combat::heldCancelsReaction(animator.flags())) {
        ++m_hitsShrugged;
        return;
    }
    // A hit ends a stereo theft (`Human_ApplyPendingDamage` sends a human in a mini-game other than lock picking to
    // `0x00268c50`, which ends it, docs/research/crimes.md#uncuffing); the reaction then plays as in free play.
    // **Coney's reading**: the clip `0x00268c50` plays for the theft is not traced, so the hit's own reaction plays.
    if (hit.react && m_combat.theft().has_value()) {
        m_combat.abortTheft();
    }
    const combat::CombatMode reactMode = m_combat.mode();
    // 5. **Coney's choice**: held or holding someone, the hit only takes health (the reactions by those states,
    // `0x002688d0` and `0x00268ea8`, are not traced).
    if (!hit.react || grabbed() || m_holdState.has_value() || reactMode != combat::CombatMode::Free) {
        return;
    }
    // With reactions off (an AI's block goal, docs/research/ai-fights.md#block) the hit only takes health.
    if (hitReactionsOff()) {
        return;
    }
    // On the ground a strike gets the ground's reaction.
    if (m_victim.grounded()) {
        animator.playCombat(clips::one(clips::kGroundedStrikeReact), clips::kGroundedIdle, AnimState::Hold);
        return;
    }
    // 6. A player's hit armour: winding up or in the chain window, its attack goes on with no reaction.
    if (m_player && combat::hitArmourHolds(animator.flags(), hit.attackAnim, hit.ignoresArmour)) {
        ++m_hitsArmoured;
        return;
    }
    // 7. The reaction; the attack playing is lost.
    m_combat.interrupt();
    m_slideUpdates = 0;
    m_steer.clear();
    if (m_victim.react(hit, here, animator, kAnimFightIdle, input.nowMs) == ReactionKind::Knockdown) {
        logging::info(logging::Category::Combat, std::format("knock-down: {} by {}", logName(), attacker));
    }
    m_reacting = true;
    // The reaction shakes the players' cameras at the hit code's strength (docs/research/camera/index.md#shake).
    m_reactionShake =
        ReactionShake{.level = combat::decodeHitCode(hit.code).strength, .attackerIsPlayer = hit.attackerIsPlayer};
}

void Fighter::dieNow(const IncomingHit& hit, const FighterInput& input, HumanAnimator& animator,
                     const NamedDying* named) {
    // Out of health: whatever it held goes, a hold on it or a tandem it plays ends, and the death chain plays for the
    // state it was in before they ended (the original ends only a mugging, a 0x8000000 pair and a tackle's hold first).
    const DyingState dying = dyingState(input);
    if (m_held != nullptr) {
        releaseHold(animator, false);
    }
    m_combat.interrupt();
    m_combat.release();
    m_grabbed.reset();
    m_holdState.reset();
    m_holdAttached = false;
    m_rearHeld = false;
    m_tandemRole = TandemRole::None;
    m_tandemRequest.reset();
    m_deathPending.reset();
    // Already in the chain's loop, it plays nothing more (`Human_PlayLethalReaction` 0x00267e48 tests the clip 349).
    if (animator.animId() == kDeathLoopClip) {
        return;
    }
    m_victim.die(hit, frame(input), dying, m_health, animator, named);
    m_reacting = true;
    const std::string_view attacker = hit.attackerName.empty() ? std::string_view("no one") : hit.attackerName;
    logging::info(logging::Category::Combat, std::format("death: {} by {}", logName(), attacker));
}

void Fighter::reportHitSound(const IncomingHit& hit, std::uint32_t struck) {
    // A charging body's strike (Strike_Contact, before the hit's own sound): `HUMAN` against `HUMAN` at the attacker.
    if (hit.charge) {
        m_sounds.push_back(HumanSound{.kind = HumanSound::Kind::Impact,
                                      .material1 = material::kHuman,
                                      .material2 = material::kHuman,
                                      .volume = 1.0F,
                                      .victimDown = false,
                                      .ownerIsPlayer = hit.attackerIsPlayer,
                                      .at = hit.attacker,
                                      .sceneFeet = std::nullopt});
    }
    // Only a strike that names its material, on a human with health left, sounds; it sounds at the attacker, his.
    if (hit.strikeMaterial == 0 || m_health.depleted()) {
        return;
    }
    m_sounds.push_back(HumanSound{.kind = HumanSound::Kind::Impact,
                                  .material1 = hit.strikeMaterial,
                                  .material2 = struck,
                                  .volume = 1.0F,
                                  .victimDown = m_victim.grounded(),
                                  .ownerIsPlayer = hit.attackerIsPlayer,
                                  .at = hit.attacker,
                                  .sceneFeet = std::nullopt});
}

bool Fighter::stepVictim(const FighterInput& input, HumanAnimator& animator) {
    // Every command made while lying down cuts the ground time (a press during the knockdown's reaction does not).
    if (m_victim.grounded() && input.command != combat::command::kNone) {
        m_victim.mash(animator, input.nowMs);
    }
    m_victim.step(animator, kAnimFightIdle, input.nowMs, !m_health.depleted());
    const bool stillDown = m_health.depleted() || m_victim.grounded() || m_victim.stunned();
    if (m_reacting && !stillDown && !animator.drivingClipPlaying()) {
        m_reacting = false;
    }
    return helpless(animator);
}

void Fighter::updateGrabber(const combat::GrabberState& grabber) {
    if (m_grabbed.has_value()) {
        m_grabbed->grabber = grabber;
    }
}

void Fighter::startGrabbed(const FighterInput& input, HumanAnimator& animator) {
    // Called only with a catch waiting.
    if (!m_catch.has_value()) {
        return;
    }
    const combat::CombatTuning& tuning = combat::combatTuning();
    const GrabCatch grab = *m_catch;
    m_catch.reset();
    if (m_health.depleted()) {
        return;
    }
    // R1 on the update the intro ends counters: 76, the grabber 77, as a paired move that needs and spends power.
    const bool raging = m_combat.rage().raging();
    const bool powered = raging || m_combat.power().fraction() > tuning.powerEndurance;
    if (combat::counterAtCatch(input.command, tuning.grabCounters) && powered) {
        if (!raging) {
            m_combat.power().spend(tuning.powerEndurance);
        }
        m_combat.interrupt();
        animator.playCombat(clips::one(clips::clipOf(combat::kGrabFrontCounter)), kAnimFightIdle, AnimState::Attack);
        m_report.countered = true;
        m_report.grabberClip = combat::kGrabFrontCounter + 1;
        // **Coney's choice**: the grabber loses the power endurance's share of its maximum (100 of 400 at runtime).
        m_report.grabberPowerCost =
            static_cast<int>(std::lround(tuning.powerEndurance * static_cast<float>(grab.grabber.powerMax)));
        m_report.grabberDamage =
            m_ranges != nullptr ? m_ranges->damage(static_cast<std::size_t>(combat::kGrabFrontCounter)) : 0;
        m_report.grabberStunned = true;
        if (grab.grabber.scoresRage) {
            earnRage(combat::kGrabFrontCounter, input.nowMs);
        }
        m_repeat.note(combat::kGrabFrontCounter, input.nowMs);
        m_reacting = true;
        return;
    }
    // Held: the grabber's set's reaction (73 from the front, 75 from the rear), then the player's held loop.
    m_combat.interrupt();
    m_grabbed = grab;
    const std::uint32_t react = grab.fromRear ? clips::kGrabReactFromRear : clips::kGrabReactFromFront;
    const std::uint32_t held = grab.fromRear ? clips::kGrabRearHeld : clips::kGrabHeld;
    if (grab.grabberAnims != nullptr) {
        animator.playPaired(clips::one(react), *grab.grabberAnims, held, AnimState::Hold);
    } else {
        animator.playCombat(clips::one(react), held, AnimState::Hold, clips::kPairFade);
    }
    m_justCaught = true;
}

void Fighter::updateGrabbed(const FighterInput& input, HumanAnimator& animator) {
    if (m_justCaught) {
        // The catch's own update only starts the hold.
        m_justCaught = false;
        return;
    }
    // Called only while held.
    if (!m_grabbed.has_value()) {
        return;
    }
    GrabCatch& grab = *m_grabbed;
    // The grabber's power ran out: the grab ends, the player escaping when the grabber is hurt.
    if (grab.grabber.power <= 0) {
        if (grab.grabber.hurt) {
            escapeGrab(grab.fromRear ? combat::kGrabEscapeRear : combat::kGrabEscapeFront, animator);
        } else {
            m_report.grabberClip = id::kGrabLetGo;
            releaseFromGrab(animator);
        }
        m_report.ended = true;
        return;
    }
    combat::GrabbedInput in;
    in.command = input.command;
    in.fromRear = grab.fromRear;
    in.hurt = hurt();
    in.ownPower = m_combat.power().value();
    in.ownPowerMax = std::max(1, m_combat.power().maximum());
    in.ownPowerFull = m_combat.rage().raging() || m_combat.power().unlimited();
    in.noEscape = hasFlag(flag::kNoEscape);
    in.ownStruggleDivisor = m_victim.powerClass().struggleDivisor;
    in.movePlaying = animator.drivingClipPlaying();
    in.grabber = grab.grabber;
    const combat::GrabbedOutcome outcome = combat::updateGrabbed(in, m_grabbedRandom);
    m_report.action = outcome.action;
    m_report.grabberPowerCost = outcome.grabberPowerCost;
    // Until the grabber reports again, its meter is taken to have paid. **Coney stand-in**: a struggle that empties it
    // still plays 96 / 97 for an update before the power-out lets go; the original lets go (94 / 95) on the press's
    // own update (combat-grabs.md#struggle-gate-runtime, #q-struggle-empties).
    grab.grabber.power = std::max(0, grab.grabber.power - outcome.grabberPowerCost);
    if (outcome.action == combat::GrabbedAction::None) {
        return;
    }
    const std::uint32_t clip = clips::clipOf(outcome.animId);
    const int damage = m_ranges != nullptr ? m_ranges->damage(static_cast<std::size_t>(outcome.animId)) : 0;
    m_report.grabberClip = outcome.animId + 1;
    switch (outcome.action) {
    case combat::GrabbedAction::Struggle:
    case combat::GrabbedAction::StrikeBack:
        // The move, then back to the held loop; the grabber takes the move's damage.
        animator.playCombat(clips::one(clip), grab.fromRear ? clips::kGrabRearHeld : clips::kGrabHeld, AnimState::Hold,
                            clips::kPairFade);
        m_report.grabberDamage = damage;
        if (outcome.action == combat::GrabbedAction::StrikeBack && grab.grabber.scoresRage) {
            earnRage(outcome.animId, input.nowMs);
            m_repeat.note(outcome.animId, input.nowMs);
        }
        break;
    case combat::GrabbedAction::Escape:
        escapeGrab(outcome.animId, animator);
        m_report.ended = true;
        break;
    case combat::GrabbedAction::Reversal:
        // The reversal, then the player holds the grabber from the rear (84; the grabber 85), draining its power.
        animator.playCombat(clips::one(clip), clips::kGrabRearHold, AnimState::Hold, clips::kPairFade);
        m_grabbed.reset();
        m_combat.startHolding();
        m_rear = true;
        m_report.ended = true;
        break;
    case combat::GrabbedAction::None:
        break;
    }
}

void Fighter::struggleInHold(const FighterInput& input, const HumanAnimator& animator) {
    const std::optional<HeldGrabber> held = std::exchange(m_heldGrabber, std::nullopt);
    // A tandem's victim does not struggle: his clips are the tandem's.
    if (!held.has_value() || m_tandemRole != TandemRole::None) {
        return;
    }
    combat::GrabbedInput in;
    in.command = input.command;
    in.fromRear = held->fromRear;
    in.hurt = hurt();
    in.ownPower = m_combat.power().value();
    in.ownPowerMax = std::max(1, m_combat.power().maximum());
    in.ownPowerFull = m_combat.rage().raging() || m_combat.power().unlimited();
    in.noEscape = hasFlag(flag::kNoEscape);
    in.ownStruggleDivisor = m_victim.powerClass().struggleDivisor;
    in.movePlaying = animator.drivingClipPlaying();
    in.grabber = held->grabber;
    combat::GrabbedOutcome outcome = combat::updateGrabbed(in, m_grabbedRandom);
    if (outcome.action == combat::GrabbedAction::Reversal) {
        outcome = combat::GrabbedOutcome{};
    }
    // The cost adds up until the grabber takes the report; a move is kept until then (one at a time plays).
    // **Coney stand-in**: as in updateGrabbed, a struggle that empties the grabber still plays before the let-go.
    m_heldReport.grabberPowerCost += outcome.grabberPowerCost;
    if (outcome.action == combat::GrabbedAction::None || m_heldReport.action != combat::GrabbedAction::None) {
        return;
    }
    m_heldReport.action = outcome.action;
    m_heldReport.victimClip = outcome.animId;
    m_heldReport.grabberClip = outcome.animId + 1;
    m_heldReport.ended = outcome.action == combat::GrabbedAction::Escape;
    if (outcome.action != combat::GrabbedAction::Escape) {
        m_heldReport.grabberDamage =
            m_ranges != nullptr ? m_ranges->damage(static_cast<std::size_t>(outcome.animId)) : 0;
    }
    if (outcome.action == combat::GrabbedAction::StrikeBack && held->grabber.scoresRage) {
        earnRage(outcome.animId, input.nowMs);
        m_repeat.note(outcome.animId, input.nowMs);
    }
}

void Fighter::struggleInMount(const FighterInput& input, const HumanAnimator& animator) {
    // The mounter's numbers as it last gave them: kept while the mount lasts (enterHold() forgets them), so an update
    // the mounter has not yet run still reads it, as the original reads the mounter's record through the link.
    const std::optional<HeldGrabber>& held = m_heldGrabber;
    if (!held.has_value()) {
        return;
    }
    // His own clip gates the input: the struggle's 0x1 lets only the drain through, any other clip's bits close it.
    combat::TackledPhase phase = combat::TackledPhase::Free;
    if (animator.drivingClipPlaying()) {
        phase = animator.animId() == static_cast<std::uint32_t>(combat::kMountStruggle)
                    ? combat::TackledPhase::Struggling
                    : combat::TackledPhase::Closed;
    }
    const combat::TackledInput in{.command = input.command,
                                  .phase = phase,
                                  .hurt = hurt(),
                                  .ownPower = m_combat.power().value(),
                                  .ownPowerMax = std::max(1, m_combat.power().maximum()),
                                  .ownStruggleDivisor = m_victim.powerClass().struggleDivisor,
                                  .noBreak = hasFlag(flag::kNoEscape),
                                  .noReversal = hasFlag(flag::kBlockTackle),
                                  .reversalCommand = combat::command::kR1Pressed,
                                  .mounter = held->grabber,
                                  .ownPowerFull = m_combat.rage().raging() || m_combat.power().unlimited()};
    const combat::TackledOutcome outcome = combat::updateTackled(in, m_grabbedRandom);
    // The drain adds up until the mounter takes the report; one move is kept until then.
    m_heldReport.grabberPowerCost += outcome.mounterPowerCost;
    if (outcome.action == combat::TackledAction::None || m_heldReport.mount != combat::TackledAction::None) {
        return;
    }
    m_heldReport.mount = outcome.action;
    m_heldReport.victimClip = outcome.animId;
    m_heldReport.grabberClip = outcome.animId + 1;
    m_heldReport.ended = outcome.action != combat::TackledAction::Struggle;
    if (outcome.action == combat::TackledAction::Struggle) {
        m_heldReport.grabberDamage =
            m_ranges != nullptr ? m_ranges->damage(static_cast<std::size_t>(outcome.animId)) : 0;
    }
}

bool Fighter::mountableOnGround(const HumanAnimator& animator) const {
    // Out of health, in a pair, or a human nobody may grab: never. Coney stand-in: no scene or height test (the
    // circle's search passes no grabber), and the standing branch is the searches' own.
    if (m_health.depleted() || inPair() || hasFlag(flag::kUngrabbable)) {
        return false;
    }
    // Down: only in the grounded idle. Coney stand-in: the state and held bits that refuse the knockdown's reaction
    // and a ground hit's 195 are read through the clip.
    const std::uint32_t clip = animator.animId();
    if (m_victim.grounded()) {
        return clip == clips::kGroundedIdle;
    }
    // Rising: while less than half of 199 has played.
    if (clip != clips::kGroundedRise) {
        return false;
    }
    const anim::AnimTask* top = animator.tasks().top();
    return top != nullptr && top->duration() > 0.0F && top->time() / top->duration() < kRiseMountableShare;
}

void Fighter::reverseMount(Holdable& mounter, HumanAnimator& animator) {
    // Out from under the mount: the hold on this human ends, and with it the ground and any stun. Coney stand-in: the
    // pair is linked the other way at once (not at 242's end); the 0xc12200 refusal and push spheres are not read.
    m_holdState.reset();
    m_holdAttached = false;
    m_holdUnkept = 0;
    m_heldGrabber.reset();
    m_heldReport = GrabbedReport{};
    m_victim.clear();
    m_reacting = false;
    // On top: 242 then the mounting idle, seated onto the old mounter at 210 (seatMount()), in the mount.
    m_held = &mounter;
    m_target = &mounter;
    m_rear = false;
    m_pair = PairStage::Moving;
    m_mountPending = true;
    m_combat.startMounting();
    animator.playCombat(clips::one(static_cast<std::uint32_t>(combat::kMountReversal)), clips::kMountingIdle,
                        AnimState::Hold, clips::kPairFade, clips::kGrabHolds);
    // The old mounter plays 243 from this human's set, then lies in the mounted idle, mounted.
    mounter.playPaired(clips::one(static_cast<std::uint32_t>(combat::kMountReversal + 1)), animator.anims(),
                       clips::kMountedIdle, AnimState::Hold, TargetState::Mounted);
    mounter.setAttached(false);
    // A player's reversal is the statistics' combat event 4.
    if (m_player) {
        ++m_mountReversals;
    }
    logging::info(logging::Category::Combat, std::format("mount reversed: {} is on top", logName()));
}

void Fighter::escapeGrab(int clip, HumanAnimator& animator) {
    // The escape knocks the grabber down and stuns it; the escapee takes the clip's own damage, as at runtime.
    animator.playCombat(clips::one(clips::clipOf(clip)), kAnimFightIdle, AnimState::Attack, clips::kPairFade);
    if (m_ranges != nullptr) {
        m_health.apply(m_ranges->damage(static_cast<std::size_t>(clip)));
    }
    m_report.grabberClip = clip + 1;
    m_report.grabberKnockedDown = true;
    m_report.grabberStunned = true;
    m_grabbed.reset();
    m_reacting = true;
}

void Fighter::stunFor(HumanAnimator& animator, std::uint64_t nowMs, std::uint64_t durationMs) {
    m_victim.stunUntil(nowMs + durationMs);
    animator.playCombat(clips::one(static_cast<std::uint32_t>(combat::kStunLoop)),
                        static_cast<std::uint32_t>(combat::kStunLoop), AnimState::Hold);
}

void Fighter::endStun(std::uint64_t /*nowMs*/) {
    // The stun's time is over whatever now is: this update's step ends it (Victim::expireStun()).
    m_victim.expireStun();
}

void Fighter::releaseFromGrab(HumanAnimator& animator) {
    if (!m_grabbed.has_value()) {
        return;
    }
    m_grabbed.reset();
    animator.playCombat(clips::one(clips::kGrabLetGoReact), kAnimFightIdle, AnimState::Attack);
    m_reacting = true;
}

void Fighter::playCounter(const FighterInput& input, HumanAnimator& animator, anim::Vec3 target) {
    const int counter = combat::duckCounterClip(combat::victimSide(input.position, input.heading, target));
    m_combat.startCounter(counter, combat::combatTuning());
    // Its fade over the old tasks is 0 s, as an attack's. **Coney stand-ins** (#683): the 0.2 s Block_DuckCounter
    // gives its chained task, the blend into the idle after it, is not given (playCombat() takes a fade-in only); no
    // steer onto the foe over 0.1 s within the clip's far range; the block state 0x8000 is not cleared, as Coney's
    // duck keeps none; the push sphere is not turned off.
    animator.playCombat(clips::one(clips::clipOf(counter)), kAnimFightIdle, AnimState::Attack, kAttackFade,
                        clips::kCounterHolds);
}

float Fighter::counterRange() const { return combat::kDuckCounterReachScale * reachOf(combat::kDuckCounterFront); }

bool Fighter::riseCounter(const FighterInput& input, HumanAnimator& animator) {
    const std::uint32_t playing = animator.animId();
    const anim::AnimTask* top = animator.tasks().top();
    const anim::AnimClip* clip = animator.clip(playing);
    // 1. Free to react: no held bit but the duck's, the rise's, a step's or 389's, and not both stunned and in the
    // endless stun. A request made earlier lapses with it. The rise holds 0x8000 until its event 0x48 (frame 14 on the
    // disc) swaps it for the recovery's 0x40000, which is refused: the clip's events fire before this runs, so a
    // request on frame 14's update is refused too.
    // The stun's state lasts until its end clip (357) plays, after the stun's time and the clip playing.
    const bool free = (animator.flags() & ~combat::kFreeToReactHeld) == 0 &&
                      !(m_victim.stunned() && hasFlag(flag::kManualStun)) && !m_health.depleted() && !grabbed() &&
                      !m_holdState.has_value() && m_tandemRole == TandemRole::None;
    // Only a player asks: an AI's Grounded goal answers no while it is down, and that lasts through the rise.
    if (!m_player || !free) {
        m_riseCounterAsked = false;
        return false;
    }
    // 2. The request (record +0x14 = 0xe): square or cross this update while the clip playing fires its own 0x25.
    if (!m_riseCounterAsked && top != nullptr && clip != nullptr && m_clipSeen == playing &&
        combat::eventBetween(*clip, combat::kDuckCounterEvent, m_clipTimeSeen, top->time()) &&
        combat::asksDuckCounter(input.command)) {
        m_riseCounterAsked = true;
    }
    if (!m_riseCounterAsked) {
        return false;
    }
    // 3. The target: **Coney's stand-in** for the foe (the human who knocked him down, not kept by Coney's victim
    // side) is the target search's pick within the counter's range, which finds the nearest when there is one.
    const Combatant* found = pickTarget(input, counterRange(), m_target);
    if (found == nullptr) {
        return false;
    }
    // 4. The counter cuts the rise and ends the stun (and the ground, already left): the player acts again.
    m_riseCounterAsked = false;
    m_victim.clear();
    m_reacting = false;
    playCounter(input, animator, found->position());
    ++m_riseCounters;
    return true;
}

bool Fighter::duckCounter(const FighterInput& input, HumanAnimator& animator) {
    const std::uint32_t duck = clips::clipOf(combat::kBlockDodge);
    const bool ducking = animator.animId() == duck && animator.drivingClipPlaying();
    // 1. Asked for on an earlier update: the counter by the side its foe stands on now, once he is within the
    // counter's range, measured in 3D from where he stands on this update (Object_Distance 0x00229960, called at
    // 0x00255170). The foe is the attacker that made the player duck, read only while he is still among the targets;
    // no one else is countered, as the original's search without a foe has its result dropped (0x00255160).
    if (m_counterAsked) {
        const bool foeHere = m_duckFoe != nullptr && targetListed(input, m_duckFoe);
        if (foeHere) {
            const anim::Vec3 foe = m_duckFoe->position();
            if (anim::distance(foe, input.position) <= counterRange()) {
                playCounter(input, animator, foe);
                m_counterAsked = false;
                m_duckFoe = nullptr;
                ++m_duckCounters;
                return true;
            }
        }
        // **Coney's stand-in** (#683, known gap): the request lapses when the duck ends. The original keeps +0x14 = 0xe
        // until the human is no longer free to react (Human_IsFreeToReact 0x00225498, in 0x00254e78) or the counter
        // plays; that lifetime is not yet measured at runtime (docs/research/combat/index.md#block).
        if (!ducking) {
            m_counterAsked = false;
            m_duckFoe = nullptr;
        }
    }
    // 2. The duck's window: its own 0x25 events fire this update while square or cross is pressed or held.
    const anim::AnimTask* top = animator.tasks().top();
    const anim::AnimClip* clip = animator.clip(duck);
    if (!ducking || m_clipSeen != duck || top == nullptr || clip == nullptr) {
        return false;
    }
    if (combat::eventBetween(*clip, combat::kDuckCounterEvent, m_clipTimeSeen, top->time()) &&
        combat::asksDuckCounter(input.command)) {
        m_counterAsked = true;
        return true;
    }
    return false;
}

void Fighter::enterHold(TargetState targetState, HumanAnimator& animator, std::uint64_t nowMs) {
    // Going down starts the ground time; anything else ends a stun and the ground (as a passive target's does).
    if (targetState != TargetState::Grounded) {
        m_victim.clear();
    } else if (!m_victim.grounded()) {
        m_victim.knockDown(nowMs, false);
        logging::info(logging::Category::Combat, std::format("knock-down: {} by a hold", logName()));
    }
    // The hold's side is told afresh by the grabber each update (setRearHeld()).
    m_rearHeld = false;
    if (targetState == TargetState::Held || targetState == TargetState::Mounted) {
        // Taken into the hold: a grab it held, a catch on it, the attack and the steer it was making all end.
        if (!m_holdState.has_value()) {
            if (m_held != nullptr) {
                releaseHold(animator, false);
            }
            m_catch.reset();
            m_grabbed.reset();
            m_heldGrabber.reset();
            m_tacklePending = false;
            m_mountPending = false;
            m_combat.interrupt();
            m_combat.release();
            m_notice.reset();
            m_slideUpdates = 0;
            m_steer.clear();
        }
        m_holdState = targetState;
        m_holdUnkept = 0;
        m_brokenFrom.reset();
        return;
    }
    // Let go: the clip the grabber gave plays out before it acts again.
    m_holdState.reset();
    m_heldGrabber.reset();
    m_holdAttached = false;
    m_reacting = true;
}

void Fighter::freeFromLostGrabber(HumanAnimator& animator) {
    // As if the grabber's placement had broken the pair: the victim's side of the break (245 then the rise from the
    // mount, 107 from a rear hold, else 145), then the idle.
    const bool mounted = m_holdState == TargetState::Mounted;
    const std::uint32_t clip = animator.animId();
    const bool rear = clip == clips::kGrabRearHeld || clip == clips::kGrabReactFromRear;
    enterHold(TargetState::Standing, animator, 0);
    if (mounted) {
        static constexpr std::array<std::uint32_t, 2> kUp{clips::kBreakMountedVictim, clips::kGroundedRise};
        animator.playCombat(kUp, clips::kIdle, AnimState::Attack);
    } else {
        animator.playCombat(clips::one(rear ? clips::kBreakRearVictim : clips::kBreakFrontVictim), clips::kIdle,
                            AnimState::Attack);
    }
}

} // namespace coney::human
