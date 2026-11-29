// SPDX-License-Identifier: GPL-3.0-or-later
#include "human/human_animator.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

#include "core/assert.h"
#include "human/fighter_clips.h"
#include "human/locomotion_gate.h"

namespace coney::human {

namespace {

// The run start is the walk start's id plus one (414 after 413).
constexpr std::uint32_t kRunStartOffset = 1;
// The gait blend's value when a move starts: the walk, or the run for a run start.
constexpr float kWalkValue = 0.0F;
constexpr float kRunValue = 2.0F;
// The gait blend a running landing hands over to: the jog (the runtime landing went "from a jog back to the run";
// **Coney's choice** of the exact value).
constexpr float kJogValue = 1.0F;
// The share of the walk start that may have played for a run to replace it.
constexpr float kRunSwapLimit = 0.5F;
// Below this share of the walk speed a human that is not asked to move counts as standing (Coney's reading of "a
// quarter of the speed 0x00221580 returns", which getter that is being open).
constexpr float kIdleSpeedShare = 0.25F;
// The highest top move style the human's message 7 (his held object broken) pops.
constexpr std::uint8_t kStyleBrokenTop = 5;

// The bat's square 34 `BAT_COMBO_S1` (28 frames at 0.75). At runtime it lasted 37 updates and 389 followed on the 38th,
// one fewer than its frame count gives, while the bat's cross 36 (26 frames) lasted its 35
// (docs/research/combat-throws.md#bat-cross). **Coney stand-in**: why is open (an open question on that page), so only
// this clip hands over early (ClipThenNextTask's handOverEarly, which ends it on the update 37 gives) until the rule
// that ends clips is known.
constexpr std::uint32_t kAnimBatComboS1 = 34;

// The bits the locomotion's clips hold on the record +0x08 (docs/research/characters/index.md#the-record): a move's
// start clip, a jump's landing, the run stop and the climbs, and 389 after a move.
constexpr HeldFlags kStartClipHeld{.held = kFlagStartClip, .set = kFlagStartClip};
constexpr HeldFlags kLandingHeld{.held = kFlagLanding, .set = kFlagLanding};
constexpr HeldFlags kRunStopHeld{.held = kFlagRunStop, .set = kFlagRunStop};
constexpr HeldFlags kNormalFromFightHeld{.held = kFlagNormalFromFight, .set = kFlagNormalFromFight};

// Whether `state` is an action whose clips play out before the controller chooses again.
bool isAction(AnimState state) {
    return state == AnimState::Land || state == AnimState::RunStop || state == AnimState::Climb ||
           state == AnimState::Attack;
}

} // namespace

// @coney-only the default slot table (0x005105d8, copied by Human_ResetAnimSlots) as data: the ids Coney plays
AnimSlots AnimSlots::player() {
    AnimSlots slots;
    slots.ids[kSlotIdle] = 388;
    slots.ids[kSlotSneak] = 407;
    slots.ids[kSlotWalk] = 408;
    slots.ids[kSlotJog] = 409;
    slots.ids[kSlotRun] = 410;
    slots.ids[kSlotSprint] = 411;
    slots.ids[kSlotWalkStart] = 413;
    slots.ids[kSlotCombatIdle] = 358;
    slots.ids[kSlotCombatWalk] = 380;
    slots.ids[kSlotDropCycle] = 428;
    slots.ids[kSlotJumpLoop] = 434;
    slots.ids[kSlotRunStop] = 417;
    return slots;
}

Speeds speedsOf(const characters::AnimSet& anims, const AnimSlots& slots) {
    return Speeds{.base = anims.speed(slots.ids[kSlotCombatWalk]),
                  .sneak = anims.speed(slots.ids[kSlotSneak]),
                  .walk = anims.speed(slots.ids[kSlotWalk]),
                  .jog = anims.speed(slots.ids[kSlotJog]),
                  .run = anims.speed(slots.ids[kSlotRun]),
                  .sprint = anims.speed(slots.ids[kSlotSprint])};
}

std::size_t HumanAnimator::clipsMissing(const characters::AnimSet& anims, const AnimSlots& slots) {
    std::size_t missing = 0;
    for (const std::size_t slot : {kSlotIdle, kSlotWalk, kSlotJog, kSlotRun, kSlotSprint, kSlotWalkStart,
                                   kSlotDropCycle, kSlotJumpLoop, kSlotRunStop}) {
        missing += anims.clip(slots.ids[slot]) == nullptr ? 1 : 0;
    }
    missing += anims.clip(slots.ids[kSlotWalkStart] + kRunStartOffset) == nullptr ? 1 : 0;
    for (const std::uint32_t id : {kAnimJumpEnd, kAnimJumpEndRunning}) {
        missing += anims.clip(id) == nullptr ? 1 : 0;
    }
    for (std::uint32_t id = kAnimFirstClimb; id <= kAnimLastClimb; ++id) {
        missing += anims.clip(id) == nullptr ? 1 : 0;
    }
    return missing;
}

// @coney-only Coney's controller set-up: the slots given are the defaults every style is written over
HumanAnimator::HumanAnimator(const characters::AnimSet& anims, const AnimSlots& slots)
    : m_anims(&anims), m_slots(slots), m_defaults(slots), m_speeds(speedsOf(anims, slots)) {
    CONEY_ASSERT(clipsMissing(anims, slots) == 0);
    // A human is made standing: its idle, with nothing to fade from.
    m_tasks.change(idleLoop(), 0.0F);
    m_state = AnimState::Idle;
}

// @coney-only Coney's change of a human's anim set (a script's new character), the style on top kept
void HumanAnimator::changeAnims(const characters::AnimSet& anims) {
    CONEY_ASSERT(clipsMissing(anims, m_defaults) == 0);
    m_anims = &anims;
    // The style on top again, over the new set's clips.
    applyStyle(m_styles.top());
    // The clips the scripts gave came from the old set's level; the new character stands in its own idle.
    m_idleClip = nullptr;
    m_overrides.clear();
    m_tasks.change(idleLoop(), 0.0F);
    m_state = AnimState::Idle;
}

// Sets the factors the gait speeds are scaled by. The speeds the original's lines leave in m_speeds (a new anim set, a
// style change) are the clips' own, so a change in them or in the factors rebuilds the scaled ones from the clips;
// otherwise there is nothing to do, which is every step of a human nobody edits.
// @coney-only debug tooling: the Entity editor's speed scale and the Movement tunables
void HumanAnimator::setSpeedFactors(const Speeds& factors) {
    const auto same = [](const Speeds& a, const Speeds& b) {
        return a.base == b.base && a.sneak == b.sneak && a.walk == b.walk && a.jog == b.jog && a.run == b.run &&
               a.sprint == b.sprint;
    };
    if (same(m_speeds, m_applied) && same(factors, m_factors)) {
        return;
    }
    m_factors = factors;
    const Speeds clips = speedsOf(*m_anims, m_slots);
    m_speeds = Speeds{.base = clips.base * factors.base,
                      .sneak = clips.sneak * factors.sneak,
                      .walk = clips.walk * factors.walk,
                      .jog = clips.jog * factors.jog,
                      .run = clips.run * factors.run,
                      .sprint = clips.sprint * factors.sprint};
    m_applied = m_speeds;
}

anim::GaitClip HumanAnimator::slotClip(std::size_t slot) const {
    const std::uint32_t id = m_slots.ids[slot];
    return anim::GaitClip{.clip = clip(id), .animId = id};
}

// @coney-only Coney's reading of the run start: the walk start's next id, or the stealth walk start itself
std::uint32_t HumanAnimator::runStartId() const {
    return stealthStyle() ? m_slots.ids[kSlotWalkStart] : m_slots.ids[kSlotWalkStart] + kRunStartOffset;
}

// @orig 0x00253688 Human_ApplyMoveStyle (unknown)
void HumanAnimator::applyStyle(int style) {
    // Coney's guard: a slot whose clip this anim set lacks (a synthetic set, a character without the barrel clips)
    // keeps its default, and so does the walk start when its run start (the next id) is missing outside the hidden
    // style, so the controller always has every clip it plays.
    // **Coney's reading**: every human counts as a player here (styles 1-3 give a player slot 14 = 380). It changes no
    // slot, as Coney's defaults for every human hold 380 in slot 14; the original's non-player table holds 372 there.
    AnimSlots styled = styledSlots(m_defaults, style, true);
    for (std::size_t slot = 0; slot < AnimSlots::kCount; ++slot) {
        const std::uint32_t id = styled.ids.at(slot);
        if (id == m_defaults.ids.at(slot)) {
            continue;
        }
        const bool runStartMissing =
            slot == kSlotWalkStart && style != kStyleHidden && clip(id + kRunStartOffset) == nullptr;
        if (clip(id) == nullptr || runStartMissing) {
            styled.ids.at(slot) = m_defaults.ids.at(slot);
        }
    }
    m_slots = styled;
    m_speeds = speedsOf(*m_anims, m_slots);
}

// @coney-only Coney's controller choosing its anim state again (the original's state 0x20000000)
void HumanAnimator::rebuildOnSlots() {
    if (m_state == AnimState::Idle) {
        m_tasks.change(idleLoop(), kIdleFade);
    } else if (m_state == AnimState::Move && gaitBlendPlaying()) {
        buildMove(false);
    }
}

void HumanAnimator::setStealthStyle(bool on) {
    if (on) {
        // Pushed unless on top already, and only when the set has the stealth clips.
        if (stealthStyle() || !hasClip(kAnimStealthIdle) || !hasClip(kAnimStealthWalk) ||
            !hasClip(kAnimStealthWalkStart)) {
            return;
        }
        applyStyle(m_styles.push(kStyleHidden));
    } else {
        // Removed wherever it is; under the top it changes no slot.
        const int applied = m_styles.remove(kStyleHidden);
        if (applied < 0) {
            return;
        }
        applyStyle(applied);
    }
    // Standing, the idle's builder plays the transition first (`Human_BuildIdleTasks`, 0x0025f770): 634 going in, 394
    // coming out of 630. Moving, a new gait blend on the new clips carries on the old one.
    constexpr HeldFlags kTransitionHeld{.held = kFlagNormalFromFight, .set = kFlagNormalFromFight};
    if (m_state == AnimState::Idle) {
        const std::uint32_t transition = on ? kAnimStealthFromNormal : kAnimNormalFromStealth;
        const bool fromStealthIdle = animId() == kAnimStealthIdle;
        if (hasClip(transition) && (on || fromStealthIdle)) {
            m_tasks.change(clipThen(transition, idleLoop(), nullptr, kTransitionHeld), kIdleFade);
        } else {
            m_tasks.change(idleLoop(), kIdleFade);
        }
    } else if (m_state == AnimState::Move && gaitBlendPlaying()) {
        buildMove(false);
    }
}

void HumanAnimator::carryStyle(int set) {
    if (set <= 0 || set > 0xff) {
        return;
    }
    if (const int applied = m_styles.carry(static_cast<std::uint8_t>(set)); applied >= 0) {
        applyStyle(applied);
    }
}

void HumanAnimator::releaseStyle(int set, bool thrown) {
    // A throw pops a top style 1-6 whatever the held set is; otherwise, and at a drop, the held set (when it has one)
    // is removed.
    const std::uint8_t top = m_styles.top();
    const bool popped = thrown && top >= 1 && top <= kStyleGhetto;
    const bool removable = set > 0 && set <= 0xff;
    if (!popped && !removable) {
        return;
    }
    if (const int applied = popped ? m_styles.pop() : m_styles.remove(static_cast<std::uint8_t>(set)); applied >= 0) {
        applyStyle(applied);
    }
    // A dropped set 4 or 6 sets state 0x20000000: the anim state is chosen again on the plain slots.
    if (!thrown && (set == kStyleCarry || set == kStyleGhetto)) {
        rebuildOnSlots();
    }
}

void HumanAnimator::heldBrokenStyle() {
    // Only a top style of 1 to 5 comes off, whatever the object held; state 0x20000000 is set either way.
    if (const std::uint8_t top = m_styles.top(); top >= 1 && top <= kStyleBrokenTop) {
        applyStyle(m_styles.pop());
    }
    rebuildOnSlots();
}

std::uint32_t HumanAnimator::pickUpLoop(int set, bool hidden, bool inStance) {
    // The object's style for the moment, as the original pushes it around reading the loop's slot.
    const auto style = static_cast<std::uint8_t>(set);
    const bool pushed = !hidden || style == kStyleGhetto || style == kStyleCarry;
    if (pushed) {
        applyStyle(m_styles.push(style));
    }
    const std::uint32_t loop = m_slots.ids.at(inStance ? kSlotCombatIdle : kSlotIdle);
    if (pushed) {
        applyStyle(m_styles.pop());
    }
    return loop;
}

std::unique_ptr<anim::GaitBlendTask> HumanAnimator::gaitBlend(float value, float phase) const {
    const std::array<anim::GaitClip, 5> clips{slotClip(kSlotWalk), slotClip(kSlotJog), slotClip(kSlotRun),
                                              slotClip(kSlotSprint), slotClip(kSlotSprint)};
    // The locomotion blends play at the human's speed multiplier (+0x3a4), 1.0 in play.
    return std::make_unique<anim::GaitBlendTask>(clips, value, kGaitValueSpeed, 1.0F, anim::kGaitBlendFlags, phase);
}

void HumanAnimator::setIdleClip(const anim::AnimClip* clip) {
    if (clip == m_idleClip) {
        return;
    }
    m_idleClip = clip;
    if (m_state == AnimState::Idle) {
        m_tasks.change(idleLoop(), kIdleFade);
    }
}

void HumanAnimator::setOverride(std::uint32_t id, const anim::AnimClip* clip) {
    if (clip == nullptr) {
        m_overrides.erase(id);
    } else {
        m_overrides[id] = clip;
    }
}

const anim::AnimClip* HumanAnimator::clip(std::uint32_t id) const {
    if (const auto found = m_overrides.find(id); found != m_overrides.end()) {
        return found->second;
    }
    return m_anims->clip(id);
}

std::unique_ptr<anim::AnimTask> HumanAnimator::idleLoop() const {
    const anim::GaitClip idle = slotClip(kSlotIdle);
    if (m_idleClip != nullptr) {
        return std::make_unique<anim::LoopTask>(*m_idleClip, idle.animId, 1.0F, 0U);
    }
    return std::make_unique<anim::LoopTask>(*idle.clip, idle.animId, m_anims->rate(idle.animId), 0U);
}

std::unique_ptr<anim::AnimTask> HumanAnimator::clipThen(std::uint32_t id, std::unique_ptr<anim::AnimTask> next,
                                                        const characters::AnimSet* from, HeldFlags held) const {
    // Single clips have no task flags, so their root motion moves the body. A paired clip is the attacker's, at the
    // attacker's rate (the original's type 6 task); it plays on this human like any other.
    const characters::AnimSet& set = from != nullptr ? *from : *m_anims;
    const anim::AnimClip* played = from != nullptr ? from->clip(id) : clip(id);
    auto task = std::make_unique<anim::ClipThenNextTask>(*played, id, set.rate(id), 0U, std::move(next), 0.0F,
                                                         id == kAnimBatComboS1);
    task->holdFlags(held.held, held.set);
    return task;
}

bool HumanAnimator::drivingClipPlaying() const {
    const anim::AnimTask* top = m_tasks.top();
    return top != nullptr && top->type() == anim::AnimTaskType::ClipThenNext;
}

bool HumanAnimator::gaitBlendPlaying() const {
    const anim::AnimTask* top = m_tasks.top();
    return top != nullptr && top->type() == anim::AnimTaskType::GaitBlend;
}

bool HumanAnimator::startClipPlaying() const { return m_state == AnimState::Move && drivingClipPlaying(); }

bool HumanAnimator::actionPlaying() const { return isAction(m_state) && drivingClipPlaying(); }

std::uint32_t HumanAnimator::animId() const {
    const anim::AnimTask* top = m_tasks.top();
    return top != nullptr ? top->animId() : 0;
}

float HumanAnimator::gaitValue() const {
    const auto* blend = dynamic_cast<const anim::GaitBlendTask*>(m_tasks.top());
    return blend != nullptr ? blend->value() : -1.0F;
}

void HumanAnimator::advance(float seconds) { m_tasks.advance(seconds); }

void HumanAnimator::buildIdle() {
    // Over a start clip the fade depends on how much of it has played.
    float fade = kIdleFade;
    if (startClipPlaying()) {
        const anim::AnimTask& start = *m_tasks.top();
        fade = start.time() / start.rate() < kStartClipEarly ? kIdleFadeEarlyStart : kIdleFadeLateStart;
    }
    // The fade holds 0x10000000 while it runs, which gates the stick's velocity: after a walk stop or a block the
    // stick turns the human on the spot for those updates and the move starts only once the fade is over
    // (docs/research/tasks.md#locomotion-gate).
    m_tasks.change(idleLoop(), fade, kFlagStartClip);
}

void HumanAnimator::buildMove(bool run) {
    const anim::AnimTask* top = m_tasks.top();
    // Already moving (the newest task is a gait blend): a new blend that carries on the old one's value, rounded down,
    // and its cycle.
    if (top != nullptr && (top->flags() & anim::kTaskGaitBlendMark) != 0) {
        const auto& old = dynamic_cast<const anim::GaitBlendTask&>(*top);
        m_tasks.change(gaitBlend(std::floor(std::min(old.value(), 3.0F)), old.phase()), kMoveFadeMoving);
        return;
    }
    // From standing: the walk start (or the run start) at once, handing over to a gait blend at the walk (or run) when
    // less than an update of it is left (13 updates at runtime).
    const std::uint32_t startId = run ? runStartId() : m_slots.ids[kSlotWalkStart];
    auto start = std::make_unique<anim::ClipThenNextTask>(*clip(startId), startId, m_anims->rate(startId), 0U,
                                                          gaitBlend(run ? kRunValue : kWalkValue, 0.0F), 0.0F, true);
    start->holdFlags(kStartClipHeld.held, kStartClipHeld.set);
    m_tasks.change(std::move(start), 0.0F);
}

void HumanAnimator::buildFall() {
    const anim::GaitClip drop = slotClip(kSlotDropCycle);
    m_tasks.change(std::make_unique<anim::LoopTask>(*drop.clip, drop.animId, m_anims->rate(drop.animId), 0U),
                   kIdleFade);
}

void HumanAnimator::startJump() {
    const anim::GaitClip loop = slotClip(kSlotJumpLoop);
    m_tasks.change(std::make_unique<anim::LoopTask>(*loop.clip, loop.animId, m_anims->rate(loop.animId), 0U),
                   kJumpFade);
    m_state = AnimState::Jump;
}

void HumanAnimator::startLanding(bool movingOn) {
    if (movingOn) {
        m_tasks.change(clipThen(kAnimJumpEndRunning, gaitBlend(kJogValue, 0.0F), nullptr, kLandingHeld), kLandFade);
    } else {
        m_tasks.change(clipThen(kAnimJumpEnd, idleLoop(), nullptr, kLandingHeld), kLandFade);
    }
    m_state = AnimState::Land;
}

void HumanAnimator::startRunStop() {
    m_tasks.change(clipThen(m_slots.ids[kSlotRunStop], idleLoop(), nullptr, kRunStopHeld), kMoveFadeMoving);
    m_state = AnimState::RunStop;
}

void HumanAnimator::startClimb(std::uint32_t firstId, bool running) {
    // The three clips in turn, then the run carries on (from a run) or the idle.
    std::unique_ptr<anim::AnimTask> after =
        running ? std::unique_ptr<anim::AnimTask>(gaitBlend(kRunValue, 0.0F)) : idleLoop();
    std::unique_ptr<anim::AnimTask> chain = clipThen(firstId + 2, std::move(after), nullptr, kRunStopHeld);
    chain = clipThen(firstId + 1, std::move(chain), nullptr, kRunStopHeld);
    chain = clipThen(firstId, std::move(chain), nullptr, kRunStopHeld);
    // No fade-in: the first clip moves the body at its full root speed from its first update, as at runtime
    // (docs/research/characters-traversal.md#climb).
    m_tasks.change(std::move(chain), 0.0F);
    m_state = AnimState::Climb;
}

void HumanAnimator::settleToIdle() {
    buildIdle();
    m_state = AnimState::Idle;
}

bool HumanAnimator::idleFading() const { return m_state == AnimState::Idle && (flags() & kFlagStartClip) != 0; }

void HumanAnimator::stopToIdle() {
    m_tasks.change(idleLoop(), kIdleFade);
    m_state = AnimState::Idle;
}

void HumanAnimator::playCombat(std::span<const std::uint32_t> clips, std::uint32_t loop, AnimState state, float fade,
                               HeldFlags held) {
    playChain(clips, nullptr, loop, state, fade, held);
}

void HumanAnimator::playPaired(std::span<const std::uint32_t> clips, const characters::AnimSet& attacker,
                               std::uint32_t loop, AnimState state, float fade, HeldFlags held) {
    playChain(clips, &attacker, loop, state, fade, held);
}

// A death chain that starts with another human's clip (Victim::die()'s named dying clip).
// @coney-only Coney's task chain; the original builds its tasks in Human_PlayDeathReaction itself
void HumanAnimator::playPairedThenOwn(std::uint32_t paired, const characters::AnimSet& attacker,
                                      std::span<const std::uint32_t> clips, std::uint32_t loop, AnimState state,
                                      float fade, HeldFlags held) {
    // Built from the end: the loop, this human's clips, then the other human's clip first.
    std::unique_ptr<anim::AnimTask> chain = chainLoop(loop);
    for (auto it = clips.rbegin(); it != clips.rend(); ++it) {
        if (clip(*it) != nullptr) {
            chain = clipThen(*it, std::move(chain), nullptr, held);
        }
    }
    if (attacker.clip(paired) != nullptr) {
        chain = clipThen(paired, std::move(chain), &attacker, held);
    }
    m_tasks.change(std::move(chain), fade);
    m_state = state;
}

// The loop a combat chain ends in.
// @coney-only the loop task Coney's chains end in
std::unique_ptr<anim::AnimTask> HumanAnimator::chainLoop(std::uint32_t loop) const {
    if (const anim::AnimClip* own = clip(loop); own != nullptr) {
        return std::make_unique<anim::LoopTask>(*own, loop, m_anims->rate(loop), 0U);
    }
    return idleLoop();
}

// Combat's chain of clips into a loop.
// @coney-only Coney's task chain behind playCombat() and playPaired()
void HumanAnimator::playChain(std::span<const std::uint32_t> clips, const characters::AnimSet* from, std::uint32_t loop,
                              AnimState state, float fade, HeldFlags held) {
    // The loop last (this human's own), then each clip handing over to what follows it, built from the end.
    std::unique_ptr<anim::AnimTask> chain = chainLoop(loop);
    for (auto it = clips.rbegin(); it != clips.rend(); ++it) {
        if ((from != nullptr ? from->clip(*it) : clip(*it)) != nullptr) {
            chain = clipThen(*it, std::move(chain), from, *it == kAnimNormalFromFight ? kNormalFromFightHeld : held);
        }
    }
    m_tasks.change(std::move(chain), fade);
    m_state = state;
}

void HumanAnimator::playTagEnd(bool stance) {
    // Built from the end: the idle, or in the stance the fight idle after its transition, then 336 before them.
    constexpr std::uint32_t kEndHeld = 0x800000;
    constexpr std::uint32_t kStanceHeld = 0x80000;
    constexpr float kEndFade = 0.05F;
    std::unique_ptr<anim::AnimTask> chain;
    if (const anim::AnimClip* idle = clip(kAnimFightIdle); stance && idle != nullptr) {
        chain = std::make_unique<anim::LoopTask>(*idle, kAnimFightIdle, m_anims->rate(kAnimFightIdle), 0U);
    } else {
        chain = idleLoop();
    }
    std::uint32_t endHeld = kEndHeld;
    if (stance) {
        // The stance's 0x80000 is set at once, so 336 sets it too; 359 holds it after 336 lets it go.
        endHeld |= kStanceHeld;
        constexpr std::uint32_t kTransition = kAnimFightIdle + 1;
        if (hasClip(kTransition)) {
            chain =
                clipThen(kTransition, std::move(chain), nullptr, HeldFlags{.held = kStanceHeld, .set = kStanceHeld});
        }
    }
    if (hasClip(clips::kTaggingEnd)) {
        chain = clipThen(clips::kTaggingEnd, std::move(chain), nullptr, HeldFlags{.held = endHeld, .set = endHeld});
    }
    m_tasks.change(std::move(chain), kEndFade);
    m_state = AnimState::Attack;
}

void HumanAnimator::playCombatThenRun(std::span<const std::uint32_t> clips, float fade, HeldFlags held) {
    std::unique_ptr<anim::AnimTask> chain = gaitBlend(kRunValue, 0.0F);
    for (auto it = clips.rbegin(); it != clips.rend(); ++it) {
        if (hasClip(*it)) {
            chain = clipThen(*it, std::move(chain), nullptr, held);
        }
    }
    m_tasks.change(std::move(chain), fade);
    m_state = AnimState::Attack;
}

void HumanAnimator::playScripted(const anim::AnimClip& clip, std::uint32_t animId, float rate, float fade,
                                 HeldFlags held, bool handOverEarly) {
    // One clip handing over to the idle, as a combat clip does; the controller chooses again once it is over.
    auto task = std::make_unique<anim::ClipThenNextTask>(clip, animId, rate, 0U, idleLoop(), 0.0F, handOverEarly);
    task->holdFlags(held.held, held.set);
    m_tasks.change(std::move(task), fade);
    m_state = AnimState::Attack;
}

void HumanAnimator::playWorkout(const anim::AnimClip& enter, const std::array<const anim::AnimClip*, 3>& loops) {
    const std::array<anim::GaitClip, 5> clips{
        anim::GaitClip{loops[0], kAnimWorkoutLoop}, anim::GaitClip{loops[1], kAnimWorkoutLoop + 1},
        anim::GaitClip{loops[2], kAnimWorkoutLoop + 2}, anim::GaitClip{loops[2], kAnimWorkoutLoop + 2},
        anim::GaitClip{loops[2], kAnimWorkoutLoop + 2}};
    auto blend = std::make_unique<anim::GaitBlendTask>(clips, 0.0F, kWorkoutBlendSpeed, 1.0F,
                                                       anim::kTaskContinuous | anim::kTaskNoRootVelocity);
    m_tasks.change(std::make_unique<anim::ClipThenNextTask>(enter, kAnimWorkoutEnter, 1.0F, 0U, std::move(blend)),
                   kWorkoutFade);
    m_state = AnimState::Workout;
}

anim::GaitBlendTask* HumanAnimator::workoutLoop() const {
    if (m_state != AnimState::Workout) {
        return nullptr;
    }
    auto* blend = dynamic_cast<anim::GaitBlendTask*>(m_tasks.top());
    return blend != nullptr && blend->animId() >= kAnimWorkoutLoop ? blend : nullptr;
}

void HumanAnimator::endWorkout(const anim::AnimClip* exit) {
    if (m_state != AnimState::Workout) {
        return;
    }
    if (exit != nullptr) {
        playScripted(*exit, kAnimWorkoutExit, 1.0F, kCombatFade, HeldFlags{});
        return;
    }
    buildIdle();
    m_state = AnimState::Idle;
}

void HumanAnimator::playCombatWalk(std::uint32_t walk) {
    // The Animation player's clip (Coney's debug tool) plays out first: the lock, which the human renews every update,
    // takes over once it ends.
    if (debugClipPlaying()) {
        return;
    }
    std::uint32_t id = walk;
    if (clip(id) == nullptr) {
        id = clip(kAnimFightIdle) != nullptr ? kAnimFightIdle : m_slots.ids[kSlotIdle];
    }
    if (m_state == AnimState::CombatWalk && animId() == id) {
        return;
    }
    // The velocity is the human's, so the clip's own root velocity is not sampled.
    m_tasks.change(std::make_unique<anim::LoopTask>(*clip(id), id, m_anims->rate(id), anim::kTaskNoRootVelocity),
                   kCombatFade);
    m_state = AnimState::CombatWalk;
}

void HumanAnimator::playDebugClip(const anim::AnimClip& clip, std::uint32_t animId, float rate, bool loop,
                                  bool inPlace) {
    // In place, the root's velocity and turn are not sampled, as the locomotion's own loops do it.
    const std::uint32_t flags = inPlace ? (anim::kTaskNoRootVelocity | anim::kTaskNoRootTurn) : 0U;
    std::unique_ptr<anim::AnimTask> task;
    if (loop) {
        task = std::make_unique<anim::LoopTask>(clip, animId, rate, flags);
    } else {
        // Once, then the idle; choose() sees the hand-over (the task is no longer the newest) and chooses again.
        task = std::make_unique<anim::ClipThenNextTask>(clip, animId, rate, flags, idleLoop());
    }
    m_debugTask = task.get();
    // No fade: the clip shows from its first frame, so what plays is the whole clip.
    m_tasks.change(std::move(task), 0.0F);
    m_state = AnimState::Debug;
}

void HumanAnimator::stopDebugClip() {
    if (!debugClipPlaying()) {
        return;
    }
    buildIdle();
    m_state = AnimState::Idle;
    m_debugTask = nullptr;
}

bool HumanAnimator::debugClipPlaying() const {
    return m_state == AnimState::Debug && m_debugTask != nullptr && m_tasks.top() == m_debugTask;
}

void HumanAnimator::leaveCombatWalk() {
    if (m_state == AnimState::CombatWalk) {
        buildIdle();
        m_state = AnimState::Idle;
    }
}

void HumanAnimator::endHold() {
    if (m_state == AnimState::Hold) {
        m_state = AnimState::Idle;
    }
}

bool HumanAnimator::settling() const {
    return m_state == AnimState::Attack && drivingClipPlaying() && animId() == kAnimNormalFromFight;
}

void HumanAnimator::choose(const AnimInputs& inputs) {
    // The Animation player's clip plays out (a loop until it is stopped or replaced); once it has handed over to the
    // idle, the controller chooses from there.
    if (m_state == AnimState::Debug) {
        if (debugClipPlaying()) {
            return;
        }
        m_debugTask = nullptr;
        const anim::AnimTask* top = m_tasks.top();
        m_state = top != nullptr && top->type() == anim::AnimTaskType::GaitBlend ? AnimState::Move : AnimState::Idle;
    }
    // A held combat pose stays until combat plays something else.
    if (m_state == AnimState::Hold || m_state == AnimState::CombatWalk || m_state == AnimState::Workout) {
        return;
    }
    // An action's clips play out (but a move's closing 389 gives way to a move asked for); then the state is whatever
    // they handed over to.
    if (isAction(m_state)) {
        if (drivingClipPlaying() && !(settling() && inputs.wantsMove)) {
            return;
        }
        const anim::AnimTask* top = m_tasks.top();
        m_state = top != nullptr && top->type() == anim::AnimTaskType::GaitBlend ? AnimState::Move : AnimState::Idle;
    }
    // The jump loop plays until the human lands (which starts the landing).
    if (m_state == AnimState::Jump && inputs.airborne) {
        return;
    }
    // The state: falling, moving (asked to, or still going faster than a quarter of the walk), or idle. A start clip
    // no longer asked for gives way to the idle at once whatever its root motion's speed, as the idle's builder fades
    // over a start clip still playing (`0x0025f770`, docs/research/characters-animation.md#clip-selection).
    AnimState next = AnimState::Idle;
    if (inputs.airborne) {
        next = AnimState::Fall;
    } else if (inputs.wantsMove || (inputs.speed >= kIdleSpeedShare * m_speeds.walk && !startClipPlaying())) {
        next = AnimState::Move;
    }
    // While the idle's fade holds 0x10000000 the move waits: the walk start begins the update the fade ends (at
    // runtime 388 for 5 updates after a block or a walk stop, then 413). **Coney's reading** of how the original holds
    // it back (the locomotion's state code 5 while the velocity is gated is not modelled).
    if (next == AnimState::Move && idleFading()) {
        return;
    }
    // A change of state calls its builder.
    if (next != m_state) {
        switch (next) {
        case AnimState::Idle:
            buildIdle();
            break;
        case AnimState::Move:
            buildMove(inputs.wantsRun);
            break;
        case AnimState::Fall:
            buildFall();
            break;
        case AnimState::None:
        case AnimState::Jump:
        case AnimState::Land:
        case AnimState::RunStop:
        case AnimState::Climb:
        case AnimState::Attack:
        case AnimState::Hold:
        case AnimState::CombatWalk:
        case AnimState::Workout:
        case AnimState::Debug:
            break;
        }
        m_state = next;
        return;
    }
    if (m_state != AnimState::Move) {
        return;
    }
    // A walk start that has played less than half its length becomes a run start when a run is asked for.
    const anim::AnimTask* top = m_tasks.top();
    if (top != nullptr && top->type() == anim::AnimTaskType::ClipThenNext &&
        top->animId() == m_slots.ids[kSlotWalkStart] && runStartId() != m_slots.ids[kSlotWalkStart] &&
        inputs.wantsRun && top->normalisedTime() < kRunSwapLimit) {
        const std::uint32_t runId = runStartId();
        const anim::AnimClip* runStart = clip(runId);
        const float startAt = top->normalisedTime() * runStart->duration;
        const float fade = std::min(kMoveFadeMoving, top->duration());
        m_tasks.change(std::make_unique<anim::ClipThenNextTask>(*runStart, runId, m_anims->rate(runId), 0U,
                                                                gaitBlend(kRunValue, 0.0F), startAt, true),
                       fade);
        return;
    }
    // While moving, the gait blend's target follows the speed every update.
    if (auto* blend = dynamic_cast<anim::GaitBlendTask*>(m_tasks.top()); blend != nullptr) {
        blend->setTarget(gaitBlendForSpeed(inputs.speed, m_speeds));
    }
}

} // namespace coney::human
