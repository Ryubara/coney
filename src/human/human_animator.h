// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <utility>

#include "animation/anim_pose.h"
#include "animation/anim_task.h"
#include "characters/anim_set.h"
#include "human/locomotion.h"
#include "human/move_styles.h"

// A human's animation controller: each update it picks an anim state from what the human is doing and, when the state
// changes, builds the animation tasks for it; while moving it keeps the gait blend's target on the speed. The human
// starts the actions (a jump, its landing, a run stop, a climb) itself; their clips play out before the controller
// chooses again.
// Research: docs/research/characters-animation.md#clip-selection

namespace coney::human {

/// The anim slots a human plays its locomotion from, by slot number (docs/research/characters-animation.md#anim-slots).
struct AnimSlots {
    static constexpr std::size_t kCount = 35;
    std::array<std::uint32_t, kCount> ids{};

    /// The player's slots as read from Rembrandt at runtime: the default table's locomotion ids and combat idle (slot
    /// 11, which a pick-up in the fight stance returns to), with slot 14 = 380. Only the slots Coney uses are filled;
    /// the rest are 0.
    [[nodiscard]] static AnimSlots player();
};

/// Slot numbers the locomotion uses.
inline constexpr std::size_t kSlotIdle = 0;
inline constexpr std::size_t kSlotSneak = 3;
inline constexpr std::size_t kSlotWalk = 4;
inline constexpr std::size_t kSlotJog = 5;
inline constexpr std::size_t kSlotRun = 6;
inline constexpr std::size_t kSlotSprint = 7;
inline constexpr std::size_t kSlotWalkStart = 10;
inline constexpr std::size_t kSlotCombatIdle = 11;
inline constexpr std::size_t kSlotCombatWalk = 14;
inline constexpr std::size_t kSlotDropCycle = 26;
inline constexpr std::size_t kSlotJumpLoop = 30;
inline constexpr std::size_t kSlotRunStop = 33;

/// The hidden move style (`0x14`, docs/research/stealth.md#sneaking): 630 `STEALTH_IDLE` for the idle, 633
/// `STEALTH_WALK` for the sneak and the walk, 631 `STEALTH_WALK_START` for the walk and the run start; the jog, run and
/// sprint keep theirs.
inline constexpr std::uint32_t kAnimStealthIdle = 630;
inline constexpr std::uint32_t kAnimStealthWalkStart = 631;
inline constexpr std::uint32_t kAnimStealthWalk = 633;
/// The idle's way into the hidden style (634 `STEALTH_TRANSITION_FROM_NORMAL`) and out of it (394
/// `NORMAL_TRANSITION_FROM_STEALTH`).
inline constexpr std::uint32_t kAnimStealthFromNormal = 634;
inline constexpr std::uint32_t kAnimNormalFromStealth = 394;

/// The jump's landing clips (not slots): 435 standing (jump end), 436 moving on (jump end running).
inline constexpr std::uint32_t kAnimJumpEnd = 435;
inline constexpr std::uint32_t kAnimJumpEndRunning = 436;
/// The climb clips: 437 to 460, four climbs of a standing and a running chain of three (src/human/climb.h).
inline constexpr std::uint32_t kAnimFirstClimb = 437;
inline constexpr std::uint32_t kAnimLastClimb = 460;

/// Anim states, by the original's numbers where it has them.
enum class AnimState : std::int8_t {
    None = -1, ///< Nothing built yet.
    Idle = 0,
    Move = 4,
    Jump = 25,     ///< The jump loop (slot 30) until the landing.
    Fall = 26,     ///< A drop: **Coney's builder** loops the drop cycle (slot 26).
    Land = 27,     ///< A jump's landing clip, then the gait blend or the idle.
    RunStop = 101, ///< **Coney's**: the run stop (slot 33) after a run's or a sprint's skid, then the idle.
    Climb = 102,   ///< **Coney's**: a climb's three clips, then the gait blend or the idle.
    Attack = 103,  ///< **Coney's**: combat clips played once (an attack, a reaction), then what follows them.
    Hold = 104,    ///< **Coney's**: a held combat pose (a block, a grab, a mount, a mugging) until combat changes it.
    CombatWalk =
        105, ///< **Coney's**: locked onto a target, the combat walk (380-387) or the fight idle, set by the human.
    Workout = 106, ///< **Coney's**: a workout's enter clip, then its loop blend, until the workout ends.
    Debug = 107, ///< **Coney's own**: the debug menus' Animation player plays a clip (HumanAnimator::playDebugClip()).
};

/// The bits of the human's record `+0x08` a clip task holds while it plays and sets as it starts
/// (anim::AnimTask::holdFlags(), docs/research/tasks.md#held-flags). `set` is a part of `held`.
struct HeldFlags {
    std::uint32_t held = 0;
    std::uint32_t set = 0;
};

/// What the controller decides from, each update.
struct AnimInputs {
    float speed = 0.0F;     ///< The human's horizontal speed, m/s.
    bool wantsMove = false; ///< The stick asks for movement (above the dead zone).
    bool wantsRun = false;  ///< The stick asks for a run (above kRunThreshold).
    bool airborne = false;  ///< The human is falling or jumping.
};

/// The fade lengths of the builders, seconds.
inline constexpr float kIdleFade = 0.15F;
inline constexpr float kIdleFadeEarlyStart = 1.0F / 15.0F;
inline constexpr float kIdleFadeLateStart = 0.2F;
inline constexpr float kStartClipEarly = 0.1333F;
inline constexpr float kMoveFadeMoving = 0.1333F;
/// The jump loop's fade (the state 25 builder's 0.1 s).
inline constexpr float kJumpFade = 0.1F;
/// The landing's fade: none. **Coney's reading**: at runtime 436 moved the body at its full 4.23 m/s from its first
/// update, which a fade from the jump loop would blend down (docs/research/feel.md).
inline constexpr float kLandFade = 0.0F;
/// The fade into a combat clip, seconds. **Coney's choice** (the combat builders are not researched).
inline constexpr float kCombatFade = 0.1F;
/// A workout's start: the fade-out it pushes (0.1333 s) and its loop blend's speed (16 units a second).
inline constexpr float kWorkoutFade = 0.1333F;
inline constexpr float kWorkoutBlendSpeed = 16.0F;
/// The workout's anim ids: the enter and exit clips and the first loop clip (slots 691-695).
inline constexpr std::uint32_t kAnimWorkoutEnter = 691;
inline constexpr std::uint32_t kAnimWorkoutExit = 692;
inline constexpr std::uint32_t kAnimWorkoutLoop = 693;
/// The fade into a new attack from the pose before it: none, so the attack's own pose shows from its first update.
/// The standing starts push a fade task (type 9) of 0 s over the old tasks (`AnimTaskBlendOut_Construct` with `f12`
/// cleared, at `0x0026281c` in `Attack_Start` and `0x0026248c` in `Attack_StartSolo`, and the same in StartSnap,
/// StartAtTarget and StartGrounded); the 0.2 s each passes to `AnimTaskChained_Construct` is the clip's blend into the
/// idle after it, at its end (docs/research/combat-moves.md#input). The charge and the run attacks (0, 23, 24, 501)
/// show their pose at once too: `Player_StartCharge` pushes a layer whose 0.3 s fade-in its 0 s fade-out skips
/// (`AnimTask5_Construct` at `0x00264b7c`). **Coney stand-in**: the end blend is not built (the clip hands over at
/// once); a chain step, which the original swaps into the running task (its blend not traced), keeps kCombatFade.
/// The dive fades in over kDiveFade instead.
/// @orig 0x002625a8 Attack_Start (unknown)
inline constexpr float kAttackFade = 0.0F;
/// The fade into the dive (anim 1) from the pose before it: `Player_StartDive` pushes its fade task over 0.2 s
/// (`AnimTaskBlendOut_Construct`, the call at `0x002649f0`), and gives its clip no end blend
/// (docs/research/combat-moves.md#input).
/// @orig 0x00264878 Player_StartDive (unknown)
inline constexpr float kDiveFade = 0.2F;
/// The fight idle (358, `ANIM_FIGHT_IDLE`) the attacks return to (docs/research/combat/index.md#attacks).
inline constexpr std::uint32_t kAnimFightIdle = 358;
/// 389 `NORMAL_FROM_FIGHT`, which a move ends in with the stick at rest: it holds neither a press nor the stick, which
/// replaces it at once (docs/research/combat/index.md#input-return).
inline constexpr std::uint32_t kAnimNormalFromFight = 389;
/// The gait blend's value speed, units a second, for the locomotion.
inline constexpr float kGaitValueSpeed = 10.0F;

/// The human's speeds from its anim set and slots: each slot's clip's root motion.
/// @orig 0x00254078 Human_ComputeSpeeds (unknown)
[[nodiscard]] Speeds speedsOf(const characters::AnimSet& anims, const AnimSlots& slots);

/// One human's animation: its task stack and the controller that fills it.
class HumanAnimator {
  public:
    /// A controller over `anims` (which must outlive it) with `slots`, standing in its idle at once. Every clip the
    /// controller plays must exist (checked by CONEY_ASSERT; see clipsMissing()).
    HumanAnimator(const characters::AnimSet& anims, const AnimSlots& slots);

    /// Plays `anims` (which must outlive it, with every clip the controller plays) from now on, as a new controller
    /// over it would: standing in its idle at once, the scripts' idle and override clips dropped. The start hook, the
    /// flags and whether events are kept stay, since they belong to the human, not to the anim set.
    void changeAnims(const characters::AnimSet& anims);

    /// How many of the clips the controller plays (slots 0, 4-7, 10, 26, 30 and 33, the run start, the two landings
    /// and the 24 climb clips) `anims` lacks; 0 when it can run.
    [[nodiscard]] static std::size_t clipsMissing(const characters::AnimSet& anims, const AnimSlots& slots);

    /// Advances every task by `seconds` (the instance's animation step).
    void advance(float seconds);
    /// Picks the anim state and builds its tasks when it changes; in the move state also sets the gait blend's
    /// target from the speed, and swaps a walk start for a run start when a run is asked for early in it. While an
    /// action's clips play (a landing, a run stop, a climb) nothing changes; the jump loop plays until the landing.
    /// @orig 0x00259578 Human_ChooseAnimState (unknown)
    void choose(const AnimInputs& inputs);

    /// The jump: the jump loop (slot 30) after a 0.1 s fade.
    /// @orig 0x0025cf30 Human_BuildJumpTasks (unknown)
    void startJump();
    /// A jump's landing: moving on (the stick above the dead zone), the jump end running (436) handing over to a gait
    /// blend at the jog; otherwise the jump end (435) and then the idle, with no fade (kLandFade).
    /// @orig 0x0025d390 Human_BuildLandTasks (unknown)
    void startLanding(bool movingOn);
    /// The run stop after a run's or a sprint's skid (slot 33, 417), then the idle. **Coney's**: what plays it is not
    /// traced; the move fade of 0.1333 s is Coney's too.
    void startRunStop();
    /// A climb: the chain `firstId`, + 1, + 2, then a gait blend at the run (`running`) or the idle, with no fade-in
    /// (docs/research/characters-traversal.md#climb).
    void startClimb(std::uint32_t firstId, bool running);
    /// Ends whatever plays with the idle (a climb that cannot go on).
    void stopToIdle();
    /// Leaves for the idle through its builder (the block let go): its fade holds `0x10000000` while it runs, so the
    /// stick turns the human on the spot and the move waits for its end (idleFading()).
    void settleToIdle();
    /// Whether the idle's fade still runs, holding `0x10000000` on the record `+0x08` (5 updates of 0.15 s): the
    /// stick's velocity is gated and a move waits (docs/research/tasks.md#locomotion-gate).
    [[nodiscard]] bool idleFading() const;
    /// Combat: plays `clips` in turn, each once, then `loop` looping, after a fade of `fade`. `state` is
    /// AnimState::Attack (the controller chooses again once the clips are over, the loop standing for the idle) or
    /// AnimState::Hold (nothing changes until combat plays something else). Ids the anim set lacks are skipped; a
    /// missing loop is the idle's (slot 0). Each clip's task holds `held` on the record `+0x08`
    /// (docs/research/tasks.md#held-flags), but 389, which holds its own `0x40000000` as at runtime.
    void playCombat(std::span<const std::uint32_t> clips, std::uint32_t loop, AnimState state, float fade = kCombatFade,
                    HeldFlags held = {});
    /// A tag spray's end: 336 `ANIM_TAGGING_END` after a 0.05 s fade, then the idle (slot 0); in a fight stance
    /// (`stance`) 336, the transition 359 and the fight idle 358 looping. 336 holds and sets `0x800000` (a hit gets no
    /// reaction while it plays), and in a fight stance also `0x80000`, which 359 holds after it. 336's event `0x31` at
    /// frame 7 drops the can its intro 334 made (docs/research/crimes.md#tag-look, "The end"). Ids the anim set lacks
    /// are skipped.
    /// @orig 0x002783b0 Tag_EndSprayClips (unknown)
    void playTagEnd(bool stance);
    /// Combat, the victim's side of a paired move: plays `clips` in turn from `attacker`'s anim set at its rates (a
    /// grab's victim plays the grabber's reaction clips, authored with the grabber's), then its own `loop`, after a
    /// fade of `fade` (0: the two humans switch on the same update). `state` as for playCombat(). Ids `attacker`
    /// lacks are skipped. Each clip's task holds `held`, but 389, as for playCombat().
    /// Research: docs/research/formats/animation.md#paired-tasks
    /// @orig 0x00108a78 PairedTask_Init (unknown)
    void playPaired(std::span<const std::uint32_t> clips, const characters::AnimSet& attacker, std::uint32_t loop,
                    AnimState state, float fade = 0.0F, HeldFlags held = {});
    /// Combat, a death chain that starts with another human's clip: `paired` from `attacker`'s set at its rate (a
    /// paired move's victim side as its dying clip), then `clips` and `loop` from its own set, after a fade of `fade`,
    /// each clip holding `held` (docs/research/combat-reactions.md#knockout-timing). Ids a set lacks are skipped.
    void playPairedThenOwn(std::uint32_t paired, const characters::AnimSet& attacker,
                           std::span<const std::uint32_t> clips, std::uint32_t loop, AnimState state, float fade,
                           HeldFlags held);
    /// Combat: plays `clips` in turn, each holding `held`, then the gait blend at the run (a run attack after which
    /// the run resumes).
    void playCombatThenRun(std::span<const std::uint32_t> clips, float fade = kCombatFade, HeldFlags held = {});
    /// A scripted clip from outside the dispatcher (the play-anim action's start, `0x0025a3e0`): `clip` (anim `animId`,
    /// which must outlive its use) once at `rate`, faded in over `fade`, then the idle; AnimState::Attack while it
    /// plays, its task holding `held` on the record `+0x08`. With `handOverEarly` the idle takes over on the advance
    /// that leaves less than one advance of the clip (anim::ClipThenNextTask), for a clip whose original end, one
    /// update before Coney's (docs/research/formats/animation.md#clip-end), was measured. It stands for the last branch
    /// of `Human_PlayScriptAnim` (the held flags set, a type 5 task pushed). **Coney stand-ins**: that branch pushes
    /// the task on top of the stack, so what played under it shows again when it ends, where this one replaces the
    /// stack (the older tasks fade out and go) and hands over to the idle; what shows after a scripted clip over a
    /// fidget or a block is not measured. None of its refusals is built, here or in the callers (the scripted brains'
    /// playClip and playNamedClip, the workout's exit): held `0x1c16a40` at its start, and on that branch any held
    /// flag, or state `0x7bf9e9f7ff0` but for 668 and 669, and anims 603 and 604 while `Human_IsBusyForScriptAnim`
    /// (`0x00223d38`) holds; nor its loop and chained branches (671, 673, a loop asked for), nor its held flags chosen
    /// by anim id (the callers pass their own). Research:
    /// docs/research/ai-scripting.md#dyn-animation
    /// @orig 0x0025a3e0 Human_PlayScriptAnim (unknown)
    void playScripted(const anim::AnimClip& clip, std::uint32_t animId, float rate, float fade, HeldFlags held,
                      bool handOverEarly = false);
    /// A workout's clips (docs/research/workouts.md#engine): a fade of kWorkoutFade, the enter clip (anim 691) and
    /// then a gait blend over the three loop clips (693-695) at kWorkoutBlendSpeed units a second, its target kept as
    /// given and no root motion sampled (flags `0x201`); the state stays Workout until endWorkout(). **Coney choice**:
    /// the blend starts at value 0 (its first value is not on the page), and slots 696-697, which the blend names but
    /// never reaches, repeat the fast clip.
    void playWorkout(const anim::AnimClip& enter, const std::array<const anim::AnimClip*, 3>& loops);
    /// The workout's loop blend once the enter clip has handed over to it; null before, or with no workout.
    [[nodiscard]] anim::GaitBlendTask* workoutLoop() const;
    /// Ends the workout's clips: the exit clip (anim 692) and then the idle, or the idle at once with none.
    void endWorkout(const anim::AnimClip* exit);
    /// The combat walk locked onto a target: `clip` (one of 380-387, or the fight idle 358 with the stick at rest)
    /// looping with no root velocity, since the human sets the velocity (docs/research/combat-targets.md#targets). A
    /// clip the set lacks is the fight idle's, or the idle's. Changes nothing while it already plays, nor while the
    /// Animation player's clip plays (playDebugClip()).
    void playCombatWalk(std::uint32_t clip);
    /// **Coney's own**, for the debug menus' Animation player (docs/guides/debug-menu.md#animation-player); the
    /// original has nothing like it, and nothing of the original's calls it. Plays `clip` (anim `animId`, which must
    /// outlive its use) from its first frame at `rate`, at once with no fade, holding no bits of the record `+0x08`:
    /// once, after which the idle takes over and the controller chooses again, or with `loop` until stopDebugClip() or
    /// something else the human plays (a hit, a jump) replaces it. With `inPlace` its root motion neither moves nor
    /// turns the body. AnimState::Debug while it plays.
    void playDebugClip(const anim::AnimClip& clip, std::uint32_t animId, float rate, bool loop, bool inPlace);
    /// Ends the clip playDebugClip() plays with the idle (its usual fade); nothing when none plays.
    void stopDebugClip();
    /// Whether a clip playDebugClip() started is still playing.
    [[nodiscard]] bool debugClipPlaying() const;
    /// Leaves the combat walk for the idle (the lock is gone); nothing in any other state.
    void leaveCombatWalk();
    /// Leaves a held combat pose (AnimState::Hold) for the controller's own choice, keeping what plays; nothing in
    /// any other state.
    void endHold();
    /// Whether a move's 389 plays after it (AnimState::Attack): combat holds nothing then, and a stick asking to move
    /// replaces it at once.
    [[nodiscard]] bool settling() const;
    /// Whether the anim set has a clip for `id`.
    [[nodiscard]] bool hasClip(std::uint32_t id) const { return clip(id) != nullptr; }
    /// Puts the hidden move style (`0x14`) on or takes it off: pushed when it is not on top already (as
    /// `Human_EnterShadow` pushes it), removed from wherever it is in the stack (`Human_ClearHiddenState`). On top, the
    /// idle, sneak, walk and both start slots play the stealth clips (kAnimStealthIdle, kAnimStealthWalk,
    /// kAnimStealthWalkStart) and the speeds are taken from the clips again, so the walk goes at 633's speed. When the
    /// top changes, standing idle, the idle is rebuilt through 634 going in, or through 394 coming out while 630 plays
    /// (each holding `0x40000000`); moving, the gait blend is rebuilt on the new clips. Nothing going in when the anim
    /// set lacks a stealth clip. The rest of those two functions is Human::enterHiding() and Human::clearHiding().
    /// Research: docs/research/stealth.md#sneaking
    /// @orig 0x00253688 Human_ApplyMoveStyle (unknown)
    void setStealthStyle(bool on);
    /// Whether the hidden move style is on top.
    [[nodiscard]] bool stealthStyle() const { return m_styles.top() == kStyleHidden; }
    /// The move style on top of the stack (`Human_GetMoveStyle`): 0 for none, 4 carrying a two-handed object.
    [[nodiscard]] std::uint8_t moveStyle() const { return m_styles.top(); }
    /// The move style stack, for the tests and the Entity editor.
    [[nodiscard]] const MoveStyles& moveStyles() const { return m_styles; }
    /// The slots now in force (the defaults with the top style's ids).
    [[nodiscard]] const AnimSlots& slots() const { return m_slots; }
    /// The take's message 3 for a held object of anim set `set`: the style goes on as `Human_SetCarryMoveStyle` puts it
    /// (over the hidden style for 4 and 6, pushed on an empty stack, otherwise under the top), the slots and speeds
    /// follow. The tasks playing are not rebuilt: a pick-up clip's follow-on was built under the style already
    /// (pickUpLoop()). Research: docs/research/objects.md#two-handed
    /// @orig 0x00221ed0 Human_SetCarryMoveStyle (unknown)
    void carryStyle(int set);
    /// A held object of anim set `set` let go: its style is removed (`Human_RemoveMoveStyle`), or at a throw
    /// (`thrown`) a held object's style on top (1-6) is popped, and the slots and speeds follow. A drop of a set 4 or 6
    /// asks for the anim state again (state `0x20000000`), so standing he goes back to the plain idle at once and
    /// moving his gait blend is rebuilt; a throw's clip plays on.
    /// @orig 0x00257f38 Human_DropHeld (unknown)
    /// @orig 0x002586d8 Human_ReleaseThrow (unknown)
    void releaseStyle(int set, bool thrown);
    /// The style half of the human's message 7, his held object broken in his hand: a top style of 1-5 is popped
    /// (`Human_PopMoveStyle`) and the slots and speeds follow, whatever the held set was (6 and the hidden style stay);
    /// then the anim state is chosen again (state `0x20000000`), so standing he goes back to the idle of the slots now
    /// in force and moving his gait blend is rebuilt. Research: docs/research/objects.md#held-broken
    /// @orig 0x00245920 Human_HandleMessage (Human.cpp)
    void heldBrokenStyle();
    /// The loop a pick-up clip of an object of anim set `set` hands over to (`Human_PlayPickupClip`): the object's
    /// style pushed for the moment (unless `hidden` with a set other than 4 or 6), the idle (slot 0) read, or the
    /// combat idle (slot 11) `inStance`, and the style popped again, so lifting a two-handed object ends in 509.
    /// @orig 0x0025e5a8 Human_PlayPickupClip (unknown)
    [[nodiscard]] std::uint32_t pickUpLoop(int set, bool hidden, bool inStance);

    /// The blended pose.
    [[nodiscard]] anim::Pose pose(std::span<const anim::Quat, anim::kPoseBones> bindRotations) const {
        return m_tasks.sample(bindRotations);
    }
    /// Whether a move's start clip is playing (human flag 0x10000000): no jump then.
    [[nodiscard]] bool startClipPlaying() const;
    /// Whether a clip that moves the body by its root is playing (a start clip, a landing, a run stop, a climb's): the
    /// locomotion sets no velocity of its own then (flags `0x110c0880`,
    /// docs/research/formats/animation.md#root-motion).
    [[nodiscard]] bool drivingClipPlaying() const;
    /// Whether the newest task is a gait blend: the human moves at its own speed (not standing, nor in a clip).
    [[nodiscard]] bool gaitBlendPlaying() const;
    /// Whether an action's clips are playing (a landing, a run stop or a climb: record `+0x08` is not 0).
    [[nodiscard]] bool actionPlaying() const;
    /// The human's record `+0x08`: the bits the clips playing hold (docs/research/tasks.md#held-flags), with any the
    /// human set itself.
    [[nodiscard]] std::uint32_t flags() const { return m_tasks.flags(); }
    /// Sets bits of the record `+0x08` no clip holds.
    void setFlags(std::uint32_t bits) { m_tasks.setFlags(bits); }
    /// Clears bits of the record `+0x08`.
    void clearFlags(std::uint32_t bits) { m_tasks.clearFlags(bits); }
    /// Called with each anim id the human starts playing (anim::AnimTaskStack::setStartHook()).
    void setStartHook(std::function<void(std::uint32_t animId)> hook) { m_tasks.setStartHook(std::move(hook)); }
    /// Reports the start of the loop the playing chain ends in now, not when it plays
    /// (anim::AnimTaskStack::announceFollowOn()).
    void announceFollowOn() { m_tasks.announceFollowOn(); }
    /// Keeps the clip events the animation passes (anim::AnimTaskStack::keepEvents()).
    void keepEvents(bool keep) { m_tasks.keepEvents(keep); }
    /// The clip events passed since the last call (anim::AnimTaskStack::takeEvents()).
    [[nodiscard]] std::vector<anim::ClipEvent> takeEvents() { return m_tasks.takeEvents(); }
    [[nodiscard]] AnimState state() const { return m_state; }
    /// `HuUseAnim`'s replacement for the idle (anim kUseAnimIds[0], human `+0x3c8`): `clip` (which must outlive its
    /// use; null puts the character's own idle back) plays wherever the idle would, under the idle's anim id, and at
    /// once with the idle's fade when the human stands idle now. **Coney stand-in**: a dynamic clip plays at rate 1
    /// (its rate flags are not traced).
    /// Research: docs/research/characters/index.md#scripts-hold, docs/research/rumble.md#match-end
    void setIdleClip(const anim::AnimClip* clip);
    /// `HuUseAnyAnim`'s replacement for anim `id` (human `+0x3c8`) other than the idle (setIdleClip()): `clip` (which
    /// must outlive its use; null puts the character's own back) plays wherever this human's set would give `id`.
    /// **Coney stand-ins**: what already plays is not restarted (the original's state flag `0x20000000`), and the
    /// clip plays at the rate of the id it stands for.
    /// @orig 0x00221a00 Human_GetDynamicAnim (unknown)
    void setOverride(std::uint32_t id, const anim::AnimClip* clip);
    /// The clip this human plays for anim `id`: its override, else its set's (null when neither has one).
    [[nodiscard]] const anim::AnimClip* clip(std::uint32_t id) const;
    /// The anim id playing (record `+0x20`): the newest task's.
    [[nodiscard]] std::uint32_t animId() const;
    /// The newest task's gait blend value, or -1 when it is not a gait blend.
    [[nodiscard]] float gaitValue() const;
    [[nodiscard]] const anim::AnimTaskStack& tasks() const { return m_tasks; }
    /// The gait speeds in use: the clips' (speedsOf()), times speedFactors() once Human has set them.
    [[nodiscard]] const Speeds& speeds() const { return m_speeds; }
    /// Multiplies each gait speed (`base` the combat walk's, the others as Speeds names them) by a factor; 1 in all is
    /// the clips' own. Coney's debug tooling (the Entity editor's speed scale, the Movement tunables); Human sets it.
    void setSpeedFactors(const Speeds& factors);
    /// The factors setSpeedFactors() set; all 1 at first.
    [[nodiscard]] const Speeds& speedFactors() const { return m_factors; }
    [[nodiscard]] const characters::AnimSet& anims() const { return *m_anims; }

  private:
    // The idle: slot 0 looping with no task flags, after a fade of 0.15 s (shorter or longer over a start clip) that
    // holds 0x10000000 while it runs.
    // @orig 0x0025f770 Human_BuildIdleTasks (unknown)
    void buildIdle();
    // The move: a start clip into a gait blend from standing, or a new gait blend carrying on the old one's value and
    // phase when already moving.
    // @orig 0x0025b200 Human_BuildMoveTasks (unknown)
    void buildMove(bool run);
    // Coney's fall: the drop cycle (slot 26) looping after a 0.15 s fade.
    void buildFall();
    // A gait blend of slots 4, 5, 6, 7, 7 at `value` and normalised time `phase`, with the locomotion's flags.
    [[nodiscard]] std::unique_ptr<anim::GaitBlendTask> gaitBlend(float value, float phase) const;
    // The idle loop task (slot 0).
    [[nodiscard]] std::unique_ptr<anim::AnimTask> idleLoop() const;
    // A clip `id` played once (at its range-flag rate, no task flags) that hands over to `next`, holding `held` on the
    // record +0x08; the clip and its rate come from `from` (another human's set, a paired clip), or from this human's
    // own set when null.
    [[nodiscard]] std::unique_ptr<anim::AnimTask> clipThen(std::uint32_t id, std::unique_ptr<anim::AnimTask> next,
                                                           const characters::AnimSet* from = nullptr,
                                                           HeldFlags held = {}) const;
    // `loop` from this human's own set as the end of a combat chain, or the idle when the set lacks it.
    [[nodiscard]] std::unique_ptr<anim::AnimTask> chainLoop(std::uint32_t loop) const;
    // Combat's chain: `clips` (from `from`, or this human's set when null) handing over in turn, each holding `held`
    // (389 its own), then this human's `loop`, after a fade of `fade`.
    void playChain(std::span<const std::uint32_t> clips, const characters::AnimSet* from, std::uint32_t loop,
                   AnimState state, float fade, HeldFlags held);
    // The clip for slot `slot` with its anim id.
    [[nodiscard]] anim::GaitClip slotClip(std::size_t slot) const;
    // The run start's id: the walk start's + 1, or the stealth walk start itself in the hidden style.
    [[nodiscard]] std::uint32_t runStartId() const;

    const characters::AnimSet* m_anims;
    const anim::AnimClip* m_idleClip = nullptr;                 // setIdleClip()
    std::map<std::uint32_t, const anim::AnimClip*> m_overrides; // setOverride()
    // The slots of `style` over the defaults (styledSlots()), with every slot whose clip this anim set lacks kept at
    // its default; then the speeds from the clips again (Human_ApplyMoveStyle's reset, switch and
    // Human_ComputeGaitSpeeds, the switch being styledSlots()).
    void applyStyle(int style);
    // Rebuilds the idle or the gait blend on the slots now in force (state 0x20000000's new anim state).
    void rebuildOnSlots();

    AnimSlots m_slots;
    AnimSlots m_defaults; // the slots with no style (the default table, Human_ResetAnimSlots)
    MoveStyles m_styles;  // the move style stack (human record +0x0c, +0x10)
    Speeds m_speeds;
    Speeds m_factors{1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F}; // setSpeedFactors()
    Speeds m_applied;                                     // what setSpeedFactors() last put in m_speeds
    anim::AnimTaskStack m_tasks;
    AnimState m_state = AnimState::None;
    const anim::AnimTask* m_debugTask = nullptr; // playDebugClip()'s task while AnimState::Debug; only compared
};

} // namespace coney::human
