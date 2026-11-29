// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "animation/anim_math.h"
#include "core/game_random.h"
#include "world_objects/object_services.h"

// A weapon worn out in its holder's hand: which contacts wear a world object, and what a melee weapon's break (its
// message 1) leaves behind. Research: docs/research/objects.md#held-break

namespace coney::world_objects {

/// The class of the weapons swung in a hand (bats, pipes, knives), whose message 1 breaks them.
inline constexpr std::string_view kMeleeWeaponClass = "melee_weapon";
/// The cash register's model, which wears on every contact while held.
inline constexpr std::uint32_t kHeldCashRegisterModel = 0x3c4e590bU;

/// What one contact of a world object's own body tells `OverheadWeapon_ContactDamage`, the wear every contact of
/// `WorldObject_OnContact` runs first.
struct ContactWearInput {
    bool overheadWeapon = false; ///< Its class is `overhead_weapon`.
    bool guitar = false;         ///< Its material is `GUITAR` (154).
    bool cashRegister = false;   ///< Its model is kHeldCashRegisterModel.
    bool held = false;           ///< A human holds it (`WorldObject_GetHolder`).
    bool otherSpent = false;     ///< The other side is a world object whose counters are already spent.
    bool throwFlag = false;      ///< Its body has flag `1`: the first contact after a throw.
    bool lastHolder = false;     ///< It names a last holder (`+0x11c`, a thrower).
    bool otherHuman = false;     ///< The other side of the contact is a human.
    bool otherNone = false;      ///< The contact has no other object (the level mesh).
    bool holderGiven = false;    ///< The contact handler was given a holder (the holder, else the last holder).
    bool holderBody = false;     ///< That holder has a physics body.
    int holderBodyWord = 0;      ///< That body's record word `+0x38` (not traced).
    bool flag10000 = false;      ///< The object's flag `0x10000`.
};

/// What a contact does to the object's counters.
struct ContactWear {
    bool wears = false;           ///< One hit is taken (`WorldObject_TakeHit(obj, -1)`).
    bool clearsThrowFlag = false; ///< Its body's flag `1` goes: it wears once per throw.
};

/// Whether a contact wears the object: an `overhead_weapon`, a `GUITAR` object or a held cash register on every
/// contact; any other loose object only while its body has the throw flag and the other side is not a spent world
/// object, the flag then cleared when it has a last holder; any other held object only on a contact with a human,
/// with a holder that has a body whose `+0x38` is 0 (the last test, a contact with no object and flag `0x10000`, can
/// never pass after the human test). Research: docs/research/objects.md#held-break
/// @orig 0x003932c8 OverheadWeapon_ContactDamage (unknown)
[[nodiscard]] ContactWear contactWear(const ContactWearInput& input);

/// One effect a melee weapon's break makes. **Coney's reading** of the original's effect calls, named after them:
/// the dust clouds (`Particles_Dust`), sub-debris pieces (`Spawn_SubDebris`), rubble bits (`Spawn_SubRubble`), wood
/// or metal splinter bits (`Spawn_WoodSplinterBit`), splinter bursts (`Particles_Splinters`) and glass pieces
/// (`Spawn_SubColouredGlass`).
struct MeleeBreakPiece {
    /// Which effect.
    enum class Kind : std::uint8_t { Dust, Debris, Rubble, SplinterBit, Splinters, Glass };
    Kind kind = Kind::Dust;
    anim::Vec3 at{};          ///< Where it starts.
    anim::Vec3 velocity{};    ///< Its velocity (bits, debris and glass).
    anim::Vec3 tint{};        ///< The weapon's colour scaled, which tints it (bursts and rubble).
    anim::Vec3 spin{};        ///< Its spin (splinter bits).
    float size = 0.0F;        ///< Its radius or size, metres.
    std::uint32_t colour = 0; ///< Its colour, `0xRRGGBBAA`.
    int life = 0;             ///< Its life in updates (bits and debris).
    int count = 0;            ///< How many a burst makes (splinter bursts).
    int variant = 0;          ///< The debris piece's type, `0x1001b` or `0x1001c`.
};

/// What a melee weapon's message 1 is given and reads.
struct MeleeBreakInput {
    std::uint32_t modelHash = 0;       ///< Its model (`+0xc4`): which pieces it makes.
    anim::Vec3 position{};             ///< Its pose now (vtable `+0xa4`): the dust's place.
    anim::Quat rotation{};             ///< Its rotation (`+0x20`), which turns the pieces' offset.
    float pieceReach = 0.0F;           ///< `CfgObj` `+0x6c`: how far along its own z the pieces start.
    anim::Vec3 direction{};            ///< The message's direction (the contact's normal).
    anim::Vec3 point{};                ///< The message's hit point (the contact's point).
    anim::Vec3 tint{1.0F, 1.0F, 1.0F}; ///< Its colour (`ScriptObj_GetColourVec`), which tints bursts and rubble.
    int kind = -1;                     ///< The message's kind: −2 leaves it in place.
    double holder = kNoObject;         ///< The holder its data still names (`+0x18`); kNoObject for none.
};

/// What a melee weapon's message 1 does.
struct MeleeBreak {
    std::vector<MeleeBreakPiece> pieces; ///< The effects, in the order they are made.
    bool hidden = false;                 ///< Its flag `0x100000`: it is not drawn from now on.
    bool notifyHolder = false;           ///< Its holder is sent message 7 (Human_HandleMessage's held-broken case).
    bool removed = false;                ///< State −5: it is removed on its next update.
};

/// A melee weapon's message 1 (`MeleeWeapon_Break`): two dust clouds at its pose, then pieces by model (pans' debris,
/// rubble, wood or metal splinter bits and bursts from `pieceReach` along its own z, a beer bottle's glass); it is
/// hidden, its holder (when it still names one) is told the weapon broke, and unless the kind is −2 it goes on its
/// next update. Random draws come from `random`'s effects stream (`0x006eb8b8`). Research:
/// docs/research/objects.md#held-break
/// @orig 0x003fd600 MeleeWeapon_Break (unknown)
[[nodiscard]] MeleeBreak meleeWeaponBreak(const MeleeBreakInput& input, GameRandom* random);

} // namespace coney::world_objects
