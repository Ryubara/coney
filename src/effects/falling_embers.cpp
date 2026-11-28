// SPDX-License-Identifier: GPL-3.0-or-later
#include "effects/falling_embers.h"

namespace coney::effects {

FallingEmbers::FallingEmbers() { construct(); }

void FallingEmbers::construct() {}

void FallingEmbers::setup(anim::Vec3 /*centre*/, std::int32_t /*minRate*/, std::int32_t /*maxRate*/) {}

void FallingEmbers::start(anim::Vec3 /*centre*/, std::int32_t /*minRate*/, std::int32_t /*maxRate*/) {}

void FallingEmbers::end() {}

void FallingEmbers::step(float /*seconds*/) {}

void FallingEmbers::update() {}

float FallingEmbers::drawSigned() { return 0.0F; }

float FallingEmbers::drawBetween(float low, float /*high*/) { return low; }

std::vector<Particle> FallingEmbers::sprites() const { return {}; }

} // namespace coney::effects
