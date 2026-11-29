// SPDX-License-Identifier: GPL-3.0-or-later
#include "camera/camera_view.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "camera/camera_lens.h"
#include "raycast/collision_mesh.h"

namespace coney::camera {

namespace {

// The materials Camera_CanSeePoint's ray skips: 30 LOW_FENCE, 2 GLASS, 122 RAILING and 107 CHAINLINK_NOCLIMB.
constexpr std::array<std::uint8_t, 4> kSeeThroughMaterials{30, 2, 122, 107};

} // namespace

anim::Quat lookRotation(anim::Vec3 forward, float roll) {
    const anim::Vec3 y = anim::normalise(forward);
    // Right is forward × up; straight up or down there is no such right, so +y stands in for up.
    anim::Vec3 x = anim::cross(y, anim::Vec3{0.0F, 0.0F, 1.0F});
    if (anim::length(x) < 1e-6F) {
        x = anim::cross(y, anim::Vec3{0.0F, 1.0F, 0.0F});
    }
    x = anim::normalise(x);
    anim::Vec3 z = anim::cross(x, y);
    // The roll turns right and up about the view direction.
    if (roll != 0.0F) {
        const float c = std::cos(roll);
        const float s = std::sin(roll);
        const anim::Vec3 rolledX = anim::add(anim::scale(x, c), anim::scale(z, -s));
        const anim::Vec3 rolledZ = anim::add(anim::scale(x, s), anim::scale(z, c));
        x = rolledX;
        z = rolledZ;
    }
    anim::Mat34 frame;
    frame.x = x;
    frame.y = y;
    frame.z = z;
    return anim::quatFromMatrix(frame);
}

anim::Vec3 viewForward(const CameraView& view) {
    return anim::transformDirection(anim::matrixFromQuat(view.orientation), anim::Vec3{0.0F, 1.0F, 0.0F});
}

anim::Vec3 viewUp(const CameraView& view) {
    return anim::transformDirection(anim::matrixFromQuat(view.orientation), anim::Vec3{0.0F, 0.0F, 1.0F});
}

bool canSeePoint(const CameraView& view, anim::Vec3 point, float range, const raycast::CollisionMesh* mesh,
                 float radius) {
    // The range: the smaller of `range` and the far clip, the far clip when `range` is 0 or less; the sphere's near
    // side must be within it.
    const float reach = range > 0.0F ? std::min(range, view.farClip) : view.farClip;
    const anim::Vec3 to = anim::subtract(point, view.position);
    const float distance = anim::length(to);
    if (distance - radius > reach) {
        return false;
    }
    // The frustum: unseen when the sphere lies wholly outside a plane (the near clip, or a side of the view window),
    // in the camera's frame: depth along +y, across along +x, up along +z.
    const anim::Mat34 frame = anim::matrixFromQuat(view.orientation);
    const float depth = anim::dot(to, frame.y);
    if (depth < view.nearClip - radius) {
        return false;
    }
    const ViewWindow window =
        viewWindow(CameraLens{.fieldOfView = view.fieldOfView, .nearClip = view.nearClip, .farClip = view.farClip});
    const auto outside = [depth, radius](float across, float half) {
        return std::abs(across) - (depth * half) > radius * std::sqrt(1.0F + (half * half));
    };
    if (outside(anim::dot(to, frame.x), window.halfWidth) || outside(anim::dot(to, frame.z), window.halfHeight)) {
        return false;
    }
    // Nothing of the world in the way: one ray toward the centre, as long as the distance less the radius (less
    // 1e-5), through the see-through materials.
    constexpr float kRayShort = 1e-5F;
    const float length = distance - radius - kRayShort;
    if (mesh == nullptr || length <= 0.0F) {
        return true;
    }
    const anim::Vec3 direction = anim::scale(to, 1.0F / distance);
    const raycast::Ray ray{.origin = {view.position.x, view.position.y, view.position.z},
                           .direction = {direction.x, direction.y, direction.z},
                           .length = length};
    return !mesh->rayCast(ray, kSeeThroughMaterials, 0).has_value();
}

CameraView viewLookingAt(anim::Vec3 position, anim::Vec3 lookAt, float fieldOfView, float nearClip, float farClip) {
    const anim::Vec3 forward = anim::subtract(lookAt, position);
    return CameraView{.position = position,
                      .orientation = anim::length(forward) > 1e-6F ? lookRotation(forward) : anim::Quat{},
                      .lookAt = lookAt,
                      .fieldOfView = fieldOfView,
                      .nearClip = nearClip,
                      .farClip = farClip};
}

CameraView pinnedView(anim::Vec3 position, anim::Quat orientation, float fieldOfView, float nearClip, float farClip) {
    CameraView view{.position = position,
                    .orientation = anim::normalise(orientation),
                    .lookAt = position,
                    .fieldOfView = fieldOfView,
                    .nearClip = nearClip,
                    .farClip = farClip};
    view.lookAt = anim::add(position, viewForward(view));
    return view;
}

} // namespace coney::camera
