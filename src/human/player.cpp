// SPDX-License-Identifier: GPL-3.0-or-later
#include "human/player.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <numbers>
#include <optional>
#include <string>
#include <utility>

#include "animation/anim_pose.h"
#include "camera/camera_lens.h"
#include "camera/camera_view.h"
#include "characters/character_list.h"
#include "characters/character_rig.h"
#include "combat/combat_tuning.h"
#include "combat/meters.h"
#include "combat/player_combat.h"
#include "human/fighter.h"
#include "human/locomotion.h"
#include "human/script_state.h"

namespace coney::human {

namespace {

// Whether the left stick points more than 157.5° from up (pulled back toward the camera), which keeps the auto-follow
// rules off (`+0x474`, docs/research/camera-follow.md#heading).
bool stickPulledBack(float x, float y) {
    constexpr float kCosBehind = -0.92388F; // cos 157.5°
    const float length = std::hypot(x, y);
    return length > 0.0F && y / length < kCosBehind;
}

// What the follow camera needs of the human after its update: where it is and faces, its stored gait (which the
// auto-follow rules and the sprint zoom read, docs/research/camera-follow.md#heading), whether it is in the air, the
// stick, the nearest enemy's distance (none with no enemies), and for the combat camera whether a pad-controlled player
// holds L1 at a fight target and where that target will be in half a second
// (docs/research/camera-follow.md#combat-camera).
camera::FollowTarget followTargetOf(const Human& human, const Pad& pad, std::optional<float> nearestEnemy,
                                    bool padControlled) {
    // L1 held at the fight target (record flags 0x8 and 0x4), not the stance's own lock-on, which also locks without
    // it.
    const Combatant* lock = padControlled && pad.held(pad::kL1) ? human.fighter().target() : nullptr;
    // **Coney's reading** of the state flags the aim point reads (docs/research/camera-follow.md#aim-point): holding a
    // victim in a grab's pair is grabbing (`0xc0`); holding one with no pair (a tackle), lying under a tackle or on the
    // ground, arrested or knocked out is down (`0xe2c00`).
    const Fighter& fighter = human.fighter();
    const bool holding = fighter.held() != nullptr;
    const bool grabbing = holding && fighter.pairStage() != PairStage::None;
    const TargetState lying = human.state();
    const bool down = (holding && !grabbing) || lying == TargetState::Mounted || lying == TargetState::Grounded ||
                      human.script().arrested || human.script().knockedOut;
    // Counts for the cameras: not dying or dead, knocked out, tackled or cuffed (**Coney's reading**: arrested; the
    // upgrade and key that let a cuffed player count are not built). A fall that begins down or limp is a long fall.
    const bool counts = !human.fighter().health().depleted() && !human.script().knockedOut &&
                        lying != TargetState::Mounted && !human.script().arrested;
    const bool longFall = human.airborne() && (!counts || lying == TargetState::Grounded);
    std::optional<anim::Vec3> enemy;
    if (lock != nullptr) {
        enemy = anim::add(lock->position(), anim::scale(lock->velocity(), 0.5F));
    }
    return camera::FollowTarget{.feet = human.position(),
                                .heading = human.heading(),
                                .gait = static_cast<std::uint8_t>(human.gait()),
                                .airborne = human.airborne(),
                                .stickBack = stickPulledBack(pad.leftX(), pad.leftY()),
                                .nearestEnemy = nearestEnemy,
                                .lockOn = lock != nullptr,
                                .lockHeld = padControlled && pad.held(pad::kL1),
                                .enemy = enemy,
                                .secondary = std::nullopt,
                                .secondaryRange = 0.0F,
                                .bodyPoint = human.bodyPoint(),
                                .grabbing = grabbing,
                                .down = down,
                                .velocity = human.velocity(),
                                .walkSpeed = human.speeds().walk,
                                .runSpeed = human.speeds().run,
                                .sprintSpeed = human.speeds().sprint,
                                .stickOwned = padControlled,
                                .counts = counts,
                                .longFall = longFall};
}

// How far trigger `button` is pulled, 0 to 1: its pressure, or a full pull for a held button that reports none (a
// script's or a digital pad's). A pressure under a few counts is a trigger at rest.
float triggerPull(const Pad& pad, pad::Pressure which, std::uint16_t button) {
    constexpr std::uint8_t kRestPressure = 8;
    const std::uint8_t pressure = pad.pressure().at(static_cast<std::size_t>(which));
    if (pressure >= kRestPressure) {
        return static_cast<float>(pressure) / 255.0F;
    }
    return pad.held(button) ? 1.0F : 0.0F;
}

} // namespace

Flight noclipFlight(const Pad& pad) {
    const float scale = pad.held(pad::kR1) ? kNoclipSpeed * kNoclipFastFactor : kNoclipSpeed;
    const float rise = triggerPull(pad, pad::Pressure::R2, pad::kR2) - triggerPull(pad, pad::Pressure::L2, pad::kL2);
    return Flight{.speed = scale, .climb = rise * scale};
}

std::optional<PlayerStart> researchedPlayerStart(std::string_view level) {
    if (level == "level99") {
        return PlayerStart{.position = anim::Vec3{-284.4F, 120.4F, 0.3F}, .headingDegrees = 0.0F};
    }
    return std::nullopt;
}

// Loads a character by model name through the Character List.
// @coney-only Coney's loader of a player's resources
std::expected<std::unique_ptr<PlayerCharacter>, Error>
PlayerCharacter::load(const io::Wad& wad, const chunk::ChunkHandlerTable& table, std::string_view name) {
    // The character's own resources, through the Character List.
    auto list = characters::loadCharacterList(wad);
    if (!list) {
        return std::unexpected(std::move(list.error()));
    }
    auto assets = characters::loadCharacterAssets(wad, *list, table, name);
    if (!assets) {
        return std::unexpected(std::move(assets.error()));
    }
    return finishLoad(wad, table, std::move(*assets), name);
}

// Loads the character at a list index, as a snapshot names it.
// @coney-only network play; the original has none
std::expected<std::unique_ptr<PlayerCharacter>, Error> PlayerCharacter::loadAt(const io::Wad& wad,
                                                                               const chunk::ChunkHandlerTable& table,
                                                                               const characters::CharacterList& list,
                                                                               std::size_t index) {
    auto assets = characters::loadCharacterAssetsAt(wad, list, table, index);
    if (!assets) {
        return std::unexpected(std::move(assets.error()));
    }
    return finishLoad(wad, table, std::move(*assets), std::format("character {}", index));
}

// The part of a load both ways share, once the character's resources are found.
// @coney-only Coney's loader of a player's resources
std::expected<std::unique_ptr<PlayerCharacter>, Error>
PlayerCharacter::finishLoad(const io::Wad& wad, const chunk::ChunkHandlerTable& table,
                            characters::CharacterAssets assets, std::string_view label) {
    // The generic clips that stand in for the default anim table.
    const std::string genericName = std::format("{}", characters::kGenericAnimDataHash);
    auto genericEntry = wad.lookup(genericName);
    if (!genericEntry) {
        return fail(ErrorCode::NotFound, std::format("the generic character data {} is not on the disc", genericName));
    }
    auto generic = characters::loadCharacterData(wad, **genericEntry, table);
    if (!generic) {
        return std::unexpected(std::move(generic.error()));
    }
    // The Anim Range List the character's moves take their damage and reach from.
    auto ranges = combat::AnimRangeList::parse(assets.data.rangeList());
    if (!ranges) {
        return std::unexpected(std::move(ranges.error()));
    }
    std::unique_ptr<PlayerCharacter> character(
        new PlayerCharacter(std::move(assets), std::move(*generic), std::move(*ranges)));
    if (const std::size_t missing = HumanAnimator::clipsMissing(character->m_anims, AnimSlots::player());
        missing != 0) {
        return fail(ErrorCode::NotFound, std::format("{}: {} locomotion clips missing", label, missing));
    }
    return character;
}

std::unique_ptr<PlayerCharacter> PlayerCharacter::fromParts(characters::CharacterAssets assets,
                                                            characters::CharacterData generic,
                                                            combat::AnimRangeList ranges) {
    return std::unique_ptr<PlayerCharacter>(
        new PlayerCharacter(std::move(assets), std::move(generic), std::move(ranges)));
}

PlayerCharacter::PlayerCharacter(characters::CharacterAssets assets, characters::CharacterData generic,
                                 combat::AnimRangeList ranges)
    : m_assets(std::move(assets)), m_generic(std::move(generic)), m_anims(m_assets.data, &m_generic),
      m_skeleton(characters::characterSkeleton(m_assets.model)), m_ranges(std::move(ranges)) {}

PlayerClass playerClassOf(const characters::CharacterTypes& types, int type) {
    std::optional<characters::PlayerTraits> traits = types.playerTraitsOf(type);
    if (!traits) {
        return {};
    }
    return PlayerClass{.damage = std::move(traits->damage),
                       .damagePercent = traits->damagePercent,
                       .powerClass = traits->powerClass,
                       .health = traits->health,
                       .rage = traits->rage};
}

void takeMetersOf(Human& player, const Human& chosen, int healthPercent) {
    // The health and its maximum scaled in single precision and rounded, as Human_MakePlayer writes record +0x144 and
    // +0x146.
    const auto scaled = [healthPercent](int value) {
        if (healthPercent <= 0) {
            return value;
        }
        const float factor = static_cast<float>(healthPercent) * 0.01F;
        // The original adds 0.5 to the float product and truncates (cvt.w.s). A health is never negative, so that
        // truncation is std::floor of the same float sum. std::lround would round the product itself and differ
        // where the float sum rounds up (0.49999997F + 0.5F is 1.0F).
        return static_cast<int>(std::floor((static_cast<float>(value) * factor) + 0.5F));
    };
    const combat::Health& own = chosen.health();
    player.fighter().health() = combat::Health(scaled(own.value()), std::max(scaled(own.maximum()), 1));
    // The power (+0x148) and the stamina (+0x14a) at their maximums; the rage is the human's own.
    combat::PowerMeter& power = player.fighter().combat().power();
    power.set(power.maximum());
    player.fillStamina();
    player.fighter().combat().rage().set(chosen.fighter().combat().rage().value());
}

void makePlayerOf(Human& player, const Human& chosen, int healthPercent) {
    // Fresh first, so nothing of the old body's fight carries over; then the chosen human's meters over the settle's.
    player.settle();
    takeMetersOf(player, chosen, healthPercent);
}

FighterProfile playerProfileOf(const PlayerClass& playerClass) {
    FighterProfile profile;
    profile.player = true;
    profile.powerClass = playerClass.powerClass.value_or(combat::kPlayerPowerClass);
    profile.health = playerClass.health;
    profile.rage = playerClass.rage.value_or(combat::kPlayerRageClass);
    return profile;
}

Player::Player(const PlayerCharacter& character, const raycast::CollisionMesh* mesh, const PlayerStart& start,
               const PlayerClass& playerClass)
    : m_start(start), m_human(character.anims(), AnimSlots::player(), anim::referenceRotations(), kPlayerBodyScale,
                              &character.ranges(), playerClass.damage, playerClass.damagePercent),
      m_camera(start.position, 0.0F) {
    m_human.setFighterProfile(playerProfileOf(playerClass));
    m_human.setSkeleton(&character.skeleton());
    m_humans.add(m_human, true);
    m_human.spawn(mesh, start.position, start.headingDegrees);
    m_camera = camera::FollowCamera(m_human.position(), m_human.heading());
    // The camera reads where the driven human stands whenever it places itself, as the original's reads its target.
    m_camera.setTargetSource(
        [this] { return camera::FollowPlace{.feet = m_driven->position(), .heading = m_driven->heading()}; });
    m_current = capture();
    m_previous = m_current;
}

void Player::changeCharacter(const PlayerCharacter& character, const raycast::CollisionMesh* mesh,
                             const PlayerClass& playerClass) {
    // The constructor's profile: the player's own where the class gives nothing.
    const FighterProfile profile = playerProfileOf(playerClass);
    const anim::Vec3 feet = m_human.position();
    const float headingDegrees = m_human.heading() * 180.0F / std::numbers::pi_v<float>;
    m_human.changeCharacter(character.anims(), &character.ranges(), playerClass.damage, playerClass.damagePercent,
                            profile);
    m_human.setSkeleton(&character.skeleton());
    m_human.spawn(mesh, feet, headingDegrees);
    m_current = capture();
    m_previous = m_current;
}

void Player::teleport(const raycast::CollisionMesh* mesh, const PlayerStart& start) {
    // TeleportToFlag's two steps (Object_TeleportToFlag): the placement (Human_SetTransform), then the motion reset
    // (Human_ResetMotion). Neither touches the camera: it follows by its own rules (FollowCamera::update()).
    m_driven->place(mesh, start.position, start.headingDegrees);
    m_driven->resetMotion();
}

void Player::place(const raycast::CollisionMesh* mesh, const PlayerStart& start) {
    // Teleport's one step (Object_Teleport): the placement, with no motion reset after it and no camera call.
    m_driven->place(mesh, start.position, start.headingDegrees);
}

void Player::standAt(const raycast::CollisionMesh* mesh, const PlayerStart& start) {
    // The walk there leaves him settled and the camera behind him: a debug tool's jump, not a script's teleport.
    m_driven->settle();
    teleport(mesh, start);
    resetCamera();
}

void Player::resetCamera() {
    // CameraReset, so what the scripts set on the camera (its configuration, the stick switch, the zoom) stays.
    m_camera.reset();
    // A jump, not a move: both snapshots hold the new state, so a render does not blend across it.
    m_current = capture();
    m_previous = m_current;
}

void Player::placeCamera(float distance, float viewHeading) {
    m_camera.place(m_driven->position(), distance, viewHeading);
    m_current = capture();
    m_previous = m_current;
}

PlayerSnapshot Player::capture() const {
    PlayerSnapshot snapshot{.feet = m_human.position(),
                            .heading = m_human.heading(),
                            .lean = m_human.lean(),
                            .pose = m_human.pose(),
                            .cameraEye = m_camera.position(),
                            .cameraTarget = m_camera.aimPoint(),
                            .fieldOfView = m_camera.fieldOfView(),
                            .nearClip = m_camera.nearClip(),
                            .farClip = camera::kPlayerCameraLens.farClip};
    // With the manager, its current view: the target on the view direction, so a blend's slerped orientation shows.
    if (m_cameras != nullptr) {
        const camera::CameraView& view = m_cameras->view();
        const float ahead = std::max(anim::distance(view.position, view.lookAt), 1.0F);
        snapshot.cameraEye = view.position;
        snapshot.cameraTarget = anim::add(view.position, anim::scale(camera::viewForward(view), ahead));
        snapshot.cameraUp = camera::viewUp(view);
        snapshot.cameraCuts = m_cameras->cuts();
        snapshot.fieldOfView = view.fieldOfView;
        snapshot.nearClip = view.nearClip;
        snapshot.farClip = view.farClip;
    }
    return snapshot;
}

Player::~Player() {
    // Only the follow camera is handed back. No snapshot is taken (setCameras() would take one): nobody reads it, and
    // the pose it samples may be a clip another character owns (the attacker's side of a paired move), which the play
    // mode may have freed before its player.
    if (m_cameras != nullptr) {
        m_cameras->attachFollow(nullptr);
    }
}

std::optional<anim::Vec3> Player::followForward() const {
    if (m_cameras == nullptr) {
        return m_camera.forward();
    }
    if (m_cameras->current().kind != camera::CameraKind::Follow) {
        return std::nullopt;
    }
    return camera::viewForward(m_cameras->view());
}

void Player::setCameras(camera::Cameras* cameras) {
    if (m_cameras != nullptr) {
        m_cameras->attachFollow(nullptr);
    }
    m_cameras = cameras;
    if (m_cameras != nullptr) {
        m_cameras->attachFollow(&m_camera);
    }
    // What the characters' step asks before it makes a knocked-out human dead or takes a dead one away: whether a
    // player's camera sees him (Cameras_CanSeePointExcept). Without the manager no camera sees him.
    if (m_cameras != nullptr) {
        m_humans.setSees([cameras](anim::Vec3 point, float radius, float range) {
            return cameras->seesPoint(point, radius, range);
        });
    } else {
        m_humans.setSees({});
    }
    m_current = capture();
    m_previous = m_current;
}

PlayerSnapshot interpolate(const PlayerSnapshot& previous, const PlayerSnapshot& current, float alpha) {
    // The ends exactly, which a blend at 0 or 1 would only round to.
    if (alpha >= 1.0F) {
        return current;
    }
    if (alpha <= 0.0F) {
        return previous;
    }
    // Across a cut the camera jumps, as the original's does.
    const PlayerSnapshot& from = previous.cameraCuts == current.cameraCuts ? previous : current;
    return PlayerSnapshot{.feet = anim::lerp(previous.feet, current.feet, alpha),
                          .heading =
                              wrapAngle(previous.heading + wrapAngle(current.heading - previous.heading) * alpha),
                          .lean = previous.lean + (current.lean - previous.lean) * alpha,
                          .pose = anim::blendPoses(previous.pose, current.pose, alpha),
                          .cameraEye = anim::lerp(from.cameraEye, current.cameraEye, alpha),
                          .cameraTarget = anim::lerp(from.cameraTarget, current.cameraTarget, alpha),
                          .cameraUp = anim::lerp(from.cameraUp, current.cameraUp, alpha),
                          .cameraCuts = current.cameraCuts,
                          .fieldOfView = current.fieldOfView,
                          .nearClip = current.nearClip,
                          .farClip = current.farClip};
}

void Player::setPadControlled(bool padControlled) {
    m_padControlled = padControlled;
    m_humans.setPadControlled(*m_driven, padControlled);
}

void Player::setNoclip(bool on) {
    m_noclip = on;
    // Off, the human stands where he is and the next update's physics drops him; on, he hovers until the pad flies him.
    m_driven->setFlight(on ? std::optional<Flight>(Flight{}) : std::nullopt);
}

void Player::drive(Human& human) {
    if (&human == m_driven) {
        return;
    }
    // The noclip goes with the pad: the human left behind drops, the new one flies.
    if (m_noclip) {
        m_driven->setFlight(std::nullopt);
        human.setFlight(Flight{});
    }
    // The human left behind keeps only what its brain writes; the new one takes the pad as it stands, with no
    // command history carried over.
    m_humans.setPadControlled(*m_driven, false);
    PlayerRecord left;
    left.cameraForward = m_driven->record().cameraForward;
    m_driven->record() = left;
    m_driven = &human;
    m_humans.setPadControlled(*m_driven, m_padControlled);
    m_matcher = combat::CommandMatcher{};
}

void Player::update(const Pad& pad, const raycast::CollisionMesh* mesh, std::span<Combatant* const> targets) {
    // The command for this sample (docs/research/combat/index.md#commands).
    // The buttons are matched even with the pad locked; a locked pad's human does not act on them (HuLockPad), and a
    // command disabled for it is kept pending, not acted on (EnableCommand). Both still reach the pad handler
    // (docs/references/bindings/input.md#padsethandlerex).
    // In the noclip the buttons fly him and nothing else: the matcher sees none, so no command starts or waits.
    const ScriptState& script = m_driven->script();
    const std::uint16_t padButtons = m_noclip ? std::uint16_t{0} : pad.buttons();
    const std::uint16_t buttons = script.padLocked ? std::uint16_t{0} : padButtons;
    const combat::CommandId matched =
        m_matcher.update(padButtons, m_tables, combat::combatTuning().historyHoldSamples, script.disabledCommands);
    const combat::CommandId command = script.padLocked ? combat::command::kNone : matched;
    const combat::CommandId padCommand = matched != combat::command::kNone ? matched : m_matcher.pending();
    // The pad into the human's per-player record, its stick turned by the camera as it stood after the last update;
    // L2 held asks for a sprint; triangle pressed (command 10) climbs or jumps
    // (docs/research/characters-locomotion.md#buttons). Then the characters' step, and the cameras last. Without the
    // pad the record keeps only the brain's move, which the brains write in the step.
    const anim::Vec3 cameraForward = m_cameras != nullptr ? camera::viewForward(m_cameras->view()) : m_camera.forward();
    if (m_noclip) {
        // The noclip: the stick and the camera fly him (Human::fly()), the triggers and R1 set the flight; no lock,
        // brain or button holds him.
        PlayerRecord flying;
        flying.stickX = pad.leftX();
        flying.stickY = pad.leftY();
        flying.cameraForward = cameraForward;
        m_driven->record() = flying;
        m_driven->setFlight(noclipFlight(pad));
    } else if (m_padControlled) {
        // A locked stick reads as centred (HuLockPadMovement); the buttons still act. In a throw's aim the stick turns
        // and pitches the aim instead (combat::ThrowAimState reads the pad itself).
        const bool stickFree = !script.movementLocked && !script.throwAiming;
        // The stick's frame: the pad's stick as its player's camera turned it in the pads update
        // (Pads::turnSticks()), handed over as the view that turns it so; a pad no camera turned (no player bound)
        // is turned by the camera's view direction.
        const anim::Vec3 stickView =
            pad.player() ? turnedStickView(pad.leftX(), pad.leftY(), pad.turnedX(), pad.turnedY(), cameraForward)
                         : cameraForward;
        m_driven->record() = PlayerRecord{.stickX = stickFree ? pad.leftX() : 0.0F,
                                          .stickY = stickFree ? pad.leftY() : 0.0F,
                                          .cameraForward = stickView,
                                          .sprintHeld = !script.padLocked && pad.held(pad::kL2),
                                          .actionPressed = !script.padLocked && pad.pressed(pad::kTriangle),
                                          .command = command,
                                          .climbToward = std::nullopt,
                                          .padCommand = padCommand,
                                          .buttons = buttons,
                                          .padDriven = false,
                                          .move = std::nullopt};
    } else {
        // Only the view and the brain's move survive; the pad's fields read as released.
        PlayerRecord idle;
        idle.cameraForward = cameraForward;
        idle.move = m_driven->record().move;
        m_driven->record() = idle;
    }
    // The characters' step: 1/30 s, or slow motion's share of it while a slow-motion event holds it.
    m_humans.update(mesh, targets, m_cameras != nullptr ? m_cameras->slowMotion().stepSeconds() : kStepSeconds);
    // The World page's gravity, where a debug tunable changed it (nothing at the original's).
    m_humans.pullByGravity(gravityTuning().gravity);
    // The step's shakes on player 1's camera (docs/research/camera/index.md#shake): a reaction to his hit, a reaction
    // of his own from strength 2, and his rage starting (level 1).
    if (m_cameras != nullptr) {
        for (const Human* human : m_humans.humans()) {
            const std::optional<ReactionShake>& shake = human->fighter().reactionShake();
            if (shake && (shake->attackerIsPlayer || (human == m_driven && shake->level >= 2))) {
                m_cameras->shake(shake->level);
            }
        }
        if (m_driven->fighter().rageStarted()) {
            m_cameras->shake(1);
        }
    }
    // What switched slow motion since the last update (docs/research/slow-motion.md#off), in the order they
    // come in the step: any human leaving normal mode ends it for every player; the player knocked out ends his; then
    // a slow-motion event his clip fired. Every human's notes are taken, so one not driven now keeps none for later.
    bool reset = false;
    bool ended = false;
    for (Human* human : m_humans.humans()) {
        reset = human->takeSlowMotionReset() || reset;
        const bool knockedOut = human->takeSlowMotionEnd();
        ended = ended || (knockedOut && human == m_driven);
    }
    if (m_cameras != nullptr) {
        if (reset) {
            m_cameras->slowMotion().reset();
        }
        if (ended) {
            m_cameras->slowMotion().event(camera::SlowMotion::kEventOff, 0);
        }
        // **Coney stand-in**: the original switches it only while the game has one player; Coney has one.
        if (const std::optional<std::uint16_t> event = m_driven->slowMotionEvent(); event) {
            m_cameras->slowMotion().event(*event, 0);
        }
    }
    if (m_driven->outOfWorld()) {
        // Put back, the camera reset behind him with its configuration kept.
        m_driven->putBack(mesh, m_start.position, m_start.headingDegrees);
        m_camera.observe(followTargetOf(*m_driven, pad, m_nearestEnemy, m_padControlled));
        m_camera.reset();
        ++m_respawns;
    }
    const auto& raw = pad.rawSticks(); // right x, right y, left x, left y
    const camera::FollowTarget after = followTargetOf(*m_driven, pad, m_nearestEnemy, m_padControlled);
    m_combatFraming = after.lockOn && !after.grabbing;
    if (m_cameras != nullptr) {
        m_cameras->update(after, raw[0], raw[1], mesh, kStepSeconds);
    } else {
        m_camera.update(after, raw[0], raw[1], mesh, kStepSeconds);
    }
    // What drawing will read: this step's state, and the last one's to interpolate from.
    m_previous = m_current;
    m_current = capture();
}

} // namespace coney::human
