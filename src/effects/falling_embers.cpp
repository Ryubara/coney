// SPDX-License-Identifier: GPL-3.0-or-later
#include "effects/falling_embers.h"

#include <cstddef>
#include <cstdint>
#include <vector>

// The falling embers (docs/research/particles.md#embers).

namespace coney::effects {

namespace {

// The spawn square's two axes (`Embers_Setup`'s constants at 0x00511720 and 0x00511730): x and y, each scaled by
// kSpread.
constexpr anim::Vec3 kAxisX{1.0F, 0.0F, 0.0F};
constexpr anim::Vec3 kAxisY{0.0F, 1.0F, 0.0F};

// What an ember's velocity starts at (0x005116c0): still.
constexpr anim::Vec3 kStill{0.0F, 0.0F, 0.0F};

// 2^-32: a raw draw times this is a share in [0, 1) (`Random_Unit`, 0x003354e0).
constexpr float kRawScale = 0x1p-32F;

} // namespace

FallingEmbers::FallingEmbers() { construct(); }

void FallingEmbers::construct() {
    // Every record free: entry i of the list names record i, and none is live.
    for (std::size_t i = 0; i < kCapacity; ++i) {
        m_list.at(i) = static_cast<std::uint8_t>(i);
    }
    m_live = 0;
}

void FallingEmbers::setup(anim::Vec3 centre, std::int32_t minRate, std::int32_t maxRate) {
    m_centre = centre;
    // The rates are a second's; an update's are a 30th, rounded toward zero.
    m_minSpawns = minRate / kUpdatesPerSecond;
    m_maxSpawns = maxRate / kUpdatesPerSecond;
}

void FallingEmbers::start(anim::Vec3 centre, std::int32_t minRate, std::int32_t maxRate) {
    // Made on first use only: a second start keeps the pool and the embers in flight.
    if (!m_running) {
        m_records = {};
        construct();
        m_updates = 0.0F;
        m_running = true;
    }
    setup(centre, minRate, maxRate);
}

void FallingEmbers::end() {
    if (m_running) {
        m_running = false;
        m_records = {};
        construct();
        m_updates = 0.0F;
    }
}

void FallingEmbers::step(float seconds) {
    if (!m_running) {
        return;
    }
    m_updates += seconds * static_cast<float>(kUpdatesPerSecond);
    while (m_updates >= 1.0F) {
        m_updates -= 1.0F;
        update();
    }
}

float FallingEmbers::drawSigned() {
    const float unit = static_cast<float>(m_random.next(RandomStream::Ambient)) * kRawScale;
    return (2.0F * unit) - 1.0F;
}

float FallingEmbers::drawBetween(float low, float high) {
    const float unit = static_cast<float>(m_random.next(RandomStream::Ambient)) * kRawScale;
    return (unit * (high - low)) + low;
}

void FallingEmbers::update() {
    // The spawns: a count in the update's range, each taking the next free record while there is one. The count is
    // walked down as an unsigned number, so a negative count (a rate range upside down) spawns until the pool is full.
    const std::int32_t count = m_random.range(RandomStream::Ambient, m_minSpawns, m_maxSpawns);
    for (auto left = static_cast<std::uint32_t>(count); left != 0; --left) {
        if (m_live >= kCapacity) {
            break;
        }
        Ember& ember = m_records.at(m_list.at(m_live));
        ++m_live;
        // At a random point of the square round the centre: its x axis, then its y axis, each scaled by -1 to 1.
        ember.position = m_centre;
        ember.position = anim::add(ember.position, anim::scale(anim::scale(kAxisX, kSpread), drawSigned()));
        ember.position = anim::add(ember.position, anim::scale(anim::scale(kAxisY, kSpread), drawSigned()));
        ember.velocity = kStill;
        // Its opacity, its share of the gravity, its rectangle and its life, drawn in that order.
        ember.alpha = static_cast<std::uint8_t>(m_random.range(RandomStream::Ambient, kMinAlpha, kMaxAlpha));
        ember.fall = drawBetween(kMinFall, kMaxFall);
        ember.rect = static_cast<std::uint16_t>(kFirstRect + m_random.range(RandomStream::Ambient, 0, kMoreRects));
        ember.life = static_cast<std::uint32_t>(m_random.range(RandomStream::Ambient, kMinLife, kMaxLife));
    }
    // Every live entry: pulled down by its share of the gravity, moved by a 30th of its velocity, one update older. One
    // whose life runs out is retired by copying its record number over the last live entry and counting one fewer;
    // the walk goes on with the next entry (the original's free list, kept as it is).
    for (std::size_t i = 0; i < m_live; ++i) {
        Ember& ember = m_records.at(m_list.at(i));
        ember.velocity.z -= ember.fall * kFallPerUpdate;
        ember.position = anim::add(ember.position, anim::scale(ember.velocity, kUpdateSeconds));
        --ember.life;
        if (ember.life == 0) {
            --m_live;
            m_list.at(m_live) = m_list.at(i);
        }
    }
}

std::vector<Particle> FallingEmbers::sprites() const {
    std::vector<Particle> sprites;
    if (!m_running) {
        return sprites;
    }
    sprites.reserve(m_live);
    for (std::size_t i = 0; i < m_live; ++i) {
        const Ember& ember = live(i);
        Particle sprite;
        // **Coney's stand-in**: a camera-facing square kSize across at the ember, where the original hands its batch
        // the identity matrix scaled by kSize, a card fixed in the world (docs/research/particles.md#embers).
        sprite.position = ember.position;
        sprite.size = kSize;
        sprite.colour = 0xFFFFFF00U | ember.alpha;
        sprite.rect = ember.rect;
        sprite.fades = false;
        sprites.push_back(sprite);
    }
    return sprites;
}

} // namespace coney::effects
