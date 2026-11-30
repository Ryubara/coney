// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "ai/ai_config.h"
#include "ai/brain.h"
#include "ai/brains.h"
#include "ai/fighter_side.h"
#include "ai/fighter_sides.h"
#include "animation/anim_math.h"
#include "human/human.h"
#include "human/player.h"
#include "human/target_human.h"
#include "raycast/collision_mesh.h"

// The AI humans of a scene where the player plays: each a human with its own brain, stepped in the player's
// characters' step (on the enemy side) with the brains at their place in it, and the player's own brain (type 0) that
// keeps his books (his enemies, which the camera's sprint zoom asks about). Front-end neutral: the play mode draws the
// humans from their snapshots, and the sandbox, the debug menus and the tests spawn them here.
// Research: docs/research/ai/index.md, docs/research/tasks.md#humans-update

namespace coney::ai {

/// One AI human and what drawing it needs.
struct AiHuman {
    std::unique_ptr<human::Human> human;
    human::TargetSnapshot previous; ///< The last step but one.
    human::TargetSnapshot current;  ///< The last step.
    bool removed = false;           ///< Deleted (`HuDelete`): out of the step and the brains, not drawn.
    /// Made by the debug menus' AI fighters page (AiHumans::markDebugSpawned()), not by a level's scripts or its
    /// layout: the one kind AiHumans::removeDebugSpawned() takes out.
    bool debugSpawned = false;
    /// The side it was spawned on (AiHumans::spawnFighter()); Enemy for the humans spawn() made and the layout's.
    FighterSide side = FighterSide::Enemy;
};

/// The AI humans of a scene.
class AiHumans {
  public:
    /// AI humans in `player`'s characters' step (both must outlive this), playing `character`'s clips (**Coney
    /// choice**: Coney loads one character, so a fighter looks and moves as the player's character does), fighting by
    /// `config`. Installs the brains in the player's step and gives the player a type-0 brain in a gang of the
    /// Warriors' kind; the fighters join a gang of kind kFighterGangKind, its enemy (or, when spawned on another side,
    /// one of that side's gangs: FighterSides). Who fights whom in the step follows the gangs: humans whose gangs are
    /// not friends (ai::Gangs::friends()).
    AiHumans(human::Player& player, const human::PlayerCharacter& character, AiConfig config);
    AiHumans(const AiHumans&) = delete;
    AiHumans& operator=(const AiHumans&) = delete;
    AiHumans(AiHumans&&) = delete;
    AiHumans& operator=(AiHumans&&) = delete;
    /// The AI humans of a level whose scripts drive them, in `player`'s characters' step: the brains are `brains`
    /// (the level's, whose gangs the scripts make; it must outlive this) and the player's brain is added to them in no
    /// gang (the scripts' `HuCreate` puts him in one). There is no stand-in gang and engaging() is off: the scripts'
    /// `GoalFight` starts the fights. Who fights whom follows the gangs, as above.
    AiHumans(human::Player& player, const human::PlayerCharacter& character, AiConfig config, Brains& brains);
    /// Takes its humans out of the player's step and its brains (the player's too) out of the brains.
    ~AiHumans();

    /// Spawns a fighter (AiConfig::fighter, of the power class AiConfig::powerClass) with its feet at `feet` on `mesh`
    /// (may be null) facing `headingDegrees`, on `side` (FighterSides::join() says which gang that is); with engaging()
    /// on, an enemy fights the player once he comes within its far melee range. Returns its human.
    human::Human& spawnFighter(const raycast::CollisionMesh* mesh, anim::Vec3 feet, float headingDegrees,
                               FighterSide side = FighterSide::Enemy);
    /// As above, as `character` (which must outlive it): its model's files, animation set and moves; the fighters'
    /// class and power class stay AiConfig's. Joins the side's gang.
    human::Human& spawnFighter(const human::PlayerCharacter& character, const raycast::CollisionMesh* mesh,
                               anim::Vec3 feet, float headingDegrees, FighterSide side = FighterSide::Enemy);
    /// Spawns an AI human playing `character` (which must outlive it), of the class and power class `config` gives,
    /// fighting by its settings, with its feet at `feet` on `mesh` (may be null: no snap) facing `headingDegrees`, in
    /// no gang. Returns its brain.
    Brain& spawn(const human::PlayerCharacter& character, const AiConfig& config, const raycast::CollisionMesh* mesh,
                 anim::Vec3 feet, float headingDegrees);
    /// Takes `human` (one of these) out of the world at the end of the step, in capture() (a script may delete a human
    /// from inside the brains' update): out of the player's step and the brains (its gang, its formation, the others'
    /// books), kept as removed so the humans keep their indexes. Nothing for another human.
    /// @orig 0x00233ef0 Human_Delete (unknown)
    void remove(const human::Human& human);
    /// What is told of an AI human the characters' step destroys, while his brain still exists (the play mode: the
    /// scripts forget his handle, ai::ScriptedBrains::humanDestroyed()).
    using Destroyed = std::function<void(Brain& brain)>;
    /// Sets what is told of a destroyed human (destroy()); empty: no one.
    void setDestroyed(Destroyed destroyed) { m_destroyed = std::move(destroyed); }
    /// What a destroyed human lets go of before his knock-out (the play mode: his held object dropped and destroyed,
    /// his carried props released).
    using LetGo = std::function<void(human::Human& human)>;
    /// Sets what a destroyed human lets go of (destroy()); empty: nothing.
    void setLetGo(LetGo letGo) { m_letGo = std::move(letGo); }
    /// Destroys `human` (one of these), which the characters' step calls once a human taken away has faded out
    /// (human::Humans::setDestroy()): he lets go of what he holds (setLetGo()), the brains knock him out
    /// (Brains::destroy(), event 18 to his scripts), the setDestroyed() callback hears of him, and he leaves the world
    /// at the end of the step (remove()). **Coney's choice**: the human the pad drives is never destroyed (a fallen
    /// player is put back, human::Player).
    void destroy(human::Human& human);
    /// Removes every AI human.
    void clear();
    /// Marks `human` (one of these) as made by the debug menus' AI fighters page, for removeDebugSpawned(). Nothing for
    /// another human.
    /// @coney-only debug tooling: the original has no spawner
    void markDebugSpawned(const human::Human& human);
    /// Takes out every human markDebugSpawned() marked and still in the world, through the normal removal (remove(),
    /// then the same take-out capture() does), and returns how many it took. Never the human the pad drives (one a
    /// switchPlayer() handed it), a level script's human, the crew or a layout's fighter: they were not marked. Call it
    /// between steps, as the debug menus' actions are.
    /// @coney-only debug tooling: the original has no spawner
    std::size_t removeDebugSpawned();
    /// Makes `fighter`'s brain fight the player at once (`GoalFight(fighter, player, 0)`); nothing for a human that is
    /// not one of these.
    void fightPlayer(const human::Human& fighter);

    /// `HuSwitchPlayer`'s hand-over to `to` (an AI human's brain, one of these): the pad drives its human
    /// (human::Player::drive()), its brain becomes the player's, and the brain of the human driven before becomes an
    /// AI brain of type `leftAs`. Nothing when `to` is the player's brain already.
    /// Research: docs/research/rumble.md#switch-player
    void switchPlayer(Brain& to, BrainType leftAs);
    /// `Human_ReleasePlayer(player, 0, 1)` with no one to take the pad: the human the pad drives becomes an AI of
    /// `leftAs` (ai::releaseToAi(): his class's brain, goals and actions cleared, the released flags) and the pad
    /// drives no one (human::Player::setPadControlled(false)), so his brain alone moves him; he stays in the world and
    /// rejoins his gang as an AI member (`Gang_AddMember`), and the follow camera keeps him. The original's own caller
    /// hands the pad to a team-mate; a test run that has every human AI-driven calls it alone (`--ai-player`). Returns
    /// false, doing nothing, when the pad's human is no longer a player (released already). **Coney's choices**: his
    /// fighter profile (body sphere, player hit flags) and power class stay a player's, as after switchPlayer(); the
    /// scripts' player 1 handle still names him; there is no difficulty scaling to undo.
    /// @orig 0x0022a2a8 Human_ReleasePlayer (unknown)
    /// Research: docs/research/characters-players.md#players, docs/research/rumble.md#coney
    bool releasePlayer(BrainType leftAs);
    /// Whether releasePlayer() has run: no human is a player any more (the original's player list is empty).
    [[nodiscard]] bool playerReleased() const { return m_playerReleased; }

    /// Whether an idle fighter starts a fight with the player when he is within its far melee range: Coney's stand-in
    /// for the level scripts' `GoalFight` calls (`level99_combat.lua`, docs/research/ai/index.md#level99), which a
    /// scene without its script needs. On by default. Only a fighter whose gang is an enemy of the player's takes part:
    /// an ally or a neutral waits to be attacked or to see an enemy of its own.
    [[nodiscard]] bool engaging() const { return m_engaging; }
    void setEngaging(bool on) { m_engaging = on; }

    /// Takes out the humans remove() asked for, then keeps each human's snapshot of this step (after the player's
    /// update), for drawing.
    void capture();

    /// The AI humans spawned, their brains and the player's brain.
    [[nodiscard]] std::size_t count() const { return m_humans.size(); }
    /// The AI humans still in the world: count() less those removed (`HuDelete`) and those about to be.
    /// @coney-only the debug menus' fighter count: the original keeps no such count
    [[nodiscard]] std::size_t liveCount() const;
    [[nodiscard]] const std::vector<AiHuman>& humans() const { return m_humans; }
    [[nodiscard]] Brains& brains() { return *m_brains; }
    [[nodiscard]] const Brains& brains() const { return *m_brains; }
    /// The brain of the human the pad drives (the player's own until switchPlayer()).
    [[nodiscard]] Brain& playerBrain() { return *m_playerBrain; }
    [[nodiscard]] const Brain& playerBrain() const { return *m_playerBrain; }
    /// `human`'s brain (null for a human that is not one of these, or the player's).
    [[nodiscard]] Brain* brainOf(const human::Human& human) { return m_brains->find(human); }
    /// The same, for a reader (a test following the humans).
    [[nodiscard]] const Brain* brainOf(const human::Human& human) const { return m_brains->find(human); }
    [[nodiscard]] const AiConfig& config() const { return m_config; }
    /// The gangs of the fighters spawnFighter() made, by side.
    [[nodiscard]] const FighterSides& sides() const { return m_sides; }

  private:
    // The player's brain in the brains, and the hooks into his step: what both constructors share.
    void install();
    // Hands `brain` the player's pad switch, which BrDead turns.
    void givePad(Brain& brain);
    // Takes the humans remove() asked for out of the step and the brains.
    void takeOutRemoved();
    // Whether `brain`'s gang is an enemy of the player's, which is what the engaging stand-in needs to start a fight; a
    // fighter or a player with no gang counts as one.
    [[nodiscard]] bool hostileToPlayer(const Brain& brain) const;
    // The brains' place in the step: the engaging stand-in, the brains, then the player's nearest enemy.
    void step();
    // The snapshot of `human` now.
    [[nodiscard]] static human::TargetSnapshot snapshotOf(const human::Human& human);

    human::Player& m_player;
    const human::PlayerCharacter& m_character;
    AiConfig m_config;
    std::unique_ptr<Brains> m_ownBrains; // its own, without a level's scripts
    Brains* m_brains;
    Brain* m_playerBrain = nullptr;
    std::vector<AiHuman> m_humans;
    std::vector<const human::Human*> m_removing; // deleted, to leave at the next step
    Destroyed m_destroyed;                       // told of a destroyed human: setDestroyed()
    LetGo m_letGo;                               // what a destroyed human lets go of: setLetGo()
    bool m_engaging = true;
    bool m_playerReleased = false; // releasePlayer() ran
    FighterSides m_sides;
};

} // namespace coney::ai
