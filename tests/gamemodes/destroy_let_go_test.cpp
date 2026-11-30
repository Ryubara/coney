// SPDX-License-Identifier: GPL-3.0-or-later
#include "gamemodes/destroy_let_go.h"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "animation/anim_clip.h"
#include "characters/anim_set.h"
#include "human/carried_prop.h"
#include "human/human.h"
#include "support/collision_fixtures.h"
#include "support/human_fixtures.h"
#include "world_objects/object_services.h"
#include "world_objects/spawn_records.h"

// What a destroyed human lets go of (docs/research/characters/index.md#destroy). A synthetic character and clip.

using coney::anim::Vec3;
using coney::human::Human;
using coney::human::HumanInput;

namespace {

// The synthetic character and its anim set, held together for a test.
struct TestCharacter {
    coney::characters::CharacterData data = coney::test::locomotionData();
    coney::characters::AnimSet anims{data, nullptr};
};

// No stick: the human stands.
HumanInput still() {
    return HumanInput{.stickX = 0.0F, .stickY = 0.0F, .cameraForward = {0.0F, 1.0F, 0.0F}, .targets = {}};
}

// A 30-frame clip whose frame 0 makes the carried prop `dyn_s_spraycan` (event 0x30, as a power move's can).
coney::anim::AnimClip propClip() {
    coney::anim::AnimClip clip;
    clip.duration = 1.0F;
    coney::anim::ClipEvent create{
        .frame = 0, .type = coney::human::kEventPropCreate, .word = 0, .position = {}, .rotation = {}};
    constexpr std::string_view kName = "s_spraycan";
    std::ranges::copy(kName, create.text.begin());
    clip.events.push_back(create);
    return clip;
}

// The record of a world object, a bat, of handle 70.
coney::world_objects::SpawnRecord batRecord() {
    coney::world_objects::SpawnRecord record;
    record.handle = 70.0;
    record.typeName = "dyn_bat";
    return record;
}

} // namespace

TEST_CASE("a human destroyed holding a world object drops it, its record is destroyed and his carried prop goes",
          "[destroy]") {
    // Expected: characters/index.md#destroy, confirmed (code) at 0x0021c7c8 (Human_Destroy: a held object that is a
    // world object, Object_AsWorldObject, is dropped from the hand and destroyed; then Human_ReleaseCarriedProps)
    const TestCharacter character;
    const auto mesh = coney::test::makeMesh(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F));
    Human human(character.anims, coney::human::AnimSlots::player(), coney::test::identityBind(), 0.97F);
    human.spawn(mesh.get(), Vec3{40.0F, 40.0F, 0.0F}, 0.0F);
    human.step(still(), mesh.get());
    const coney::anim::AnimClip clip = propClip();
    human.playScripted(clip, 59, 1.0F, 0.0F, coney::human::HeldFlags{.held = 0x2000});
    human.step(still(), mesh.get());
    REQUIRE(human.carriedProp().has_value());

    coney::world_objects::SpawnRecords records;
    REQUIRE(records.add(batRecord()) != nullptr);
    human.script().heldObject = 70.0;
    human.script().heldObjectName = "dyn_bat";
    std::vector<double> dropped;

    coney::letGoOnDestroy(human, &records, [&dropped](double held) { dropped.push_back(held); });
    CHECK(dropped == std::vector<double>{70.0});
    REQUIRE(records.find(70.0) != nullptr);
    CHECK(records.find(70.0)->removed);
    CHECK(human.script().heldObject == coney::world_objects::kNoObject);
    CHECK(human.script().heldObjectName.empty());
    CHECK_FALSE(human.carriedProp().has_value());
}

TEST_CASE("a human destroyed with a held handle that names no world object only has his hand emptied", "[destroy]") {
    // Expected: characters/index.md#destroy, confirmed (code) at 0x0021c7c8 (the drop and the destroy run only when
    // Object_AsWorldObject finds a world object for the held handle)
    const TestCharacter character;
    const auto mesh = coney::test::makeMesh(coney::test::floorAt(0.0F, 0.0F, 80.0F, 0.0F, 80.0F));
    Human human(character.anims, coney::human::AnimSlots::player(), coney::test::identityBind(), 0.97F);
    human.spawn(mesh.get(), Vec3{40.0F, 40.0F, 0.0F}, 0.0F);
    coney::world_objects::SpawnRecords records;
    REQUIRE(records.add(batRecord()) != nullptr);
    human.script().heldObject = 71.0;
    human.script().heldObjectName = "dyn_bottle";
    std::vector<double> dropped;

    coney::letGoOnDestroy(human, &records, [&dropped](double held) { dropped.push_back(held); });
    CHECK(dropped.empty());
    CHECK_FALSE(records.find(70.0)->removed);
    CHECK(human.script().heldObject == coney::world_objects::kNoObject);
    CHECK(human.script().heldObjectName.empty());
}
