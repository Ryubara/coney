// SPDX-License-Identifier: GPL-3.0-or-later
#include "effects/raindrops.h"

// The rain's switch and its ground splashes (docs/research/particles.md#rain). Stubs until the port.

namespace coney::effects {

TriangleSide classifyTriangle(const GroundTriangle& /*triangle*/, const ClipPlane& /*plane*/,
                              std::array<float, 3>& /*distances*/) {
    return TriangleSide::Unsplit;
}

RainVolume buildRainVolume(anim::Vec3 /*position*/, anim::Vec3 /*right*/, anim::Vec3 /*forward*/, anim::Vec3 /*up*/) {
    return {};
}

std::optional<RainCamera> rainCameraOf(const EffectsViewer& /*viewer*/) { return std::nullopt; }

Raindrops::Raindrops() = default;

void Raindrops::enable() {}

void Raindrops::disable() {}

void Raindrops::configure(float /*size*/, std::uint32_t /*count*/, std::uint32_t /*colour*/) {}

void Raindrops::step(float /*seconds*/, const std::optional<EffectsViewer>& /*viewer*/,
                     const raycast::CollisionMesh* /*mesh*/, std::size_t /*tasksInUse*/) {}

void Raindrops::update(std::span<const RainCamera> /*cameras*/, const raycast::CollisionMesh* /*mesh*/,
                       std::size_t /*tasksInUse*/) {}

void Raindrops::gatherGround(const RainCamera& /*camera*/, const raycast::CollisionMesh& /*mesh*/) {}

std::span<const GroundTriangle> Raindrops::ground(std::size_t /*view*/) const { return {}; }

std::vector<Particle> Raindrops::sprites() const { return {}; }

void RainLayer::start(const RainLayerSettings& /*settings*/, Raindrops& /*drops*/) {}

void RainLayer::end(Raindrops& /*drops*/) {}

} // namespace coney::effects
