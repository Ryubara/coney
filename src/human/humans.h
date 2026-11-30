// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "human/combatant.h"
#include "human/human.h"
#include "raycast/collision_mesh.h"

// The characters' step: every human stepped together in the original's order, each pass over all of them before the
// next (records, brains, animation, state update, actions), so what one human's actions start is seen by every other
// human on the next update, as in the original. Every human is driven through its per-player record: a pad writes the
// player's before the step, and a brain writes an AI human's at the brains' place in it (src/ai/brains.h).
// Research: docs/research/tasks.md#humans-update

namespace coney::human {

/// The World page's gravity (docs/guides/debug-menu.md#world): what pulls an airborne human down, in m/s². The game
/// reads it once a step (Player::update()); the debug tunable `World/Gravity` changes it between steps.
struct GravityTuning {
    /// The original's 15.68 m/s² (Human::kGravity, Human_StateUpdate 0x0023fea8), which the ported update applies
    /// itself: any other value is made up by Humans::pullByGravity() after the update.
    float gravity = Human::kGravity;
};

/// The live gravity the game reads (one per program, as the other tunings are). Only the debug tools set it (the
/// `World/Gravity` tunable), so a networked game's peers can differ only when one of them changes it there.
/// @coney-only the World page's gravity, a debug tunable
[[nodiscard]] GravityTuning& gravityTuning();

/// The humans a level steps, and the characters' step over them.
///
/// **Coney choice**: the step runs once per fixed 1/30 s update. The original calls it on every 60 Hz tick of its task
/// manager and works on every second one (docs/research/tasks.md#tick); with Coney's fixed step the result is the
/// same for the humans. The 60 Hz tick and the timing wheel that steps the world's other objects are left for when
/// those objects (doors, pick-ups, cars) come.
class Humans {
  public:
    /// What runs at the brains' place in the step (after the records, before the animation): it writes the AI humans'
    /// records, as `Brains_Update` writes their commands (docs/research/ai/index.md#update); ai::Brains::hook() gives
    /// one.
    using BrainsHook = std::function<void(std::span<Human* const> humans)>;

    /// Whether one human fights another: `opposed(attacker, victim)`. The gangs give it (ai::Gangs::friends(), whose
    /// friends do not fight each other).
    using Opposition = std::function<bool(const Human& attacker, const Human& victim)>;
    /// Whether `other` is a threat to `human` (`Human_IsThreatTo`, ai::isThreat(): their gangs are enemies, or both are
    /// pad players): what the player's fight stance takes as an enemy (Fighter's stance update), where the attacks pick
    /// from every human they are opposed to.
    using Threat = std::function<bool(const Human& human, const Human& other)>;

    /// Adds `human` (not owned; it must outlive the step, or be removed) as the next slot. With `padControlled` a pad
    /// writes its record before each step; otherwise its command and buttons are cleared at the step's start, as the
    /// original clears the command of a record no pad drives, and only a brain gives it one. A human added
    /// pad-controlled also fights the step's passive targets (the sandbox's dummies, which have no gang).
    /// @coney-only Coney's slot list; the original's humans sit in fixed per-player slots
    void add(Human& human, bool padControlled);
    /// Takes the pad from `human` or gives it back (a player's brain set dead takes it, `BrDead`); nothing when it is
    /// not in the step.
    /// @coney-only Coney's slot list's flag; the original reads the per-player record's pad
    void setPadControlled(const Human& human, bool padControlled);
    /// Holds `human` still, or lets it go (the Entity inspector's freeze, Coney's own debug tooling): a held human
    /// keeps its record, state and place, and the step skips its animation, state update and actions; its brain still
    /// runs and the others still see and hit it. Nothing when it is not in the step.
    /// @coney-only debug tooling (the Entity inspector's freeze)
    void setHeld(const Human& human, bool held);
    /// Whether `human` is held (setHeld()); false for one not in the step.
    /// @coney-only debug tooling (the Entity inspector's freeze)
    [[nodiscard]] bool held(const Human& human) const;
    /// Sets who fights whom. Without one (the default) the humans added pad-controlled and the others fight each other,
    /// as the player and the AI humans of a scene without gangs do.
    void setOpposition(Opposition opposition) { m_opposition = std::move(opposition); }
    /// Sets who is a threat to whom. Without one (the default) every human a human is opposed to is a threat to it, as
    /// are the passive targets.
    void setThreat(Threat threat) { m_threat = std::move(threat); }
    /// Takes `human` out of the step (a spawned AI cleared away); nothing when it is not in it.
    /// @coney-only Coney's slot list; the original's humans sit in fixed per-player slots
    void remove(const Human& human);
    /// Sets what runs at the brains' place.
    void setBrains(BrainsHook brains) { m_brains = std::move(brains); }
    /// What destroys a human taken away once he has faded out (`Human_Destroy(human, 0)`, `0x0021c7c8`): his knock-out,
    /// what the scripts hold of him, and his leaving the step, which it must not do at once (it is called from inside
    /// update()), only by the step's end. Called again on each later update while he is still in the step.
    using Destroy = std::function<void(Human& human)>;
    /// Sets what destroys a human taken away once faded out (update()); empty: nothing, and he stays faded.
    void setDestroy(Destroy destroy) { m_destroy = std::move(destroy); }
    /// A human taken away loses this much fade an update (docs/research/characters-ground.md#out-of-world).
    static constexpr int kFadeStep = 10;
    /// While his fade is at least this he fades; below it he is destroyed.
    static constexpr int kFadeFloor = 11;
    /// Whether any player's camera sees a sphere of `radius` at `point` within `range` (`Cameras_CanSeePointExcept`,
    /// camera::Cameras::seesPoint()): what keeps a knocked-out or dead human from being made dead or taken away.
    using Sees = std::function<bool(anim::Vec3 point, float radius, float range)>;
    /// Sets the camera test (update()); empty: no camera sees anything.
    void setSees(Sees sees) { m_sees = std::move(sees); }
    /// The camera test's sphere round a down human's place, m (`Humans_Update`'s 0.3).
    static constexpr float kSeeRadius = 0.3F;
    /// The camera test's range, m (the float at `0x0050cc60`).
    static constexpr float kSeeRange = 70.0F;
    /// A dead human is taken away this long after he was made dead or last seen, ms (the s32 at `0x00510790`).
    static constexpr std::uint64_t kTakeAwayMs = 500;
    /// Sets what an airborne human's body touches (Human::BodyContact), given to every human it steps; empty: nothing.
    void setBodyContact(Human::BodyContact contact) { m_bodyContact = std::move(contact); }
    /// Sets what a walking human slides along beyond the walls (Human::ObjectPush), given to every human it steps;
    /// empty: nothing.
    void setObjectPush(Human::ObjectPush push) { m_objectPush = std::move(push); }
    /// Sets what a human's switched-on strike shapes meet beyond the humans (Human::testStrikes()); empty: nothing.
    void setStrikeContact(Human::StrikeContact contact) { m_strikeContact = std::move(contact); }
    /// The humans the last strike test of update() was given, in the order it takes them.
    [[nodiscard]] std::span<Human* const> strikeVictims() const { return m_victims; }

    /// Sets whose face shows (FaceRules::shown); without a rule (the default) every face shows.
    void setFaceShown(std::function<bool(const Human& human)> shown) { m_faceRules->shown = std::move(shown); }
    /// Draws the face clips from the game's random table (GameRandom::kTableSize numbers), their own stream.
    void setRandomTable(std::span<const std::uint32_t> table) { m_faceRules->random.setTable(table); }

    /// One characters' step, in the original's order (docs/research/tasks.md#humans-update): the records no pad
    /// drives lose their command; the brains write theirs; every human's animation; every human's state update (the
    /// locomotion, then its strike test against the humans it is opposed to and setStrikeContact()'s objects); every
    /// human's actions (the dispatcher from its record, against the passive `targets` and the humans it is opposed to,
    /// as add() and setOpposition() say), the order alternating between first-to-last and last-to-first from one step
    /// to the next. A human taken away (Human::outOfWorld()) acts not: his fade drops by kFadeStep while it is at least
    /// kFadeFloor, else he is destroyed (setDestroy(); docs/research/characters-ground.md#out-of-world). `mesh` is what
    /// they stand on (may be null). Every human advances by `stepSeconds`, the characters' step, which slow motion
    /// shortens (docs/research/camera/index.md#slow-motion).
    /// @orig 0x00249108 Humans_Update (unknown)
    void update(const raycast::CollisionMesh* mesh, std::span<Combatant* const> targets = {},
                float stepSeconds = kStepSeconds);

    /// The World page's gravity after a step: every human the step moved (none it holds, setHeld()) gets the pull of
    /// `gravity` in place of the original's (Human::addGravityPull()). Nothing at the original's gravity.
    /// @coney-only the World page's gravity (docs/guides/debug-menu.md#world): debug tooling outside the ported step
    void pullByGravity(float gravity);

    /// The humans, in slot order.
    [[nodiscard]] std::span<Human* const> humans() const { return m_humans; }
    /// Steps run.
    [[nodiscard]] std::uint64_t steps() const { return m_steps; }

  private:
    // Where the humans stood across the ground when the state pass or the actions pass started: a uniform grid whose
    // cells hold their slots in ascending order, so the slots near a point are found in slot order (issues 1550,
    // 1556).
    struct TargetGrid {
        float cell = 2.5F;
        float minX = 0.0F;
        float minY = 0.0F;
        int nx = 0;
        int ny = 0;
        std::vector<std::uint32_t> start; // per cell, where its slots begin in `items` (one more at the end)
        std::vector<std::uint32_t> items; // the slots, ascending within a cell
        std::vector<anim::Vec3> places;   // each slot's place as built
        std::size_t count = 0;            // how many slots it holds (those added later are not in it)
        float widest = 0.0F;              // the largest capsule radius of the humans it holds
        bool valid = false;
    };
    // One slot's targets on demand (Fighter's TargetSource), from the grid: the passive targets for a human added
    // pad-controlled, then the humans it is opposed to, in slot order: what a list of them all would hold, in its
    // order.
    // @coney-only Coney's per-slot target query, the dispatcher's input
    class SlotTargets final : public TargetSource {
      public:
        // Starts slot `slot`'s actions: its passive targets, nothing kept.
        void begin(Humans& owner, std::size_t slot, std::span<Combatant* const> passive);
        [[nodiscard]] std::span<Combatant* const> within(const anim::Vec3& from, float radius) const override;
        [[nodiscard]] bool listed(const Combatant* target) const override;
        [[nodiscard]] bool calm(const Combatant* target) const override;

      private:
        Humans* m_owner = nullptr; // set by begin(): a moved Humans stays its own
        std::size_t m_slot = 0;
        std::span<Combatant* const> m_passive;
        mutable std::vector<Combatant*> m_near; // the last within()'s answer
        mutable float m_radius = -1.0F;         // what m_near covers; below 0: nothing
        mutable anim::Vec3 m_from{};
    };
    // The humans a walking body may meet (Human's ContactSource), from the grid: those of the step's contact list near
    // the move, in the list's order (slots), the nulls left out; the whole list when the grid cannot answer.
    // @coney-only Coney's broad phase for the contacts
    class SlotContacts final : public ContactSource {
      public:
        // Starts the state pass of `owner`.
        void begin(Humans& owner) { m_owner = &owner; }
        [[nodiscard]] std::span<Human* const> near(const anim::Vec3& at, float reach) const override;

      private:
        Humans* m_owner = nullptr;          // set by begin(): a moved Humans stays its own
        mutable std::vector<Human*> m_near; // the last near()'s answer
    };
    // Whether any player's camera sees `human` (setSees()).
    // @orig 0x00249108 Humans_Update (unknown)
    [[nodiscard]] bool seen(const Human& human) const;
    // A knocked-out human's turn before his actions: one who is not revivable made dead once his 14 s have passed
    // where no camera sees him (docs/research/characters-ground.md#taken-away).
    // @orig 0x00249108 Humans_Update (unknown)
    void stepDown(Human& human) const;
    // A dead human's turn in place of his actions: taken away once his 500 ms have passed unseen, else his down update.
    // @orig 0x00249108 Humans_Update (unknown)
    void stepDead(Human& human, std::span<Combatant* const> targets, std::size_t slot,
                  const raycast::CollisionMesh* mesh);
    // Builds the grid from where the humans stand now.
    // @coney-only Coney's broad phase for the target searches
    void buildTargetGrid();
    // Builds the grid again when the human of slot `slot`, or the one he holds, moved further than the grid's margin
    // since it was built, after his state update or his actions: neither pass moves any other (a contact only adds to
    // the other's pending push, which his own update takes), so no search misses one within reach.
    // @coney-only Coney's broad phase for the target searches
    void keepTargetGrid(std::size_t slot);
    // Marks every slot the grid holds within `reach` of `at` (and some beyond) in m_marks; false when the grid cannot
    // answer (not built, or no finite place or reach), so every slot is to be looked at. `at` is the acting human's
    // place, so near the grid; a window past its edges is clamped to it and marks nothing there.
    // @coney-only Coney's broad phase for the target searches
    [[nodiscard]] bool markNear(const anim::Vec3& at, float reach);
    // Calls `visit(slot)` for every marked slot in ascending order, then for the slots added since the grid was
    // built, and clears the marks.
    // @coney-only Coney's broad phase for the target searches
    template <class Visit> void visitMarked(const Visit& visit);
    // Puts in m_victims the humans slot `slot`'s strike may meet: those it fights within the strike test's broad reach
    // of where it stands, from the grid, then in the order of the original's box query (human::sortAsBoxQuery(), x
    // order); the distance is tested before the AI is asked.
    // @coney-only Coney's broad phase for the strikes
    void gatherVictims(std::size_t slot);
    // Whether slot `slot` fights slot `other`.
    // @coney-only Coney's per-slot target list, the dispatcher's input
    [[nodiscard]] bool opposed(std::size_t slot, std::size_t other) const;

    std::vector<Human*> m_humans;      // not owned
    std::vector<bool> m_padControlled; // per slot
    std::vector<bool> m_fightsTargets; // per slot: added pad-controlled
    std::vector<bool> m_held;          // per slot: setHeld()
    Opposition m_opposition;
    Threat m_threat;
    TargetGrid m_grid;
    std::vector<std::uint64_t> m_marks; // a bit per slot, for visitMarked()
    SlotTargets m_slotTargets;
    SlotContacts m_slotContacts;
    std::unordered_map<const Combatant*, std::size_t> m_slotOf; // each human's slot, kept by add() and remove()
    BrainsHook m_brains;
    Destroy m_destroy;
    Sees m_sees;
    Human::BodyContact m_bodyContact;
    Human::ObjectPush m_objectPush;
    Human::StrikeContact m_strikeContact;
    std::vector<Human*> m_victims;     // the strike test's list
    std::vector<Human*> m_contactList; // the humans the walking bodies meet this step (Human::setHumanContacts())
    std::uint64_t m_steps = 0;
    // The rules every added human's face follows; on the heap, so a moved Humans keeps them where the humans point.
    std::unique_ptr<FaceRules> m_faceRules = std::make_unique<FaceRules>();
};

} // namespace coney::human
