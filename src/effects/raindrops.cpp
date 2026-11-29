// SPDX-License-Identifier: GPL-3.0-or-later
#include "effects/raindrops.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "raycast/collision_mesh.h"

// The rain's switch and its ground splashes (docs/research/particles.md#rain).

namespace coney::effects {

namespace {

// A corner this close to a plane counts as on it.
constexpr float kOnPlane = 0.001F;

// The gather's box: its width across the camera and its height (each halved either way), and its depth ahead.
constexpr float kBoxWidth = 10.0F;
constexpr float kBoxHeight = 10.0F;
constexpr float kBoxDepth = 20.0F;

// The world's up axis (0x00511740), the gather box's third axis.
constexpr anim::Vec3 kUp{0.0F, 0.0F, 1.0F};

// The collision triangle flags the gather reads: enabled, and 0x20, which keeps a triangle dry (its meaning
// otherwise is not traced).
constexpr std::uint16_t kTypeBits = 0x0FFF;
constexpr std::uint16_t kEnabled = 0x0001;
constexpr std::uint16_t kDry = 0x0020;

// 2^-32: a raw draw times this is a share in [0, 1) (`Random_Unit`, 0x003354e0).
constexpr float kRawScale = 0x1p-32F;

// @coney-only vector glue: the point `t` of the way from `from` to `to`, worked as (to - from) × t + from.
anim::Vec3 along(anim::Vec3 from, anim::Vec3 to, float t) {
    return anim::add(anim::scale(anim::subtract(to, from), t), from);
}

// The squared distance of two points across the ground (x and y).
// @orig 0x00336c98 Vec_DistSq2D (unknown)
float groundDistanceSquared(anim::Vec3 a, anim::Vec3 b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return (dx * dx) + (dy * dy);
}

// Two `0xRRGGBBAA` colours blended byte by byte, `t` of the way from `from` to `to`, each byte truncated; `from` when
// they are the same.
// @orig 0x00338240 Colour_LerpRatio (unknown)
std::uint32_t blendColour(std::uint32_t from, std::uint32_t to, float t) {
    if (from == to) {
        return from;
    }
    std::uint32_t blended = 0;
    for (std::uint32_t shift = 0; shift < 32; shift += 8) {
        const auto a = static_cast<float>((from >> shift) & 0xFFU);
        const auto b = static_cast<float>((to >> shift) & 0xFFU);
        const auto byte = static_cast<std::uint32_t>(static_cast<std::int32_t>((b * t) + (a * (1.0F - t))));
        blended |= (byte & 0xFFU) << shift;
    }
    return blended;
}

// @coney-only lookup glue: a drop's update interval, 15 ticks for a splash, 30 for a ripple.
float intervalOf(const RainDrop& drop) {
    return drop.kind == RainDrop::Kind::Splash ? Raindrops::kSplashSeconds : Raindrops::kRippleSeconds;
}

// @coney-only type glue: a collision vertex in the effects' vector type.
anim::Vec3 toVec(raycast::Vec3 v) { return anim::Vec3{v.x, v.y, v.z}; }

} // namespace

TriangleSide classifyTriangle(const GroundTriangle& triangle, const ClipPlane& plane, std::array<float, 3>& distances) {
    // Each corner's distance, counted in front, behind, or snapped to 0 on the plane.
    int front = 0;
    int behind = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        float d = anim::dot(triangle.corners.at(i), plane.normal) - plane.distance;
        if (d > kOnPlane) {
            ++front;
        } else if (d < -kOnPlane) {
            ++behind;
        } else {
            d = 0.0F;
        }
        distances.at(i) = d;
    }
    if (front == 0) {
        return behind == 0 ? TriangleSide::OnPlane : TriangleSide::Behind;
    }
    if (behind == 0) {
        return TriangleSide::Front;
    }
    // Across the plane: the first edge whose two corners lie on opposite sides.
    if (distances[0] * distances[1] < 0.0F) {
        return TriangleSide::Cuts01;
    }
    if (distances[2] * distances[0] < 0.0F) {
        return TriangleSide::Cuts20;
    }
    if (distances[1] * distances[2] < 0.0F) {
        return TriangleSide::Cuts12;
    }
    return TriangleSide::Unsplit;
}

RainVolume buildRainVolume(anim::Vec3 position, anim::Vec3 right, anim::Vec3 forward, anim::Vec3 up) {
    // Half the box's width and height along their axes.
    const anim::Vec3 across = anim::scale(anim::scale(right, kBoxWidth), 0.5F);
    const anim::Vec3 ahead = anim::scale(forward, kBoxDepth);
    const anim::Vec3 rise = anim::scale(anim::scale(up, kBoxHeight), 0.5F);
    RainVolume box{.low = position, .high = position};
    bool first = true;
    // The eight corners: the near and far face, each low and high, each to the left and the right.
    for (const bool high : {false, true}) {
        for (const bool far : {true, false}) {
            for (const bool toRight : {false, true}) {
                anim::Vec3 corner = toRight ? anim::add(position, across) : anim::subtract(position, across);
                if (far) {
                    corner = anim::add(corner, ahead);
                }
                corner = high ? anim::add(corner, rise) : anim::subtract(corner, rise);
                if (first) {
                    box = RainVolume{.low = corner, .high = corner};
                    first = false;
                }
                box.low = anim::Vec3{std::min(box.low.x, corner.x), std::min(box.low.y, corner.y),
                                     std::min(box.low.z, corner.z)};
                box.high = anim::Vec3{std::max(box.high.x, corner.x), std::max(box.high.y, corner.y),
                                      std::max(box.high.z, corner.z)};
            }
        }
    }
    return box;
}

std::optional<RainCamera> rainCameraOf(const EffectsViewer& viewer) {
    if (!viewer.window) {
        return std::nullopt;
    }
    const ViewWindow& window = *viewer.window;
    // A plane through the eye whose normal points into the view.
    const auto through = [&viewer](anim::Vec3 normal) {
        const float length = std::sqrt(anim::dot(normal, normal));
        const anim::Vec3 unit = length > 0.0F ? anim::scale(normal, 1.0F / length) : normal;
        return ClipPlane{.normal = unit, .distance = anim::dot(unit, viewer.position)};
    };
    const anim::Vec3 slope = anim::scale(window.forward, window.tanHalfWidth);
    RainCamera camera;
    camera.position = viewer.position;
    camera.forward = window.forward;
    camera.planes = {
        through(anim::add(window.right, slope)), through(anim::subtract(slope, window.right)),
        ClipPlane{.normal = window.forward, .distance = anim::dot(window.forward, viewer.position) + window.nearClip}};
    return camera;
}

Raindrops::Raindrops() : m_count(kDefaultCount), m_size(kDefaultSize), m_colour(kDefaultColour) {}

void Raindrops::enable() { m_on = true; }

void Raindrops::disable() { m_on = false; }

void Raindrops::configure(float size, std::uint32_t count, std::uint32_t colour) {
    m_colour = colour;
    m_count = count;
    m_size = size;
}

void Raindrops::step(float seconds, const std::optional<EffectsViewer>& viewer, const raycast::CollisionMesh* mesh,
                     std::size_t tasksInUse) {
    // The drops in flight first, so the new ones start their intervals at this step's end.
    std::erase_if(m_drops, [seconds](RainDrop& drop) { return !advance(drop, seconds); });
    const std::optional<RainCamera> camera = viewer ? rainCameraOf(*viewer) : std::nullopt;
    m_updates += seconds * static_cast<float>(kUpdatesPerSecond);
    while (m_updates >= 1.0F) {
        m_updates -= 1.0F;
        if (camera) {
            update(std::span<const RainCamera>(&*camera, 1), mesh, tasksInUse);
        }
    }
}

void Raindrops::update(std::span<const RainCamera> cameras, const raycast::CollisionMesh* mesh,
                       std::size_t tasksInUse) {
    // Coney's stand-in for the task clock's pause test: the level's effects step only with the play step, never while
    // paused. Coney's choice: no views, no update (the original always has one).
    if (!m_on || cameras.empty()) {
        return;
    }
    const std::size_t views = std::min(cameras.size(), kViews);
    if (m_view >= views) {
        m_view = 0;
    }
    const RainCamera& camera = cameras[m_view];
    if (mesh != nullptr) {
        gatherGround(camera, *mesh);
    } else {
        // Coney's choice: no level collision, no ground (the original always has a mesh).
        m_lists.at(m_view)[0].count = 0;
        m_filling.at(m_view) = 0;
    }
    const List& list = m_lists.at(m_view).at(m_filling.at(m_view));
    // The particle manager's room: more than kTaskRoom tasks free. Coney's stand-in: the drops are kept here, not as
    // the manager's tasks, so the drops in flight are counted with its tasks in use.
    const auto hasRoom = [this, tasksInUse] {
        const std::size_t used = std::min(ParticleSystems::kSystemPool, tasksInUse + m_drops.size());
        return ParticleSystems::kSystemPool - used > kTaskRoom;
    };
    for (std::size_t v = 0; v < views; ++v) {
        for (std::uint32_t made = 0; made < m_count && hasRoom(); ++made) {
            // A random triangle (the first record when the list is empty), and a random point of it.
            const GroundTriangle& triangle = list.triangles.at(drawBelow(static_cast<std::uint32_t>(list.count)));
            float a = drawUnit(RandomStream::Ambient);
            float b = drawUnit(RandomStream::Ambient);
            if (a + b > 1.0F) {
                a = 1.0F - a;
                b = 1.0F - b;
            }
            const anim::Vec3 point =
                anim::add(anim::add(anim::scale(triangle.corners[0], a), anim::scale(triangle.corners[1], b)),
                          anim::scale(triangle.corners[2], (1.0F - a) - b));
            spawnSplash(point);
            if (groundDistanceSquared(camera.position, point) < kRippleRangeSquared) {
                spawnRipple(point, triangle.normal);
            }
        }
    }
    ++m_view;
}

void Raindrops::gatherGround(const RainCamera& camera, const raycast::CollisionMesh& mesh) {
    // The view's list emptied, the first one filled.
    m_lists.at(m_view)[0].count = 0;
    m_filling.at(m_view) = 0;
    // The camera's forward axis kept level (Coney's choice: a camera looking straight down keeps the zero axis, where
    // the original normalises a zero vector), and its right axis across it.
    anim::Vec3 forward{camera.forward.x, camera.forward.y, 0.0F};
    const float length = std::sqrt(anim::dot(forward, forward));
    if (length > 0.0F) {
        forward = anim::scale(forward, 1.0F / length);
    }
    const anim::Vec3 right = anim::cross(forward, kUp);
    const RainVolume box = buildRainVolume(camera.position, right, forward, kUp);
    // The cells under the box, from its low corner's to its high corner's, x outermost.
    const std::array<std::uint32_t, 3> low = mesh.cellOf(raycast::Vec3{box.low.x, box.low.y, box.low.z});
    const std::array<std::uint32_t, 3> high = mesh.cellOf(raycast::Vec3{box.high.x, box.high.y, box.high.z});
    // Each triangle looked at once. Coney's stand-in: a set of its own, where the original clears and uses the mesh's
    // checked bits (the same triangles either way).
    m_checked.assign(mesh.triangles().size(), false);
    const std::span<const raycast::CollisionTriangle> triangles = mesh.triangles();
    const std::span<const raycast::Vec3> vertices = mesh.vertices();
    for (std::uint32_t x = low[0]; x <= high[0]; ++x) {
        for (std::uint32_t y = low[1]; y <= high[1]; ++y) {
            for (std::uint32_t z = low[2]; z <= high[2]; ++z) {
                for (const std::uint16_t index : mesh.cellTriangles(x, y, z)) {
                    if (m_checked[index]) {
                        continue;
                    }
                    m_checked[index] = true;
                    const raycast::CollisionTriangle& source = triangles[index];
                    const std::uint16_t type = source.flags & kTypeBits;
                    if ((type & kEnabled) == 0 || (type & kDry) != 0) {
                        continue;
                    }
                    // Upward-facing within about 26°. Coney's choice: a degenerate triangle's zero normal fails this,
                    // where the original's is not a number and passes.
                    const GroundTriangle ground{.normal = toVec(mesh.faceNormal(index)),
                                                .corners = {toVec(vertices[source.vertices[0]]),
                                                            toVec(vertices[source.vertices[1]]),
                                                            toVec(vertices[source.vertices[2]])}};
                    if (ground.normal.z < kUpward) {
                        continue;
                    }
                    if (!collect(ground, camera.planes[2])) {
                        return;
                    }
                }
            }
        }
    }
    // The near plane's pieces cut against the left plane into the other list, then back against the right plane.
    for (const std::size_t plane : {std::size_t{0}, std::size_t{1}}) {
        const std::size_t from = m_filling.at(m_view);
        const std::size_t to = 1 - from;
        const List& source = m_lists.at(m_view).at(from);
        const std::size_t count = source.count;
        m_lists.at(m_view).at(to).count = 0;
        m_filling.at(m_view) = to;
        for (std::size_t i = 0; i < count; ++i) {
            if (!collect(source.triangles.at(i), camera.planes.at(plane))) {
                return;
            }
        }
    }
}

std::span<const GroundTriangle> Raindrops::ground(std::size_t view) const {
    const List& list = m_lists.at(view).at(m_filling.at(view));
    return std::span<const GroundTriangle>(list.triangles).first(list.count);
}

bool Raindrops::collect(const GroundTriangle& triangle, const ClipPlane& plane) {
    std::array<float, 3> distances{};
    switch (classifyTriangle(triangle, plane, distances)) {
    case TriangleSide::Front:
        return add(triangle);
    case TriangleSide::Cuts01:
        return clip(triangle, 0, 1, 2, distances);
    case TriangleSide::Cuts20:
        return clip(triangle, 2, 0, 1, distances);
    case TriangleSide::Cuts12:
        return clip(triangle, 1, 2, 0, distances);
    case TriangleSide::Unsplit:
    case TriangleSide::OnPlane:
    case TriangleSide::Behind:
        break;
    }
    // Dropped: the gather goes on.
    return true;
}

bool Raindrops::add(const GroundTriangle& triangle) {
    List& list = m_lists.at(m_view).at(m_filling.at(m_view));
    if (list.count >= kListCapacity) {
        return false;
    }
    list.triangles.at(list.count) = triangle;
    ++list.count;
    return true;
}

bool Raindrops::addClipped(anim::Vec3 a, anim::Vec3 b, anim::Vec3 c, anim::Vec3 normal) {
    return add(GroundTriangle{.normal = normal, .corners = {a, b, c}});
}

bool Raindrops::clip(const GroundTriangle& triangle, std::size_t i, std::size_t j, std::size_t k,
                     const std::array<float, 3>& distances) {
    // A, B and C are the corners i, j and k; the edge A-B crosses the plane at P.
    const anim::Vec3 a = triangle.corners.at(i);
    const anim::Vec3 b = triangle.corners.at(j);
    const anim::Vec3 c = triangle.corners.at(k);
    const float da = distances.at(i);
    const float db = distances.at(j);
    const float dc = distances.at(k);
    const anim::Vec3 n = triangle.normal;
    const anim::Vec3 p = along(a, b, da / (da - db));
    if (da > 0.0F) {
        // A in front: with C in front too, the quad A-P-Q-C in two; with C behind, A-P-Q; with C on the plane, A-P-C.
        if (dc > 0.0F) {
            const anim::Vec3 q = along(b, c, db / (db - dc));
            return addClipped(a, p, q, n) && addClipped(a, q, c, n);
        }
        if (dc < 0.0F) {
            return addClipped(a, p, along(c, a, dc / (dc - da)), n);
        }
        return addClipped(a, p, c, n);
    }
    // B in front: with C in front, the quad B-C-Q-P in two; with C behind, B-Q-P; with C on the plane, B-C-P.
    if (dc > 0.0F) {
        const anim::Vec3 q = along(a, c, da / (da - dc));
        return addClipped(b, c, p, n) && addClipped(c, q, p, n);
    }
    if (dc < 0.0F) {
        return addClipped(b, along(c, b, dc / (dc - db)), p, n);
    }
    return addClipped(b, c, p, n);
}

void Raindrops::spawnSplash(anim::Vec3 point) {
    const float size = drawBetween(kSplashMin, kSplashMax) * m_size;
    m_drops.push_back(RainDrop{.kind = RainDrop::Kind::Splash,
                               .position = anim::Vec3{point.x, point.y, point.z + kSplashLift},
                               .normal = anim::Vec3{},
                               .previousColour = m_colour,
                               .colour = m_colour,
                               .previousSize = size,
                               .size = size});
}

void Raindrops::spawnRipple(anim::Vec3 point, anim::Vec3 normal) {
    const float size = drawBetween(kRippleMin, kRippleMax) * m_size;
    // It grows in from nothing. It keeps the ground's normal, where the original turns it into the ripple's
    // orientation (Vec_PickConstant) to lie flat: Coney's stand-in, drawn facing the camera (#1740).
    m_drops.push_back(RainDrop{.kind = RainDrop::Kind::Ripple,
                               .position = anim::Vec3{point.x, point.y, point.z + kRippleLift},
                               .normal = normal,
                               .previousColour = m_colour,
                               .colour = m_colour,
                               .previousSize = 0.0F,
                               .size = size});
}

bool Raindrops::advance(RainDrop& drop, float seconds) {
    const float interval = intervalOf(drop);
    const float growth = drop.kind == RainDrop::Kind::Splash ? kSplashGrowth : kRippleGrowth;
    drop.sinceUpdate += seconds;
    while (drop.sinceUpdate >= interval) {
        drop.sinceUpdate -= interval;
        // The shared step keeps the current values as the previous ones; the third update ends the drop.
        drop.previousColour = drop.colour;
        drop.previousSize = drop.size;
        if (drop.updates > 1) {
            return false;
        }
        drop.colour = kFaded;
        drop.size = drop.previousSize * growth;
        ++drop.updates;
    }
    return true;
}

std::vector<Particle> Raindrops::sprites() const {
    std::vector<Particle> sprites;
    sprites.reserve(m_drops.size());
    for (const RainDrop& drop : m_drops) {
        // The share of the interval since the last update blends the previous values into the current ones.
        const float t = drop.sinceUpdate / intervalOf(drop);
        const float size = (drop.previousSize * (1.0F - t)) + (drop.size * t);
        Particle sprite;
        sprite.position = drop.position;
        sprite.colour = blendColour(drop.previousColour, drop.colour, t);
        sprite.size = size + size;
        sprite.rect = drop.kind == RainDrop::Kind::Splash ? kSplashRect : kRippleRect;
        sprite.sizeByRect = drop.kind == RainDrop::Kind::Splash;
        sprites.push_back(sprite);
    }
    return sprites;
}

// Coney's stand-in: the rain's own generator, on the stream's index of the game's table (the original shares it).
float Raindrops::drawUnit(RandomStream stream) { return static_cast<float>(m_random.next(stream)) * kRawScale; }

// Coney's stand-in: the particles' stream of the rain's own generator.
float Raindrops::drawBetween(float low, float high) { return (drawUnit(RandomStream::Effects) * (high - low)) + low; }

// Coney's stand-in: the ambient stream of the rain's own generator.
std::uint32_t Raindrops::drawBelow(std::uint32_t n) {
    if (n == 0) {
        return 0;
    }
    return m_random.next(RandomStream::Ambient) % n;
}

void RainLayer::start(const RainLayerSettings& settings, Raindrops& drops) {
    // Made, or a running one given the new settings: the same here, as the layer's drawing is not ported (#1740).
    // Coney's stand-in: one layer for its one view, where the original starts it on both screen-effects managers.
    m_settings = settings;
    m_on = true;
    drops.enable();
}

void RainLayer::end(Raindrops& drops) {
    // Coney's stand-in: one layer for its one view, where the original ends it on both screen-effects managers.
    m_on = false;
    drops.disable();
}

} // namespace coney::effects
