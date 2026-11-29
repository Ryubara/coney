// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "animation/anim_math.h"
#include "core/game_random.h"
#include "effects/particle_types.h"
#include "effects/particles.h"

// The falling embers of a burning building (docs/research/particles.md#embers): `InitFallingEmbers(object, minRate,
// maxRate)` starts them round the object, each 30 Hz update spawns a few embers in a 10 m square round it that fall and
// burn out, and `TermFallingEmbers()` drops them all.

namespace coney::effects {

/// One ember (a `0x30`-byte record of the original).
struct Ember {
    anim::Vec3 position;
    anim::Vec3 velocity;    ///< Metres a second (an update moves the ember by a 30th of it).
    std::uint16_t rect = 0; ///< The rectangle of `part_page1` it draws, 8-11.
    std::uint32_t life = 0; ///< Updates left, from 60-90; it is retired when this reaches 0.
    std::uint8_t alpha = 0; ///< Its opacity, 128-225 on RenderWare's 0-255 scale.
    float fall = 0.0F;      ///< The share, 0.8-1.0, of the embers' gravity that pulls it down.
};

/// The falling embers (the object at `0x005971ac`, `FallingEmbers.cpp`).
///
/// Presentation, owned by the level's effects: it reads nothing of the simulation and draws its numbers from a
/// GameRandom of its own, on the ambient stream's index (`0x006eb8a8`) of the game's table when setTable() is given it.
/// **Coney's stand-ins**: only the embers draw from that index (the original shares it with the lights, the fog and
/// smoke, the cars and some gameplay), and it starts at 0 when the level's effects are made.
///
/// The pool is the original's: 150 records and a list of them whose first `liveCount()` entries are the live ones. A
/// retired ember's entry is copied over the last live entry, which is not moved into its place, as the original does
/// (docs/research/particles.md#embers): the retired record then stays in the live list and is also the next one a
/// spawn takes, and the last live record leaves the list for good.
class FallingEmbers {
  public:
    /// Records in the pool: the original's 150, kept as a ceiling (docs/guides/conventions.md#original-limits) because
    /// what a player sees inside the range depends on it. At the script's rates (80-110 a second, 2-3 an update, each
    /// living 60-90 updates) the embers would want about 190 records, so the pool is full in normal play (149 of 150
    /// live in run r-20261128-falling-embers): the cap sets how many embers show, the spawns it stops leave the
    /// stream's draws where the original's are, and the retire's lost records come out of it
    /// (docs/research/particles.md#embers).
    static constexpr std::size_t kCapacity = 150;
    /// The spawn square's half-width round the centre, metres, along x and along y.
    static constexpr float kSpread = 5.0F;
    /// The rates are embers a second; an update spawns a 30th of them (whole numbers).
    static constexpr std::int32_t kUpdatesPerSecond = 30;
    /// The first of the four `part_page1` rectangles an ember draws, and how many follow it.
    static constexpr std::uint16_t kFirstRect = 8;
    static constexpr std::int32_t kMoreRects = 3;
    /// An ember's life in updates, its opacity and its share of the gravity: each drawn in these ranges.
    static constexpr std::int32_t kMinLife = 60;
    static constexpr std::int32_t kMaxLife = 90;
    static constexpr std::int32_t kMinAlpha = 128;
    static constexpr std::int32_t kMaxAlpha = 225;
    static constexpr float kMinFall = 0.8F;
    static constexpr float kMaxFall = 1.0F;
    /// Metres a second an ember's z velocity loses each update at a share of 1: 1.6 × 9.8 m/s² over a 30th of a second.
    static constexpr float kFallPerUpdate = 0.5226667F;
    /// An update's length, seconds: what the velocity is scaled by to move an ember.
    static constexpr float kUpdateSeconds = 0.033333335F;
    /// The sprites' size, metres across, and their sheet.
    static constexpr float kSize = 0.05F;
    static constexpr ParticleSheet kSheet = ParticleSheet::PartPage1;

    /// An empty pool, not running.
    /// @coney-only the pool is made with the level's effects; the original allocates it on first use (start())
    FallingEmbers();

    /// Draws from the game's random table (GameRandom::kTableSize numbers) from now on.
    void setTable(std::span<const std::uint32_t> table) { m_random.setTable(table); }

    /// `InitFallingEmbers(object, minRate, maxRate)` with the object at `centre`: the embers made on first use (an
    /// empty pool), then centred there with `minRate / 30` to `maxRate / 30` spawns an update. A second call moves the
    /// centre and changes the rates, keeping the embers in flight.
    /// @orig 0x00178fd8 Embers_Create (FallingEmbers.cpp)
    void start(anim::Vec3 centre, std::int32_t minRate, std::int32_t maxRate);
    /// `TermFallingEmbers()`, and the level's unload: the embers deleted with every ember in flight; nothing when none
    /// run.
    /// @orig 0x001790a8 Embers_Destroy (FallingEmbers.cpp)
    void end();
    /// Whether the embers run (started and not ended).
    [[nodiscard]] bool running() const { return m_running; }

    /// One step of `seconds`: the 30 Hz updates due (update()), while the embers run.
    /// @coney-only the fixed step's glue: the original runs update() from every characters' step (Humans_Update)
    void step(float seconds);
    /// One 30 Hz update: a random count of embers spawned round the centre (as many as the pool has room for), then
    /// every live one pulled down, moved and aged, and retired when its life runs out.
    /// @orig 0x00179378 Embers_Update (FallingEmbers.cpp)
    void update();

    /// The live embers' sprites, in the list's order: each white at its opacity, kSize across, its rectangle of kSheet.
    /// Nothing while the embers are not running.
    /// @orig 0x001795f8 Embers_Render (FallingEmbers.cpp)
    [[nodiscard]] std::vector<Particle> sprites() const;

    /// How many entries of the list are live.
    [[nodiscard]] std::size_t liveCount() const { return m_live; }
    /// The ember that live entry `i` (below liveCount()) names.
    [[nodiscard]] const Ember& live(std::size_t i) const { return m_records.at(m_list.at(i)); }
    /// The record live entry `i` names (its place in the pool).
    [[nodiscard]] std::size_t recordOf(std::size_t i) const { return m_list.at(i); }
    /// The centre the embers spawn round.
    [[nodiscard]] anim::Vec3 centre() const { return m_centre; }
    /// The fewest spawns an update.
    [[nodiscard]] std::int32_t minSpawns() const { return m_minSpawns; }
    /// The most spawns an update.
    [[nodiscard]] std::int32_t maxSpawns() const { return m_maxSpawns; }

  private:
    // The pool made afresh: every record free, the list in record order.
    // @orig 0x00179138 Embers_Construct (FallingEmbers.cpp)
    void construct();
    // The centre and the per-update counts.
    // @orig 0x00179310 Embers_Setup (FallingEmbers.cpp)
    void setup(anim::Vec3 centre, std::int32_t minRate, std::int32_t maxRate);
    // `Random_Signed`: a number in [-1, 1) from the ambient stream.
    // @orig 0x00335540 Random_Signed (unknown)
    float drawSigned();
    // `Random_FloatRange2(low, high)`: a number in [low, high) from the ambient stream.
    // @orig 0x00335420 Random_FloatRange2 (unknown)
    float drawBetween(float low, float high);

    std::array<Ember, kCapacity> m_records{};
    std::array<std::uint8_t, kCapacity> m_list{}; // record numbers; the first m_live entries are live
    std::size_t m_live = 0;
    anim::Vec3 m_centre;
    std::int32_t m_minSpawns = 0;
    std::int32_t m_maxSpawns = 0;
    bool m_running = false;
    float m_updates = 0.0F; // updates due, not yet run
    GameRandom m_random;    // the embers' own: its ambient stream (0x006eb8a8)
};

} // namespace coney::effects
