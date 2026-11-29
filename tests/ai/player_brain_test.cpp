// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/player_brain.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "ai/brain.h"
#include "ai/gangs.h"
#include "human/human.h"
#include "support/ai_fixtures.h"

// The player's own brain update (docs/research/ai-brain-types.md#think-player): the lost target dropped, the near-enemy
// scan every 2 s, his heading noted, and the war chief's crew range check
// (docs/research/ai-gangs.md#warrior-range-flag). Synthetic floor 80 m square; the player (slot 0) at (40, 40) facing
// +y.

using coney::ai::Brain;
using coney::ai::CrewRange;
using coney::anim::Vec3;

namespace {

// Puts the player in gang "Warriors" and `hostiles` in gang "Rogues", enemies of each other; the hostiles never start
// a fight (threat response 0), so nothing but the scan lists them on the player.
int makeSides(coney::test::AiScene& scene, const std::vector<Brain*>& hostiles) {
    auto& gangs = scene.brains.gangs();
    const int warriors = gangs.create(0, "Warriors");
    const int rogues = gangs.create(2, "Rogues");
    gangs.addMember(warriors, scene.player());
    for (Brain* hostile : hostiles) {
        gangs.addMember(rogues, *hostile);
        hostile->setThreatResponse(0);
    }
    gangs.makeEnemies(warriors, rogues);
    return warriors;
}

// Whether `brain` lists `other`.
bool lists(const Brain& brain, const Brain& other) { return std::ranges::contains(brain.enemies(), &other); }

// How many times `scene`'s player was told of `other` as a new enemy (event 0xb offered to his human's handlers).
int toldOf(const coney::test::AiScene& scene, const Brain& other) {
    return static_cast<int>(std::ranges::count_if(scene.services.humanEvents, [&scene, &other](const auto& offered) {
        return offered.first == &scene.brains.at(0) && offered.second.id == coney::ai::kEventEnemyAdded &&
               offered.second.other == &other;
    }));
}

// Every brain of `scene`, as the scan takes them.
std::vector<Brain*> everyone(coney::test::AiScene& scene) {
    std::vector<Brain*> all;
    all.reserve(scene.brains.size());
    for (std::size_t k = 0; k < scene.brains.size(); ++k) {
        all.push_back(&scene.brains.at(k));
    }
    return all;
}

} // namespace

TEST_CASE("a player's brain drops a target that is no longer up", "[ai][player]") {
    // Expected: ai-brain-types.md#think-player, confirmed (code)
    coney::test::AiScene scene;
    Brain& rogue = scene.add(Vec3{40.0F, 44.0F, 0.0F}, 180.0F);
    makeSides(scene, {&rogue});
    scene.player().setTarget(&rogue);
    scene.run(1);
    CHECK(scene.player().target() == &rogue);
    // His health run out (Coney's stand-in for the original's dead), the player's next update lets him go.
    rogue.human().fighter().health().set(0);
    scene.run(1);
    CHECK(scene.player().target() == nullptr);
}

TEST_CASE("a player's brain drops a target made dead with health left", "[ai][player]") {
    // Expected: ai-brain-types.md#think-player, confirmed (code) at 0x003035d8 (the target dropped unless Human_IsUp
    // 0x0029ce40, which reads the dead state 0x100000000)
    coney::test::AiScene scene;
    Brain& rogue = scene.add(Vec3{40.0F, 44.0F, 0.0F}, 180.0F);
    makeSides(scene, {&rogue});
    scene.player().setTarget(&rogue);
    scene.run(1);
    REQUIRE(scene.player().target() == &rogue);
    rogue.human().setDead(true);
    REQUIRE_FALSE(rogue.human().fighter().health().depleted());
    scene.run(1);
    CHECK(scene.player().target() == nullptr);
}

TEST_CASE("a player's near-enemy scan leaves out a hostile made dead with health left", "[ai][player]") {
    // Expected: ai-code.md#perception, confirmed (code) at 0x0029be58 (Brain_CanSeeLiving: not state 0x100000000 and
    // not knocked out); characters-ground.md#taken-away (the dead step clears the knock-out)
    coney::test::AiScene scene;
    Brain& rogue = scene.add(Vec3{40.0F, 45.0F, 0.0F}, 180.0F);
    makeSides(scene, {&rogue});
    std::vector<Brain*> all = everyone(scene);
    REQUIRE(coney::ai::scanNearEnemies(all, scene.player()) == 1);
    rogue.human().setDead(true);
    REQUIRE_FALSE(rogue.human().knockedOut());
    REQUIRE_FALSE(rogue.human().fighter().health().depleted());
    CHECK(coney::ai::scanNearEnemies(all, scene.player()) == 0);
    CHECK(scene.player().enemies().empty());
}

TEST_CASE("a player's near-enemy scan lists the hostiles within 7.5 m he can see, every 2 s", "[ai][player]") {
    // Expected: ai-brain-types.md#think-player, confirmed (code)
    coney::test::AiScene scene;
    Brain& ahead = scene.add(Vec3{40.0F, 45.0F, 0.0F}, 180.0F);  // 5 m ahead, in his view
    Brain& behind = scene.add(Vec3{40.0F, 35.0F, 0.0F}, 0.0F);   // 5 m behind: in line of sight only
    Brain& far = scene.add(Vec3{40.0F, 49.0F, 0.0F}, 180.0F);    // 9 m: beyond the radius
    Brain& down = scene.add(Vec3{41.0F, 43.0F, 0.0F}, 180.0F);   // knocked out
    Brain& friendly = scene.add(Vec3{39.0F, 44.0F, 0.0F}, 0.0F); // no enemy gang
    makeSides(scene, {&ahead, &behind, &far, &down});
    // His brain's services are the scene's, as a level's scripted brains give them, so his handlers are seen.
    scene.player().setServices(&scene.services);
    down.human().fighter().health().set(0);
    friendly.setThreatResponse(0);

    // Nothing before 2 s of game time (the scan's time starts at 0); then the first scan.
    scene.run(59);
    CHECK(scene.player().enemies().empty());
    scene.run(1);
    CHECK(lists(scene.player(), ahead));
    CHECK(lists(scene.player(), behind));
    CHECK_FALSE(lists(scene.player(), far));
    CHECK_FALSE(lists(scene.player(), down));
    CHECK_FALSE(lists(scene.player(), friendly));
    CHECK(scene.player().enemies().size() == 2);
    // Only the one in his view was told to his human, once.
    CHECK(toldOf(scene, ahead) == 1);
    CHECK(toldOf(scene, behind) == 0);

    // The far one comes within 6 m: not listed until the next scan, 2 s after the last.
    far.human().place(scene.mesh.get(), Vec3{40.0F, 46.0F, 0.0F}, 180.0F);
    scene.run(59);
    CHECK_FALSE(lists(scene.player(), far));
    scene.run(1);
    CHECK(lists(scene.player(), far));
    CHECK(toldOf(scene, far) == 1);
    CHECK(toldOf(scene, ahead) == 1); // still listed: not told again
}

TEST_CASE("a player's near-enemy scan leaves out a hidden hostile beyond 2 m", "[ai][player]") {
    // Expected: stealth.md#seen, confirmed (code); ai-brain-types.md#think-player, confirmed (code)
    coney::test::AiScene scene;
    Brain& near = scene.add(Vec3{40.0F, 41.5F, 0.0F}, 180.0F);
    Brain& far = scene.add(Vec3{40.0F, 45.0F, 0.0F}, 180.0F);
    makeSides(scene, {&near, &far});
    near.human().enterHiding();
    far.human().enterHiding();
    REQUIRE(far.human().hidden());
    std::vector<Brain*> all = everyone(scene);
    CHECK(coney::ai::scanNearEnemies(all, scene.player()) == 0);
    CHECK(scene.player().enemies().empty());
    // Seen again, the far one is listed and told.
    far.human().clearHiding();
    CHECK(coney::ai::scanNearEnemies(all, scene.player()) == 1);
    CHECK(lists(scene.player(), far));
    CHECK_FALSE(lists(scene.player(), near));
}

TEST_CASE("a player's near-enemy scan tells his brain of a new enemy, which calls no one for help", "[ai][player]") {
    // Expected: ai-brain-types.md#think-player, confirmed (code): PlayerBrain_ScanNearEnemies 0x0028af88 sends event
    // 0xb to the player's human; PlayerBrain_OnEvent 0x00303e90 takes it before the shared handler's 20 m help call
    coney::test::AiScene scene;
    Brain& ahead = scene.add(Vec3{40.0F, 45.0F, 0.0F}, 180.0F); // 5 m ahead, in his view
    const int warriors = makeSides(scene, {&ahead});
    Brain& mate = scene.add(Vec3{44.0F, 40.0F, 0.0F}, 0.0F); // 4 m off: within the call's reach
    scene.brains.gangs().addMember(warriors, mate);
    std::vector<Brain*> all = everyone(scene);

    CHECK(coney::ai::scanNearEnemies(all, scene.player()) == 1);
    CHECK(lists(scene.player(), ahead));
    CHECK(scene.player().helpCalls() == 0);
    CHECK(mate.target() == nullptr);
}

TEST_CASE("a player's brain notes his heading every update", "[ai][player]") {
    // Expected: ai-brain-types.md#think-player, confirmed (code)
    coney::test::AiScene scene;
    scene.player().human().place(scene.mesh.get(), Vec3{40.0F, 40.0F, 0.0F}, 90.0F);
    scene.run(1);
    CHECK(scene.player().playerHeading() == Catch::Approx(scene.player().human().heading()));
    CHECK(scene.player().playerHeading() == Catch::Approx(std::numbers::pi_v<float> / 2.0F));
}

TEST_CASE("a war chief's crew range check: within 50 m in range, beyond it out of range with his line",
          "[ai][player]") {
    // Expected: ai-gangs.md#warrior-range-flag, confirmed (code)
    coney::test::AiScene scene;
    Brain& member = scene.add(Vec3{40.0F, 70.0F, 0.0F}, 0.0F); // 30 m
    auto& gangs = scene.brains.gangs();
    const int warriors = gangs.create(0, "Warriors");
    // No other member yet: nothing checked.
    gangs.addMember(warriors, scene.player());
    CHECK(coney::ai::checkCrewInRange(scene.player(), false, false) == CrewRange::Unchecked);
    gangs.addMember(warriors, member);
    scene.player().setServices(&scene.services); // his lines go through his brain's services
    CHECK(coney::ai::checkCrewInRange(scene.player(), false, false) == CrewRange::InRange);
    CHECK(scene.services.said.empty());
    // Not a war chief: an AI member's check does nothing.
    CHECK(coney::ai::checkCrewInRange(member, false, false) == CrewRange::Unchecked);

    // 55 m off (across the floor's diagonal): out of range; the line only when neither quiet nor forced.
    member.human().place(scene.mesh.get(), Vec3{79.0F, 79.0F, 0.0F}, 0.0F);
    CHECK(coney::ai::checkCrewInRange(scene.player(), true, false) == CrewRange::OutOfRange);
    CHECK(coney::ai::checkCrewInRange(scene.player(), false, true) == CrewRange::OutOfRange);
    CHECK(scene.services.said.empty());
    CHECK(coney::ai::checkCrewInRange(scene.player(), false, false) == CrewRange::OutOfRange);
    REQUIRE(scene.services.said.size() == 1);
    CHECK(scene.services.said[0] == std::pair<Brain*, std::uint32_t>{&scene.player(), 18});
    // With a member knocked out, `range2`.
    member.human().fighter().health().set(0);
    member.human().script().knockedOut = true;
    CHECK(coney::ai::checkCrewInRange(scene.player(), false, false) == CrewRange::OutOfRange);
    REQUIRE(scene.services.said.size() == 2);
    CHECK(scene.services.said[1].second == 92);
}

TEST_CASE("a war chief's crew range check sorts the gang's members nearest him first", "[ai][player]") {
    // Expected: ai-brain-types.md#think-player, Gang_FindNearestOtherMember 0x0016c078 sorting the slots in place by
    // HandleArray16_SortNearest 0x004edd20, confirmed (code); equal distances keep their slot order (the BSD qsort's
    // insertion sort below 7 entries, combat-targets.md#searches-coney)
    coney::test::AiScene scene;                               // the player stands at (40, 40)
    Brain& far = scene.add(Vec3{40.0F, 70.0F, 0.0F}, 0.0F);   // 30 m
    Brain& gone = scene.add(Vec3{41.0F, 40.0F, 0.0F}, 0.0F);  // leaves, freeing slot 1
    Brain& near = scene.add(Vec3{50.0F, 40.0F, 0.0F}, 0.0F);  // 10 m
    Brain& east = scene.add(Vec3{60.0F, 40.0F, 0.0F}, 0.0F);  // 20 m
    Brain& north = scene.add(Vec3{40.0F, 60.0F, 0.0F}, 0.0F); // 20 m, a slot after east's
    auto& gangs = scene.brains.gangs();
    const int warriors = gangs.create(0, "Warriors");
    for (Brain* member : {&far, &gone, &scene.player(), &near, &east, &north}) {
        gangs.addMember(warriors, *member);
    }
    gangs.removeMember(gone);
    REQUIRE(coney::ai::checkCrewInRange(scene.player(), true, true) == CrewRange::InRange);
    const std::vector<Brain*> nearestFirst{&scene.player(), &near, &east, &north, &far};
    CHECK(gangs.find(warriors)->members() == nearestFirst);
}

TEST_CASE("from 7 members the crew range check's sort leaves equal distances in the library sort's order",
          "[ai][player]") {
    // Expected: ai-code.md#library-sort, confirmed (code): HandleArray16_SortByDistance 0x004edba8 keys the live slots
    // by squared distance in slot order and sorts them with the library's qsort (Libc_QsortBsd 0x00433fd8) and the
    // comparator 0x0028a328 (ascending, 0 for equal keys); for 7 members 5 m off and the chief last, that sort gives
    // the chief, then the members of slots 1, 2, 3, 0, 5, 6, 4.
    coney::test::AiScene scene; // the player stands at (40, 40)
    std::vector<Brain*> crew;
    for (const auto& [x, y] :
         std::vector<std::pair<int, int>>{{43, 44}, {44, 43}, {37, 44}, {36, 43}, {43, 36}, {44, 37}, {37, 36}}) {
        crew.push_back(&scene.add(Vec3{static_cast<float>(x), static_cast<float>(y), 0.0F}, 0.0F));
    }
    auto& gangs = scene.brains.gangs();
    const int warriors = gangs.create(0, "Warriors");
    for (Brain* member : crew) {
        gangs.addMember(warriors, *member);
    }
    gangs.addMember(warriors, scene.player());
    REQUIRE(coney::ai::checkCrewInRange(scene.player(), true, true) == CrewRange::InRange);
    const std::vector<Brain*> sorted{&scene.player(), crew[1], crew[2], crew[3], crew[0], crew[5], crew[6], crew[4]};
    CHECK(gangs.find(warriors)->members() == sorted);
}

TEST_CASE("a war chief's update refreshes the crew's out-of-range flag every 40 updates, silently", "[ai][player]") {
    // Expected: ai-gangs.md#warrior-range-flag, confirmed (code)
    coney::test::AiScene scene;
    Brain& member = scene.add(Vec3{79.0F, 79.0F, 0.0F}, 0.0F); // 55 m
    auto& gangs = scene.brains.gangs();
    const int warriors = gangs.create(0, "Warriors");
    gangs.addMember(warriors, scene.player());
    gangs.addMember(warriors, member);
    scene.player().setServices(&scene.services);
    bool outOfRange = false;
    // Checked only on an update whose count is a multiple of 40.
    while (scene.player().updates() % coney::ai::kCrewRangeUpdates != coney::ai::kCrewRangeUpdates - 1) {
        scene.run(1);
        coney::ai::refreshCrewRange(scene.player(), outOfRange);
        REQUIRE_FALSE(outOfRange);
    }
    scene.run(1);
    coney::ai::refreshCrewRange(scene.player(), outOfRange);
    CHECK(outOfRange);
    CHECK(scene.services.said.empty());
    // Back within 50 m, the flag stays until the next check, then clears.
    member.human().place(scene.mesh.get(), Vec3{40.0F, 60.0F, 0.0F}, 0.0F);
    scene.run(1);
    coney::ai::refreshCrewRange(scene.player(), outOfRange);
    CHECK(outOfRange);
    scene.run(39);
    coney::ai::refreshCrewRange(scene.player(), outOfRange);
    CHECK_FALSE(outOfRange);
}
