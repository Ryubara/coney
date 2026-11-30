// SPDX-License-Identifier: GPL-3.0-or-later
// The rain's ground splashes (docs/research/particles.md#rain): the raindrops' settings and switch, a triangle's side
// of a plane and its clip, the gather's box and walk, the update's splashes and ripples, their lives and sprites, and
// the rain layer's start and end. The expected values are those of the functions each case names.
#include "effects/raindrops.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "core/game_random.h"
#include "effects/particles.h"
#include "raycast/collision_builder.h"
#include "raycast/collision_mesh.h"

using Catch::Matchers::WithinAbs;
using coney::GameRandom;
using coney::anim::Vec3;
using coney::effects::buildRainVolume;
using coney::effects::classifyTriangle;
using coney::effects::ClipPlane;
using coney::effects::EffectsViewer;
using coney::effects::GroundTriangle;
using coney::effects::Particle;
using coney::effects::ParticleSystems;
using coney::effects::RainCamera;
using coney::effects::RainDrop;
using coney::effects::Raindrops;
using coney::effects::RainLayer;
using coney::effects::RainLayerSettings;
using coney::effects::RainVolume;
using coney::effects::TriangleSide;
using coney::effects::ViewWindow;
namespace raycast = coney::raycast;

namespace {

// A synthetic random table: every entry 0 but the ones given. Each stream's draw k reads entry k, so entry 1 is both
// the ambient stream's first draw (the update's pick) and the particles' stream's first (the splash's size).
struct Table {
    std::vector<std::uint32_t> words = std::vector<std::uint32_t>(GameRandom::kTableSize, 0U);
    Table& at(std::size_t draw, std::uint32_t word) {
        words.at(draw) = word;
        return *this;
    }
};

constexpr std::uint32_t kQuarter = 0x40000000U;
constexpr std::uint32_t kThreeQuarters = 0xC0000000U;

// A camera at `position` looking along +y, whose left and right planes are 100 m out (they clip nothing near it) and
// whose near plane is 0.1 m in front.
RainCamera wideCamera(Vec3 position) {
    RainCamera camera;
    camera.position = position;
    camera.forward = Vec3{0.0F, 1.0F, 0.0F};
    camera.planes = {ClipPlane{.normal = {1.0F, 0.0F, 0.0F}, .distance = position.x - 100.0F},
                     ClipPlane{.normal = {-1.0F, 0.0F, 0.0F}, .distance = -position.x - 100.0F},
                     ClipPlane{.normal = {0.0F, 1.0F, 0.0F}, .distance = position.y + 0.1F}};
    return camera;
}

// A collision mesh of `triangles`, in 4 m cells.
std::unique_ptr<raycast::CollisionMesh> meshOf(const std::vector<raycast::BuildTriangle>& triangles) {
    auto mesh = raycast::buildCollisionMesh(triangles, 4.0F);
    REQUIRE(mesh.has_value());
    return std::move(*mesh);
}

// A flat ground triangle facing up: (b - a) × (c - a) points along +z.
raycast::BuildTriangle ground(raycast::Vec3 a, raycast::Vec3 b, raycast::Vec3 c, std::uint16_t flags = 0) {
    return raycast::BuildTriangle{.corners = {a, b, c}, .flags = flags};
}

// Whether two points are within 1e-4 of each other.
bool near(Vec3 a, Vec3 b) {
    constexpr float kTolerance = 1e-4F;
    return std::abs(a.x - b.x) < kTolerance && std::abs(a.y - b.y) < kTolerance && std::abs(a.z - b.z) < kTolerance;
}

// The ground triangle with these corners, its normal straight up.
GroundTriangle flat(Vec3 a, Vec3 b, Vec3 c) {
    return GroundTriangle{.normal = {0.0F, 0.0F, 1.0F}, .corners = {a, b, c}};
}

} // namespace

TEST_CASE("the raindrops start off with two splashes an update of size 0.6, white at alpha 64", "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_Construct (0x001835d8): off, 2, 0.6, 0xffffff40; Enable / Disable (0x00183618, 0x00183628) set the
    // switch; Raindrops_Configure (0x00183630) takes the size, count and colour.
    Raindrops drops;
    CHECK_FALSE(drops.enabled());
    CHECK(drops.count() == 2);
    CHECK(drops.size() == 0.6F);
    CHECK(drops.colour() == 0xFFFFFF40U);
    drops.enable();
    CHECK(drops.enabled());
    drops.configure(1.0F, 3, 0x11223344U);
    CHECK(drops.size() == 1.0F);
    CHECK(drops.count() == 3);
    CHECK(drops.colour() == 0x11223344U);
    drops.disable();
    CHECK_FALSE(drops.enabled());
    // The settings outlive the switch.
    CHECK(drops.count() == 3);
}

TEST_CASE("a ground triangle is in front of, behind, on or across a plane, corners within 0.001 counting as on it",
          "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_ClassifyTriangle (0x00183640): n · p - d per corner, 0 within 0.001; no corner in front: on (all 0) or
    // behind; none behind: front; otherwise the first of 0-1, 2-0, 1-2 whose distances multiply below 0.
    const ClipPlane plane{.normal = {0.0F, 1.0F, 0.0F}, .distance = 1.0F};
    std::array<float, 3> d{};
    CHECK(classifyTriangle(flat({0, 2, 0}, {1, 3, 0}, {0, 1.0005F, 0}), plane, d) == TriangleSide::Front);
    CHECK(d[2] == 0.0F);
    CHECK_THAT(d[0], WithinAbs(1.0, 1e-6));
    CHECK(classifyTriangle(flat({0, 0, 0}, {1, -1, 0}, {0, 0.5F, 0}), plane, d) == TriangleSide::Behind);
    CHECK(classifyTriangle(flat({0, 1, 0}, {1, 1, 0}, {2, 1.0009F, 0}), plane, d) == TriangleSide::OnPlane);
    CHECK(classifyTriangle(flat({0, 2, 0}, {0, 0, 0}, {1, 2, 0}), plane, d) == TriangleSide::Cuts01);
    CHECK(classifyTriangle(flat({0, 2, 0}, {0, 3, 0}, {1, 0, 0}), plane, d) == TriangleSide::Cuts20);
    CHECK(classifyTriangle(flat({0, 1, 0}, {0, 3, 0}, {1, 0, 0}), plane, d) == TriangleSide::Cuts12);
    CHECK(d[0] == 0.0F);
}

TEST_CASE("the gather's box runs 5 m either side, 20 m ahead and 5 m up and down from the camera", "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_BuildVolume (0x00183c58): corners at ±0.5 × 10 along right, +20 along forward for four of them, ±5
    // along up; their lowest and highest coordinates.
    const RainVolume box =
        buildRainVolume({10.0F, 20.0F, 3.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    CHECK(near(box.low, {5.0F, 20.0F, -2.0F}));
    CHECK(near(box.high, {15.0F, 40.0F, 8.0F}));
    // Facing -x: the box lies toward -x.
    const RainVolume west =
        buildRainVolume({0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {-1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    CHECK(near(west.low, {-20.0F, -5.0F, -5.0F}));
    CHECK(near(west.high, {0.0F, 5.0F, 5.0F}));
}

TEST_CASE("the gather keeps the enabled upward triangles under the box and cuts one across the near plane",
          "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_GatherGround (0x00183f48): flag 0x20, a wall and a ceiling are skipped; a triangle beyond the box's
    // cells is never looked at. Raindrops_ClipTriangle (0x00183838) cuts (-1,-1)-(1,-1)-(0,3) at y = 0.1 (corner 2
    // in front, edge 2-0 first): one piece, corner 2 and the two cuts at x = -0.725 and 0.725.
    const auto mesh = meshOf({
        ground({-1.0F, -1.0F, 0.0F}, {1.0F, -1.0F, 0.0F}, {0.0F, 3.0F, 0.0F}),
        ground({2.0F, 5.0F, 0.0F}, {3.0F, 5.0F, 0.0F}, {2.0F, 6.0F, 0.0F}, 0x20),
        raycast::BuildTriangle{.corners = {{{-2.0F, 6.0F, 0.0F}, {-1.0F, 6.0F, 0.0F}, {-2.0F, 6.0F, 1.0F}}}},
        ground({-2.0F, 8.0F, 2.0F}, {-2.0F, 9.0F, 2.0F}, {-1.0F, 8.0F, 2.0F}),
        ground({0.0F, 70.0F, 0.0F}, {1.0F, 70.0F, 0.0F}, {0.0F, 71.0F, 0.0F}),
        ground({1.0F, 10.0F, 0.0F}, {2.0F, 10.0F, 0.0F}, {1.0F, 11.0F, 0.0F}),
    });
    Raindrops drops;
    drops.gatherGround(wideCamera({0.0F, 0.0F, 1.5F}), *mesh);
    const auto kept = drops.ground(0);
    REQUIRE(kept.size() == 2);
    CHECK(near(kept[0].normal, {0.0F, 0.0F, 1.0F}));
    CHECK(near(kept[0].corners[0], {0.0F, 3.0F, 0.0F}));
    CHECK(near(kept[0].corners[1], {-0.725F, 0.1F, 0.0F}));
    CHECK(near(kept[0].corners[2], {0.725F, 0.1F, 0.0F}));
    CHECK(near(kept[1].corners[0], {1.0F, 10.0F, 0.0F}));
}

TEST_CASE("the gather cuts against the left and right planes after the near one, keeping the front pieces",
          "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_GatherGround (0x00183f48): the near plane's list is clipped into the second list against plane 0
    // (left), then back into the first against plane 1 (right). (1,2)-(1,4)-(-1,2) across a left plane x >= 0: corner
    // 2 behind, edge 2-0 first, so Raindrops_ClipTriangle (0x00183838) cuts it at (0, 2) and (0, 3) into two stores.
    const auto mesh = meshOf({ground({1.0F, 2.0F, 0.0F}, {1.0F, 4.0F, 0.0F}, {-1.0F, 2.0F, 0.0F})});
    RainCamera camera = wideCamera({0.0F, 0.0F, 1.5F});
    camera.planes[0] = ClipPlane{.normal = {1.0F, 0.0F, 0.0F}, .distance = 0.0F};
    Raindrops drops;
    drops.gatherGround(camera, *mesh);
    const auto kept = drops.ground(0);
    REQUIRE(kept.size() == 2);
    CHECK(near(kept[0].corners[0], {1.0F, 2.0F, 0.0F}));
    CHECK(near(kept[0].corners[1], {1.0F, 4.0F, 0.0F}));
    CHECK(near(kept[0].corners[2], {0.0F, 2.0F, 0.0F}));
    CHECK(near(kept[1].corners[0], {1.0F, 4.0F, 0.0F}));
    CHECK(near(kept[1].corners[1], {0.0F, 3.0F, 0.0F}));
    CHECK(near(kept[1].corners[2], {0.0F, 2.0F, 0.0F}));
}

TEST_CASE("a gather stops at the 100th triangle of a list", "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_AddTriangle (0x00183760): a store into a list of 100 fails, and the failure ends the gather.
    std::vector<raycast::BuildTriangle> triangles;
    for (int i = 0; i < 120; ++i) {
        const float x = -4.5F + (0.075F * static_cast<float>(i));
        triangles.push_back(ground({x, 5.0F, 0.0F}, {x + 0.05F, 5.0F, 0.0F}, {x, 5.05F, 0.0F}));
    }
    const auto mesh = meshOf(triangles);
    Raindrops drops;
    drops.gatherGround(wideCamera({0.0F, 0.0F, 1.5F}), *mesh);
    CHECK(drops.ground(0).size() == Raindrops::kListCapacity);
}

TEST_CASE("an update drops a splash and a ripple at a random point of a random ground triangle", "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_Update (0x00184568): Random_IntBelow(1) (entry 1, 0) picks triangle 0; units a = b = 0.25 (entries 2,
    // 3) give 0.25 c0 + 0.25 c1 + 0.5 c2 = (1, 6, 0), 37 m² from the camera across the ground, so a ripple too.
    // SubSplash_Init (0x003f2f40): 0.05 up, size × 2.5 (particles' entry 1, 0). SubRipple_Init (0x003f2d70): 0.01 up,
    // previous size 0, size × (0.09 + 0.25 × 0.06) (particles' entry 2).
    const auto mesh = meshOf({ground({0.0F, 4.0F, 0.0F}, {4.0F, 4.0F, 0.0F}, {0.0F, 8.0F, 0.0F})});
    Raindrops drops;
    drops.setTable(Table{}.at(2, kQuarter).at(3, kQuarter).words);
    drops.configure(0.8F, 1, 0xFFFFFF40U);
    drops.enable();
    const std::array<RainCamera, 1> cameras{wideCamera({0.0F, 0.0F, 1.5F})};
    drops.update(cameras, mesh.get(), 0);
    REQUIRE(drops.drops().size() == 2);
    const RainDrop& splash = drops.drops()[0];
    CHECK(splash.kind == RainDrop::Kind::Splash);
    CHECK(near(splash.position, {1.0F, 6.0F, 0.05F}));
    CHECK(splash.colour == 0xFFFFFF40U);
    CHECK(splash.previousColour == 0xFFFFFF40U);
    CHECK_THAT(splash.size, WithinAbs(2.0, 1e-5));
    CHECK_THAT(splash.previousSize, WithinAbs(2.0, 1e-5));
    const RainDrop& ripple = drops.drops()[1];
    CHECK(ripple.kind == RainDrop::Kind::Ripple);
    CHECK(near(ripple.position, {1.0F, 6.0F, 0.01F}));
    CHECK(near(ripple.normal, {0.0F, 0.0F, 1.0F}));
    CHECK(ripple.previousSize == 0.0F);
    CHECK_THAT(ripple.size, WithinAbs(0.105 * 0.8, 1e-5));
}

TEST_CASE("an update folds two units adding past 1 and drops no ripple 15 m or more away", "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_Update (0x00184568): a = b = 0.75 add past 1, so 0.25 and 0.25; the point (10, 40, 0) is 1,325 m²
    // from the camera across the ground, past 225: a splash only.
    const auto mesh = meshOf({ground({0.0F, 20.0F, 0.0F}, {40.0F, 20.0F, 0.0F}, {0.0F, 60.0F, 0.0F})});
    Raindrops drops;
    drops.setTable(Table{}.at(2, kThreeQuarters).at(3, kThreeQuarters).words);
    drops.configure(1.0F, 1, 0xFFFFFF40U);
    drops.enable();
    // The camera stands 15 m back so the gather's box (to 20 m ahead) reaches the triangle.
    const std::array<RainCamera, 1> cameras{wideCamera({0.0F, 5.0F, 1.5F})};
    drops.update(cameras, mesh.get(), 0);
    REQUIRE(drops.ground(0).size() == 1);
    REQUIRE(drops.drops().size() == 1);
    CHECK(drops.drops()[0].kind == RainDrop::Kind::Splash);
    const Vec3 c0 = drops.ground(0)[0].corners[0];
    const Vec3 c1 = drops.ground(0)[0].corners[1];
    const Vec3 c2 = drops.ground(0)[0].corners[2];
    const Vec3 expected{(0.25F * c0.x) + (0.25F * c1.x) + (0.5F * c2.x),
                        (0.25F * c0.y) + (0.25F * c1.y) + (0.5F * c2.y), 0.05F};
    CHECK(near(drops.drops()[0].position, expected));
}

TEST_CASE("an update with an empty list splashes at the list's first record and draws no triangle", "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_Update (0x00184568) with Random_IntBelow(0) (0x00335498): 0 and no draw, so a and b are entries 1 and
    // 2; the first record of a list never written is all zero, so the splash is at (0, 0, 0.05).
    Raindrops drops;
    drops.setTable(Table{}.at(1, kQuarter).at(2, kQuarter).words);
    drops.configure(1.0F, 1, 0xFFFFFF40U);
    drops.enable();
    const std::array<RainCamera, 1> cameras{wideCamera({0.0F, 0.0F, 1.5F})};
    drops.update(cameras, nullptr, 0);
    CHECK(drops.ground(0).empty());
    REQUIRE(drops.drops().size() == 2);
    CHECK(near(drops.drops()[0].position, {0.0F, 0.0F, 0.05F}));
    // The particles' first draw (entry 1, 0.25) sized the splash: 2.5 + 0.25 × 1.25.
    CHECK_THAT(drops.drops()[0].size, WithinAbs(2.8125, 1e-5));
}

TEST_CASE("an update makes nothing while off or without room among the particle manager's tasks", "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_Update (0x00184568): off does nothing; ParticlePool_HasRoom (0x003a5a50) wants more than 512 free.
    const std::array<RainCamera, 1> cameras{wideCamera({0.0F, 0.0F, 1.5F})};
    Raindrops off;
    off.update(cameras, nullptr, 0);
    CHECK(off.drops().empty());
    Raindrops full;
    full.enable();
    full.configure(1.0F, 3, 0xFFFFFF40U);
    full.update(cameras, nullptr, ParticleSystems::kSystemPool - Raindrops::kTaskRoom);
    CHECK(full.drops().empty());
    // One task more free: room for one drop (a splash and its ripple fill it).
    full.update(cameras, nullptr, ParticleSystems::kSystemPool - Raindrops::kTaskRoom - 1);
    CHECK(full.drops().size() == 2);
}

TEST_CASE("each update gathers for one view, taking the views in turn", "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_Update (0x00184568): the view index wraps to 0 past the views, the count is spawned once per view,
    // and the index goes up after.
    const auto mesh = meshOf({ground({0.0F, 4.0F, 0.0F}, {4.0F, 4.0F, 0.0F}, {0.0F, 8.0F, 0.0F})});
    Raindrops drops;
    drops.configure(1.0F, 1, 0xFFFFFF40U);
    drops.enable();
    const std::array<RainCamera, 2> cameras{wideCamera({0.0F, 0.0F, 1.5F}), wideCamera({0.0F, 100.0F, 1.5F})};
    drops.update(cameras, mesh.get(), 0);
    CHECK(drops.view() == 1);
    CHECK(drops.ground(0).size() == 1);
    CHECK(drops.ground(1).empty());
    // Two views: two splashes (and ripples) from view 0's list.
    CHECK(drops.drops().size() == 4);
    drops.update(cameras, mesh.get(), 0);
    CHECK(drops.view() == 2);
    // One view: the index wraps to 0 before the gather.
    drops.update(std::span(cameras).first(1), mesh.get(), 0);
    CHECK(drops.view() == 1);
}

TEST_CASE("a splash doubles while it fades and ends at its third update; a ripple grows in, then triples",
          "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // SubSplash_Update (0x003f3038), every 15 ticks; SubRipple_Update (0x003f2ea0), every 30: the current values
    // become the previous ones, then the first two updates fade the colour and grow the size; the third ends it.
    Raindrops drops;
    drops.setTable(Table{}.words);
    drops.configure(1.0F, 1, 0xFFFFFF40U);
    drops.enable();
    const std::array<RainCamera, 1> cameras{wideCamera({0.0F, 0.0F, 1.5F})};
    drops.update(cameras, nullptr, 0);
    REQUIRE(drops.drops().size() == 2);
    const float splash = drops.drops()[0].size;
    const float ripple = drops.drops()[1].size;
    drops.step(Raindrops::kSplashSeconds, std::nullopt, nullptr, 0);
    REQUIRE(drops.drops().size() == 2);
    CHECK(drops.drops()[0].previousSize == splash);
    CHECK(drops.drops()[0].size == 2.0F * splash);
    CHECK(drops.drops()[0].colour == Raindrops::kFaded);
    CHECK(drops.drops()[0].previousColour == 0xFFFFFF40U);
    CHECK(drops.drops()[1].updates == 0);
    drops.step(Raindrops::kSplashSeconds, std::nullopt, nullptr, 0);
    CHECK(drops.drops()[0].previousSize == 2.0F * splash);
    CHECK(drops.drops()[0].size == 4.0F * splash);
    CHECK(drops.drops()[1].previousSize == ripple);
    CHECK_THAT(drops.drops()[1].size, WithinAbs(3.0 * ripple, 1e-6));
    CHECK(drops.drops()[1].colour == Raindrops::kFaded);
    drops.step(Raindrops::kSplashSeconds, std::nullopt, nullptr, 0);
    REQUIRE(drops.drops().size() == 1);
    CHECK(drops.drops()[0].kind == RainDrop::Kind::Ripple);
    drops.step(Raindrops::kRippleSeconds * 1.5F, std::nullopt, nullptr, 0);
    CHECK(drops.drops().empty());
}

TEST_CASE("a drop's sprite blends its colour and size over the interval and is twice the size across",
          "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // ParticleTask_Draw (0x0039b020) with Colour_LerpRatio (0x00338240): halfway through the splash's first faded
    // interval, alpha trunc(64 × 0.5) = 32 and size 2 × (s + 2s) / 2; the splash is sized by its rectangle (flag
    // 0x400000), rectangle 51; the ripple rectangle 39 of the same sheet.
    Raindrops drops;
    drops.setTable(Table{}.words);
    drops.configure(1.0F, 1, 0xFFFFFF40U);
    drops.enable();
    const std::array<RainCamera, 1> cameras{wideCamera({0.0F, 0.0F, 1.5F})};
    drops.update(cameras, nullptr, 0);
    const float splash = drops.drops()[0].size;
    std::vector<Particle> sprites = drops.sprites();
    REQUIRE(sprites.size() == 2);
    CHECK(sprites[0].rect == Raindrops::kSplashRect);
    CHECK(sprites[0].sizeByRect);
    CHECK(sprites[0].colour == 0xFFFFFF40U);
    CHECK_THAT(sprites[0].size, WithinAbs(2.0 * splash, 1e-5));
    CHECK(sprites[1].rect == Raindrops::kRippleRect);
    CHECK_FALSE(sprites[1].sizeByRect);
    CHECK(sprites[1].size == 0.0F);
    drops.step(Raindrops::kSplashSeconds * 1.5F, std::nullopt, nullptr, 0);
    sprites = drops.sprites();
    REQUIRE(sprites.size() == 2);
    CHECK(sprites[0].colour == 0xFFFFFF20U);
    CHECK_THAT(sprites[0].size, WithinAbs(3.0 * splash, 1e-4));
}

TEST_CASE("the raindrops step at 30 updates a second while on, with a camera", "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Humans_Update (0x00249108) runs Raindrops_Update on every second tick. Two splashes an update by default.
    EffectsViewer viewer{.position = {0.0F, 0.0F, 1.5F}, .target = {0.0F, 5.0F, 0.0F}, .window = ViewWindow{}};
    Raindrops drops;
    drops.step(1.0F / 30.0F, viewer, nullptr, 0);
    CHECK(drops.drops().empty());
    drops.enable();
    drops.step(1.0F / 60.0F, viewer, nullptr, 0);
    CHECK(drops.drops().empty());
    drops.step(1.0F / 60.0F, viewer, nullptr, 0);
    CHECK(drops.drops().size() == 4);
    // No camera: no update.
    drops.step(1.0F / 30.0F, std::nullopt, nullptr, 0);
    CHECK(drops.drops().size() == 4);
}

TEST_CASE("StartRain's layer switches the raindrops on, a second start gives it new settings, EndRain ends both",
          "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // ScreenFx_StartLayer (0x0018bae0) for layer 0: made, or a running one configured; then Raindrops_Enable.
    // ScreenFx_EndLayer (0x0018bd48): deleted, then Raindrops_Disable. level93.lua's drizzle3 settings.
    RainLayerSettings first;
    first.layers[0] = {.sprite = 34996224,
                       .tilesV = 1,
                       .tilesU = 4,
                       .driftU = 0.015F,
                       .fallV = 0.0672F,
                       .colour = {190, 190, 190, 80}};
    first.layers[1] = {
        .sprite = 35192832, .tilesV = 4, .tilesU = 8, .driftU = 0.01F, .fallV = 0.18F, .colour = {190, 190, 190, 150}};
    RainLayer layer;
    Raindrops drops;
    layer.start(first, drops);
    CHECK(layer.running());
    CHECK(drops.enabled());
    CHECK(layer.settings() == first);
    RainLayerSettings second = first;
    second.layers[1].colour = {190, 190, 190, 140};
    layer.start(second, drops);
    CHECK(layer.settings() == second);
    layer.end(drops);
    CHECK_FALSE(layer.running());
    CHECK_FALSE(drops.enabled());
}

TEST_CASE("a view's rain camera has its window's forward axis and its left, right and near planes", "[effects][rain]") {
    // Expected: particles.md#rain, confirmed (code)
    // Raindrops_GatherGround (0x00183f48) clips to the camera's planes 2 (near), 0 (left) and 1 (right)
    // (camera-rail.md#rail-frame), each facing in.
    const EffectsViewer viewer{.position = {0.0F, 0.0F, 0.0F},
                               .target = {0.0F, 1.0F, 0.0F},
                               .window = ViewWindow{.tanHalfWidth = 1.0F, .nearClip = 0.1F}};
    const auto camera = coney::effects::rainCameraOf(viewer);
    REQUIRE(camera.has_value());
    // REQUIRE stops the test but does not guard the optional to clang-tidy (clang-tidy.md#differences).
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    CHECK(near(camera->forward, {0.0F, 1.0F, 0.0F}));
    const auto side = [&camera](std::size_t plane, Vec3 p) {
        const ClipPlane& c = camera->planes.at(plane);
        return (c.normal.x * p.x) + (c.normal.y * p.y) + (c.normal.z * p.z) - c.distance;
    };
    CHECK(side(0, {0.0F, 1.0F, 0.0F}) > 0.0F);
    CHECK(side(0, {-2.0F, 1.0F, 0.0F}) < 0.0F);
    CHECK(side(0, {2.0F, 1.0F, 0.0F}) > 0.0F);
    CHECK(side(1, {2.0F, 1.0F, 0.0F}) < 0.0F);
    CHECK(side(1, {-2.0F, 1.0F, 0.0F}) > 0.0F);
    CHECK_THAT(side(2, {0.0F, 0.1F, 0.0F}), WithinAbs(0.0, 1e-6));
    CHECK(side(2, {0.0F, 0.05F, 0.0F}) < 0.0F);
    CHECK_FALSE(coney::effects::rainCameraOf(EffectsViewer{}).has_value());
}
