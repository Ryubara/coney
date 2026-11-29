// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "animation/anim_math.h"
#include "camera/camera_blend.h"
#include "camera/camera_lens.h"
#include "camera/camera_shake.h"
#include "camera/camera_view.h"
#include "camera/failed_camera.h"
#include "camera/fixed_camera.h"
#include "camera/follow_camera.h"
#include "camera/locked_camera.h"
#include "camera/path_camera.h"
#include "camera/rail_camera.h"
#include "camera/slow_motion.h"
#include "camera/third_camera.h"
#include "camera/win_camera.h"
#include "raycast/collision_mesh.h"

// Player 1's cameras, as the camera manager keeps them: the follow camera, the locked cameras the scripts make, which
// one is current and the blend between two, the camera stack a scene pushes and pops, the switches `CamEnable` sets,
// the shared target list, the human kept in view, the shake and slow motion. The script bindings
// (scripting/camera_bindings.h) and the scene player drive it; the player steps it after the characters, and the
// renderer draws view(). Platform-neutral and deterministic. Research: docs/research/camera.md

namespace coney::camera {

/// The kinds of camera Coney has (docs/research/camera.md#types).
enum class CameraKind : std::uint8_t {
    None,   ///< No camera yet.
    Follow, ///< The player's follow camera (type 2).
    Locked, ///< A locked camera (type 1).
    Scene,  ///< A scene's camera (type 4), which the scene player moves.
    Win,    ///< The Rumble win camera (`Cam_Win`), which circles the winner.
    Path,   ///< The scripts' path camera (type 3, `Cam_Spline`), which flies through its points.
    Failed, ///< The death camera (type 12, `Cam_Failed`), the game-over shot.
    Rail,   ///< The rail camera (type 9, `Cam_Rail`), which runs along a rail after its target.
    Fixed,  ///< A fixed camera (type 0, `Cam_Fixed`), which turns to look at the shared target list.
    Third,  ///< A third-person camera (type 16, `Cam_3rdPerson`), behind its target.
};

/// A camera the manager knows: its kind and, for a locked one, its handle.
struct CameraRef {
    CameraKind kind = CameraKind::None;
    double handle = 0.0;
    friend bool operator==(const CameraRef&, const CameraRef&) = default;
};

/// The cameras of player 1.
class Cameras {
  public:
    /// `CamEnable`'s fourteen switches (docs/references/cameras.md#switch).
    static constexpr std::size_t kSwitches = 14;
    /// The switches Coney acts on.
    static constexpr std::size_t kSwitchStick = 0;       ///< The right stick and zoom buttons.
    static constexpr std::size_t kSwitchSprintZoom = 5;  ///< The follow camera's sprint zoom.
    static constexpr std::size_t kSwitchShakeView = 6;   ///< The shake's view offset.
    static constexpr std::size_t kSwitchRailLead = 7;    ///< A leading rail camera stands beside its target.
    static constexpr std::size_t kSwitchLookBehind = 11; ///< The look-behind button.
    /// The shared target list holds at most this many humans (`0x005d91a8`).
    static constexpr std::size_t kTargetListSize = 4;
    /// The cameras' update a scene's end runs once, seconds, so the follow camera settles before the next frame.
    static constexpr float kSceneSettleSeconds = 0.17F;

    /// Finds where a human is by its script handle, for the human kept in view; nothing for a handle that names none.
    using Locator = std::function<std::optional<anim::Vec3>(double handle)>;

    /// The cameras with the switches as a level's camera reset leaves them.
    /// Its part of the original: the switches' defaults.
    /// @orig 0x00122b80 Cameras_ResetLevel (unknown)
    Cameras();

    /// Hands the manager player 1's follow camera (which must outlive it, or be detached with nullptr) and makes it
    /// current when nothing else is: the player's camera from the start, as `CameraMakeActive(MainCam, 0)` makes it.
    /// The level script runs before the player exists, so a `CfgFollowCamera` and `CamSetupFollow` made before are
    /// applied to it here (the configuration, then the reset).
    /// @coney-only Coney's wiring: the follow camera is made after the level script has run
    void attachFollow(FollowCamera* follow);
    /// The follow camera, or null.
    [[nodiscard]] FollowCamera* follow() const { return m_follow; }
    /// Sets how the manager finds humans by handle.
    void setLocator(Locator locator) { m_locate = std::move(locator); }
    /// Where a human stands and faces (feet, heading in degrees) by its script handle, for the win camera; nothing for
    /// a handle that names none.
    using Placer = std::function<std::optional<std::pair<anim::Vec3, float>>(double handle)>;
    /// Sets how the manager finds a human's placement.
    void setPlacer(Placer placer) { m_place = std::move(placer); }
    /// Sets how the manager finds an object (not a human) by handle, for CamCanSee.
    void setObjectLocator(Locator locator) { m_locateObject = std::move(locator); }
    /// Sets how the manager finds a human's locomotion velocity (m/s) by handle, which the rail's mode 3 reads
    /// (`Task_GetVelocity`, docs/research/camera.md#rail-mode3).
    void setVelocityLocator(Locator locator) { m_velocity = std::move(locator); }
    /// Whether a human is jumping or falling (state `0x1c00000000`) by handle; the rail's damping skips such a target
    /// (docs/research/camera.md#rail).
    using AirborneTest = std::function<bool(double handle)>;
    /// Sets how the manager tells an airborne human (null: never).
    void setAirborneTest(AirborneTest test) { m_airborne = std::move(test); }
    /// The radius the rail's keep-in-frame push gives its target, metres: a player of scale 1's (his scale x 0.5,
    /// docs/research/camera.md#rail-frame).
    static constexpr float kRailRadius = 0.5F;

    /// `CamCanSee(object, range)`: whether the current camera sees the point just above the human (1 m up) or object
    /// (0.3 m up) `handle` names: within `range` of the camera (at most its far clip; 0 or less: the far clip), inside
    /// its view and with nothing of the level's collision mesh (the last update's) on the line to it. False for a
    /// handle that names nothing. **Coney's reading**: player 1's camera is the only one; the line takes the default
    /// ray mask.
    /// @orig 0x0011dd78 Camera_CanSeeObject (unknown)
    [[nodiscard]] bool canSee(double handle, float range) const;

    /// Whether a player's camera sees a sphere of `radius` at `point`: within `range` of the current camera (at most
    /// its far clip), inside its view and with nothing of the level's collision mesh (the last update's) on the line to
    /// it. False while no camera is current.
    /// @orig 0x00120380 Cameras_CanSeePointExcept (unknown)
    [[nodiscard]] bool seesPoint(anim::Vec3 point, float radius, float range) const;

    /// `CamSetupFollow(name, target)`: puts the follow camera on its target behind it (its reset) and returns its
    /// handle, `handle` the first time and the same one after (without a follow camera yet, it is reset when one is
    /// attached).
    /// @orig 0x0011bfa8 Camera_SetupFollow (unknown)
    [[nodiscard]] double setupFollow(double handle);
    /// The follow camera's handle, once `CamSetupFollow` gave it one.
    [[nodiscard]] std::optional<double> followHandle() const { return m_followHandle; }
    /// `CfgFollowCamera`: the follow camera's configuration (FollowCamera::configure()) and slow motion's factor.
    /// @coney-only hands the call to FollowCamera::configure() (0x0011c0b8) and slow motion, or keeps it for later
    void configureFollow(const FollowSettings& settings, float slowMotion);

    /// `CameraCreateLocked`: keeps a locked camera under `handle`.
    /// @coney-only Coney's store of the locked cameras by handle; the binding builds the camera
    void createLocked(double handle, const LockedCamera& camera);
    /// The locked camera with `handle`, or null.
    /// @coney-only a lookup by handle
    [[nodiscard]] const LockedCamera* locked(double handle) const;
    /// `CamLockLocked(camera, human, on)`: `on` adds the human to the locked camera's kept-in-view list (once), off
    /// removes it. Nothing for a handle that names no locked camera.
    /// @orig 0x0011bdc0 Camera_LockLocked (unknown)
    /// @orig 0x001358d0 LockedCam_SetKeptInView (unknown)
    void lockLocked(double camera, double human, bool on);
    /// Moves a human's feet to a point, keeping its heading; the kept-in-view push uses it.
    using Mover = std::function<void(double handle, anim::Vec3 feet)>;
    /// Sets how the manager moves humans (null: the push moves no one).
    void setMover(Mover mover) { m_move = std::move(mover); }
    /// `CamDelete(camera)`: forgets the locked or fixed camera with `handle`; the shared kinds (follow, win) are kept.
    /// When it is current the follow camera is made current at once (**Coney choice**: what the original shows then is
    /// not traced).
    /// @orig 0x0011b888 Camera_Delete (unknown)
    void deleteCamera(double handle);
    /// `CameraCreateWin`: sets the one win camera up on the human `target` with `settings` and returns its handle,
    /// `handle` the first time and the same one after. It starts from where the target stands (through the placer)
    /// now, and again when it is made active, as the original starts a camera on activation (the winner is moved onto
    /// his flag between the two).
    /// @orig 0x0011c858 Camera_CreateWin (unknown)
    [[nodiscard]] double createWin(double handle, double target, const WinCameraSettings& settings);
    /// The win camera, once made.
    [[nodiscard]] const WinCamera* win() const { return m_win ? &*m_win : nullptr; }
    /// `CamSetFollowHeading(degrees)`: the follow camera placed at once `degrees` round its target from the target's
    /// facing, clockwise (180 behind), at the nearest preset distance (FollowCamera::placeBehind()). Nothing before
    /// the follow camera has a target.
    /// @orig 0x0011c2f0 Camera_SetFollowHeading (unknown)
    void setFollowHeading(float degrees);

    /// `CameraSetClipping(camera, near, far)`: the camera's near clip and its own far clip, at most
    /// LockedCamera::kMaxFarClip; the follow camera keeps its near clip. Nothing for a handle that names no camera.
    /// @orig 0x0011bb98 Camera_SetClipping (unknown)
    void setClipping(double handle, float nearClip, float farClip);
    /// The follow camera's own far clip (the player camera's 115 until `CameraSetClipping`).
    [[nodiscard]] float followFarClip() const { return m_followFarClip; }
    /// `CameraGetActive`: the handle of the current camera; nothing for none or a scene's camera.
    /// @orig 0x0011b838 Camera_GetActiveHandle (unknown)
    [[nodiscard]] std::optional<double> activeHandle() const;
    /// `CamGetPos`: where the camera with `handle` is now; nothing for a handle that names no camera.
    /// @orig 0x0011b920 Camera_GetPositionByHandle (unknown)
    [[nodiscard]] std::optional<anim::Vec3> positionOf(double handle) const;
    /// `CamSetFollowPos`: the follow camera put at `position` at once (FollowCamera::placeAt()); nothing without one.
    /// @coney-only a forwarder to FollowCamera::placeAt(), which ports 0x0011c638
    void setFollowPosition(anim::Vec3 position);

    /// `CamSetupPoizo`: the one path camera started over from the view of the camera `start` names
    /// (PathCamera::setup()) and its handle, `handle` the first time and the same one after; nothing when `start` names
    /// no camera.
    /// Its part of the original: the start camera's lookup and the handle.
    /// @orig 0x0011c9e0 Camera_SetupPoizo (unknown)
    [[nodiscard]] std::optional<double> setupPath(double handle, double start, float seconds, std::string onEnd,
                                                  float fieldOfView, float farClip);
    /// `CamAddPoizoPoint`: a point appended to the path; false without a path camera.
    /// @orig 0x0011cbb0 Camera_AddPoizoPoint (unknown)
    bool addPathPoint(const PathPoint& point);
    /// `CamAddPoizoPointCam`: the view of the camera `camera` names now, appended as a point; false without a path
    /// camera or for a handle that names no camera.
    /// @orig 0x0011cc68 Camera_AddPoizoPointCam (unknown)
    bool addPathPointFrom(double camera, float seconds, std::string onReach);
    /// `CamReversePoizo`: the path camera flown back (PathCamera::reverse()), made first when there is none; true, as
    /// the original's always has one.
    /// @orig 0x0011cb70 Camera_ReversePoizo (unknown)
    bool reversePath(std::string onEnd);
    /// The game-over shot's start (`Cam_GetFailed(1)` in the gameplay's update): the first time only (while there is
    /// no death camera yet, `Cam_GetFailed(0)` = 0), makes the death camera over the player whose feet are at `feet`
    /// (FailedCamera's placement, with `mesh` and `yawStep`), keeps the current camera and cuts to the shot with no
    /// blend. Returns whether it started now. The caller checks the gates: the mission has failed, the level is not
    /// an Armies level and no player fell out of the world.
    /// @orig 0x00158728 Mode1::Update (unknown)
    /// @orig 0x001236e0 CamFailed_Activate (unknown)
    bool startFailed(anim::Vec3 feet, const raycast::CollisionMesh* mesh, int yawStep);
    /// The death camera, once made.
    [[nodiscard]] const FailedCamera* failed() const { return m_failed ? &*m_failed : nullptr; }
    /// Whether the mission has failed (game state `+0x14c` = 1), which the gameplay sets each update: while it has and
    /// the death camera is current, makeActive() switches to nothing (the shot cannot be replaced until a retry clears
    /// the failure).
    void setMissionFailed(bool failed) { m_missionFailed = failed; }
    /// The camera the death camera replaced (`+0x1e4`).
    [[nodiscard]] CameraRef beforeFailed() const { return m_beforeFailed; }
    /// The path camera, once made.
    [[nodiscard]] const PathCamera* path() const { return m_path ? &*m_path : nullptr; }
    /// `CamSetupRail`: the one rail camera (made on first use) put on the human `target` (also put on the shared target
    /// list when it is not there) and reset with `setup`
    /// (RailCamera::setup()); its handle, `handle` the first time and the same one after.
    /// @orig 0x0011fbb0 Camera_GetPlayerRail (unknown)
    [[nodiscard]] double setupRail(double handle, double target, const RailSetup& setup);
    /// `CamAddRailPoint`: a point appended to the rail; false without a rail camera.
    /// @orig 0x0011d098 Camera_AddRailPoint (unknown)
    bool addRailPoint(anim::Vec3 point);
    /// `CamLeadRail`: the rail camera led ahead of or behind its target (RailCamera::setLead()); nothing without one.
    /// @coney-only a forwarder to RailCamera::setLead(), which ports 0x0011cf70
    void leadRail(float lead, float seconds, bool ahead);
    /// `CamModifyRail`: one of the rail camera's settings eased (RailCamera::modify()); nothing without one.
    /// @coney-only a forwarder to RailCamera::modify(), which ports 0x0011d228
    void modifyRail(std::uint32_t param, float value, float seconds);
    /// `CamLockRail(on, player)`: player `player`'s rail camera held or let go (RailCamera::setHeld()); a negative
    /// player is player 0, and -1 also sets every other player's. Coney has player 1's rail only (player 0), so
    /// another player's finds no rail and does nothing, as the original's does for a player with none.
    /// @orig 0x0011d180 Camera_LockRail (unknown)
    void lockRail(int player, bool on);
    /// The rail camera, once made.
    [[nodiscard]] const RailCamera* rail() const { return m_rail ? &*m_rail : nullptr; }

    /// `CameraCreateFixed`: keeps `camera` under `handle` and puts the human `target` on the shared target list when it
    /// is not there and the list has room.
    /// Its part of the original: the camera kept and its target put on the list.
    /// @orig 0x0011c6b8 Camera_CreateFixed (unknown)
    void createFixed(double handle, double target, const FixedCamera& camera);
    /// The fixed camera with `handle`, or null.
    /// @coney-only a lookup by handle
    [[nodiscard]] const FixedCamera* fixed(double handle) const;
    /// `CameraCreateThird`: keeps a third-person camera on the human `target` under `handle`.
    /// @coney-only Coney's store of the third-person cameras by handle; the binding builds the settings
    void createThird(double handle, double target, const ThirdCameraSettings& settings);
    /// The third-person camera with `handle`, or null.
    /// @coney-only a lookup by handle
    [[nodiscard]] const ThirdCamera* third(double handle) const;

    /// The script functions the path camera reached since the last call (its points' and its end's), in order: the
    /// gameplay calls them after the step.
    /// @coney-only Coney's hand-off of the path camera's script calls to the gameplay step
    [[nodiscard]] std::vector<std::string> takeFired() { return std::exchange(m_fired, {}); }

    /// `CameraMakeActive(camera, seconds)`: makes the camera with `handle` current, at once with 0 seconds or no
    /// current camera (which runs the follow camera's activation), otherwise through a blend from the view shown now.
    /// While a scene camera is current it replaces the camera on the stack instead. A handle that names no camera
    /// does nothing, and so does any call while the death camera is current and the mission has failed
    /// (setMissionFailed()).
    /// @orig 0x0011ee08 Camera_MakeActive (Cam_ICamera.cpp)
    void makeActive(double handle, float seconds);
    /// `CameraReset(camera)`: the follow camera's reset (FollowCamera::reset()); nothing for a locked camera.
    /// @orig 0x0011bad8 Camera_ResetByHandle (unknown)
    void reset(double handle);
    /// `CamEnable(switch, on)`: sets a switch; 0 also turns the follow camera's stick on or off and 5 its sprint zoom.
    /// Switches out of range do nothing.
    /// @orig 0x0011de58 Camera_EnableFeature (unknown)
    void enable(std::size_t which, bool on);
    /// A switch's state.
    [[nodiscard]] bool enabled(std::size_t which) const { return which < kSwitches && m_switches.at(which); }
    /// `CamTarget(mode, camera, human)`: 0 adds the human to the shared list (false for NilHandle or a full list), 1
    /// removes it, 2 clears the list. Returns whether the list changed as the binding reports it.
    /// @orig 0x0011c270 Camera_TargetList (unknown)
    [[nodiscard]] bool target(int mode, double human);
    /// The shared target list. The follow camera follows player 1 whatever it holds, as the original does with one
    /// player (it falls back to its last target).
    [[nodiscard]] const std::vector<double>& targets() const { return m_targets; }
    /// `HuSwitchPlayer`: the cameras that followed human `from` follow `to`: its place in the shared target list and
    /// the kept-in-view human (the follow camera follows player 1, whoever the pad drives).
    /// @orig 0x00122248 Camera_SwitchTarget (unknown)
    void switchTarget(double from, double to);
    /// `CamSetSecondary(object, range)`: a human to keep in view in place of auto-follow; NilHandle (0) ends it.
    /// @orig 0x0011dcf0 Camera_SetFollowSecondary (unknown)
    void setSecondary(double human, float range);
    /// Where the human kept in view is, through the locator; nothing when there is none.
    /// @coney-only a lookup through the locator
    [[nodiscard]] std::optional<anim::Vec3> secondaryPoint() const;
    /// Its range (0 for none).
    [[nodiscard]] float secondaryRange() const { return m_secondaryRange; }
    /// `CamSetFollowZoom(preset)` and `CamSetFollowAngle(degrees)` on the follow camera.
    /// @coney-only a forwarder to FollowCamera::setZoom(), which ports 0x0011c470
    void setFollowZoom(FollowZoom preset);
    /// `CamSetFollowAngle(degrees)`: the follow camera's pitch.
    /// @coney-only a forwarder to FollowCamera::setPitch(), which ports 0x0011c3b8
    void setFollowAngle(float degrees);
    /// `CamSetSplitMode(mode)`: the two-player split-screen layout, 0 or 1 (any other value is ignored). **Coney
    /// stand-in**: Coney has one player and one view, so the layout is kept and not applied.
    /// @orig 0x0011e0a8 Camera_SetSplitMode (unknown)
    void setSplitMode(std::uint32_t mode) {
        if (mode <= 1) {
            m_splitMode = mode;
        }
    }
    /// The split-screen layout.
    [[nodiscard]] std::uint32_t splitMode() const { return m_splitMode; }
    /// `CamAssignRevCamButton(button)`: the button that shows the reverse (look-behind) camera (`0x0050b230`).
    /// **Coney stand-in**: Coney has no reverse camera yet, so the button is kept.
    /// @orig 0x0011e198 Camera_AssignReverseButton (unknown)
    void setReverseButton(std::uint32_t button) { m_reverseButton = button; }
    /// The reverse camera's button.
    [[nodiscard]] std::uint32_t reverseButton() const { return m_reverseButton; }

    /// A scene with a camera starts: the current camera (a blend's destination) is pushed on the stack and the scene
    /// camera, showing `view`, made current at once.
    /// Its part of the original: the push; SceneTask_Start's port calls this.
    /// @orig 0x00120450 CameraStack_Push (unknown)
    void beginScene(const CameraView& view);
    /// The scene camera's view this update.
    /// @coney-only Coney's hand-off of the scene player's camera view
    void setSceneView(const CameraView& view);
    /// The scene ends: the camera on the stack is popped, reset and made current over `blendSeconds` (0 or below: a
    /// cut), the scene camera released, and the cameras updated once with kSceneSettleSeconds.
    /// Its part of the original: the pop; SceneTask_End's port calls this.
    /// @orig 0x00120488 CameraStack_Pop (unknown)
    void endScene(float blendSeconds);
    /// The cameras the scenes will return to, oldest first.
    [[nodiscard]] const std::vector<CameraRef>& stack() const { return m_stack; }

    /// Starts a shake of `level` (1-3, 0 stops) on the current camera, weaker while the combat camera is on.
    /// @coney-only a forwarder to CameraShake::start() (0x001210f8) with the combat camera's state
    void shake(int level);
    /// The shake and its pad rumble.
    [[nodiscard]] const CameraShake& shaking() const { return m_shake; }
    /// Slow motion, which the player's animation events drive and `CfgFollowCamera` configures.
    [[nodiscard]] SlowMotion& slowMotion() { return m_slowMotion; }
    [[nodiscard]] const SlowMotion& slowMotion() const { return m_slowMotion; }

    /// One update of `seconds`, after the characters' step: the follow camera's own update when it is current or a
    /// blend's destination (otherwise it only notes where `target` is), the blend toward its destination (which becomes
    /// current when the time is up), the shake; then the current view. `mesh` may be null and must outlive the next
    /// endScene().
    /// @orig 0x0011e878 Cameras_Update (Cam_ICamera.cpp)
    void update(const FollowTarget& target, std::uint8_t rawRightX, std::uint8_t rawRightY,
                const raycast::CollisionMesh* mesh, float seconds);

    /// The current camera (the blend's destination while blending).
    [[nodiscard]] CameraRef current() const { return m_current; }
    /// Whether a blend is under way.
    [[nodiscard]] bool blending() const { return m_blend.has_value(); }
    /// What the current camera shows, after the last update (with the shake's offset while switch 6 is on).
    [[nodiscard]] const CameraView& view() const { return m_view; }
    /// How many cuts (a switch with no blend) there have been: a renderer drawing between two steps must not sweep the
    /// view across one, as the original draws only whole steps.
    [[nodiscard]] std::uint32_t cuts() const { return m_cuts; }

  private:
    // The view of the camera `ref` names now, without the shake.
    /// @coney-only a lookup of the camera's view by kind
    [[nodiscard]] CameraView viewOf(CameraRef ref) const;
    // The camera a handle names, or none.
    /// @coney-only a lookup by handle
    [[nodiscard]] std::optional<CameraRef> find(double handle) const;
    // Starts the win camera on its target where it stands now; nothing when the target is not found.
    /// @coney-only finds the target's placement for WinCamera's start (0x001439d8)
    void startWin();
    // Makes `ref` current at once, running the follow camera's activation.
    /// Its part of the original: the switch at once and the camera's activation.
    /// @orig 0x0011ee08 Camera_MakeActive (Cam_ICamera.cpp)
    void setCurrent(CameraRef ref);
    // Starts a blend from the view shown now to `ref`, or cuts when there is nothing to blend from.
    /// Its part of the original: the blend or the cut.
    /// @orig 0x0011ee08 Camera_MakeActive (Cam_ICamera.cpp)
    void switchTo(CameraRef ref, float seconds);
    // The current locked camera's update of its listed humans (keepInView()), with the level's `mesh`.
    /// Its part of the original: the loop over the list.
    /// @orig 0x00135ca8 LockedCam_KeepHumansInView (unknown)
    void keepHumansInView(const raycast::CollisionMesh* mesh);
    // One update of the rail, fixed or third-person camera `ref` names, from where its target is now.
    /// @coney-only hands each tracking camera its target's place; their own updates are the ports
    void stepTracking(CameraRef ref, float seconds);

    FollowCamera* m_follow = nullptr;
    std::optional<double> m_followHandle;
    std::optional<FollowSettings> m_pendingSettings; // a CfgFollowCamera made before the follow camera was attached
    std::map<double, LockedCamera> m_locked;
    float m_followFarClip = kPlayerCameraLens.farClip;
    std::optional<WinCamera> m_win;
    std::optional<PathCamera> m_path;
    std::optional<FailedCamera> m_failed;
    CameraRef m_beforeFailed;
    bool m_missionFailed = false; // game state +0x14c, for makeActive()'s lock
    double m_pathHandle = 0.0;
    std::optional<RailCamera> m_rail;
    double m_railHandle = 0.0;
    double m_railTarget = 0.0;
    // The rail target (handle) and his feet after the last update, for the push.
    std::optional<std::pair<double, anim::Vec3>> m_railBefore;
    std::map<double, FixedCamera> m_fixed;
    std::map<double, std::pair<double, ThirdCamera>> m_third; // each one's target and camera
    std::vector<std::string> m_fired;                         // the path camera's functions reached, for takeFired()
    double m_winHandle = 0.0;                                 // the win camera's handle once made
    double m_winTarget = 0.0;
    WinCameraSettings m_winSettings;
    Placer m_place;
    CameraRef m_current;
    std::uint32_t m_cuts = 0;
    std::optional<CameraBlend> m_blend; // toward m_current
    std::vector<CameraRef> m_stack;
    CameraView m_sceneView;
    CameraView m_view;
    std::array<bool, kSwitches> m_switches{};
    std::vector<double> m_targets;
    double m_secondary = 0.0;
    float m_secondaryRange = 0.0F;
    std::uint32_t m_splitMode = 0;
    std::uint32_t m_reverseButton = 0;
    Locator m_locate;
    Locator m_locateObject;
    Locator m_velocity;
    AirborneTest m_airborne;
    Mover m_move;
    std::map<double, anim::Vec3> m_keptBefore; // each kept-in-view human's feet at the last update
    CameraShake m_shake;
    SlowMotion m_slowMotion;
    // The last update's target and mesh, for the scene end's settling update.
    std::optional<FollowTarget> m_lastTarget;
    const raycast::CollisionMesh* m_lastMesh = nullptr;
};

} // namespace coney::camera
