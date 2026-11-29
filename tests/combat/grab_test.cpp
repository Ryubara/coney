// SPDX-License-Identifier: GPL-3.0-or-later
#include "combat/grab.h"

#include <array>
#include <bit>
#include <cstdint>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "support/fixtures.h"

using Catch::Approx;
using namespace coney::combat;

namespace {

// A range list of 71 ids where the grab's (70) far range is 2.499 m and the tackle's (3) is left to its reach of
// 2.3992 m (so 2.999 m), as the player's read at runtime.
AnimRangeList grabRanges() {
    coney::test::Bytes bytes;
    bytes.u32(71);
    for (std::uint32_t id = 0; id < 71; ++id) {
        const float reach = id == 3 ? 2.3992F : 1.0F;
        const std::uint16_t far = id == 70 ? 2499 : 0;
        bytes.u16(0).u16(1000).u32(std::bit_cast<std::uint32_t>(reach)).u16(far).u16(10).u16(10).u16(0);
    }
    auto list = AnimRangeList::parse(bytes.span());
    REQUIRE(list.has_value());
    return std::move(list).value_or(AnimRangeList{});
}

// One grab update with `command` and the stick at (x, y) in the player's frame.
GrabOutcome grabWith(CommandId command, Stick stick, PowerMeter& power, CombatRandom& random, bool wall = false) {
    GrabInput input;
    input.command = command;
    input.stick = stick;
    input.wallInReach = wall;
    return updateGrab(input, power, CombatTuning{}, random);
}

} // namespace

TEST_CASE("a grab searches 3.12 m and a tackle 3.75 m from the clips' far ranges", "[combat]") {
    const AnimRangeList ranges = grabRanges();
    CHECK(grabSearchRange(ranges, GrabKind::Grab, 1.25F) == Approx(3.124F).margin(0.001F));
    CHECK(grabSearchRange(ranges, GrabKind::Tackle, 1.25F) == Approx(3.749F).margin(0.001F));
}

TEST_CASE("a grab or tackle is refused while an attack phase is set", "[combat]") {
    CHECK(grabAllowed(0));
    CHECK_FALSE(grabAllowed(0x1));
    CHECK_FALSE(grabAllowed(0x2));
    CHECK_FALSE(grabAllowed(0x40000));
    CHECK(grabAllowed(0x8)); // not among the refusing bits
}

TEST_CASE("the target search takes the nearest available candidate within range", "[combat]") {
    const std::array<TargetCandidate, 4> candidates{
        TargetCandidate{{0.0F, 3.5F, 0.0F}, true},  // a tackle's reach, not a grab's
        TargetCandidate{{0.0F, 1.0F, 0.0F}, false}, // nearest, but not available
        TargetCandidate{{2.0F, 2.0F, 0.0F}, true},  // 2.83 m
        TargetCandidate{{-6.0F, 0.0F, 0.0F}, true},
    };
    const coney::anim::Vec3 player{};
    CHECK(nearestTarget(player, candidates, 3.12F) == 2);
    CHECK(nearestTarget(player, candidates, 2.5F) == kNoTarget);
    CHECK(nearestTarget({0.0F, 3.0F, 0.0F}, candidates, 3.75F) == 0);
}

TEST_CASE("of two candidates at the same distance the grab and cone searches take the earlier one", "[combat]") {
    // The original sorts its list with SortByKeyAscending 0x003868d0, a BSD qsort that below 7 entries moves an entry
    // back only past a greater key, so the earlier of two equal keys stays first and is taken.
    // Expected: combat-targets.md#searches-coney, confirmed (code)
    const std::array<TargetCandidate, 3> tied{
        TargetCandidate{{0.0F, -4.0F, 0.0F}, true}, // beyond every range here
        TargetCandidate{{-0.3F, 1.0F, 0.0F}, true}, // left
        TargetCandidate{{0.3F, 1.0F, 0.0F}, true},  // right, as far
    };
    const coney::anim::Vec3 player{};
    const coney::anim::Vec3 ahead{0.0F, 1.0F, 0.0F};
    CHECK(nearestTarget(player, tied, 3.12F) == 1);
    CHECK(nearestInCone(player, ahead, tied, 3.0F, kStrongGrappleCone, kStrongGrappleHeight) == 1);
    // A single candidate exactly at the range is still found: only a tie keeps the earlier one.
    const std::array<TargetCandidate, 1> edge{TargetCandidate{{0.0F, 2.0F, 0.0F}, true}};
    CHECK(nearestTarget(player, edge, 2.0F) == 0);
    CHECK(nearestInCone(player, ahead, edge, 2.0F, kStrongGrappleCone, kStrongGrappleHeight) == 0);
}

TEST_CASE("of seven or more candidates at the same distance the grab and cone searches take the sort's first",
          "[combat]") {
    // The searches list the candidates in order, at most 32 (0x20, Humans_FindInRange 0x00227598 stops when the list
    // is full), and take the first that SortByKeyAscending 0x003868d0 leaves: from 7 entries the BSD qsort's partition,
    // which puts the last of eight equal keys first and the middle of seven.
    // Expected: combat-targets.md#searches-coney and ai-code.md#library-sort, confirmed (code) at 0x00433fd8 and
    // 0x00227598, and confirmed (runtime), run r-20261128-sort-equal-keys
    const coney::anim::Vec3 player{};
    const coney::anim::Vec3 ahead{0.0F, 1.0F, 0.0F};
    const TargetCandidate atOne{{0.0F, 1.0F, 0.0F}, true};
    const std::vector<TargetCandidate> eight(8, atOne);
    CHECK(nearestTarget(player, eight, 3.12F) == 7);
    CHECK(nearestInCone(player, ahead, eight, 3.0F, kStrongGrappleCone, kStrongGrappleHeight) == 7);
    // Seven in the cone and an eighth as far behind: the cone is the list's filter, so the list holds seven.
    std::vector<TargetCandidate> sevenAhead(7, atOne);
    sevenAhead.push_back(TargetCandidate{{0.0F, -1.0F, 0.0F}, true});
    CHECK(nearestInCone(player, ahead, sevenAhead, 3.0F, kStrongGrappleCone, kStrongGrappleHeight) == 3);
    CHECK(nearestTarget(player, sevenAhead, 3.12F) == 7);
    // Thirty-two at 2 m fill the list, so a nearer thirty-third is never listed: of the 32 equal keys the last.
    std::vector<TargetCandidate> crowd(32, TargetCandidate{{0.0F, 2.0F, 0.0F}, true});
    crowd.push_back(atOne);
    CHECK(nearestTarget(player, crowd, 3.12F) == 31);
    CHECK(nearestInCone(player, ahead, crowd, 3.0F, kStrongGrappleCone, kStrongGrappleHeight) == 31);
}

TEST_CASE("a throw goes by the stick's side, the THROW_02 set with a wall in reach", "[combat]") {
    CHECK(throwAttack(sideOf(Stick{0.0F, 0.6F}.angleDegrees()), false) == anim_id::kThrow1Front);
    CHECK(throwAttack(sideOf(Stick{0.5F, 0.4F}.angleDegrees()), false) == anim_id::kThrow1Right);
    CHECK(throwAttack(sideOf(Stick{-0.1F, -0.4F}.angleDegrees()), false) == anim_id::kThrow1Rear);
    CHECK(throwAttack(sideOf(Stick{-0.6F, 0.1F}.angleDegrees()), false) == anim_id::kThrow1Left);
    CHECK(throwAttack(Side::Front, true) == anim_id::kThrow2Front);
    CHECK(throwAttack(Side::Rear, true) == anim_id::kThrow2Rear);
}

TEST_CASE("in a grab, strikes cost 40, a throw 100, and the power strike needs a quarter of the meter", "[combat]") {
    PowerMeter power;
    CombatRandom random(7);

    // Square: 51 or 53 at random, both seen over a few presses; 40 of 400 each.
    bool sawFirst = false;
    bool sawSecond = false;
    for (int i = 0; i < 6; ++i) {
        power.set(400);
        const GrabOutcome strike = grabWith(command::kSquarePressed, {}, power, random);
        CHECK(strike.action == GrabAction::Strike);
        CHECK(strike.powerSpent == 40);
        sawFirst = sawFirst || strike.animId == anim_id::kGrabComboStrike1;
        sawSecond = sawSecond || strike.animId == anim_id::kGrabComboStrike2;
        CHECK((strike.animId == anim_id::kGrabComboStrike1 || strike.animId == anim_id::kGrabComboStrike2));
    }
    CHECK(sawFirst);
    CHECK(sawSecond);

    // Cross (its 0x10): 55.
    power.set(400);
    CHECK(grabWith(command::kCrossLongHold, {}, power, random).animId == anim_id::kGrabComboStrike3);
    CHECK(power.value() == 360);

    // Circle with the stick at 0.6 ahead: the front throw, 100 of the meter. A stick of 0.2 from the front is no
    // stick: the mount (118), costing nothing, wherever the victim stands.
    const GrabOutcome thrown = grabWith(command::kCirclePressed, {0.0F, 0.6F}, power, random);
    CHECK(thrown.action == GrabAction::Throw);
    CHECK(thrown.animId == anim_id::kThrow1Front);
    CHECK(thrown.powerSpent == 100);
    const GrabOutcome mount = grabWith(command::kCirclePressed, {0.1F, 0.17F}, power, random);
    CHECK(mount.action == GrabAction::Mount);
    CHECK(mount.animId == anim_id::kGrabMount);
    CHECK(mount.powerSpent == 0);
    GrabInput away;
    away.command = command::kCirclePressed;
    away.victimInPlace = false;
    CHECK(updateGrab(away, power, CombatTuning{}, random).action == GrabAction::Mount);

    // The power strike: above 0.25 of the meter it plays and spends 100; at or below it the grab is released.
    power.set(101);
    const GrabOutcome strong = grabWith(command::kCrossSquare, {}, power, random);
    CHECK(strong.action == GrabAction::PowerStrike);
    CHECK(strong.animId == anim_id::kGrabPower1Strike1);
    CHECK(strong.powerSpent == 100);
    CHECK_FALSE(strong.spinFirst);
    power.set(100);
    CHECK(grabWith(command::kCrossSquare, {}, power, random).action == GrabAction::Release);
    CHECK(grabWith(command::kCirclePressed, {0.0F, 0.6F}, power, random).action == GrabAction::Release);
    CHECK(power.value() == 100);
    // A strike still spends at any level.
    power.set(30);
    CHECK(grabWith(command::kSquarePressed, {}, power, random).powerSpent == 30);
    // Circle + cross does nothing in a player's grab.
    power.set(400);
    CHECK(grabWith(command::kCircleCross, {}, power, random).action == GrabAction::None);

    // Triangle mugs only a victim that qualifies.
    GrabInput mug;
    mug.command = command::kTrianglePressed;
    CHECK(updateGrab(mug, power, CombatTuning{}, random).action == GrabAction::None);
    mug.victimMuggable = true;
    CHECK(updateGrab(mug, power, CombatTuning{}, random).action == GrabAction::Mug);

    // In rage the power strike is the second set's, and nothing is spent or needed.
    GrabInput rage;
    rage.command = command::kCrossSquare;
    rage.raging = true;
    power.set(20);
    const GrabOutcome raging = updateGrab(rage, power, CombatTuning{}, random);
    CHECK(raging.animId == anim_id::kGrabPower2Strike1);
    CHECK(raging.powerSpent == 0);
    rage.command = command::kSquarePressed;
    CHECK(updateGrab(rage, power, CombatTuning{}, random).powerSpent == 0);
    CHECK(power.value() == 20);
}

TEST_CASE("in a grab, R1 spins the hold, circle spins a rear hold to the front, and L2 lets go", "[combat]") {
    PowerMeter power;
    CombatRandom random(3);
    GrabInput input;
    input.command = command::kR1Pressed;
    const GrabOutcome toRear = updateGrab(input, power, CombatTuning{}, random);
    CHECK(toRear.action == GrabAction::Spin);
    CHECK(toRear.animId == anim_id::kGrabSpinToRear);
    input.fromRear = true;
    CHECK(updateGrab(input, power, CombatTuning{}, random).animId == anim_id::kGrabSpinToFront);
    // Circle with the stick at rest (0.2) from the rear.
    input.command = command::kCirclePressed;
    input.stick = {0.0F, 0.2F};
    const GrabOutcome circle = updateGrab(input, power, CombatTuning{}, random);
    CHECK(circle.action == GrabAction::Spin);
    CHECK(circle.animId == anim_id::kGrabSpinToFront);
    // A power strike from the rear spins to the front first.
    input.command = command::kCrossSquare;
    CHECK(updateGrab(input, power, CombatTuning{}, random).spinFirst);
    input.command = command::kL2Held;
    const GrabOutcome letGo = updateGrab(input, power, CombatTuning{}, random);
    CHECK(letGo.action == GrabAction::LetGo);
    CHECK(letGo.animId == anim_id::kGrabLetGo);
}

TEST_CASE("in a grab, circle's tap and hold act as its press: an AI grabber throws and mounts on 0xd", "[combat]") {
    // Expected: combat-grabs.md#grabbing, confirmed (code) (`PlayerCmd_IsCircleAny` takes 0x1e, 0xd and 0xe); an AI
    // grabber's throws and its circle are command 0xd (ai/index.md#fight-reactions, confirmed (runtime))
    CombatRandom random(5);
    for (const CommandId command : {command::kCircleTapped, command::kCircleHeld}) {
        PowerMeter power;
        const GrabOutcome thrown = grabWith(command, {0.0F, 0.6F}, power, random);
        CHECK(thrown.action == GrabAction::Throw);
        CHECK(thrown.animId == anim_id::kThrow1Front);
        CHECK(thrown.powerSpent == 100);
        CHECK(grabWith(command, {}, power, random).action == GrabAction::Mount);
        GrabInput rear;
        rear.command = command;
        rear.fromRear = true;
        CHECK(updateGrab(rear, power, CombatTuning{}, random).action == GrabAction::Spin);
    }
}

TEST_CASE("a strike, power strike or throw is refused while the victim is out of its place", "[combat]") {
    PowerMeter power;
    CombatRandom random(1);
    GrabInput input;
    input.victimInPlace = false;
    for (const CommandId command : {command::kSquarePressed, command::kCrossLongHold, command::kCrossSquare}) {
        input.command = command;
        CHECK(updateGrab(input, power, CombatTuning{}, random).action == GrabAction::None);
    }
    input.command = command::kCirclePressed;
    input.stick = Stick{0.0F, 0.7F};
    CHECK(updateGrab(input, power, CombatTuning{}, random).action == GrabAction::None);
    CHECK(power.value() == 400);
    // The spin needs no place.
    input.command = command::kR1Pressed;
    CHECK(updateGrab(input, power, CombatTuning{}, random).action == GrabAction::Spin);
}

TEST_CASE("exactly 45 degrees from the facing is a side, not the front; exactly 135 is still a side", "[combat]") {
    // The original's test is `0.785 <= |d|` for a side (docs/research/combat-throws.md#throw-direction, item 2).
    CHECK(sideOf(44.9F) == Side::Front);
    CHECK(sideOf(-44.9F) == Side::Front);
    CHECK(sideOf(45.0F) == Side::Right);
    CHECK(sideOf(-45.0F) == Side::Left);
    CHECK(sideOf(135.0F) == Side::Right);
    CHECK(sideOf(-135.0F) == Side::Left);
    CHECK(sideOf(135.1F) == Side::Rear);
    CHECK(sideOf(-135.1F) == Side::Rear);
}

TEST_CASE("only a front hold's plain throw needs the victim in its place; a rear hold's throw spins first",
          "[combat]") {
    // `Pair_CheckPlace` runs for 147-153 from the front hold only: not for the wall throws, and not on the rear hold's
    // path (`Grab_StartPairedMove`), which plays the spin to the front first
    // (docs/research/combat-throws.md#throw-direction).
    CombatRandom random(1);
    GrabInput input;
    input.command = command::kCirclePressed;
    input.stick = Stick{0.0F, 0.7F};
    input.victimInPlace = false;
    {
        PowerMeter power;
        input.wallInReach = true;
        const GrabOutcome wall = updateGrab(input, power, CombatTuning{}, random);
        CHECK(wall.action == GrabAction::Throw);
        CHECK(wall.animId == anim_id::kThrow2Front);
        CHECK_FALSE(wall.spinFirst);
    }
    {
        PowerMeter power;
        input.wallInReach = false;
        input.fromRear = true;
        input.rearThrow = true;
        const GrabOutcome rear = updateGrab(input, power, CombatTuning{}, random);
        CHECK(rear.action == GrabAction::Throw);
        CHECK(rear.animId == anim_id::kThrow1Front);
        CHECK(rear.spinFirst);
    }
    {
        // From behind with the grab block 0x40000000 the front hold's path is taken: the place is checked.
        PowerMeter power;
        input.rearThrow = false;
        CHECK(updateGrab(input, power, CombatTuning{}, random).action == GrabAction::None);
        input.victimInPlace = true;
        const GrabOutcome front = updateGrab(input, power, CombatTuning{}, random);
        CHECK(front.action == GrabAction::Throw);
        CHECK_FALSE(front.spinFirst);
    }
}

TEST_CASE("the mount: square 219 or 221, cross 223, the power strike, circle back to the hold, L2 off", "[combat]") {
    PowerMeter power;
    CombatRandom random(7);
    const auto mountWith = [&](CommandId command, bool raging = false) {
        return updateMount(MountInput{.command = command, .raging = raging}, power, CombatTuning{}, random);
    };
    // Square: 219 or 221 at random, 40 of the meter each.
    bool sawFirst = false;
    bool sawSecond = false;
    for (int i = 0; i < 32; ++i) {
        power.set(400);
        const MountOutcome strike = mountWith(command::kSquarePressed);
        CHECK(strike.action == MountAction::Strike);
        CHECK(strike.powerSpent == 40);
        sawFirst = sawFirst || strike.animId == anim_id::kMountStrike1;
        sawSecond = sawSecond || strike.animId == anim_id::kMountStrike2;
    }
    CHECK(sawFirst);
    CHECK(sawSecond);
    // Cross (0x10): 223.
    CHECK(mountWith(command::kCrossLongHold).animId == anim_id::kMountStrike3);
    // The power strike: 225 above 0.25 of the meter (231 in rage, free); at or below it the player gets off.
    power.set(101);
    const MountOutcome strong = mountWith(command::kCrossSquare);
    CHECK(strong.action == MountAction::PowerStrike);
    CHECK(strong.animId == anim_id::kMountPower1);
    CHECK(mountWith(command::kCrossSquare).action == MountAction::GetOff);
    const MountOutcome raging = mountWith(command::kCrossSquare, true);
    CHECK(raging.animId == anim_id::kMountPower2);
    CHECK(raging.powerSpent == 0);
    // Circle on any of its commands goes back to the hold; L2 gets off.
    for (const CommandId circle : {command::kCirclePressed, command::kCircleTapped, command::kCircleHeld}) {
        const MountOutcome back = mountWith(circle);
        CHECK(back.action == MountAction::ToHold);
        CHECK(back.animId == anim_id::kMountPickup);
    }
    const MountOutcome off = mountWith(command::kL2Held);
    CHECK(off.action == MountAction::GetOff);
    CHECK(off.animId == anim_id::kMountRelease);
}

TEST_CASE("the strong grapple searches anim 1's far range within 54 degrees of the aim and 2 m in height", "[combat]") {
    // Anim 1 has reach 1.0 and no far range here: 1.25 m.
    CHECK(strongGrappleRange(grabRanges()) == Approx(1.25F));
    const std::array<TargetCandidate, 5> candidates{
        TargetCandidate{{2.0F, 1.0F, 0.0F}, true},  // 63 degrees off +y: outside the cone
        TargetCandidate{{1.0F, 2.0F, 0.0F}, true},  // 27 degrees off, 2.24 m
        TargetCandidate{{0.0F, 1.5F, 2.5F}, true},  // straight ahead but too high
        TargetCandidate{{0.0F, 1.0F, 0.0F}, false}, // nearest, but not available
        TargetCandidate{{0.0F, -1.0F, 0.0F}, true}, // behind
    };
    const coney::anim::Vec3 player{};
    const coney::anim::Vec3 ahead{0.0F, 1.0F, 0.0F};
    CHECK(nearestInCone(player, ahead, candidates, 3.0F, kStrongGrappleCone, kStrongGrappleHeight) == 1);
    CHECK(nearestInCone(player, ahead, candidates, 2.0F, kStrongGrappleCone, kStrongGrappleHeight) == kNoTarget);
    CHECK(nearestInCone(player, {0.0F, -1.0F, 0.0F}, candidates, 3.0F, kStrongGrappleCone, kStrongGrappleHeight) == 4);
    CHECK(nearestInCone(player, {1.0F, 0.0F, 0.0F}, candidates, 3.0F, kStrongGrappleCone, kStrongGrappleHeight) == 0);
}
