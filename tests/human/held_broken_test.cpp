// SPDX-License-Identifier: GPL-3.0-or-later
// A held weapon broken in a human's hand (Human::heldBroken, the human's message 7): the hand emptied, the top move
// style popped when it is 1-5, and the anim state chosen again, on the synthetic locomotion character.
#include <catch2/catch_test_macros.hpp>

#include "animation/anim_math.h"
#include "characters/anim_set.h"
#include "human/fighter.h"
#include "human/human.h"
#include "human/human_animator.h"
#include "human/move_styles.h"
#include "human/script_state.h"
#include "raycast/collision_mesh.h"
#include "support/collision_fixtures.h"
#include "support/human_fixtures.h"

using coney::anim::Vec3;
using coney::human::AnimSlots;
using coney::human::Human;
using coney::human::HumanInput;

namespace {

// The synthetic locomotion character and its anim set, held together for a test.
struct Character {
    coney::characters::CharacterData data = coney::test::locomotionData();
    coney::characters::AnimSet anims{data, nullptr};
};

// No stick, seen from a camera looking along +y.
HumanInput still() {
    return HumanInput{
        .stickX = 0.0F, .stickY = 0.0F, .cameraForward = Vec3{0.0F, 1.0F, 0.0F}, .sprintHeld = false, .targets = {}};
}

// A human standing on a flat floor holding object 7 of anim set `set`, as a take leaves him.
void arm(Human& human, int set) {
    human.script().heldObject = 7.0;
    human.script().heldObjectName = "dyn_bat";
    human.takeHeldStyle(set);
    human.fighter().setAnimSet(set);
    human.fighter().setHoldingObject(true);
}

} // namespace

TEST_CASE("a weapon broken in the hand empties it and pops the top move style when it is 1 to 5",
          "[human][held_break]") {
    // Expected: objects.md#held-broken, confirmed (code) at 0x00245920 (its case 7)
    const Character character;
    const auto mesh = coney::test::makeMesh(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F));
    for (const int set : {1, 2, 3, 4, 5}) {
        Human human(character.anims, AnimSlots::player(), coney::test::identityBind());
        human.spawn(mesh.get(), Vec3{20.0F, 20.0F, 0.0F}, 0.0F);
        human.step(still(), mesh.get());
        arm(human, set);
        REQUIRE(human.animator().moveStyle() == set);
        human.heldBroken();
        INFO("anim set " << set);
        CHECK(human.script().heldObject == 0.0);
        CHECK(human.script().heldObjectName.empty());
        CHECK(human.animator().moveStyle() == coney::human::kStyleNone);
        CHECK(human.fighter().animSet() == 0);
    }
}

TEST_CASE("a weapon broken in the hand leaves a top move style of 6 in place", "[human][held_break]") {
    // Expected: objects.md#held-broken, confirmed (code) at 0x00245920 (its case 7): only a top style 1-5 is popped,
    // whatever the held set was
    const Character character;
    const auto mesh = coney::test::makeMesh(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F));
    Human ghetto(character.anims, AnimSlots::player(), coney::test::identityBind());
    ghetto.spawn(mesh.get(), Vec3{20.0F, 20.0F, 0.0F}, 0.0F);
    ghetto.step(still(), mesh.get());
    arm(ghetto, coney::human::kStyleGhetto);
    REQUIRE(ghetto.animator().moveStyle() == coney::human::kStyleGhetto);
    ghetto.heldBroken();
    CHECK(ghetto.script().heldObject == 0.0);
    CHECK(ghetto.animator().moveStyle() == coney::human::kStyleGhetto);
}
