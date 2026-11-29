// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>

#include "animation/anim_math.h"

namespace coney::raycast {
class CollisionMesh;
} // namespace coney::raycast

namespace coney::human {
class Human;
} // namespace coney::human

// What an AI human sees: the line of sight between two humans (two rays through the level's collision, which pass
// through fences, railings and glass), the field of view, and "can see" (a range, then the line). The brains' attack
// warnings, the enemy scores and the run-in ask these. Research: docs/research/ai-fights.md#sight

namespace coney::ai {

/// The eye height the first sight ray leaves from and aims at, above the feet, m (`0x00222288`).
inline constexpr float kEyeHeight = 1.7F;
/// The height the second ray aims at when the first is blocked, m.
inline constexpr float kChestHeight = 1.0F;
/// The materials a sight ray passes through (the list `Ray_IsClear` builds): `LOW_FENCE` 30, `GLASS` 2,
/// `STOREDOOR_GLASS` 187, `RAILING` 122, `CHAINLINK_NOCLIMB` 107 and `NONE` 1. So an AI sees through fences and glass.
inline constexpr std::array<std::uint8_t, 6> kSightSeeThrough{30, 2, 187, 122, 107, 1};

/// What a line-of-sight test found.
struct SightLine {
    bool clear = false;             ///< Either ray reached the other human.
    std::uint8_t crossedMaterial{}; ///< The material the first ray hit (0 when it hit nothing).
};

/// The line of sight from `from`'s feet to `to`'s (`Human_HasLineOfSight`): a ray from 1.7 m above `from` to 1.7 m
/// above `to` through `mesh` (mask 0, kSightSeeThrough passed); when it hits, a second ray to 1.0 m above `to`. Clear
/// when either reaches. The distance is not limited (callers test range). With no mesh every line is clear. **Coney
/// choice**: only the level's static collision blocks a line (the world manager's other objects are not cast against).
/// @orig 0x00222288 Human_HasLineOfSight (unknown)
/// @orig 0x0024df40 Ray_IsClear (unknown)
[[nodiscard]] SightLine lineOfSight(const raycast::CollisionMesh* mesh, anim::Vec3 from, anim::Vec3 to);

/// The `GLASS` material: an intact pane's triangles (docs/research/objects.md#pane).
inline constexpr std::uint8_t kGlassMaterial = 2;
/// How far past its end a clear ray still looks for the pane it ends on, m. **Coney's reading**: a ray aimed at a
/// pane's centre ends on its plane, where the cast may or may not count the crossing; the page does not say which.
inline constexpr float kGlassEndSlack = 0.05F;

/// What `Human_HasClearRayTo` found.
struct ClearRay {
    bool clear = false;        ///< Nothing but the see-through materials lies on the ray.
    bool throughGlass = false; ///< It is clear and its result is `GLASS` (2): it crossed an intact pane.
};

/// `Human_HasClearRayTo(human, point, &result, mask)`: `Ray_IsClear` from 1.7 m above `feet` to 0.1 m above `point`
/// through `mesh`, the triangles whose type bits meet `mask` skipped and kSightSeeThrough passed. Clear when nothing
/// else is hit; the result is the material of an excluded triangle crossed (`CollisionMesh_RayTestCell` writes it
/// while nothing solid is hit), so result 2 means an intact pane lies on the way. **Coney's reading**: result 2 when
/// any enabled `GLASS` triangle lies on the clear ray (or within kGlassEndSlack past its end), whatever else
/// see-through it crosses; the page says the last one written wins without the cells' order. With no mesh the ray is
/// clear and crosses nothing. Research: docs/research/ai/index.md#get-item
/// @orig 0x00222370 Human_HasClearRayTo (unknown)
[[nodiscard]] ClearRay clearRayTo(const raycast::CollisionMesh* mesh, anim::Vec3 feet, anim::Vec3 point,
                                  std::uint32_t mask);

/// Whether `point` lies within `fieldOfView` (a full angle, radians) of `human`'s facing: the angle between the
/// facing and the direction to the point in plan is at most half of it (the dot product against cos(fov × 0.5)). A
/// point on the human counts as in view.
/// @orig 0x00222710 Human_IsInFieldOfView (unknown)
[[nodiscard]] bool inFieldOfView(float fieldOfView, const human::Human& human, anim::Vec3 point);

/// How near a hidden human must be to be seen at all, m (docs/research/stealth.md#seen).
inline constexpr float kHiddenSightRange = 2.0F;

/// Whether the shadow lets `viewer` see `other`: always when `other` is not hidden; hidden, only within
/// kHiddenSightRange and only when `viewer` himself stands on shadow ground (a guard on normal ground does not see a
/// hidden human even next to him).
/// Research: docs/research/stealth.md#seen
[[nodiscard]] bool shadowAllowsSight(const human::Human& viewer, const human::Human& other);

/// Whether `viewer` can see `other` (`Human_CanSeeHuman`): `other` within `range` in 3D, the shadow's rule
/// (shadowAllowsSight()), then the line of sight.
/// @orig 0x002223e8 Human_CanSeeHuman (unknown)
[[nodiscard]] bool canSeeHuman(const raycast::CollisionMesh* mesh, const human::Human& viewer,
                               const human::Human& other, float range);

/// The arguments of `Human_CanSeeHuman`: the field of view, the range and the near and shadow squared distances.
struct SightRules {
    float fieldOfView = 0.0F;   ///< The full view angle, radians (brain `+0x12c`).
    float range = 0.0F;         ///< Nothing farther is seen, m.
    float nearSquared = 0.0F;   ///< Within this squared distance the field of view is not asked, m².
    float shadowSquared = 0.0F; ///< A human hidden in shadow is seen only below this squared distance, m².
};

/// `Human_CanSeeHuman(fov, range, near², shadow², viewer, other)` with every argument: `other` within `rules.range`
/// in 3D; when `other` hides in shadow (Human::hidden(), brain `+0x2d4`), only below `rules.shadowSquared`; within
/// `rules.nearSquared` all round, else in `viewer`'s field of view (inFieldOfView()); then the line of sight decides.
/// Unlike canSeeHuman() above, the hidden test does not ask where the viewer stands. Research:
/// docs/research/ai-fights.md#sight
/// @orig 0x002223e8 Human_CanSeeHuman (unknown)
[[nodiscard]] bool canSeeHumanWithin(const raycast::CollisionMesh* mesh, const human::Human& viewer,
                                     const human::Human& other, const SightRules& rules);

} // namespace coney::ai
