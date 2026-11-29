// SPDX-License-Identifier: GPL-3.0-or-later
#include "camera/cameras.h"

#include <algorithm>
#include <utility>

#include "camera/camera_lens.h"

namespace coney::camera {

namespace {

// The right stick's raw byte at rest.
constexpr std::uint8_t kStickRest = 128;
// The switches a level's camera reset turns off; the rest are on (0x00122b80).
constexpr std::array<std::size_t, 2> kSwitchesOff{1, 13};

// The follow camera's view: at its position facing its aim point, through its lens and `farClip`. @coney-only glue
CameraView followView(const FollowCamera& follow, float farClip) {
    return viewLookingAt(follow.position(), follow.aimPoint(), follow.fieldOfView(), follow.nearClip(), farClip);
}

} // namespace

Cameras::Cameras() {
    // Not ported: the players' view flags, the global one and the views laid out again (#549); the registered-object
    // list, the hide-and-seek flag and the word 0x00510548 cleared, which Coney does not keep (#1017).
    m_switches.fill(true);
    for (const std::size_t off : kSwitchesOff) {
        m_switches.at(off) = false;
    }
}

void Cameras::attachFollow(FollowCamera* follow) {
    m_follow = follow;
    if (m_follow == nullptr) {
        return;
    }
    // What the scripts set before the level's player existed: the configuration, then the reset CamSetupFollow asked.
    if (m_pendingSettings) {
        m_follow->configure(*m_pendingSettings);
        m_pendingSettings.reset();
    }
    if (m_followHandle) {
        m_follow->reset();
    }
    if (m_current.kind == CameraKind::None || m_current.kind == CameraKind::Follow) {
        m_current = CameraRef{.kind = CameraKind::Follow, .handle = 0.0};
        m_view = followView(*m_follow, m_followFarClip);
    }
}

double Cameras::setupFollow(double handle) {
    if (!m_followHandle) {
        m_followHandle = handle;
    }
    if (m_follow != nullptr) {
        m_follow->reset();
    }
    return *m_followHandle;
}

void Cameras::configureFollow(const FollowSettings& settings, float slowMotion) {
    if (m_follow != nullptr) {
        m_follow->configure(settings);
    } else {
        m_pendingSettings = settings;
    }
    m_slowMotion.setFactor(slowMotion);
}

void Cameras::createLocked(double handle, const LockedCamera& camera) { m_locked.insert_or_assign(handle, camera); }

void Cameras::deleteCamera(double handle) {
    if (m_locked.erase(handle) + m_fixed.erase(handle) == 0) {
        return;
    }
    if ((m_current.kind == CameraKind::Locked || m_current.kind == CameraKind::Fixed) && m_current.handle == handle) {
        ++m_cuts;
        setCurrent(CameraRef{.kind = m_follow != nullptr ? CameraKind::Follow : CameraKind::None});
    }
}

double Cameras::createWin(double handle, double target, const WinCameraSettings& settings) {
    if (m_winHandle == 0.0) {
        m_winHandle = handle;
    }
    m_winTarget = target;
    m_winSettings = settings;
    startWin();
    return m_winHandle;
}

void Cameras::startWin() {
    if (!m_place) {
        return;
    }
    if (const std::optional<std::pair<anim::Vec3, float>> placed = m_place(m_winTarget)) {
        m_win.emplace(placed->first, placed->second, m_winSettings);
    }
}

void Cameras::setFollowHeading(float degrees) {
    if (m_follow == nullptr || !m_lastTarget) {
        return;
    }
    m_follow->placeBehind(degrees);
}

const LockedCamera* Cameras::locked(double handle) const {
    const auto found = m_locked.find(handle);
    return found == m_locked.end() ? nullptr : &found->second;
}

void Cameras::lockLocked(double camera, double human, bool on) {
    const auto found = m_locked.find(camera);
    if (found == m_locked.end()) {
        return;
    }
    std::vector<double>& list = found->second.keptInView;
    const auto listed = std::ranges::find(list, human);
    if (on && listed == list.end()) {
        list.push_back(human);
    } else if (!on && listed != list.end()) {
        list.erase(listed);
    }
}

void Cameras::keepHumansInView(const raycast::CollisionMesh* mesh) {
    if (m_current.kind != CameraKind::Locked || !m_locate) {
        return;
    }
    const auto found = m_locked.find(m_current.handle);
    if (found == m_locked.end()) {
        return;
    }
    const CameraView view = found->second.view();
    // The pushed flag carries over from one human to the next, as the original's does.
    bool pushed = false;
    for (const double human : found->second.keptInView) {
        const std::optional<anim::Vec3> feet = m_locate(human);
        if (!feet) {
            continue; // stand-in (#1017): the original's loop stops at the first human it cannot find
        }
        const auto before = m_keptBefore.find(human);
        const anim::Vec3 from = before != m_keptBefore.end() ? before->second : *feet;
        anim::Vec3 now = *feet;
        if (const std::optional<anim::Vec3> placed = keepInView(view, *feet, from, mesh, pushed)) {
            pushed = true;
            now = *placed;
            if (m_move) {
                m_move(human, now);
            }
        }
        // Not ported (#1017): a human in the falling states is landed here and his new height eased 30% of the way
        // from the old.
        m_keptBefore.insert_or_assign(human, now);
    }
}

std::optional<CameraRef> Cameras::find(double handle) const {
    if (m_followHandle && *m_followHandle == handle) {
        return CameraRef{.kind = CameraKind::Follow, .handle = 0.0};
    }
    if (m_locked.contains(handle)) {
        return CameraRef{.kind = CameraKind::Locked, .handle = handle};
    }
    if (m_win && m_winHandle != 0.0 && handle == m_winHandle) {
        return CameraRef{.kind = CameraKind::Win, .handle = handle};
    }
    if (m_path && m_pathHandle != 0.0 && handle == m_pathHandle) {
        return CameraRef{.kind = CameraKind::Path, .handle = handle};
    }
    if (m_rail && m_railHandle != 0.0 && handle == m_railHandle) {
        return CameraRef{.kind = CameraKind::Rail, .handle = handle};
    }
    if (m_fixed.contains(handle)) {
        return CameraRef{.kind = CameraKind::Fixed, .handle = handle};
    }
    if (m_third.contains(handle)) {
        return CameraRef{.kind = CameraKind::Third, .handle = handle};
    }
    return std::nullopt;
}

void Cameras::setClipping(double handle, float nearClip, float farClip) {
    const std::optional<CameraRef> ref = find(handle);
    if (!ref) {
        return;
    }
    const float far = std::min(farClip, LockedCamera::kMaxFarClip);
    if (ref->kind == CameraKind::Follow) {
        m_followFarClip = far;
    } else if (ref->kind == CameraKind::Locked) {
        LockedCamera& camera = m_locked.at(handle);
        camera.nearClip = nearClip;
        camera.farClip = far;
    } else if (ref->kind == CameraKind::Win) {
        m_winSettings.farClip = std::min(far, WinCamera::kMaxFarClip);
    } else if (ref->kind == CameraKind::Fixed) {
        m_fixed.at(handle).setClipping(nearClip, far);
    } else if (ref->kind == CameraKind::Third) {
        m_third.at(handle).second.setClipping(nearClip, far);
    }
}

std::optional<double> Cameras::setupPath(double handle, double start, float seconds, std::string onEnd,
                                         float fieldOfView, float farClip) {
    const std::optional<CameraRef> from = find(start);
    if (!from) {
        return std::nullopt; // Coney's choice: no start camera, no path (the original's case is not traced)
    }
    // Not ported (#549): a start camera of another player's kind (rail, follow, hood) swapped for this player's own.
    const CameraView view = viewOf(*from);
    if (m_pathHandle == 0.0) {
        m_pathHandle = handle;
    }
    if (!m_path) {
        m_path.emplace();
    }
    m_path->setup(view, seconds, std::move(onEnd), fieldOfView, farClip);
    return m_pathHandle;
}

bool Cameras::addPathPoint(const PathPoint& point) {
    if (!m_path) {
        return false;
    }
    m_path->addPoint(point);
    return true;
}

bool Cameras::reversePath(std::string onEnd) {
    if (!m_path) {
        m_path.emplace();
    }
    m_path->reverse(std::move(onEnd));
    return true;
}

bool Cameras::addPathPointFrom(double camera, float seconds, std::string onReach) {
    const std::optional<CameraRef> ref = find(camera);
    if (!m_path || !ref) {
        return false;
    }
    const CameraView view = viewOf(*ref);
    m_path->addPoint(PathPoint{
        .position = view.position, .orientation = view.orientation, .seconds = seconds, .onReach = std::move(onReach)});
    return true;
}

double Cameras::setupRail(double handle, double target, const RailSetup& setup) {
    if (m_railHandle == 0.0) {
        m_railHandle = handle;
    }
    if (!m_rail) {
        m_rail.emplace();
    }
    m_railTarget = target;
    // Its target joins the shared target list, as `CameraTargets_Add(human, 1)` puts it there.
    if (std::ranges::find(m_targets, target) == m_targets.end()) {
        (void)this->target(0, target);
    }
    m_rail->setup(setup);
    return m_railHandle;
}

bool Cameras::addRailPoint(anim::Vec3 point) {
    if (!m_rail) {
        return false;
    }
    m_rail->addPoint(point);
    return true;
}

void Cameras::leadRail(float lead, float seconds, bool ahead) {
    if (m_rail) {
        m_rail->setLead(lead, seconds, ahead);
    }
}

void Cameras::modifyRail(std::uint32_t param, float value, float seconds) {
    if (m_rail) {
        m_rail->modify(param, value, seconds);
    }
}

void Cameras::lockRail(int player, bool on) {
    // A negative player is player 0. **Coney's stand-in**: Coney keeps player 0's rail camera only (one player), so
    // another player finds none, and -1's walk over the other players' rails has none to set.
    if (player > 0 || !m_rail) {
        return;
    }
    m_rail->setHeld(on);
}

void Cameras::createFixed(double handle, double target, const FixedCamera& camera) {
    // Stand-in (#692): the original resolves the target first and makes no camera for a handle that names nothing;
    // Coney's binding (makeCameraCreateFixed) tests only for NilHandle, so a stale handle still makes one.
    m_fixed.insert_or_assign(handle, camera);
    if (std::ranges::find(m_targets, target) == m_targets.end()) {
        (void)this->target(0, target);
    }
}

const FixedCamera* Cameras::fixed(double handle) const {
    const auto found = m_fixed.find(handle);
    return found == m_fixed.end() ? nullptr : &found->second;
}

void Cameras::createThird(double handle, double target, const ThirdCameraSettings& settings) {
    m_third.insert_or_assign(handle, std::pair<double, ThirdCamera>(target, ThirdCamera(settings)));
}

const ThirdCamera* Cameras::third(double handle) const {
    const auto found = m_third.find(handle);
    return found == m_third.end() ? nullptr : &found->second.second;
}

void Cameras::stepTracking(CameraRef ref, float seconds) {
    switch (ref.kind) {
    case CameraKind::Rail:
        if (m_rail && m_place) {
            const auto placed = m_place(m_railTarget);
            const std::optional<anim::Vec3> velocity = m_velocity ? m_velocity(m_railTarget) : std::nullopt;
            // Stand-in (#1406): gameplay sets no airborne test yet, so the damping never skips an airborne target.
            const bool airborne = m_airborne && m_airborne(m_railTarget);
            const std::optional<anim::Vec3> feet =
                placed ? std::optional<anim::Vec3>(placed->first) : std::optional<anim::Vec3>();
            // The keep-in-frame push: where he stood at the start of his update (the last update's feet, pushed or
            // not, while the target is the same), his radius and the level's mesh. Stand-in: the push's fall
            // test (`0x1400000000`) is taken as the airborne test (`0x1c00000000`), which gameplay does not set
            // yet (#1406). Stand-in: the radius is a player of scale 1's; a scaled player's and a non-player
            // target's capsule radius are not read.
            const bool sameTarget = m_railBefore && m_railBefore->first == m_railTarget;
            const RailFrameInput frame{.before = sameTarget ? m_railBefore->second : feet.value_or(anim::Vec3{}),
                                       .radius = kRailRadius,
                                       .falling = airborne,
                                       .mesh = m_lastMesh};
            const std::optional<anim::Vec3> pushed = m_rail->update(feet, enabled(kSwitchRailLead), seconds,
                                                                    velocity.value_or(anim::Vec3{}), airborne, &frame);
            // The push places him with his rotation (Human_SetTransform).
            if (pushed && m_move) {
                m_move(m_railTarget, *pushed);
            }
            m_railBefore.reset();
            if (const std::optional<anim::Vec3> after = pushed ? pushed : feet) {
                m_railBefore = std::pair{m_railTarget, *after};
            }
        }
        break;
    case CameraKind::Fixed:
        if (const auto found = m_fixed.find(ref.handle); found != m_fixed.end()) {
            // The listed humans that are found.
            std::vector<anim::Vec3> at;
            for (const double human : m_targets) {
                if (const std::optional<anim::Vec3> feet = m_locate ? m_locate(human) : std::nullopt) {
                    at.push_back(*feet);
                }
            }
            found->second.update(at);
        }
        break;
    case CameraKind::Third:
        if (const auto found = m_third.find(ref.handle); found != m_third.end() && m_place) {
            if (const auto placed = m_place(found->second.first)) {
                found->second.second.update(placed->first, placed->second);
            }
        }
        break;
    default:
        break;
    }
}

std::optional<double> Cameras::activeHandle() const {
    switch (m_current.kind) {
    case CameraKind::Follow:
        return m_followHandle;
    case CameraKind::Locked:
    case CameraKind::Win:
    case CameraKind::Path:
    case CameraKind::Rail:
    case CameraKind::Fixed:
    case CameraKind::Third:
        return m_current.handle;
    default:
        return std::nullopt;
    }
}

bool Cameras::canSee(double handle, float range) const {
    // The point above a human or an object (class flag 0x40, inferred humans, takes 1 m).
    std::optional<anim::Vec3> point;
    if (m_locate) {
        if (const std::optional<anim::Vec3> feet = m_locate(handle)) {
            point = anim::add(*feet, anim::Vec3{0.0F, 0.0F, 1.0F});
        }
    }
    if (!point && m_locateObject) {
        if (const std::optional<anim::Vec3> at = m_locateObject(handle)) {
            point = anim::add(*at, anim::Vec3{0.0F, 0.0F, 0.3F});
        }
    }
    if (!point || m_current.kind == CameraKind::None) {
        return false;
    }
    return canSeePoint(m_view, *point, range, m_lastMesh);
}

bool Cameras::seesPoint(anim::Vec3 point, float radius, float range) const {
    // Each player's camera in turn (Coney has player 1's alone), and none while none is current. **Coney stand-in**:
    // the sphere is taken as its centre (canSeePoint() tests a point), and a player whose screen has faded out fully
    // (his screen effects' fade level 1.0) is not left out, Coney keeping no such level here.
    static_cast<void>(radius);
    if (m_current.kind == CameraKind::None) {
        return false;
    }
    return canSeePoint(m_view, point, range, m_lastMesh);
}

std::optional<anim::Vec3> Cameras::positionOf(double handle) const {
    const std::optional<CameraRef> ref = find(handle);
    if (!ref) {
        return std::nullopt;
    }
    return viewOf(*ref).position;
}

void Cameras::setFollowPosition(anim::Vec3 position) {
    if (m_follow != nullptr) {
        m_follow->placeAt(position);
    }
}

CameraView Cameras::viewOf(CameraRef ref) const {
    switch (ref.kind) {
    case CameraKind::Follow:
        return m_follow != nullptr ? followView(*m_follow, m_followFarClip) : m_view;
    case CameraKind::Locked:
        if (const LockedCamera* camera = locked(ref.handle); camera != nullptr) {
            return camera->view();
        }
        return m_view;
    case CameraKind::Scene:
        return m_sceneView;
    case CameraKind::Win:
        return m_win ? m_win->view() : m_view;
    case CameraKind::Path:
        return m_path ? m_path->view() : m_view;
    case CameraKind::Failed:
        return m_failed ? m_failed->view() : m_view;
    case CameraKind::Rail:
        return m_rail ? m_rail->view() : m_view;
    case CameraKind::Fixed:
        if (const FixedCamera* camera = fixed(ref.handle); camera != nullptr) {
            return camera->view();
        }
        return m_view;
    case CameraKind::Third:
        if (const ThirdCamera* camera = third(ref.handle); camera != nullptr) {
            return camera->view();
        }
        return m_view;
    case CameraKind::None:
        break;
    }
    return m_view;
}

void Cameras::setCurrent(CameraRef ref) {
    m_blend.reset();
    m_current = ref;
    if (ref.kind == CameraKind::Follow && m_follow != nullptr) {
        m_follow->activate();
    }
    if (ref.kind == CameraKind::Path && m_path) {
        m_path->activate();
    }
    m_view = viewOf(ref);
}

void Cameras::switchTo(CameraRef ref, float seconds) {
    // A blend needs a camera to blend from; the source is the view shown now (a blend's own, mid-way).
    if (seconds > 0.0F && m_current.kind != CameraKind::None) {
        m_blend.emplace(m_view, seconds);
        m_current = ref;
        return;
    }
    ++m_cuts;
    setCurrent(ref);
}

void Cameras::makeActive(double handle, float seconds) {
    // During a mission failure the death camera stays.
    if (m_missionFailed && m_current.kind == CameraKind::Failed) {
        return;
    }
    // Not ported: the player argument, other players' cameras and the split-screen views and hand-overs (#549); the
    // third argument's script function, stored and called when the camera is made current, and the previous base
    // camera's deactivation (#951).
    const std::optional<CameraRef> ref = find(handle);
    if (!ref) {
        return;
    }
    if (ref->kind == CameraKind::Win) {
        startWin();
    }
    if (ref->kind == CameraKind::Path && m_path) {
        m_path->activate();
    }
    // The rail snaps its settings and starts over (CamRail_Activate); with two points or more its reset runs one
    // short update at once (CamRail_Reset), which does mode 3's start.
    float placeSeconds = 0.0F;
    if (ref->kind == CameraKind::Rail && m_rail) {
        m_rail->activate();
        if (m_rail->pointCount() >= 2) {
            placeSeconds = RailCamera::kActivationSeconds;
        }
    }
    // A tracking camera is placed on its target before it is first shown.
    stepTracking(*ref, placeSeconds);
    // A scene camera keeps the screen: the script changes what the scene returns to.
    if (m_current.kind == CameraKind::Scene) {
        if (!m_stack.empty()) {
            m_stack.back() = *ref;
        }
        return;
    }
    switchTo(*ref, seconds);
}

void Cameras::reset(double handle) {
    const std::optional<CameraRef> ref = find(handle);
    if (ref && ref->kind == CameraKind::Follow && m_follow != nullptr) {
        m_follow->reset();
    }
}

void Cameras::enable(std::size_t which, bool on) {
    if (which >= kSwitches) {
        return;
    }
    m_switches.at(which) = on;
    if (m_follow == nullptr) {
        return;
    }
    if (which == kSwitchStick) {
        m_follow->enableStick(on);
    } else if (which == kSwitchSprintZoom) {
        m_follow->enableSprintZoom(on);
    }
}

bool Cameras::target(int mode, double human) {
    switch (mode) {
    case 0:
        if (human == 0.0 || m_targets.size() >= kTargetListSize) {
            return false;
        }
        m_targets.push_back(human);
        return true;
    case 1:
        std::erase(m_targets, human);
        return true;
    case 2:
        m_targets.clear();
        return true;
    default:
        return false;
    }
}

void Cameras::switchTarget(double from, double to) {
    std::ranges::replace(m_targets, from, to);
    if (m_secondary == from) {
        m_secondary = to;
    }
}

void Cameras::setSecondary(double human, float range) {
    m_secondary = human;
    m_secondaryRange = human == 0.0 ? 0.0F : range;
}

std::optional<anim::Vec3> Cameras::secondaryPoint() const {
    if (m_secondary == 0.0 || !m_locate) {
        return std::nullopt;
    }
    return m_locate(m_secondary);
}

void Cameras::setFollowZoom(FollowZoom preset) {
    if (m_follow != nullptr) {
        m_follow->setZoom(preset);
    }
}

// The follow camera's pitch, when there is one.
void Cameras::setFollowAngle(float degrees) {
    if (m_follow != nullptr) {
        m_follow->setPitch(degrees);
    }
}

void Cameras::beginScene(const CameraView& view) {
    // The camera underneath a blend is its destination. Stand-in (#1017): no depth limit, where the original's stack
    // holds two; scenes do not nest in play, so it never fills.
    if (m_current.kind != CameraKind::None && m_current.kind != CameraKind::Scene) {
        m_stack.push_back(m_current);
    }
    m_sceneView = view;
    ++m_cuts;
    setCurrent(CameraRef{.kind = CameraKind::Scene, .handle = 0.0});
}

void Cameras::setSceneView(const CameraView& view) {
    m_sceneView = view;
    if (m_current.kind == CameraKind::Scene && !m_blend) {
        m_view = view;
    }
}

void Cameras::endScene(float blendSeconds) {
    if (m_current.kind != CameraKind::Scene) {
        return;
    }
    // Pop, reset and make current (a blend from the scene camera's last view above 0 s, else a cut).
    CameraRef back{.kind = m_follow != nullptr ? CameraKind::Follow : CameraKind::None, .handle = 0.0};
    if (!m_stack.empty()) {
        back = m_stack.back();
        m_stack.pop_back();
    }
    if (back.kind == CameraKind::Follow && m_follow != nullptr) {
        m_follow->reset();
    }
    m_view = m_sceneView;
    if (back.kind == CameraKind::None) {
        m_current = back;
        return;
    }
    switchTo(back, blendSeconds);
    // The settling update, with the stick at rest and the last target where it stands now (the scene may have let the
    // player go elsewhere since the last update; the original's update reads its target live). **Coney's reading**:
    // the rest of the target (its gait, velocity) is the last update's.
    if (m_lastTarget) {
        FollowTarget target = *m_lastTarget;
        if (m_follow != nullptr) {
            const FollowPlace now = m_follow->targetPlace();
            target.feet = now.feet;
            target.heading = now.heading;
        }
        update(target, kStickRest, kStickRest, m_lastMesh, kSceneSettleSeconds);
    }
}

bool Cameras::startFailed(anim::Vec3 feet, const raycast::CollisionMesh* mesh, int yawStep) {
    if (m_failed) {
        return false;
    }
    // A blend under way is the destination's; the shot replaces whatever is current, with a cut.
    m_failed.emplace(feet, mesh, yawStep);
    m_beforeFailed = m_current;
    ++m_cuts;
    setCurrent(CameraRef{.kind = CameraKind::Failed, .handle = 0.0});
    return true;
}

void Cameras::shake(int level) { m_shake.start(level, m_follow != nullptr && m_follow->combatOn()); }

void Cameras::update(const FollowTarget& target, std::uint8_t rawRightX, std::uint8_t rawRightY,
                     const raycast::CollisionMesh* mesh, float seconds) {
    m_lastTarget = target;
    m_lastMesh = mesh;
    // The follow camera runs while it is current or a blend's destination; otherwise it only follows its target.
    if (m_follow != nullptr) {
        if (m_current.kind == CameraKind::Follow) {
            FollowTarget withSecondary = target;
            withSecondary.secondary = secondaryPoint();
            withSecondary.secondaryRange = m_secondaryRange;
            m_follow->update(withSecondary, rawRightX, rawRightY, mesh, seconds);
        } else {
            m_follow->observe(target);
        }
    }
    // The win camera orbits while it is shown; the path camera flies while it is current (`+0x33c`).
    if (m_win && m_current.kind == CameraKind::Win) {
        m_win->update(seconds);
    }
    if (m_path && m_current.kind == CameraKind::Path) {
        m_path->update(seconds, m_fired);
    }
    if (m_failed && m_current.kind == CameraKind::Failed) {
        m_failed->update(seconds);
    }
    // The rail, fixed and third-person cameras follow their targets while current.
    stepTracking(m_current, seconds);
    // A current locked camera keeps its listed humans inside the frame's sides.
    keepHumansInView(mesh);
    // The blend toward the destination's live view; at the end the destination becomes current directly.
    CameraView view = viewOf(m_current);
    if (m_blend) {
        view = m_blend->step(view, seconds);
        if (m_blend->done()) {
            setCurrent(m_current);
        }
    }
    // The shake, counted down with the characters' step; its offset only while switch 6 is on.
    m_shake.update(seconds, m_slowMotion.stepSeconds());
    if (enabled(kSwitchShakeView)) {
        view.position = anim::add(view.position, m_shake.offset());
        view.lookAt = anim::add(view.lookAt, m_shake.offset());
    }
    m_view = view;
}

} // namespace coney::camera
