// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <functional>
#include <string_view>

#include "scripting/lua_vm.h"
#include "scripting/script_bindings.h"

namespace coney::script {

/// The camera bindings level99 calls: the follow camera's set-up, configuration, zoom, pitch and watched human, the
/// locked, fixed, third-person and rail cameras, making a camera current with or without a blend, resets, the switches
/// and the shared target list. All real; installBindings() registers them.
inline constexpr std::array<std::string_view, 20> kCameraBindings{
    "CamLockRail",       "CamAddRailPoint", "CamAssignRevCamButton", "CamEnable",         "CameraCreateFixed",
    "CameraCreateThird", "CamLeadRail",     "CamModifyRail",         "CamSetupRail",      "CameraCreateLocked",
    "CameraMakeActive",  "CameraReset",     "CamLockLocked",         "CamSetFollowAngle", "CamSetFollowZoom",
    "CamSetSecondary",   "CamSetSplitMode", "CamSetupFollow",        "CamTarget",         "CfgFollowCamera"};

/// Registers kCameraBindings in `vm`, working on `context.cameras` as it is at each call (null keeps no cameras: the
/// making bindings still return new handles, the rest do nothing); `context` must outlive the state. `nextHandle`
/// gives each new camera its handle, from the counter the other world objects' handles come from. The cameras' owner
/// gives them the locator `CamSetSecondary` finds its human with (camera::Cameras::setLocator()).
///
/// Research: docs/research/camera-levels.md#script-calls, docs/references/bindings/camera.md
void addCameraBindings(LuaVm& vm, const BindingContext& context, std::function<double()> nextHandle);

} // namespace coney::script
