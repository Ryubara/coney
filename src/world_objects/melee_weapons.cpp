// SPDX-License-Identifier: GPL-3.0-or-later
#include "world_objects/melee_weapons.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <numbers>

#include "animation/anim_math.h"
#include "core/game_random.h"
#include "world_objects/object_services.h"

namespace coney::world_objects {

namespace {

using Kind = MeleeBreakPiece::Kind;

constexpr float kPi = std::numbers::pi_v<float>;
// 2^-32: a raw draw, unsigned, to [0, 1).
constexpr float kOverTwoTo32 = 2.3283064e-10F;
// The dust: a cloud of 1.75 m and one of 0.75 m at the weapon's pose.
constexpr float kBigDust = 1.75F;
constexpr float kSmallDust = 0.75F;
constexpr std::uint32_t kBigDustColour = 0x8b7d6964U;
constexpr std::uint32_t kSmallDustColour = 0x8b7d6994U;
// The bits' spin: three draws in ±π scaled by three draws in [0, 1), then by one in [2.5, 3.5).
constexpr float kSpinLeast = 2.5F;
constexpr float kSpinMost = 3.5F;
// The bits' lives in updates, the share of the base velocity the first takes, and the second's range of shares.
constexpr int kShortLife = 60;
constexpr int kLongLife = 120;
constexpr float kFirstShare = 0.75F;
constexpr float kShareLeast = 0.5F;
constexpr float kShareMost = 1.0F;
// The bursts start half a metre above the tip and the pose; their tint is the weapon's × 1.5 and × 2.
constexpr float kBurstLift = 0.5F;
constexpr int kLightBurst = 4;
constexpr int kDarkBurst = 2;
constexpr float kLightBurstTint = 1.5F;
constexpr float kDarkBurstTint = 2.0F;
constexpr std::uint32_t kLightWood = 0xbea780ffU;
constexpr std::uint32_t kDarkBurstColour = 0x5c3f27ffU;
// The cookware's sub-debris: six rounds of a light and a dark piece, each at a random velocity up to 0.5 m/s across and
// 0.25 up, of 0.15-0.2 and of type 0x1001b or 0x1001c.
constexpr int kDebrisRounds = 6;
constexpr float kDebrisAcross = 0.5F;
constexpr float kDebrisUp = 0.25F;
constexpr float kDebrisLeast = 0.15F;
constexpr float kDebrisMost = 0.2F;
constexpr int kDebrisVariant = 0x1001b;
constexpr std::uint32_t kDebrisLight = 0xc3a07fffU;
constexpr std::uint32_t kDebrisDark = 0x715d46ffU;
// A beer bottle's glass: 4-8 pieces within 0.04 m of the hit point, of 0.025-0.045.
constexpr int kGlassLeast = 4;
constexpr int kGlassMoreUpTo = 4;
constexpr float kGlassOffset = 0.04F;
constexpr float kGlassLeastSize = 0.025F;
constexpr float kGlassMostSize = 0.045F;
constexpr std::uint32_t kGlassColour = 0x6f4d42ffU;
// The grey bits of a pipe and a bare table.
constexpr float kMetalBit = 0.1F;
constexpr std::uint32_t kMetalColour = 0xa1a8b4ffU;
// The rubble bits' sizes.
constexpr float kSalamiBit = 0.02F;
constexpr float kMetalRubble = 0.03F;
constexpr float kFlamingoBit = 0.1F;
// The usual pair of splinter bit sizes, and the one size the chairs give both.
constexpr float kSmallBit = 0.1F;
constexpr float kLargeBit = 0.3F;

// The models the break names, by the CRC-32 of each type's name.
namespace model {
constexpr std::uint32_t kPan = 0xf9c943b0U;
constexpr std::uint32_t kPot = 0x9a289744U;
constexpr std::uint32_t kWok = 0x126f8c34U;
constexpr std::uint32_t kSalami = 0x8246960dU;
constexpr std::uint32_t kBat = 0x1b09cdd4U;
constexpr std::uint32_t kBlackBatA = 0x69d8bd59U;
constexpr std::uint32_t kBlackBatB = 0xf0d1ece3U;
constexpr std::uint32_t kCrutch = 0x78a81d52U;
constexpr std::uint32_t kWoodBoard = 0xdf869cc5U;
constexpr std::uint32_t kTableKc = 0x92a4471eU;
constexpr std::uint32_t kWoodBarb = 0x9fdf0a12U;
constexpr std::uint32_t kRazorBat = 0x3a515456U;
constexpr std::uint32_t kChairKd = 0x6c9c3da4U;
constexpr std::uint32_t kChairBd = 0xbd5e86edU;
constexpr std::uint32_t kUnnamed = 0x70e3305eU; // no `CfgObj` name on the disc hashes to it
constexpr std::uint32_t kChairWd = 0x8aeb60f9U;
constexpr std::uint32_t kTableWc = 0x74d31a43U;
constexpr std::uint32_t kCane = 0x66eef8e4U;
constexpr std::uint32_t kFencePost = 0x21e29dc8U;
constexpr std::uint32_t kCrateAc = 0x9e07bf18U;
constexpr std::uint32_t kPoolCue = 0xc328e9c6U;
constexpr std::uint32_t kGuitarA = 0x238535b4U;
constexpr std::uint32_t kGuitarD = 0x53efc13bU;
constexpr std::uint32_t kGuitarB = 0xba8c640eU;
constexpr std::uint32_t kGuitarC = 0xcd8b5498U;
constexpr std::uint32_t kHoe = 0xe2ad457eU;
constexpr std::uint32_t kPitchfork = 0xa8cd67b7U;
constexpr std::uint32_t kRake = 0xf33c3c5bU;
constexpr std::uint32_t kShovel = 0x3c3990e0U;
constexpr std::uint32_t kSledgehammer = 0x4b95d669U;
constexpr std::uint32_t kPipe = 0xcacf33daU;
constexpr std::uint32_t kBoltCutter = 0xc04f32d9U;
constexpr std::uint32_t kTableBc = 0x4366fc57U;
constexpr std::uint32_t kFlamingo = 0xbc6578aeU;
constexpr std::uint32_t kBeerBottle = 0x6effeee0U;
} // namespace model

// What the pieces after the dust are made of: wood (two splinter bits and two bursts), metal (two grey bits), or
// neither. The original's own byte has a fourth value, 2, for the garden tools, which it turns into wood at once.
enum class Splinters : std::uint8_t { None, Wood, Metal };

// A number in [0, 1) from the effects stream: the next raw number, unsigned, × 2^-32; 0 without a random source.
// @orig 0x003354e0 Random_Unit (unknown)
float unitDraw(GameRandom* random) {
    return random != nullptr ? static_cast<float>(random->next(RandomStream::Effects)) * kOverTwoTo32 : 0.0F;
}

// A number in [low, high): one unit draw across the range.
// @orig 0x00335460 Random_FloatRange (unknown)
float between(GameRandom* random, float low, float high) { return (unitDraw(random) * (high - low)) + low; }

// Three unit draws, x first, each scaling its own of `scales`.
// @orig 0x00335570 Random_ScaledVector (unknown)
anim::Vec3 scaledDraws(GameRandom* random, anim::Vec3 scales) {
    const float x = unitDraw(random);
    const float y = unitDraw(random);
    const float z = unitDraw(random);
    // Coney's choice: a Vec3, so the original's w of 1 is not kept (nothing here reads it).
    return anim::Vec3{x * scales.x, y * scales.y, z * scales.z};
}

// Three draws in [-across, across), [-across, across) and [-up, up), drawn in that order, then scaledDraws() of them:
// the cookware's and the glass's random offsets. @coney-only helper
anim::Vec3 spreadDraws(GameRandom* random, float across, float up) {
    const float x = between(random, -across, across);
    const float y = between(random, -across, across);
    const float z = between(random, -up, up);
    return scaledDraws(random, anim::Vec3{x, y, z});
}

// `v` raised by `up` metres. @coney-only helper
anim::Vec3 raised(anim::Vec3 v, float up) { return anim::Vec3{v.x, v.y, v.z + up}; }

// A piece of `kind` at `at`. @coney-only helper
MeleeBreakPiece pieceAt(Kind kind, anim::Vec3 at) {
    MeleeBreakPiece piece;
    piece.kind = kind;
    piece.at = at;
    return piece;
}

// A rubble bit of `size` and `colour` at `at`, tinted by `tint` (`Spawn_SubRubble`). @coney-only helper
MeleeBreakPiece rubbleAt(anim::Vec3 at, float size, std::uint32_t colour, anim::Vec3 tint) {
    MeleeBreakPiece piece = pieceAt(Kind::Rubble, at);
    piece.size = size;
    piece.colour = colour;
    piece.tint = tint;
    return piece;
}

// A splinter bit of `size`, `colour` and `life` from `at` at `velocity`, spinning at `spin`. @coney-only helper
MeleeBreakPiece bitAt(anim::Vec3 at, anim::Vec3 velocity, anim::Vec3 spin, float size, int life, std::uint32_t colour) {
    MeleeBreakPiece piece = pieceAt(Kind::SplinterBit, at);
    piece.velocity = velocity;
    piece.spin = spin;
    piece.size = size;
    piece.life = life;
    piece.colour = colour;
    return piece;
}

// A burst of `count` splinters of `colour` at `at`, tinted by `tint` (`Particles_Splinters`). @coney-only helper
MeleeBreakPiece burstAt(anim::Vec3 at, int count, std::uint32_t colour, anim::Vec3 tint) {
    MeleeBreakPiece piece = pieceAt(Kind::Splinters, at);
    piece.count = count;
    piece.colour = colour;
    piece.tint = tint;
    return piece;
}

// Whether `hash` is one of `models`. @coney-only helper
template <std::size_t N> bool isOneOf(std::uint32_t hash, const std::array<std::uint32_t, N>& models) {
    for (const std::uint32_t one : models) {
        if (one == hash) {
            return true;
        }
    }
    return false;
}

// The two splinter bits from `tip` along `base`: the first at 0.75 × it for 60 updates, the second at a share of
// 0.5-1 × it for 120, both spinning at `spin`. @coney-only helper
void addBits(MeleeBreak& result, GameRandom* random, anim::Vec3 tip, anim::Vec3 base, anim::Vec3 spin, float firstSize,
             float secondSize, std::uint32_t colour) {
    result.pieces.push_back(bitAt(tip, anim::scale(base, kFirstShare), spin, firstSize, kShortLife, colour));
    const float share = between(random, kShareLeast, kShareMost);
    result.pieces.push_back(bitAt(tip, anim::scale(base, share), spin, secondSize, kLongLife, colour));
}

} // namespace

ContactWear contactWear(const ContactWearInput& input) {
    // An overhead weapon, a guitar or a held cash register wears on every contact.
    if (input.overheadWeapon || input.guitar || (input.held && input.cashRegister)) {
        return ContactWear{.wears = true, .clearsThrowFlag = false};
    }
    // Loose: never against a spent world object, and only with the throw flag, which goes when it names a thrower.
    if (!input.held) {
        if (input.otherSpent || !input.throwFlag) {
            return {};
        }
        return ContactWear{.wears = true, .clearsThrowFlag = input.lastHolder};
    }
    // Held: only against a human, with a holder whose body exists and has word +0x38 at 0.
    if (!input.otherHuman || !input.holderGiven || !input.holderBody || input.holderBodyWord != 0) {
        return {};
    }
    // The original's last test, kept as it has it: no other object and flag 0x10000. The human test above rules it out.
    if (input.otherNone && input.flag10000) {
        return {};
    }
    return ContactWear{.wears = true, .clearsThrowFlag = false};
}

MeleeBreak meleeWeaponBreak(const MeleeBreakInput& input, GameRandom* random) {
    MeleeBreak result;
    // Coney stand-in: the message's strength and handles are not read, and of the object's own state only what Coney
    // draws is kept (hidden, removed): its flag 0x200000, its +0xd4 = 0.1 and its +0xc8 copied to +0xcc without the
    // low byte are not, their readers not being traced.
    // The tip: pieceReach along its own z, turned by its rotation, from its pose. The base velocity: that offset less
    // the message's direction made a unit vector.
    const anim::Vec3 offset =
        anim::transformDirection(anim::matrixFromQuat(input.rotation), anim::Vec3{0.0F, 0.0F, input.pieceReach});
    const anim::Vec3 tip = anim::add(offset, input.position);
    const float length = anim::length(input.direction);
    const anim::Vec3 unit = length > 0.0F ? anim::scale(input.direction, 1.0F / length) : anim::Vec3{};
    const anim::Vec3 base = anim::subtract(offset, unit);
    // The bits' spin, drawn before anything is made.
    const float sx = between(random, -kPi, kPi);
    const float sy = between(random, -kPi, kPi);
    const float sz = between(random, -kPi, kPi);
    const anim::Vec3 drawn = scaledDraws(random, anim::Vec3{sx, sy, sz});
    const anim::Vec3 spin = anim::scale(drawn, between(random, kSpinLeast, kSpinMost));

    // The two dust clouds at its pose.
    MeleeBreakPiece big = pieceAt(Kind::Dust, input.position);
    big.size = kBigDust;
    big.colour = kBigDustColour;
    result.pieces.push_back(big);
    MeleeBreakPiece small = pieceAt(Kind::Dust, input.position);
    small.size = kSmallDust;
    small.colour = kSmallDustColour;
    result.pieces.push_back(small);

    const std::uint32_t hash = input.modelHash;
    // The cookware: twelve sub-debris pieces from the hit point, a light then a dark one each round.
    if (isOneOf(hash, std::array{model::kPan, model::kPot, model::kWok})) {
        for (int round = 0; round < kDebrisRounds; ++round) {
            for (const std::uint32_t colour : {kDebrisLight, kDebrisDark}) {
                MeleeBreakPiece debris = pieceAt(Kind::Debris, input.point);
                // Coney stand-in: Spawn_SubDebris's first argument (pi, a spin) is not carried.
                debris.velocity = spreadDraws(random, kDebrisAcross, kDebrisUp);
                debris.size = between(random, kDebrisLeast, kDebrisMost);
                debris.variant = kDebrisVariant + randomBelow(random, 2);
                debris.life = kLongLife;
                debris.colour = colour;
                result.pieces.push_back(debris);
            }
        }
    }
    // The salami: two rubble bits, at its pose and at the hit point.
    if (hash == model::kSalami) {
        constexpr std::uint32_t kSalamiColour = 0x4d141affU;
        result.pieces.push_back(rubbleAt(input.position, kSalamiBit, kSalamiColour, input.tint));
        result.pieces.push_back(rubbleAt(input.point, kSalamiBit, kSalamiColour, input.tint));
    }

    // The wood: each model's two bit sizes and colour, some sizes drawn (the first before the second).
    Splinters splinters = Splinters::None;
    float firstSize = 0.0F;
    float secondSize = 0.0F;
    std::uint32_t colour = 0;
    const auto wood = [&](float first, float second, std::uint32_t c) {
        splinters = Splinters::Wood;
        firstSize = first;
        secondSize = second;
        colour = c;
    };
    // Two drawn sizes, the first from [lowFirst, highFirst), then the second.
    const auto drawnWood = [&](float lowFirst, float highFirst, float lowSecond, float highSecond, std::uint32_t c) {
        const float first = between(random, lowFirst, highFirst);
        wood(first, between(random, lowSecond, highSecond), c);
    };
    if (hash == model::kBat) {
        wood(kSmallBit, kLargeBit, kLightWood);
    }
    if (isOneOf(hash, std::array{model::kBlackBatA, model::kBlackBatB})) {
        wood(kSmallBit, kLargeBit, 0x211e1effU);
    }
    if (hash == model::kCrutch) {
        drawnWood(0.2F, 0.33F, 0.3F, 0.33F, kLightWood);
    }
    if (isOneOf(hash, std::array{model::kWoodBoard, model::kTableKc, model::kWoodBarb, model::kRazorBat})) {
        drawnWood(0.08F, 0.13F, 0.2F, 0.3F, 0x847c78ffU);
    }
    if (isOneOf(hash, std::array{model::kChairKd, model::kChairBd})) {
        wood(kSmallBit, kSmallBit, 0x847c78ffU);
    }
    if (isOneOf(hash, std::array{model::kUnnamed, model::kChairWd, model::kTableWc})) {
        wood(kSmallBit, kSmallBit, 0x584438ffU);
    }
    if (isOneOf(hash, std::array{model::kCane, model::kFencePost, model::kCrateAc})) {
        wood(kSmallBit, kLargeBit, 0x482f23ffU);
    }
    if (hash == model::kPoolCue) {
        drawnWood(0.1F, 0.2F, 0.1F, 0.2F, 0xf78617ffU);
    }
    if (isOneOf(hash, std::array{model::kGuitarA, model::kGuitarD})) {
        drawnWood(0.2F, 0.33F, 0.3F, 0.33F, 0x101010ffU);
    }
    if (hash == model::kGuitarB) {
        drawnWood(0.2F, 0.33F, 0.3F, 0.33F, 0x7e2b25ffU);
    }
    if (hash == model::kGuitarC) {
        drawnWood(0.2F, 0.33F, 0.3F, 0.33F, 0x9f6f52ffU);
    }
    // The garden tools: the plain wood.
    if (isOneOf(hash, std::array{model::kHoe, model::kPitchfork, model::kRake, model::kShovel, model::kSledgehammer})) {
        wood(kSmallBit, kLargeBit, 0x816452ffU);
    }
    // The pipe: a rubble bit at its pose, then metal; the bolt cutter: two rubble bits.
    if (hash == model::kPipe) {
        splinters = Splinters::Metal;
        result.pieces.push_back(rubbleAt(input.position, kMetalRubble, 0x240b06ffU, input.tint));
    }
    if (hash == model::kBoltCutter) {
        result.pieces.push_back(rubbleAt(input.position, kMetalRubble, 0x6a5848ffU, input.tint));
        result.pieces.push_back(rubbleAt(input.position, kMetalRubble, 0x713621a0U, input.tint));
    }
    // Wood: the two bits from the tip, then 4 light splinters above the tip and 2 dark ones above its pose.
    // Coney stand-in: the bursts' other arguments (2 pi, 1, 0.111 and 0.2: spread, speed, sizes) are not carried.
    if (splinters == Splinters::Wood) {
        addBits(result, random, tip, base, spin, firstSize, secondSize, colour);
        result.pieces.push_back(
            burstAt(raised(tip, kBurstLift), kLightBurst, kLightWood, anim::scale(input.tint, kLightBurstTint)));
        result.pieces.push_back(burstAt(raised(input.position, kBurstLift), kDarkBurst, kDarkBurstColour,
                                        anim::scale(input.tint, kDarkBurstTint)));
    }
    // Metal (the pipe, a bare table): two grey bits from the tip.
    if (hash == model::kTableBc || splinters == Splinters::Metal) {
        addBits(result, random, tip, base, spin, kMetalBit, kMetalBit, kMetalColour);
    }
    // The plastic flamingo: one pink rubble bit.
    if (hash == model::kFlamingo) {
        result.pieces.push_back(rubbleAt(input.position, kFlamingoBit, 0xffb8caffU, input.tint));
    }

    // Hidden from here; the holder it still names hears message 7.
    result.hidden = true;
    result.notifyHolder = input.holder != kNoObject;
    // A beer bottle: 4-8 brown glass pieces about the hit point, each along the base velocity at a share of 0.5-1.
    if (hash == model::kBeerBottle) {
        const int pieces = kGlassLeast + randomBelow(random, kGlassMoreUpTo + 1);
        for (int k = 0; k < pieces; ++k) {
            MeleeBreakPiece glass =
                pieceAt(Kind::Glass, anim::add(input.point, spreadDraws(random, kGlassOffset, kGlassOffset)));
            glass.velocity = anim::scale(base, between(random, kShareLeast, kShareMost));
            glass.size = between(random, kGlassLeastSize, kGlassMostSize);
            glass.colour = kGlassColour;
            result.pieces.push_back(glass);
        }
    }
    // State -5 unless the kind is -2: it goes at its next update.
    result.removed = input.kind != -2;
    return result;
}

} // namespace coney::world_objects
