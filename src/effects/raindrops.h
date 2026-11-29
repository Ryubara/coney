// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "animation/anim_math.h"
#include "core/game_random.h"
#include "effects/ground_fog.h"
#include "effects/particle_types.h"
#include "effects/particles.h"

// The rain's switch and its ground splashes (docs/research/particles.md#rain): `StartRain` switches the rain layer on
// and the raindrops with it, `CfgRaindrops` sets them up and `EndRain` switches both off. While on, each 30 Hz update
// gathers the upward-facing collision triangles in a box in front of the camera, clipped to the view, and drops
// splashes (and, near the camera, ripples) at random points of them.

namespace coney::raycast {
class CollisionMesh;
} // namespace coney::raycast

namespace coney::effects {

/// A plane a ground triangle is clipped to: a point `p` lies in front when `dot(normal, p) - distance` is above 0.
struct ClipPlane {
    anim::Vec3 normal;
    float distance = 0.0F;
};

/// One ground triangle of a view's list (a 64-byte record of the original): its unit normal and its three corners.
struct GroundTriangle {
    anim::Vec3 normal;
    std::array<anim::Vec3, 3> corners{};
};

/// Which side of a plane a ground triangle lies on: `Raindrops_ClassifyTriangle`'s answers.
enum class TriangleSide : std::int8_t {
    Unsplit = -1, ///< Corners on both sides with no edge across (cannot happen; dropped).
    OnPlane = 0,  ///< Every corner within 0.001 of the plane: dropped.
    Front = 1,    ///< No corner behind: kept whole.
    Behind = 2,   ///< No corner in front: dropped.
    Cuts01 = 3,   ///< Across the plane, corners 0 and 1 on opposite sides.
    Cuts20 = 4,   ///< Across, corners 2 and 0 on opposite sides (and not 0 and 1).
    Cuts12 = 5,   ///< Across, corners 1 and 2 on opposite sides (and neither pair above).
};

/// Which side of `plane` `triangle` lies on, with each corner's distance to it in `distances` (0 within 0.001).
/// @orig 0x00183640 Raindrops_ClassifyTriangle (RainDrops.cpp)
[[nodiscard]] TriangleSide classifyTriangle(const GroundTriangle& triangle, const ClipPlane& plane,
                                            std::array<float, 3>& distances);

/// The box the gather walks the collision grid under: its lowest and highest corner.
struct RainVolume {
    anim::Vec3 low;
    anim::Vec3 high;
};

/// The gather's box in front of a camera at `position` with the level axes `right`, `forward` and `up`: 5 m either
/// way along `right`, 0 to 20 m along `forward` and 5 m down or up, as its lowest and highest coordinates.
/// @orig 0x00183c58 Raindrops_BuildVolume (RainDrops.cpp)
[[nodiscard]] RainVolume buildRainVolume(anim::Vec3 position, anim::Vec3 right, anim::Vec3 forward, anim::Vec3 up);

/// The camera a view's rain gathers under: where it is, its forward axis, and its left, right and near frustum planes
/// (in that order, facing in).
struct RainCamera {
    anim::Vec3 position;
    anim::Vec3 forward;
    std::array<ClipPlane, 3> planes{};
};

/// The rain camera of `viewer`: its position, its view window's forward axis and the window's left, right and near
/// planes; nothing without a window.
/// @coney-only the frustum planes from Coney's view window; the original reads its camera's own (Camera_BuildFrustum)
[[nodiscard]] std::optional<RainCamera> rainCameraOf(const EffectsViewer& viewer);

/// Where the raindrops find the level's collision now (null: no level collision yet).
using RainGround = std::function<const raycast::CollisionMesh*()>;

/// A splash or a ripple in flight: a `sub_splash` or `sub_ripple` particle task.
struct RainDrop {
    enum class Kind : std::uint8_t {
        Splash, ///< `sub_splash`: shows, then doubles while it fades.
        Ripple, ///< `sub_ripple`: grows in, then triples while it fades.
    };
    Kind kind = Kind::Splash;
    anim::Vec3 position;
    anim::Vec3 normal;                ///< The ground's normal (a ripple lies in its plane).
    std::uint32_t previousColour = 0; ///< `+0xb0`, `0xRRGGBBAA`: the colour the draw blends from.
    std::uint32_t colour = 0;         ///< `+0xb4`: the colour it blends to.
    float previousSize = 0.0F;        ///< `+0xbc`: the size the draw blends from.
    float size = 0.0F;                ///< `+0xc0`: the size it blends to.
    std::uint32_t updates = 0;        ///< Its updates so far; the third ends it.
    float sinceUpdate = 0.0F;         ///< Seconds since its last update (or its start).
};

/// `StartRain`'s settings (docs/references/bindings/effects.md#startrain): two layers of streaks.
struct RainLayerSettings {
    /// One layer: a texture repeated over the view, scrolling each frame.
    struct Layer {
        std::uint32_t sprite = 0;             ///< Sprite word: sheet in the top 16 bits, rectangle in the low.
        std::uint8_t tilesV = 0;              ///< Repeats down the view.
        std::uint8_t tilesU = 0;              ///< Repeats across it.
        float driftU = 0.0F;                  ///< Sideways scroll a frame, texture widths.
        float fallV = 0.0F;                   ///< Downward scroll a frame, texture heights.
        std::array<std::uint8_t, 4> colour{}; ///< `{r, g, b, a}`.
        friend bool operator==(const Layer&, const Layer&) = default;
    };
    std::array<Layer, 2> layers{};
    friend bool operator==(const RainLayerSettings&, const RainLayerSettings&) = default;
};

/// The ground splashes of rain: the raindrops object of the original (`0x005971a8`, `RainDrops.cpp`).
///
/// Presentation, owned by the level's effects: it reads the level's collision and the camera, never the simulation's
/// state, and draws its numbers from a GameRandom of its own (the ambient stream for the update's picks, the
/// particles' stream for the drops' sizes), from the game's table when setTable() is given it. **Coney's stand-ins**:
/// only the rain draws from its two indices (the original shares them with the embers, the lights and every particle)
/// and they start at 0 when the level's effects are made; the drops are kept here, not as tasks of the particle
/// manager, and count against its free tasks for the original's room test (update()); one view, as Coney has.
class Raindrops {
  public:
    /// Ground triangles a list holds: the original's 100, kept as a ceiling
    /// (docs/guides/conventions.md#original-limits) because what a player sees inside the range depends on it: a gather
    /// stops at the first store into a full list, which decides the triangles the splashes fall on, and a splash's
    /// triangle is drawn from the count it reached (docs/research/particles.md#rain).
    static constexpr std::size_t kListCapacity = 100;
    /// The views the object keeps lists for (the original's two screen-effects managers).
    static constexpr std::size_t kViews = 2;
    /// Its settings before any `CfgRaindrops`.
    static constexpr std::uint32_t kDefaultCount = 2;
    static constexpr float kDefaultSize = 0.6F;
    static constexpr std::uint32_t kDefaultColour = 0xFFFFFF40U;
    /// The updates a second (from every second tick of the characters' step).
    static constexpr std::int32_t kUpdatesPerSecond = 30;
    /// A ripple too when the point is within this many metres of the camera across the ground (squared).
    static constexpr float kRippleRangeSquared = 225.0F;
    /// The particle manager must have more than this many tasks free for a splash (`ParticlePool_HasRoom`).
    static constexpr std::size_t kTaskRoom = 512;
    /// A ground triangle faces up enough when its normal's z is at least this.
    static constexpr float kUpward = 0.9F;
    /// The colour a drop fades to: white at alpha 0.
    static constexpr std::uint32_t kFaded = 0xFFFFFF00U;
    /// A splash: lifted this far above the point, its size the configured one × 2.5-3.75, an update every 15 ticks,
    /// `part_page1` rectangle 51, doubling each update.
    static constexpr float kSplashLift = 0.05F;
    static constexpr float kSplashMin = 2.5F;
    static constexpr float kSplashMax = 3.75F;
    static constexpr float kSplashSeconds = 15.0F / 60.0F;
    static constexpr std::uint16_t kSplashRect = 51;
    static constexpr float kSplashGrowth = 2.0F;
    /// A ripple: lifted 0.01 m, its size the configured one × 0.09-0.15, an update every 30 ticks, `part_page1`
    /// rectangle 39, tripling each update.
    static constexpr float kRippleLift = 0.01F;
    static constexpr float kRippleMin = 0.09F;
    static constexpr float kRippleMax = 0.15F;
    static constexpr float kRippleSeconds = 30.0F / 60.0F;
    static constexpr std::uint16_t kRippleRect = 39;
    static constexpr float kRippleGrowth = 3.0F;
    /// The sheet both draw from.
    static constexpr ParticleSheet kSheet = ParticleSheet::PartPage1;

    /// Off, with the default settings and empty lists.
    /// @orig 0x001835d8 Raindrops_Construct (RainDrops.cpp)
    Raindrops();

    /// Draws from the game's random table (GameRandom::kTableSize numbers) from now on.
    void setTable(std::span<const std::uint32_t> table) { m_random.setTable(table); }

    /// Switched on with the rain layer.
    /// @orig 0x00183618 Raindrops_Enable (RainDrops.cpp)
    void enable();
    /// Switched off with the rain layer (and at the level's unload).
    /// @orig 0x00183628 Raindrops_Disable (RainDrops.cpp)
    void disable();
    /// Whether it is on.
    [[nodiscard]] bool enabled() const { return m_on; }

    /// `CfgRaindrops`: a drop's size, the splashes an update and their colour `0xRRGGBBAA`.
    /// @orig 0x00183630 Raindrops_Configure (RainDrops.cpp)
    void configure(float size, std::uint32_t count, std::uint32_t colour);
    /// The splashes an update.
    [[nodiscard]] std::uint32_t count() const { return m_count; }
    /// A drop's size before its random factor.
    [[nodiscard]] float size() const { return m_size; }
    /// The drops' colour, `0xRRGGBBAA`.
    [[nodiscard]] std::uint32_t colour() const { return m_colour; }

    /// One step of `seconds`: the drops in flight advanced, then the 30 Hz updates due (update()) for `viewer`'s
    /// camera over `mesh`, with `tasksInUse` tasks of the particle manager in use. No camera (or no window): no update.
    /// @coney-only the fixed step's glue: the original runs update() from every characters' step (Humans_Update)
    void step(float seconds, const std::optional<EffectsViewer>& viewer, const raycast::CollisionMesh* mesh,
              std::size_t tasksInUse);
    /// One update for the views' `cameras` (one per view): while on, the current view's ground gathered over `mesh`
    /// (an empty list without one), then for each view `count()` splashes at random points of that list while the
    /// particle manager has room (more than kTaskRoom of ParticleSystems::kSystemPool free, the drops in flight and
    /// `tasksInUse` counted), each with a ripple within 15 m of the camera; then the next view.
    /// @orig 0x00184568 Raindrops_Update (RainDrops.cpp)
    void update(std::span<const RainCamera> cameras, const raycast::CollisionMesh* mesh, std::size_t tasksInUse);
    /// The current view's ground under `camera`: the list emptied, then every enabled, upward-facing triangle of
    /// `mesh`'s cells under the box in front of the camera, clipped to its near, left and right planes, until a list
    /// is full.
    /// @orig 0x00183f48 Raindrops_GatherGround (RainDrops.cpp)
    void gatherGround(const RainCamera& camera, const raycast::CollisionMesh& mesh);

    /// The view whose turn the next update is.
    [[nodiscard]] std::size_t view() const { return m_view; }
    /// The ground triangles view `view`'s gather kept. @coney-only an accessor for the tests and the draw
    [[nodiscard]] std::span<const GroundTriangle> ground(std::size_t view) const;
    /// The drops in flight, oldest first.
    [[nodiscard]] const std::vector<RainDrop>& drops() const { return m_drops; }
    /// The drops' sprites, oldest first: each at its blended colour and twice its blended size across, of kSheet;
    /// a splash sized by its rectangle (Particle::sizeByRect). Only the rain's part of the particle draw: the
    /// splash and ripple types' colour, size and blend; the draw itself is the particle renderer's.
    /// @orig 0x0039b020 ParticleTask_Draw (unknown)
    [[nodiscard]] std::vector<Particle> sprites() const;

  private:
    // One list of a view: its triangles and how many are kept.
    struct List {
        std::array<GroundTriangle, kListCapacity> triangles{};
        std::size_t count = 0;
    };

    // Clips `triangle` to `plane` into the list being filled; false when a store found it full.
    // @orig 0x00183b88 Raindrops_CollectTriangle (RainDrops.cpp)
    bool collect(const GroundTriangle& triangle, const ClipPlane& plane);
    // Stores `triangle` whole; false when the list is full.
    // @orig 0x00183760 Raindrops_AddTriangle (RainDrops.cpp)
    bool add(const GroundTriangle& triangle);
    // Stores the triangle `a`, `b`, `c` with `normal`; false when the list is full.
    // @orig 0x001837c8 Raindrops_AddClippedTriangle (RainDrops.cpp)
    bool addClipped(anim::Vec3 a, anim::Vec3 b, anim::Vec3 c, anim::Vec3 normal);
    // Cuts `triangle` at its edge `i`-`j` (corners on opposite sides; `k` the third) and stores its front pieces.
    // @orig 0x00183838 Raindrops_ClipTriangle (RainDrops.cpp)
    bool clip(const GroundTriangle& triangle, std::size_t i, std::size_t j, std::size_t k,
              const std::array<float, 3>& distances);
    // A splash at `point`.
    // @orig 0x003f2f40 SubSplash_Init (unknown)
    void spawnSplash(anim::Vec3 point);
    // A ripple at `point` on ground of `normal`.
    // @orig 0x003f2d70 SubRipple_Init (unknown)
    void spawnRipple(anim::Vec3 point, anim::Vec3 normal);
    // Advances `drop` by `seconds`, updating it at each interval; false once it has ended.
    // @orig 0x003f3038 SubSplash_Update (unknown)
    // @orig 0x003f2ea0 SubRipple_Update (unknown)
    static bool advance(RainDrop& drop, float seconds);
    // `Random_Unit` on `stream`: a number in [0, 1).
    // @orig 0x003354e0 Random_Unit (unknown)
    float drawUnit(RandomStream stream);
    // `Random_FloatRange2(low, high)` on the particles' stream.
    // @orig 0x00335420 Random_FloatRange2 (unknown)
    float drawBetween(float low, float high);
    // `Random_IntBelow(n)` on the ambient stream: 0 to n - 1, and 0 with no draw when n is 0.
    // @orig 0x00335498 Random_IntBelow (unknown)
    std::uint32_t drawBelow(std::uint32_t n);

    bool m_on = false;
    std::size_t m_view = 0;
    std::uint32_t m_count = 0;
    float m_size = 0.0F;
    std::uint32_t m_colour = 0;
    // Per view: the two lists, which one is being filled (0 or 1).
    std::array<std::array<List, 2>, kViews> m_lists{};
    std::array<std::size_t, kViews> m_filling{};
    std::vector<RainDrop> m_drops;
    std::vector<bool> m_checked; // the gather's triangles looked at
    float m_updates = 0.0F;      // updates due, not yet run
    GameRandom m_random;         // the rain's own: its ambient (0x006eb8a8) and particles' (0x006eb8b8) streams
};

/// The rain layer (screen-effects layer 0, `OE_Rain`): on or off, with `StartRain`'s settings. **Not ported**
/// (issue #1740): its drawing, two sheets of streaks over the view and on each rain plane
/// (docs/research/graphics.md#code-overlay-effects).
class RainLayer {
  public:
    /// `StartRain(...)`: the layer made with `settings` (or a running one given them), then `drops` switched on.
    /// @orig 0x0018dda0 ScreenFx_StartRain (ScreenEffectsManager.cpp)
    /// @orig 0x0018bae0 ScreenFx_StartLayer (ScreenEffectsManager.cpp)
    void start(const RainLayerSettings& settings, Raindrops& drops);
    /// `EndRain()`: the layer deleted and `drops` switched off.
    /// @orig 0x0018deb0 ScreenFx_EndRain (ScreenEffectsManager.cpp)
    /// @orig 0x0018bd48 ScreenFx_EndLayer (ScreenEffectsManager.cpp)
    void end(Raindrops& drops);
    /// Whether the layer is on.
    [[nodiscard]] bool running() const { return m_on; }
    /// The settings the last start gave it.
    [[nodiscard]] const RainLayerSettings& settings() const { return m_settings; }

  private:
    bool m_on = false;
    RainLayerSettings m_settings;
};

} // namespace coney::effects
