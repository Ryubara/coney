// SPDX-License-Identifier: GPL-3.0-or-later
// A weapon worn out in its holder's hand (world_objects/melee_weapons.h): which contacts wear a world object, and what
// a melee weapon's break makes and does, on synthetic poses and the models' hashes.
#include "world_objects/melee_weapons.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "animation/anim_math.h"
#include "core/game_random.h"
#include "world_objects/object_services.h"

using Catch::Approx;
using coney::anim::Quat;
using coney::anim::Vec3;
using coney::world_objects::ContactWear;
using coney::world_objects::ContactWearInput;
using coney::world_objects::MeleeBreak;
using coney::world_objects::MeleeBreakInput;
using coney::world_objects::MeleeBreakPiece;

namespace {

using Kind = MeleeBreakPiece::Kind;

// The models' hashes (the CRC-32 of each type's name): the ones the break gives pieces of their own, and one it
// gives nothing but the dust.
constexpr std::uint32_t kBat = 0x1b09cdd4U;     // dyn_bat
constexpr std::uint32_t kBatTuff = 0x03c5256cU; // dyn_bat_tuff: dust only
constexpr std::uint32_t kPan = 0xf9c943b0U;     // dyn_pan
constexpr std::uint32_t kHoe = 0xe2ad457eU;     // dyn_hoe
constexpr std::uint32_t kPipe = 0xcacf33daU;    // dyn_pipe_a
constexpr std::uint32_t kBeerBottle = 0x6effeee0U;

// A held weapon's break at (10, 20, 1), unturned, its pieces 0.42 m along its z, met along +x at (10.3, 20, 1.2).
MeleeBreakInput breakOf(std::uint32_t model) {
    MeleeBreakInput input;
    input.modelHash = model;
    input.position = Vec3{10.0F, 20.0F, 1.0F};
    input.rotation = Quat{0.0F, 0.0F, 0.0F, 1.0F};
    input.pieceReach = 0.42F;
    input.direction = Vec3{2.0F, 0.0F, 0.0F};
    input.point = Vec3{10.3F, 20.0F, 1.2F};
    input.kind = -1;
    return input;
}

// The pieces of one kind, in order.
std::vector<MeleeBreakPiece> piecesOf(const MeleeBreak& result, Kind kind) {
    std::vector<MeleeBreakPiece> found;
    for (const MeleeBreakPiece& piece : result.pieces) {
        if (piece.kind == kind) {
            found.push_back(piece);
        }
    }
    return found;
}

// Whether `a` is within 1e-4 of `b` on every axis.
bool near(Vec3 a, Vec3 b) {
    return a.x == Approx(b.x).margin(1e-4) && a.y == Approx(b.y).margin(1e-4) && a.z == Approx(b.z).margin(1e-4);
}

} // namespace

TEST_CASE("a held melee weapon wears only on a contact with a human, from a holder whose body word is 0",
          "[world_objects][held_break]") {
    // Expected: objects.md#held-break, confirmed (code) at 0x003932c8 and confirmed (runtime), run
    // r-20261129-held-bat-wear (each hit on the civilian took one)
    ContactWearInput held;
    held.held = true;
    held.otherHuman = true;
    held.holderGiven = true;
    held.holderBody = true;
    const ContactWear onHuman = coney::world_objects::contactWear(held);
    CHECK(onHuman.wears);
    CHECK_FALSE(onHuman.clearsThrowFlag);
    // The level mesh, or another object, wears it not.
    ContactWearInput mesh = held;
    mesh.otherHuman = false;
    mesh.otherNone = true;
    CHECK_FALSE(coney::world_objects::contactWear(mesh).wears);
    // A holder without a body, or whose body's word +0x38 is set, wears it not.
    ContactWearInput noBody = held;
    noBody.holderBody = false;
    CHECK_FALSE(coney::world_objects::contactWear(noBody).wears);
    ContactWearInput word = held;
    word.holderBodyWord = 1;
    CHECK_FALSE(coney::world_objects::contactWear(word).wears);
    ContactWearInput noHolder = held;
    noHolder.holderGiven = false;
    CHECK_FALSE(coney::world_objects::contactWear(noHolder).wears);
}

TEST_CASE("an overhead weapon, a guitar and a held cash register wear on every contact",
          "[world_objects][held_break]") {
    // Expected: objects.md#held-break, confirmed (code) at 0x003932c8
    ContactWearInput overhead;
    overhead.overheadWeapon = true;
    overhead.held = true;
    overhead.otherNone = true;
    CHECK(coney::world_objects::contactWear(overhead).wears);
    ContactWearInput guitar;
    guitar.guitar = true;
    guitar.otherNone = true;
    CHECK(coney::world_objects::contactWear(guitar).wears);
    ContactWearInput register_;
    register_.cashRegister = true;
    register_.held = true;
    register_.otherNone = true;
    CHECK(coney::world_objects::contactWear(register_).wears);
    // A loose register is like any other loose object: no throw flag, no wear.
    register_.held = false;
    CHECK_FALSE(coney::world_objects::contactWear(register_).wears);
}

TEST_CASE("a loose object wears once per throw: only with the throw flag, which its thrower's contact clears",
          "[world_objects][held_break]") {
    // Expected: objects.md#throws, confirmed (code) at 0x003932c8
    ContactWearInput thrown;
    thrown.throwFlag = true;
    thrown.lastHolder = true;
    thrown.otherNone = true;
    const ContactWear first = coney::world_objects::contactWear(thrown);
    CHECK(first.wears);
    CHECK(first.clearsThrowFlag);
    // No thrower: it wears and the flag stays.
    ContactWearInput noThrower = thrown;
    noThrower.lastHolder = false;
    const ContactWear kept = coney::world_objects::contactWear(noThrower);
    CHECK(kept.wears);
    CHECK_FALSE(kept.clearsThrowFlag);
    // Without the flag, or against a world object already spent, nothing.
    ContactWearInput dropped = thrown;
    dropped.throwFlag = false;
    CHECK_FALSE(coney::world_objects::contactWear(dropped).wears);
    ContactWearInput spent = thrown;
    spent.otherSpent = true;
    CHECK_FALSE(coney::world_objects::contactWear(spent).wears);
}

TEST_CASE("a melee weapon's break makes two dust clouds at its pose, hides it and removes it unless the kind is -2",
          "[world_objects][held_break]") {
    // Expected: objects.md#held-break, confirmed (code) at 0x003fd600
    coney::GameRandom random;
    const MeleeBreak plain = coney::world_objects::meleeWeaponBreak(breakOf(kBatTuff), &random);
    REQUIRE(plain.pieces.size() == 2);
    CHECK(plain.pieces[0].kind == Kind::Dust);
    CHECK(plain.pieces[0].size == Approx(1.75F));
    CHECK(plain.pieces[0].colour == 0x8b7d6964U);
    CHECK(near(plain.pieces[0].at, Vec3{10.0F, 20.0F, 1.0F}));
    CHECK(plain.pieces[1].kind == Kind::Dust);
    CHECK(plain.pieces[1].size == Approx(0.75F));
    CHECK(plain.pieces[1].colour == 0x8b7d6994U);
    CHECK(plain.hidden);
    CHECK(plain.removed);
    MeleeBreakInput kept = breakOf(kBatTuff);
    kept.kind = -2;
    const MeleeBreak stays = coney::world_objects::meleeWeaponBreak(kept, &random);
    CHECK(stays.hidden);
    CHECK_FALSE(stays.removed);
}

TEST_CASE("a melee weapon's break tells only the holder it still names that the weapon broke",
          "[world_objects][held_break]") {
    // Expected: objects.md#held-broken, confirmed (code) at 0x003fd600; at runtime the holder was already cleared
    // (run r-20261129-held-bat-wear), so a weapon worn out in the hand names none
    coney::GameRandom random;
    MeleeBreakInput held = breakOf(kBat);
    held.holder = 42.0;
    CHECK(coney::world_objects::meleeWeaponBreak(held, &random).notifyHolder);
    CHECK_FALSE(coney::world_objects::meleeWeaponBreak(breakOf(kBat), &random).notifyHolder);
}

TEST_CASE("a bat's break makes two wood splinter bits from its piece reach and two splinter bursts",
          "[world_objects][held_break]") {
    // Expected: objects.md#held-break, confirmed (code) at 0x003fd600
    coney::GameRandom random;
    const MeleeBreak bat = coney::world_objects::meleeWeaponBreak(breakOf(kBat), &random);
    const std::vector<MeleeBreakPiece> bits = piecesOf(bat, Kind::SplinterBit);
    REQUIRE(bits.size() == 2);
    // From 0.42 m along its z; the first at 0.75 x (that offset less the unit direction), life 60, the second at
    // 0.5-1 x it, life 120; sizes 0.1 and 0.3, the bat's light wood.
    const Vec3 tip{10.0F, 20.0F, 1.42F};
    const Vec3 base{-1.0F, 0.0F, 0.42F};
    CHECK(near(bits[0].at, tip));
    CHECK(near(bits[0].velocity, Vec3{base.x * 0.75F, base.y * 0.75F, base.z * 0.75F}));
    CHECK(bits[0].size == Approx(0.1F));
    CHECK(bits[0].life == 60);
    CHECK(bits[0].colour == 0xbea780ffU);
    CHECK(near(bits[1].at, tip));
    CHECK(bits[1].size == Approx(0.3F));
    CHECK(bits[1].life == 120);
    CHECK(bits[1].colour == 0xbea780ffU);
    const float share = bits[1].velocity.x / base.x;
    CHECK(share >= 0.5F);
    CHECK(share < 1.0F);
    CHECK(near(bits[1].velocity, Vec3{base.x * share, base.y * share, base.z * share}));
    // The same spin for both, each axis within 3.5 pi.
    CHECK(near(bits[0].spin, bits[1].spin));
    // The bursts: 4 light ones half a metre above the tip, 2 dark ones half a metre above its pose.
    const std::vector<MeleeBreakPiece> bursts = piecesOf(bat, Kind::Splinters);
    REQUIRE(bursts.size() == 2);
    CHECK(bursts[0].count == 4);
    CHECK(bursts[0].colour == 0xbea780ffU);
    CHECK(near(bursts[0].at, Vec3{10.0F, 20.0F, 1.92F}));
    CHECK(bursts[1].count == 2);
    CHECK(bursts[1].colour == 0x5c3f27ffU);
    CHECK(near(bursts[1].at, Vec3{10.0F, 20.0F, 1.5F}));
}

TEST_CASE("the garden tools' break makes the plain wood's splinter bits", "[world_objects][held_break]") {
    // Expected: objects.md#held-break, confirmed (code) at 0x003fd600
    coney::GameRandom random;
    const std::vector<MeleeBreakPiece> bits =
        piecesOf(coney::world_objects::meleeWeaponBreak(breakOf(kHoe), &random), Kind::SplinterBit);
    REQUIRE(bits.size() == 2);
    CHECK(bits[0].size == Approx(0.1F));
    CHECK(bits[1].size == Approx(0.3F));
    CHECK(bits[0].colour == 0x816452ffU);
    CHECK(bits[1].colour == 0x816452ffU);
}

TEST_CASE("a pan's break throws twelve sub-debris pieces from the hit point", "[world_objects][held_break]") {
    // Expected: objects.md#held-break, confirmed (code) at 0x003fd600
    coney::GameRandom random;
    const MeleeBreak pan = coney::world_objects::meleeWeaponBreak(breakOf(kPan), &random);
    const std::vector<MeleeBreakPiece> debris = piecesOf(pan, Kind::Debris);
    REQUIRE(debris.size() == 12);
    for (std::size_t i = 0; i < debris.size(); ++i) {
        CHECK(near(debris[i].at, Vec3{10.3F, 20.0F, 1.2F}));
        CHECK(debris[i].size >= 0.15F);
        CHECK(debris[i].size < 0.2F);
        CHECK(debris[i].life == 120);
        CHECK(debris[i].colour == (i % 2 == 0 ? 0xc3a07fffU : 0x715d46ffU));
        CHECK((debris[i].variant == 0x1001b || debris[i].variant == 0x1001c));
        CHECK(debris[i].velocity.x >= -0.5F);
        CHECK(debris[i].velocity.x < 0.5F);
        CHECK(debris[i].velocity.z >= -0.25F);
        CHECK(debris[i].velocity.z < 0.25F);
    }
    CHECK(piecesOf(pan, Kind::SplinterBit).empty());
}

TEST_CASE("a pipe's break makes a rubble bit and two grey metal bits", "[world_objects][held_break]") {
    // Expected: objects.md#held-break, confirmed (code) at 0x003fd600
    coney::GameRandom random;
    const MeleeBreak pipe = coney::world_objects::meleeWeaponBreak(breakOf(kPipe), &random);
    const std::vector<MeleeBreakPiece> rubble = piecesOf(pipe, Kind::Rubble);
    REQUIRE(rubble.size() == 1);
    CHECK(rubble[0].size == Approx(0.03F));
    CHECK(rubble[0].colour == 0x240b06ffU);
    const std::vector<MeleeBreakPiece> bits = piecesOf(pipe, Kind::SplinterBit);
    REQUIRE(bits.size() == 2);
    CHECK(bits[0].colour == 0xa1a8b4ffU);
    CHECK(bits[0].size == Approx(0.1F));
    CHECK(bits[0].life == 60);
    CHECK(bits[1].life == 120);
    CHECK(piecesOf(pipe, Kind::Splinters).empty());
}

TEST_CASE("a beer bottle model's break scatters four to eight brown glass pieces about the hit point",
          "[world_objects][held_break]") {
    // Expected: objects.md#held-break, confirmed (code) at 0x003fd600
    coney::GameRandom random;
    const std::vector<MeleeBreakPiece> glass =
        piecesOf(coney::world_objects::meleeWeaponBreak(breakOf(kBeerBottle), &random), Kind::Glass);
    CHECK(glass.size() >= 4);
    CHECK(glass.size() <= 8);
    for (const MeleeBreakPiece& piece : glass) {
        CHECK(piece.colour == 0x6f4d42ffU);
        CHECK(piece.size >= 0.025F);
        CHECK(piece.size < 0.045F);
        CHECK(std::abs(piece.at.x - 10.3F) <= 0.04F);
        CHECK(std::abs(piece.at.z - 1.2F) <= 0.04F);
    }
}
