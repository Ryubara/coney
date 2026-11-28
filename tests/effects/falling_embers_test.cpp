// SPDX-License-Identifier: GPL-3.0-or-later
// The falling embers (docs/research/particles.md#embers): the spawns round the centre, the fall and the life of an
// ember, the pool's retire as the original does it, the sprites, the 30 Hz step and InitFallingEmbers' second call.
// The expected values are Embers_Setup's (0x00179310), Embers_Update's (0x00179378) and Embers_Render's (0x001795f8).
#include "effects/falling_embers.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "core/game_random.h"

using Catch::Matchers::WithinAbs;
using coney::GameRandom;
using coney::anim::Vec3;
using coney::effects::Ember;
using coney::effects::FallingEmbers;
using coney::effects::Particle;

namespace {

// A synthetic random table: every entry 0 but the ones given, so draw k (which reads entry k) is known. A raw 0 is the
// low end of every range and -1 for Random_Signed; 0x80000000 is the middle (0 signed); 0xC0000000 is 0.5 signed.
struct Table {
    std::vector<std::uint32_t> words = std::vector<std::uint32_t>(GameRandom::kTableSize, 0U);
    Table& at(std::size_t draw, std::uint32_t word) {
        words.at(draw) = word;
        return *this;
    }
};

constexpr std::uint32_t kHalf = 0x80000000U;
constexpr std::uint32_t kThreeQuarters = 0xC0000000U;
constexpr std::uint32_t kQuarter = 0x40000000U;

// Embers with `table`, started at `centre` with the rates given.
FallingEmbers started(const Table& table, Vec3 centre, std::int32_t minRate, std::int32_t maxRate) {
    FallingEmbers embers;
    embers.setTable(table.words);
    embers.start(centre, minRate, maxRate);
    return embers;
}

// An ember's z after its first update from `z`: its velocity's z (-fall × 0.5226667) for a 30th of a second.
float afterOneUpdate(float z, float fall) {
    const float velocity = 0.0F - (fall * FallingEmbers::kFallPerUpdate);
    return z + (velocity * FallingEmbers::kUpdateSeconds);
}

} // namespace

TEST_CASE("falling embers spawn minRate/30 to maxRate/30 embers an update in the 10 m square round the centre",
          "[effects][embers]") {
    // Expected: particles.md#embers, confirmed (code)
    // 60 and 90 a second: 2 to 3 an update. Draw 1 is the count (2 + 1 mod 2 = 3); then six draws an ember: x, y,
    // opacity (128-225), share of the gravity (0.8-1.0), rectangle (8 + 0-3) and life (60-90).
    Table table;
    table.at(1, 1U);
    table.at(8, kThreeQuarters).at(9, kQuarter).at(10, 97U).at(11, kHalf).at(12, 3U).at(13, 30U);
    FallingEmbers embers = started(table, Vec3{10.0F, 20.0F, 3.0F}, 60, 90);
    CHECK(embers.running());
    CHECK(embers.minSpawns() == 2);
    CHECK(embers.maxSpawns() == 3);
    embers.update();
    REQUIRE(embers.liveCount() == 3);
    // The first and third: all draws 0, so the square's -x, -y corner, the lowest of every range.
    const Ember& first = embers.live(0);
    CHECK_THAT(first.position.x, WithinAbs(5.0F, 1e-5F));
    CHECK_THAT(first.position.y, WithinAbs(15.0F, 1e-5F));
    CHECK(first.alpha == 128);
    CHECK_THAT(first.fall, WithinAbs(0.8F, 1e-6F));
    CHECK(first.rect == 8);
    CHECK(first.life == 59); // spawned and aged in the same update
    // The second: x 0.5 and y -0.5 of the 5 m half-width, the top of the opacity, the middle of the share, the last
    // rectangle and the longest life.
    const Ember& second = embers.live(1);
    CHECK_THAT(second.position.x, WithinAbs(12.5F, 1e-5F));
    CHECK_THAT(second.position.y, WithinAbs(17.5F, 1e-5F));
    CHECK(second.alpha == 225);
    CHECK_THAT(second.fall, WithinAbs(0.9F, 1e-6F));
    CHECK(second.rect == 11);
    CHECK(second.life == 89);
    // Each moved by its first update: still, then pulled down by its share of 0.5226667 m/s an update.
    CHECK_THAT(second.velocity.z, WithinAbs(-0.9F * 0.5226667F, 1e-6F));
    CHECK_THAT(second.position.z, WithinAbs(afterOneUpdate(3.0F, 0.9F), 1e-6F));
    CHECK_THAT(second.velocity.x, WithinAbs(0.0F, 1e-6F));
    CHECK(embers.recordOf(0) == 0);
    CHECK(embers.recordOf(2) == 2);
}

TEST_CASE("an ember falls faster each update and is retired when its life of 60 updates runs out",
          "[effects][embers]") {
    // Expected: particles.md#embers, confirmed (code)
    // 30 a second is one an update; then the rates go to 0 (a second InitFallingEmbers keeps it).
    Table table;
    FallingEmbers embers = started(table, Vec3{0.0F, 0.0F, 10.0F}, 30, 30);
    embers.update();
    REQUIRE(embers.liveCount() == 1);
    embers.start(Vec3{0.0F, 0.0F, 10.0F}, 0, 0);
    // Its z velocity after n updates is n × 0.8 × 0.5226667 down; its z the sum of the velocities over 30.
    float velocity = 0.0F - (0.8F * FallingEmbers::kFallPerUpdate);
    float z = 10.0F + (velocity * FallingEmbers::kUpdateSeconds);
    for (int update = 2; update <= 59; ++update) {
        embers.update();
        velocity -= 0.8F * FallingEmbers::kFallPerUpdate;
        z += velocity * FallingEmbers::kUpdateSeconds;
    }
    REQUIRE(embers.liveCount() == 1);
    CHECK(embers.live(0).life == 1);
    CHECK_THAT(embers.live(0).velocity.z, WithinAbs(velocity, 1e-4F));
    CHECK_THAT(embers.live(0).position.z, WithinAbs(z, 1e-3F));
    embers.update();
    CHECK(embers.liveCount() == 0);
}

TEST_CASE("a retired ember's record is copied over the last live entry, which leaves the list, and a spawn takes it",
          "[effects][embers]") {
    // Expected: particles.md#embers, confirmed (code)
    // 90 a second: three an update. Their lives 62, 60 and 65: the middle one runs out first, at update 60.
    Table table;
    table.at(7, 2U).at(13, 0U).at(19, 5U);
    FallingEmbers embers = started(table, Vec3{}, 90, 90);
    embers.update();
    REQUIRE(embers.liveCount() == 3);
    embers.start(Vec3{}, 0, 0);
    for (int update = 2; update <= 60; ++update) {
        embers.update();
    }
    // Entry 1's record (1) was copied over entry 2 and the count dropped: record 2 is gone from the list, and record
    // 1, its life at 0, is still live at entry 1.
    REQUIRE(embers.liveCount() == 2);
    CHECK(embers.recordOf(0) == 0);
    CHECK(embers.recordOf(1) == 1);
    CHECK(embers.live(1).life == 0);
    // The next spawn takes entry 2, which names record 1 again: one record, live twice.
    embers.start(Vec3{}, 30, 30);
    embers.update();
    REQUIRE(embers.liveCount() == 3);
    CHECK(embers.recordOf(1) == 1);
    CHECK(embers.recordOf(2) == 1);
}

TEST_CASE("the embers draw white 0.05 m sprites of part_page1 at their opacity, and nothing once ended",
          "[effects][embers]") {
    // Expected: particles.md#embers, confirmed (code)
    Table table;
    table.at(1, 1U).at(4, 50U).at(6, 2U);
    FallingEmbers embers = started(table, Vec3{1.0F, 2.0F, 3.0F}, 30, 60);
    embers.update();
    const std::vector<Particle> sprites = embers.sprites();
    REQUIRE(sprites.size() == 2);
    CHECK_THAT(sprites[0].position.x, WithinAbs(embers.live(0).position.x, 1e-6F));
    CHECK_THAT(sprites[0].position.z, WithinAbs(embers.live(0).position.z, 1e-6F));
    CHECK_THAT(sprites[0].size, WithinAbs(0.05F, 1e-6F));
    CHECK(sprites[0].colour == 0xFFFFFFB2U); // opacity 128 + 50
    CHECK(sprites[0].rect == 10);
    CHECK_FALSE(sprites[0].fades);
    CHECK(sprites[1].colour == 0xFFFFFF80U);
    CHECK(FallingEmbers::kSheet == coney::effects::ParticleSheet::PartPage1);
    embers.end();
    CHECK_FALSE(embers.running());
    CHECK(embers.liveCount() == 0);
    CHECK(embers.sprites().empty());
}

TEST_CASE("the embers update 30 times a second while they run, and a second start keeps those in flight",
          "[effects][embers]") {
    // Expected: particles.md#embers, confirmed (code)
    Table table;
    FallingEmbers idle;
    idle.setTable(table.words);
    idle.step(1.0F);
    CHECK(idle.liveCount() == 0);
    FallingEmbers embers = started(table, Vec3{}, 30, 30);
    embers.step(FallingEmbers::kUpdateSeconds * 0.5F);
    CHECK(embers.liveCount() == 0);
    embers.step(FallingEmbers::kUpdateSeconds * 0.5F);
    CHECK(embers.liveCount() == 1);
    embers.step(FallingEmbers::kUpdateSeconds * 2.0F);
    CHECK(embers.liveCount() == 3);
    // InitFallingEmbers again: the centre moves and the rates change (80 and 110 a second: 2 and 3), the embers stay.
    embers.start(Vec3{4.0F, 5.0F, 6.0F}, 80, 110);
    CHECK(embers.liveCount() == 3);
    CHECK(embers.minSpawns() == 2);
    CHECK(embers.maxSpawns() == 3);
    CHECK_THAT(embers.centre().y, WithinAbs(5.0F, 1e-6F));
}
