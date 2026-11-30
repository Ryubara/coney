---
kind: topic
system: camera
owns:
  ranges: ["0x00124778-0x00134b90"]
---
# Camera: the follow camera

Verified against: `SLUS_212.15` (NTSC-U); runtime claims cite run records.

## Summary

The camera behind the player in normal play: how a level script creates it, what it is configured with, how it is made
current, and what its update does. It is a leash camera: it stays where it is until the player drags it, keeps a band of
distance from a point above his feet, swings toward his facing, pulls in while he sprints or fights, and keeps out of
the world. The right stick, its buttons and the head look are on [Right stick](camera-stick.md); the cameras it hands
over to, and the manager that makes it current, on [Camera](camera/index.md).

In one paragraph: there is one **`Cam_Follow`** object per player, a singleton made on first use. `level99.lua` creates
the follow camera with the `global.lua` helper `CameraCreateFollow("follow", player)`, which sets it up on the player
(`CamSetupFollow`) and configures it (`CfgFollowCamera`): distance 3 to 6.6 m (4.8 by default), a pitch of 13°, a 65°
field of view, a near plane of 0.1 and a look-at point 1.4 m above the player's feet. `CameraMakeActive` makes it
current with no blend. It is a leash camera: each update it keeps its look-at point on the player, is dragged back into
a band 0.5 m deep (3.0-3.5 m after `CfgFollowCamera`, which starts it at the minimum; 4.8-5.3 m from checkpoint 2, where
`CamSetFollowZoom(1)` moves it to the default, [Script calls](camera-levels.md#script-calls)) when the player moves
away, covers 22% of its wanted move per update, swings round toward the player's facing once the angle passes 22.5°
(seen in the street, not at checkpoint 1, [Runtime checks](#runtime-checks)), holds a 13° pitch, pulls in to 3.0-3.5 m
and lowers its pitch to 7° while the player sprints, turns with the right stick at 60-150°/s, and swings or pulls in
when the world is in the way, using ray casts and sphere pushes against the collision mesh. While the player holds a
lock-on in a fight it pulls in to 2.4-2.9 m and frames the enemy 27° off centre ([Combat camera](#combat-camera)). The
tutorial's cut-aways are locked cameras reached and left with 1 s blends ([Blends](camera/index.md#blends)).

## Map {#original-structure}

`Cam_Follow.cpp`, `0x00124778`-`0x00134b90` (inferred from the class order of
[Camera](camera/index.md#original-structure)), less the right stick, looking behind and the head look ([Right
stick](camera-stick.md)).

| Behaviour | Function | Section |
| --- | --- | --- |
| Set up and configure the camera | `0x0011bfa8` `Camera_SetupFollow`, `0x0011c0b8` `Cam_ConfigureFollow` | [Setting up](#setting-up) |
| Made current: the activation | `0x00125cc0` `Cam_Follow_Activate` | [Setting up](#setting-up) |
| `CameraReset`: behind the player | `0x00124d00` `Cam_Follow_Reset` | [Setting up](#setting-up) |
| The update | `0x0012ae58` `Cam_Follow_Update` | [The follow update](#update) |
| The look-at point | `0x00127d88` `Cam_Follow_LookAt` | [The follow update](#update) |
| The aim point the view faces | `0x00130990` `Cam_Follow_Collide` | [The aim point](#aim-point) |
| Auto-follow and auto-centre | `0x00129c78` `Cam_Follow_AutoFollow` | [Heading](#heading) |
| Keep a target in view | `0x0012e170` `Cam_Follow_KeepInView` | [Heading](#heading) |
| Pitch and its limits | `0x0012d4e8` `Cam_Follow_Pitch`, `0x001254f0` `Cam_Follow_StepZoom` | [Pitch](#pitch) |
| The sprint zoom | `0x00128cf0` `Cam_Follow_SprintZoom`, `0x0012aae0` `Cam_Follow_EaseBand` | [Sprint zoom](#sprint-zoom) |
| A ledge: show the drop | `0x0012da20` `Cam_Follow_ReactToLedge` | [Ledges](#ledge) |
| The height hold | `0x0012a7d8` `Cam_Follow_HeightProbe` | [Height hold](#height-hold) |
| Aiming a throw | `0x00128678` `Cam_Follow_AimView` | [Aiming](#aiming) |
| World collision | `0x00130990` `Cam_Follow_Collide` | [World collision](#collision) |
| The combat camera | `0x0012e9a8` `Cam_Follow_FrameEnemy` | [Combat camera](#combat-camera) |

### `Cam_Follow` (type 2) {#fn-follow}

`Cam_Follow.cpp`, `0x00124778`-`0x00134b90`; the behaviour is under [Behaviour](#setting-up). Confirmed (code).

## Data

### The follow camera object {#the-follow-camera-object}

0x480 bytes. Fields written by the constructor and `CfgFollowCamera`, confirmed (code); "runtime" values are from
`level99` with the player standing, after the tutorial script's own calls.

| Offset | Meaning | Constructor | `CfgFollowCamera` in `level99` (runtime) |
| --- | --- | --- | --- |
| `+0x180` | look-at point (target position + offset) | | player position + (0, 0, 1.4) |
| `+0x200` | the target's offset (set by `CamSetupFollow`) | | |
| `+0x1e0` / `+0x1f0` | the camera's position and orientation at the end of the last update (copied from `+0x10` / `+0x20`) | | |
| `+0x240` | the [aim point](#aim-point) the view faces | | look-at + 0.36 m along the facing, at the body's height |
| `+0x250` | the wanted position (after the leash and the rules that turn it) | | |
| `+0x260` | the held position: the wanted position after the lag and the hard band, before collision | | |
| `+0x270` | last update's look-at point | | |
| `+0x2b0` | the position the collision step returned on the last update ("allowed") | | |
| `+0x2e0` | the eased copy of the target's rotation the aim point leads along (35% per update) | | |
| `+0x210`-`+0x21c` | look-at offset from the target's feet | (0, 0, 1.4) | (0, 0, 1.4) |
| `+0x300` | minimum distance | 4 | 3 |
| `+0x304` | maximum distance | 9 | 6.6 |
| `+0x308` | default distance (also written to `+0x344` and `+0x32c`) | 6 | 4.8 |
| `+0x30c` (and `+0x3b4`) | pitch, radians | 15° | 0.2269 (13°) |
| `+0x310` (and `+0x394`) | field of view, degrees | 65 | 65 |
| `+0x32c` / `+0x330` | the leash band: default and default + min(0.5, max − min) (also `+0x344` / `+0x348`) | 6 / 6.5 | 3.0 / 3.5 at checkpoint 1; **4.8 / 5.3** in the street, and 3.0 / 3.5 while sprinting ([In the street](#street)) |
| `+0x320` / `+0x3fc` | handle of a human or object the camera keeps in view (`CamSetSecondary`) / its range | | |
| `+0x3cc` | the band's near edge saved by the [combat camera](#combat-camera) (0 for none) | | 0 |
| `+0x46f` | the combat camera is on | | 0; 1 with L1 held at a target |
| `+0x33c` / `+0x340` | the hard band: the leash band widened by max(5%, 0.2 m) and max(6%, 0.35 m) | | |
| `+0x34c` | the band's wanted near edge: `+0x32c` eases toward it ([Sprint zoom](#sprint-zoom)); −1 for none | | 3.0 while sprinting, else −1 |
| `+0x36c` | seconds the target has run or sprinted (zeroed when it stops on the ground) | | |
| `+0x3c8` | a band saved by another zoom (`0x00126558` / `0x00126878`, not the sprint); while it is set the sprint zoom leaves the band alone | 0 | 0 |
| `+0x3e0` / `+0x3e8` / `+0x3e4` | the sprint zoom's saved band near edge, zoom distance and target pitch (`+0x3e4` −FLT_MAX for none) | | 4.8 / 6.6 / 13° |
| `+0x448` | sprint zoom state: 0 off, 1 zoomed in, otherwise the game time (ms) at which to zoom back out | 0 | |
| `+0x45b` / `+0x45c` / `+0x45d` | `+0x45b`: the collision step's main ray was blocked this update; `+0x45c`: a sticky copy of it; `+0x45d`: a sticky "the view was blocked" latch. The latches hold until the player stops, and auto-follow stays off while they are set ([Heading](#heading)) | 0 | 0 in the street; 1 for the whole run at checkpoint 1 |
| `+0x466` / `+0x467` / `+0x468` | sprint zoom latched / armed for this sprint / enabled (`CamEnable(5, on)`) | | 0 / 0 / 1 |
| `+0x474` | auto-centre latch: cleared while the stick points more than 157.5° from up, set again when the target moves | | 1 |
| `+0x350` | heading target (a direction; −FLT_MAX for none) | | |
| `+0x354` | pitch override (−FLT_MAX for none), set only by aiming (`0x00128678`) and `TurnToMatrix` ([update step 16](#update)) | | |
| `+0x370` | hold timer of a reverse button shared with the zoom button (one per pad) ([buttons](camera-stick.md#buttons)) | | |
| `+0x47c` / `+0x3c0` | queued hand-over: the camera to make current when the timed move `+0x40c` ends, and the blend time (s); set by `TurnToMatrix` ([mini-game and mugging cameras](camera-minigame.md#mini-mug)) | 0 / 0 | |
| `+0x3d4` | target pitch saved by [ReactToLedge](#ledge) (−FLT_MAX for none) | | |
| `+0x35c` | band near edge saved while [looking behind](camera-stick.md#reverse) | | |
| `+0x455` / `+0x458` / `+0x459` | view pulled out behind / pad holding the reverse button (−1 for none) / drop the reverse hold ([looking behind](camera-stick.md#reverse)) | | |
| `+0x453`, `+0x220` / `+0x230`, `+0x324` | [height hold](#height-hold): on, the stored face's normal and point, the held height | | |
| `+0x464` / `+0x471` / `+0x479` | collision: wall push allowed (set with `+0x462` / `+0x463` by `0x0012fd20`) / a given-up turn found one side open / full-block turn latch (0, 1, 2, −1) ([collision](#collision)) | | |
| `+0x358` | right-stick yaw rate, rad/s | | |
| `+0x368` | stick hold timer: 0.334 s after any camera input | | |
| `+0x380` | recovered distance (eases 10% per update) | | |
| `+0x388` | position lag: share of the wanted move covered per update | 0.22 | |
| `+0x398` | scale of the height hold's 30% ease (1 normally; 0.25 after `0x00125888`) | | 1 |
| `+0x3ac` | an upper pitch limit | 50° | 30° at checkpoint 1; **40°** in the street (band 4.8-5.3) |
| `+0x3b0` | a lower pitch limit: `atan((1 − offset.z) / max)`, at least −20° | −20° | |
| `+0x3b8` | right-stick pitch rate, rad/s | | |
| `+0x400` | zoom step: the preset the zoom button goes to **next** (the default while the band is at the minimum, the maximum while it is at the default, the minimum while it is at the maximum) | 6.5 | 4.8 at checkpoint 1; 6.6 from checkpoint 2 |
| `+0x40c` | timed-move timer, seconds (heading target, pitch override, and the sprint zoom's 0.5 s) | | |
| `+0x434` / `+0x438` | side factors capping the stick yaw: 1, or −1 on the side of a wall push ([right stick](camera-stick.md#right-stick)) | | |
| `+0x444` | number of targets | | |
| `+0x418` | the [aim point](#aim-point)'s lag, worked out each update from 0.06 | 0.06 | 0.061 standing, 0.14-0.16 running |
| `+0x440` | the current distance | | 1.85 standing (runtime) |
| slot `+0x1a4` | near plane | 0.1 | 0.1 |
| `0x005148a0` (global) | slow-motion factor | | 0.2 |

The far clip is 115 for this camera ([The streamed world](world.md#player-camera)).

### `level99`'s values {#level99-values}

`CameraCreateFollow` (`global.lua:f15`) passes the `global.lua` constants its main chunk sets
([Scripts](scripting.md#cameras-from-lua)): minimum 3, maximum 6.6, default 4.8, pitch 13°, field of view 65, near plane
0.1, offset (0, 0, 1.4), slow motion 0.2. Confirmed (code) at `global.lua:f15`; an old PCSX2 read found them in the
object above ([How this was checked](#checked-follow)).

## Behaviour

### Setting up {#setting-up}

1. `CamSetupFollow(name, target)` (`0x0011bfa8`): get the player's `Cam_Follow`, store the target (slot `+0x1bc`), place
   the camera at the target's position plus the offset at `+0x200`, call `0x00124f38(180, -1)` (a reset of its heading
   and state, inferred from its arguments, a heading of 180° and −1) and return the camera's handle. Confirmed (code).
2. `CfgFollowCamera(min, max, default, pitchDegrees, fov, near, {offset}, slowmo)` (`0x0011c0b8`, player 0's follow
   camera only): the three distance setters (each clamps against the others; the default also sets the band to
   default .. default + min(0.5, max − min); the maximum recomputes the lower pitch limit `+0x3b0`), the pitch as both
   the configured and the target pitch, the field of view as both the configured and the wanted one, then
   `0x00125888`: the view is turned to the pitch at once and the field of view eases to the new value over 1 s
   (`+0x39c` = the difference per second). Then the offset (`+0x210`), the near plane (slot `+0x1a4`) and the
   slow-motion factor `0x005148a0`. **Last, with one player camera, the band is moved to the minimum** (3.0-3.5 m) and
   the zoom step to the default, exactly as `CamSetFollowZoom(0)` ([Script calls](camera-levels.md#script-calls)); with
   two, as `CamSetFollowZoom(1)`. Confirmed (code).
3. `CameraMakeActive(camera, seconds, ...)` (`0x0011b770` → `0x0011ee08`): with 0 seconds the camera becomes current
   at once; otherwise the blend camera (type 5, `0x0011fac8`) runs between the old and the new one
   ([Blends](camera/index.md#blends)). `CameraReset` (`0x00365a10`) then calls the camera's slot `+0x13c`. Confirmed
   (code).
4. **Activation** (slot `+0x144`, `0x00125cc0`, whenever the follow camera becomes current directly, including at the
   end of a blend): it updates the glass tasks and lays out the views, then runs the activation step `0x00125e50`. That
   step gathers the targets and snaps the look-at point onto **where the target stands now** (no ease,
   `Cam_Follow_RefreshLookAt` `0x00127d48`), so a camera made current right after a teleport looks at the new place;
   sets the **field of view to the wanted one at once** (slot `+0x194`, `ICamera_SetFov`, with `+0x394`); clears the
   wanted near edge `+0x34c` (−1); and keeps the camera's direction from the look-at point but puts it at its distance
   clamped to the band. Then, with fewer than two player cameras (`0x0050b19c`), a camera whose player index (slot
   `+0x27c`, inferred from its comparison with that count) is not below their count is reset (`0x00124d00`) and only
   then gets its hard band `+0x33c`/`+0x340` from `+0x334`/`+0x338`, so player 1's camera with one player camera keeps
   its hard band; with two player cameras the lost test (one target and more than 1.3 × the maximum distance across the
   ground, or more than 30 m in height) resets it. Last, the recovered distance `+0x380` is set to the band's near edge.
   Confirmed (code) at `0x00125cc0` and `0x00125e50`.

**`CameraReset` on the follow camera** (`0x00124d00(camera, 1)`), confirmed (code): `0x00124f38(180, −1)` places the
camera **behind the target** (heading 180° from its facing, inferred from `0x001250a8`) at a distance picked from the
current one clamped to the band: the minimum when it is at most halfway from the minimum to the default (zoom step then
the default), the default when at most halfway from the default to the maximum (zoom step the maximum), else the maximum
− 0.5 (zoom step the minimum); then the previous look-at points are set to the current one, the wanted near edge
cleared, **the target pitch set back to the configured pitch** (13°) and reached at once, the wanted field of view set
back to the configured one (over 1 s). It moves the band to that distance (`0x00124f38` passes 1 as `0x001250a8`'s last
argument, which sets `+0x32c` to it and `+0x330` to it + min(0.5, max − min); this page said before that it did not move
the band). Last, it turns the camera to look from its new position at the look-at point (`Mat_LookAt` `0x00337028`, then
`Mat_ToQuat` `0x003365c8`) and copies the position and orientation into the last update's camera (`+0x1e0`). **It casts
no ray**: its only callees are `0x00124f38`, `Cam_Follow_ArmSplitTimers`, `Cam_Follow_GetViewPitch`, `Cam_Follow_Pitch`,
`Mat_LookAt`, `Mat_ToQuat` and `Quat_AxisX`/`Quat_AxisY`, and the camera's position and orientation slots (`+0x1bc`,
`+0x1c4` of the vtable `0x00535d50`) are bare stores into `+0x10` and `+0x20` (one `lq`, one `sq`; Ghidra has no
function there). Confirmed (code) at `0x00124d00`. So a camera reset into a wall stays there until the next update's
[collision step](#collision) (`0x00130990`) moves it, inferred. For a follow camera the other player's follow camera is
reset too. The placement reads the target where it stands at that moment: `Cam_Follow_PlaceAtHeading` first gathers the
targets and snaps the look-at point onto the target's transform (`Cam_Follow_RefreshLookAt` `0x00127d48`), and its
heading is the target's facing then, so a `CameraReset` right after a teleport goes behind the new place. Confirmed
(code). The distance it starts from is the held position's (`+0x260`) from the look-at point before that snap.

### The follow update {#update}

`0x0012ae58` runs once per character step (30 Hz; it stores its `dt` argument at `+0x1a0`, where the heading rules read
it) for each follow camera. It is a **leash camera**: the camera does not sit at a fixed spot behind the player but
stays where it is until the player drags it, and a few separate rules turn it. The steps below are **in the order the
code runs them** (`0x0012ae58`-`0x0012d3a0`); confirmed (code) at the cited addresses unless marked. Angles are given
in degrees, the code holds radians. "One target" means one human in the camera's target list (`+0x444` = 1), the
single-player case.

1. **Targets and states.** The target list is gathered (`0x001282a0`); with one target the update reads, for the
   steps below, whether the player is idle, walking, running or sprinting (the run timer `+0x36c` grows by `dt` while
   he runs or sprints), whether he is tagging, in a fight stance, or hidden in shadow, and sets the **aiming** flag
   `+0x454` while his control function is the throw-aim one (`Human_MoveThrowAim`) with his `+0x256` set and none of
   state flags `0x1c00000000`. Two factors passed to the collision step are 2.0 and 0.25 (1.9 and 0.3 × scale with a
   target: a probe height and a sphere-radius factor, inferred from how the collision step uses them).
2. **Right stick and buttons** (`0x00129050`, [below](camera-stick.md#right-stick)): yaw rate `+0x358`, pitch rate
   `+0x3b8`, the zoom, centre and reverse buttons, and the head-look angles of step 17. Confirmed (code).
3. **Bookkeeping.** `+0x46e` = the player is in a fight stance that counts for the camera; the sprint-zoom latches
   ([Sprint zoom](#sprint-zoom)); and the **saved pitch** `+0x3d4` (kept by [ReactToLedge](#ledge)) is put back into the
   target pitch `+0x3b4` once the player no longer has state flag `0x1800000000` (falling or a long fall,
   [Characters](characters/index.md)): after he lands.
4. **Previous look-at** (`+0x180` copied to `+0x270`), then the band eases toward a wanted near edge (`0x0012aae0`,
   the [sprint zoom](#sprint-zoom)) and the stick hold timer `+0x368` counts down by `dt`. Confirmed (code).
5. **Look-at point** (`+0x180`, `0x00127d88`, called with 0 from the update at `0x0012b740`): the target's position
   plus the offset (runtime: feet + 1.4 m). The offset itself eases toward its wanted value by 15% per update
   (`+0x200` toward `+0x210`). Unless the target is jumping or falling (`0x00227f90`), the look-at point's move this
   update is **limited by its length** `d` (in 3D, from the previous look-at point `+0x270`): above 0.8 m it moves
   20% of the way; from 0.4 to 0.8 m it moves `1 − 2 × (d − 0.4)` of the way (100% at 0.4 m, 20% at 0.8 m); below
   0.4 m all of it. So a climb's rise of 1.3-2.6 m is followed at 20% an update until 0.8 m is left, then in two more
   updates, and a jump is followed directly. **While the player is hidden in shadow** (record flag `0x200000`, tested
   by `0x00228168`, set by `Brain_SetHiddenInShadow` `0x0028ee88` → `0x0022ff88`) and not running or sprinting, with
   one target, the look-at height is instead set straight to feet + 1.75 − 0.1 = **1.65 m** (no ease;
   `0x0012b3fc`-`0x0012b7e0`). While aiming the look-at point is the player's aim origin (player record `+0x5750`).
   `level99` has no hiding spot on its path (inferred from its scripts, which make none).
6. **Field of view** eases toward `+0x394` at `+0x39c` degrees per second, at most 7.5, or over the timed move's
   remaining time `+0x40c` when one runs (then `|fov − wanted| / +0x40c` per second).
7. **Reset when lost** (only with one player camera, `0x0050b19c` = 1): when the held position `+0x260` of the last
   update is more than **1.3 × the maximum distance** `+0x304` from the look-at point **across the ground** (x and y
   only; the squares are compared with 1.69 × max², and only with one target), or the camera (its position at
   `+0x10`) is more than **30 m** above or below it, `0x00124d00` puts the camera behind the player as `CameraReset`
   does, with its pitch and field of view step when the target is a player (its byte `+0x1b0` is not −1).
   Confirmed (code) at `0x0012b918`-`0x0012b9c8` and `0x0012aff0`-`0x0012b014`.
8. **Look-behind** (`0x001298c0`, [below](camera-stick.md#reverse)) while the reverse button is held, and on the update
   it is let go. Confirmed (code).
9. **Framing rules**, only while the stick has been still for 0.334 s (`+0x368` = 0) and the view is not pulled out
   behind (`+0x455` = 0), or while a hand-over is queued (`+0x47c`): the [combat camera](#combat-camera) (player 1
   with the lock-on button, `0x0012e9a8`), else [keep in view](#combat-camera) of the fight target (0.4) or of a
   secondary target (`+0x320`, 0.25); a queued **heading from `+0x43c`** (`+0x462`: the heading target `+0x350` =
   `+0x43c` with a 0.1 s timer, and the band moved to the default distance when it was at the minimum); then
   **auto-follow** (`0x00129c78`, [Heading](#heading)) when nothing above framed the player. Confirmed (code).
10. **Leash** to the distance band `+0x32c`-`+0x330`: when the distance from the wanted position to the look-at point
    leaves the band, the wanted position is moved along that line back to the nearer edge. `level99`'s band is
    3.0-3.5 m at checkpoint 1 and 4.8-5.3 m in the street.
11. **Pitch toward its target** `+0x3b4`, skipped in the height hold: the wanted position's pitch about the look-at
    point is measured (`0x0012d908`, from the unit direction look-at point to wanted position, negative below) and
    `0x0012d4e8` turns the wanted position about the look-at point by the **whole** difference to the target, the
    new pitch kept within [`+0x3b0`, `+0x3ac`] (the call at `0x0012beac`). So the pitch is put back every update, not
    eased: a leash pull along a steep line (a [long fall](#long-fall)) does not carry the wanted position up. See
    [Pitch](#pitch). Confirmed (code).
12. **Height hold** `+0x453` ([below](#height-hold)): the probe `0x0012a7d8` enters or leaves it; while it is set the
    wanted position's height moves 30% (close zoom), 40.5% (default) or 48% (far) of the way per update toward the
    look-at height plus the height it held (`+0x378` + `+0x324`), times `+0x398` (1, or 0.25 after `0x00125888`).
    `0x00125588` reads the zoom level from the zoom step `+0x400` (with one player camera: 2 far when `+0x400` ≤ the
    minimum, 1 default when `+0x400` > the default, else 0 close). Confirmed (code) at `0x0012c0c0`-`0x0012c14c`.
13. **Aiming** ([below](#aiming)): while `+0x454` is set, `0x00128678` sets the heading target, the pitch limits and a
    pitch override every update. On the first update after aiming ends the wanted near edge `+0x34c` goes back to the
    distance saved in `+0x3cc`, the lower pitch limit to max(−20°, an angle of (1 − offset z) / maximum distance,
    `0x004b8d30`, inferred from its ratio argument to be an arcsine), the target pitch into the limits, and the timer
    `+0x40c` to at least 0.35 s.
14. **Placed heading** `+0x3f0` (inferred from what this step does with it: a scene's hand-back): with one target, no
    stick turn this update and `+0x3f0` set (with `+0x465`, only while the player runs), `0x001250a8` puts the camera at
    that heading round the look-at point at the far edge of the band, every update.
15. **Heading target** `+0x350` (the centre button, [ReactToLedge](#ledge), aiming, `TurnToMatrix`, `+0x43c`): when
    set, the camera yaws about the look-at point by the angle `a` between its horizontal forward and the target
    heading, or by `a × dt / +0x40c` when the timer runs and that is smaller, toward it; the target (and `+0x43c`) is
    cleared once `a` is within **0.1°** (`0x3ae4c389` is 0.1° in radians, passed to the cosine). **Without a heading
    target** the right stick's yaw rate turns the camera by `+0x358 × dt` (`0x0012d3b8`) and the rate is cleared. So
    a heading target overrides the right stick. Confirmed (code).
16. **Pitch** ([Pitch](#pitch)): the sprint zoom (`0x00128cf0`) when its latch is due; then, **with a stick pitch
    rate**, the target pitch moves by `+0x3b8 × dt` within the limits (with the slope flag `+0x460` = 1, also kept on
    the side of `+0x3a4` that its sign gives) and the camera pitches by `rate × dt`; **without one**, a **pitch
    override** `+0x354` (when above −FLT_MAX) is reached: with the timer `+0x40c` = 0 at once (when not aiming) or at
    **10°/s** (when aiming, cleared within 0.001°), with the timer by `(override − pitch) × dt / +0x40c`; the target
    pitch follows the camera's pitch meanwhile. With neither, outside the height hold, the pitch returns to its
    target at most **85°/s** (`1.4835` rad/s). Confirmed (code).
17. **Head look** (`0x00128b20`, [below](camera-stick.md#head-look)) while the stick gave a head angle, with one target,
    the player idle and not in a fight stance. Confirmed (code).
18. **Position lag**, only when there is no heading target and `+0x46b` (set by `PlaceBehind`) is clear, and not while
    the reverse button is held unless the view is pulled out: `wanted = held + (wanted − held) × +0x388`, with `held`
    the position `+0x260` of the last update. `+0x388` is 0.22 normally (0.27 after a blocked collision, chosen by the
    [collision step](#collision) of the previous update), **0.8 while aiming**, and **0.05** while the player is in a
    task of type 11 (inferred from the near-still lag it gets: a grapple) with no other input. When the move is under
    10⁻⁵ m but the stick pitches the camera, only the height moves, by max(`+0x388`, 0.35).
19. **Hard band**: the wanted position is then kept between `+0x33c` and `+0x340` from the look-at point: the leash
    band widened by max(5% of the near edge, 0.2 m) and max(6% of the far edge, 0.35 m); when they shrink they ease
    back by 1% per update. In a task of type 11 the band is the leash band × 0.85 and × 1.2; on the first update the
    player has state flag `0x1000000000` (a long fall) the far edge becomes min(2 × far, 1.1 × the maximum
    distance) and the near edge max(itself, 0.85 × near). The result is the **held position** `+0x260`.
20. **Tilt over camera obstacles** (`0x0012ec50`), then **world collision** (`0x00130990`, [below](#collision)), which
    also moves the [aim point](#aim-point) `+0x240`; the camera is placed (vtable slot `+0x1bc`) at the position it
    returns, that position and the orientation are copied to `+0x1e0` / `+0x1f0` (the camera of the last update,
    which the next update's collision step reads), the shake is applied (`0x00121298`), and the camera is turned to
    face the **aim point** `+0x240` with `Mat_LookAt` (`0x00337028`), not the look-at point. `Mat_LookAt` fails only
    when the eye and the aim point are within 0.005 m; the position is then put back and the orientation kept. There
    is no line-of-sight test here. Then the roll eases (`0x0012ac58`) and the view frustum is rebuilt. Confirmed (code).
21. **Timers**: `+0x40c` counts down by `dt`; at 0 the timed move ends (`+0x475` and `+0x43c` cleared) and a queued
    **hand-over** runs: when `+0x47c` holds a camera, `Camera_MakeActive` (`0x0011ee08`) makes it current for this
    camera's player, blending over `+0x3c0` seconds, and both are cleared (`0x0012d07c`-`0x0012d0c4`, confirmed (code);
    see [Mini-game and mugging cameras](camera-minigame.md#mini-mug)). `+0x410` and `+0x414` count down. A fade timer
    `+0x424` sets the alpha byte `+0x1b4` of the two objects at `0x005fdeb8` and `0x005fdebc` to `min(10 × t, 1) × 225`
    (inferred from the objects it writes: the player models fading when the camera is close). `+0x46b` and `+0x469` are
    cleared.

### The aim point {#aim-point}

The view does not face the look-at point: it faces an **aim point** `+0x240` that leads the player a little along his
facing and rises and falls with his body, eased twice. The collision step moves it each update (`0x00130990`, at
`0x00133320`-`0x00134290`); confirmed (code) there.
With one target that is a player (with any other target, only a 1.0 m sphere push of the old aim point, when switch
`0x0050b1c0` is 0):

1. **Lead.** `+0x2e0`, a copy of the target's rotation, is slerped 35% of the way to it each update (snapped while the
   target does not count for the cameras, while the camera aims, `+0x454`, or while the target plays clip 1). Its
   forward `f`, the view's direction `v` (from the camera of the last update `+0x1e0` to the look-at point) and
   `L = max(0.75, 0.15 × band near edge)`: `L` is scaled by allowed ÷ wanted distance when the world holds the camera
   in, and by 0.4 while the target has state flag `0x40` or `0x80` (mask `0xc0`: he is grabbing someone from the front
   or the rear, [Combat](combat/index.md#state-flags)). A world ray (`WorldManager_RayCast` `0x0040db88`, at
   `0x00133604`) from the look-at point along `f`, `L − 0.5 × L × |f · v|` long, gives the lead point `P` = look-at +
   `f` × (the free length − 0.01). So running away from the camera the aim point is about 0.36 m ahead of the look-at
   point (0.375 − 0.01 at the default band). Confirmed (code); old PCSX2 reads of the distance are in [How this was
   checked](#checked-follow).
2. **Height.** With `d` = the human's body point height `+0x4e8` − 1.0 (the [body point](#body-point) `+0x4e0` is the
   hips' position in the body's frame, runtime 1.035 m standing, 0.93-1.0 running, 2.37 at the top of a fence vault,
   0.62 landing). **While the target runs or sprints** (below) this step is replaced. Otherwise: nothing (`P` stays at
   the look-at height) while `|d|` ≤ 0.27, unless the human has any of the state flags `0xe2c00`: `0x400` tackling (on
   top of the victim), `0x800` being tackled, `0x2000` (not named; paired attacks read it), `0x20000` arrested,
   `0x40000` knocked out, `0x80000` knocked down ([Combat](combat/index.md#state-flags),
   [Characters](characters/index.md#the-record), `Human_EndDownState` `0x0025e250`), so on the ground or in a tackle the
   height follows the body with no dead band. Otherwise `d` is scaled by `max(0, (0.27 − |d|) × 0.9 / 0.27 + 0.1)` when
   `|d|` ≤ 0.27, by `min(1, (|d| − 0.27) × 0.9 / 0.27 + 0.1)` up to 0.54, and kept beyond; a negative `d` is lowered by
   `(offset z − 1) × 0.6` more when the look-at offset is above 1.25 m (0.24 in `level99`). The height goal `zt` =
   look-at height + `d`; the new height is the old aim point's height moved 35% toward `zt`, but where that does not lie
   between the look-at height and `zt` it is `zt` itself; the result is stored as the look-at point's height `+0x188`
   (`0x001339c0`). (With `+0x465`, the target takeover of `0x00126558`, no dead band and 75%.) Confirmed (code); the
   body point's heights confirmed (runtime), run r-20261130-camera-fence-climb.

   **Running and sprinting** (`0x00133674`-`0x001337d0`), confirmed (code): `+0x450` is a switch the constructor sets
   to 1 (`0x00124940`, its only writer), so it is always on. The update (`0x0012b310`-`0x0012b3f4`) passes the
   collision step two flags of this update: **sprinting** (gait `+0x1a8` 5 with no blocking record flags,
   `0x00223a98`) and **running or sprinting** (that, or gait 4, `0x00223a60`); both are 0 under the takeover `+0x465`.
   While either is set the height step above is skipped and the old aim point is moved instead:
   - **running** (gait 4): by 0.22 × (`+0x4e0` − (0, 0, 1)), the body point's offset as it is, not turned by the
     human's heading; the sway `+0x3f8` is set to 0. So the aim point bobs with the hips: 0.22 × (0.93-1.0 − 1), a
     little below its old height each update;
   - **sprinting**: a sideways **sway**. The sway `+0x3f8` moves by `+0x3f4` × 0.028 × a random number in 0.125-0.25
     (`0x00335420`), 0.0035-0.007 m an update; past ±0.028 it is held at `+0x3f4` × 0.028 and the direction `+0x3f4`
     (1.0 at construction) flips. The aim point moves sideways by the sway along the view's horizontal side axis (the
     unit cross product made at `0x00130b68`) and up by (2 × |sway| − 0.028) × 0.6, so between −0.017 and +0.017 m.
     Confirmed (code).
3. **Push.** Unless the camera aims, `P` is pushed out of the world by a sphere of radius 1.0 (0.95 with two targets ×
   the target's scale; `CollisionMesh_SpherePush`).
4. **Lag** `+0x418`, worked out afresh each update from 0.06: × (1 + (1 − `c`) × 0.5) where `c` = `|unit(velocity) ·
   camera forward|`, both in **3D** (the velocity's z too; the forward is the y axis of the orientation `+0x20`,
   `Quat_AxisY` `0x003363b0` called at `0x00133434`, the view as the last update left it, toward the aim point, not the
   look-at point; confirmed (code)), once the target is faster than his walk speed (else `c` = 1); + `s` × it × ((1 −
   `c`) × 0.5625 + 0.1875) with `s` = (horizontal speed − walk speed) ÷ sprint speed (≥ 0; `s` is scaled by (0.75 −
   `+0x38c`) × 4/3 while the timer `+0x38c` runs down, set to 0.375 s after a blocked view clears and 0.75 s after a
   sphere push ends); × 2.5 when the target's **3D** speed is above walk + 18% of (run − walk) and either the new aim
   point would end farther from `P` than the look-at point is (the lag being built is kept in `+0x418` for that test:
   stored at `0x00133be8` and `0x00133d4c`, read at `0x00133e20`), or the stick is not his (`+0x1b` of the per-player
   record 0) ([below](#long-fall)); × 1.25 when slower and the latches `+0x45b`/`+0x45d` are set on a slope (`+0x460`).
   Then `+0x418` = last update's value + 3% of the difference; 0.6 while the human has state flag `0x1000000000` (a long
   fall); at least 0.8 when the main ray is blocked while aiming; at least 0.3 during a takeover; halved while the
   target does not count or the game mode is not 1. Runtime: 0.061 standing, 0.14-0.16 running.
5. **Move**: `+0x240` = old + (`P` − old) × `+0x418` (when the main ray is blocked by a wall whose normal is nearly
   level, by `min(1, (3.5 − the feet's distance in front of it) × 0.4) × 0.3` instead); then, if that left it farther
   from the look-at point than `P` is, it is pulled back in plan to `P`'s distance.

**Steps 4 and 5 in detail** (confirmed (code), `0x00133b40`-`0x00134180`; `old` is the aim point `+0x240` before
this update, `P` the pushed lead point):

- **The tests in player terms.** "The target does not count for the cameras" is `Camera_HumanCounts`
  (`0x00123500`) returning 0: he is down or dead (`Human_IsDownOrDead` `0x00227e60`: dying, dead, knocked out or
  tackled, state `0x180050000`; not knocked down), or he is **cuffed** (`Human_IsCuffed` `0x00223b70`, state
  `0x20000`) and cannot free himself (he still counts with upgrade (6, 15) unlocked and a key, item 6, carried,
  [Crimes](crimes.md)). "The game mode is not 1" is `GameModeStack_TopId` (`0x0015e748`) ≠ 1: another mode is on top
  of gameplay ([Boot](boot.md)). **The long fall** (state flag `0x1000000000`, read only for a player, human `+0x1b0`
  ≠ −1) is set by `Human_BuildFallClip` (`0x0025d020`) when a fall (anim state 26) starts while he is knocked down,
  knocked out or cuffed (state `0xe0000`), dying or dead, or already falling (held flag `0x400000`): he goes over an
  edge limp, as when knocked or thrown off a ledge, and plays the long-fall cycles 422 / 425. Confirmed (code).
- **The timer `+0x38c`.** Set to **0.375 s** when the main ray hit a face this update (its hit plane is not zero) but
  the hit does not hold the camera (`+0x45b` clear) while the sticky copy `+0x45c` is still set; set to **0.75 s**
  when the main ray hit a face this update and the step-3 push of `P` (the 1.0 m `CollisionMesh_SpherePush`, which
  returns whether it touched a wall) touched nothing this update but touched (or did not run, while aiming) on the
  last (`+0x45a`, this update's result kept at the end of the step). With any other target the push in question is
  the 1.0 m push of the old aim point. It **counts down by `dt` only while `s` > 0** (the target faster than his
  walk), so it waits while he stands.
- **The overshoot test** (the ×2.5), confirmed (code) at `0x00133dcc`-`0x00133ec8` (the `fall_high` trace shows it,
  [Long falls](#long-fall)): the speed it compares is the **3D** speed (`sp+0x35c`, `vmul.xyz` at `0x00130f90`; the `s`
  above uses the horizontal one, `sp+0x358`, `vmul.xy` at `0x00130f68`). With `new` = `old` + (`P` − `old`) × the lag
  being built, it compares squared 3D distances: (|`P` − look-at|² > 10⁻⁵ or the slope latch `+0x460`) and |`P` −
  look-at|² < |`P` − `new`|², so the lag is × 2.5 whenever this update's aim point would still be farther from `P` than
  the look-at point is (about 0.36 m, the lead); only when that fails is the per-player record's `+0x1b` read (0: ×
  2.5). (This page used to read the first distance as |`P` − `old`|, which made the test never hold; the subtrahend at
  `0x00133df4` is the pointer at `sp+0x3b4`, the look-at point `+0x180`.) The ×1.25 needs the target at or below walk +
  18% of (run − walk), the latch bytes `+0x45b` or `+0x45d` set (`+0x458` & `0xff00ff000000`) and the slope latch
  `+0x460`.
- **The blocked-wall share** replaces the lag in step 5 when the main ray's hit holds the camera (`+0x45b`), the
  camera does not aim, and the hit face is steep: |normal `z`| < **0.6** (`0x005d91cc`, steeper than 53.13°). Its
  "feet's distance in front" is the target's transform position (his feet) against the **hit face's plane**:
  `n · feet − d`, with `n` and `d` the plane of the main ray's hit (the ray from the look-at point toward the
  camera). The share is `min(1, (3.5 − that distance) × 0.4) × 0.3`: 0.3 within 1 m of the wall, falling to 0 at
  3.5 m. (Aiming, the lag is at least 0.8 instead.) Confirmed (code).

The camera's yaw and pitch therefore lag the look-at point: the trace's `cam_pitch` (camera to look-at) is not the
pitch of the view; the view's pitch is camera to `+0x240`.

#### The body point {#body-point}

A human's `+0x4e0` (`+0x4e8` its height) is **pose bone 2** of his skeleton (HAnim node 0, the hips: the parent of the
spine and of both legs, [Animation](formats/animation.md)), its position in the model's frame: z up, the model facing
`+y`, relative to the feet and **not turned by the human's heading**, times the human's scale (`+0x65c`, 0.97 for
Rembrandt). Confirmed (code): each update `Human_StateUpdate` (`0x0023fea8`, vtable `+0x13c`, at `0x002400d4`) calls the
human's bone transform (vtable `+0xbc`, `Human_GetBoneTransform` `0x0023bde8`) with bone 2 and the destination
`+0x4e0` (the 32-byte entry: position at `+0x4e0`, rotation at `+0x4f0`); in the same call it fetches bone 0 (the root,
for the root motion), 3 into `+0x540`, 5 into `+0x520` and 6 into `+0x500` (the head look's origin). The bone comes from
the per-update bone cache ([Combat](combat-grabs.md#grab-posing)), built from the playing pose and already composed
through
the parent table, so it is the animated hips, not the clip's root track. With no model instance (`+0xd8` 0) it is not
written and keeps its old value. Its position is the pelvis channel's: the idle's pelvis height 1.067 × 0.97 = 1.035,
the runtime value standing (inferred from that match).

**When**: in the human's state update, after the state function and the head look and before the root motion and the
move. The cameras update at the end of the same 30 Hz step ([`Humans_Update`](tasks.md#humans-update)), so the camera
reads this update's value; whether the clip time has already been advanced in this step when the cache is built is not
traced.

### Long falls {#long-fall}

User checklist item 48 asked what the follow camera does when the player falls from a great height. **There is no
long-fall camera for a plain fall**: the long-fall state flag `0x1000000000` (aim lag 0.6, update step 19's wider hard
band) is set only when a fall starts limp or while the drop's held flag `0x400000` is still set, and a 40 m fall
does not set it. What keeps the view on the player is the [aim point](#aim-point)'s lag, which climbs from 0.06 toward
about 0.21 because a fall is fast in 3D.

**The trace** (confirmed (runtime), run r-20261130-camera-fall-high; confirmed (runtime), run
r-20261130-camera-fall-high-stick; scenarios `repo:research/traces/scenarios/fall_high.toml` and `fall_high_stick.toml`,
field set `fall` of `repo:research/traces/fields.toml`): slot 1, Rembrandt in `level99`'s street; at frame 5 his feet
are put 40 m up and he lands about 70 updates (2.3 s) later, at 35 m/s. Every update:

- **State**: the drop starts at once (clip 428, anim state 26 by `Human_BuildFallClip` `0x0025d020`, state
  `0x800000000` falling). The state word's `0x1000000000` (`state_hi` `0x10`) is
  **never** set, with the stick at rest or at 45 %: the fall clip is built once. The landing gives state `0x80001`
  (knocked down) and clip 429 for one update, then 294 with the stick at rest; the roll 436 with it held. Confirmed
  (runtime), run r-20261130-camera-fall-high.
- **Look-at point** `+0x180`: follows the feet + 1.4 m exactly, every update ([step 5](#update)).
- **Aim lag** `+0x418`: from the update the fall passes about 3 m/s, the value built each update is 0.06 × (1 + (1 −
  `c`) × 0.5) × **2.5** = 0.211-0.224 (`c` 0.03-0.2: the fall runs across the view; the ratio to 0.06 × (1 + (1 − `c`)
  × 0.5) is 2.50 ± 0.03 at every sampled update); eased 3% an update, the stored lag reads 0.061 (step 12), 0.077 (18),
  0.121 (30), 0.161 (48), 0.188 (72). The ×2.5 is the overshoot test's: the per-player record's `+0x1b` is 1
  throughout.
- **Aim point** `+0x240`: trails above the look-at point by 0.23 m (step 12), 1.6 (24), 2.7 (36), 3.4 (48), 4.1 (60)
  and 4.7 m at 34 m/s (72): about v / 30 × (1 − lag) / lag.
- **Camera, the stick at rest**: 4.4-5.4 m from the look-at point, pitched 13° above it at the start, 25° (step 30),
  38° (48) and 51° (74), as its 22 % position lag leaves it above the falling look-at point; the view's pitch (camera
  to aim point) goes from −13° to +10° (+14° on the last update in the air). No reset behind the player (step 7's 30 m
  limit is not reached once falling), and the hard band only eases in (far edge 5.65 to 5.01 m).
- **Camera, the stick at 45 %**: the target pitch drops to 7° and the camera keeps 3.5 m from the look-at point, near
  its height, so the aim point's trail tilts the view up: +16° (step 30), +38° (42), +46° (54), +55° (72). The original
  looks up a good way too in a long fall with the stick held, but its view tops out at about 56°.

**Several heights** (does the original's camera fly up too? confirmed (runtime), run r-20261130-camera-fall-20;
confirmed (runtime), run r-20261130-camera-fall-40; confirmed (runtime), run r-20261130-camera-fall-70;
confirmed (runtime), run r-20261130-camera-fall-120): scenario
`repo:research/traces/scenarios/fall_heights.toml` recorded with `--let rise=20`, `40`, `70` and the default 120: the
same spot, slot 1, the stick at rest, 300 updates sampled every update. While he falls (vertical speed under −0.5 m/s):

| Rise | Updates falling | Top speed | Highest lag | Aim point above look-at | Camera pitch | View pitch | Look-at off the view's centre |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 20 m | 47 | 24.6 m/s | 0.153 | 4.2 m | 41.9° | 15.5° | 57.5° |
| 40 m | 67 | 35.0 m/s | 0.189 | 4.8 m | 51.5° | 14.0° | 65.6° |
| 70 m | 89 | 46.5 m/s | 0.193 | 6.2 m | 59.1° | 36.9° | 96.1° |
| 120 m | 119 | 50.0 m/s | 0.193 | 7.6 m | 61.8° | 55.2° | 117.1° |

The columns are each the largest value of the fall: the camera's pitch above the look-at point, the view's pitch
(camera to aim point, positive up) and the angle between the view and the look-at point. The fall caps at 50 m/s.
So **the original's camera rises too**: it stays 4.4-5.4 m from the look-at point and climbs above it to about 62°,
and in a fall of 20 m or more the player leaves the frame below (the look-at point is more than 57° off the view's
centre); from about 70 m the view also tilts up, to 55° at 120 m. What it never does is face straight up: at 40 m the
view stays within 15° of level. After the landing the lag eases back to 0.061 by about 150 updates.

### Climbs {#climbs}

The follow camera has no climbing mode: the climb start (`Climb_TryStart` `0x002826f0`,
[Characters](characters-traversal.md#climb)) calls no camera function (confirmed (code) for its direct callees), and the
only traversal hooks are the drop ([Ledges](#ledge)), the landing shake and the long-fall far edge (update step 19).
There are no ladders or drainpipes: the executable holds no such names, and climbing is the fence and wall climb
(inferred from the string search and the climb code). A climb is followed by the ordinary rules: the look-at point's
distance limit (step 5) and the aim point.

Does the original's camera jump when the player climbs? **No**, the climb itself moves it smoothly; one level spot
pulls it in once. Confirmed (runtime), run r-20261130-camera-fence-climb: slot 7 (`level99` checkpoint 3, the street
fence), scenario `fence_climb` (left stick 100 % straight ahead, triangle every 2 updates from 4.6 m before the fence),
every update:

| Updates | Body | Camera |
| --- | --- | --- |
| run (410) | 7.80 m/s, body point 0.93-1.0 m | moves 0.260 m per update with the player, 5.65 m from the look-at point (the hard band's far edge), pitch 10.8° |
| 440, the 2 snap updates | feet 1.11 m, then 1.17 m forward in one update each | look-at point moves 0.22 m, then 0.41 m (20% of the gap, [step 5](#update)); the camera 0.22 m, then 0.41 m: **no jump** |
| 440, to the fence | the clip carries the body 0.18 m per update | camera 0.37, 0.33, 0.30, … 0.22 m per update as the look-at point catches up; its distance stays 5.65 m |
| 440's last update | the body point rises to 1.49 m | the camera moves **0.91 m in one update** (5.65 → 4.93 m from the look-at point) |
| 441, over the fence | body point 1.59 → 2.37 → 1.79 m; feet stay at ground height | aim point height 1.67 → 2.23 m (eased: 0.03-0.05 m per update); camera moves 0.23, 0.34 and 0.29 m on its first three updates, then 0.07-0.11 m per update, and creeps back out (4.93 → 5.15 m) |
| 442, landing | body point 2.37 → 0.62 → 0.98 m | aim point height eases back down to 1.60 m over 10 updates |

The one 0.91 m move is the street's **disabled panel** ([In the street](#street)): the camera, held 5.65 m behind, is
then 0.27 m behind the 2.65 m panel at `y` = 31.17 and comes to rest 0.25 m in front of it; from the next update
the main ray hits the panel (`+0x290` read its plane, `y` = 31.17), because the camera of the last update is now in
front of it ([World collision](#collision)), and the camera stays held 4.9-5.4 m away, creeping out at about 3% of the
gap per update with the 0.27 lag. It comes from the level's data at that spot: in the same run without the climb
(stopping against the fence) the camera crossed the panel at 0.26 m per update with no pull, then moved 0.34 m
once, pulled in to 5.47 m as the player stopped. Which test pulled it in on 440's last update (the main ray was
clear on that update, `+0x45b` 0, while the blocked-view latch `+0x45d` was set) is not traced. What does move with
a climb is the **aim point**, which rises 0.6 m with the body during the vault and comes
back down over a third of a second, and the look-at point's 20% follow of the snap.

### Heading {#heading}

The yaw rotation is done by `0x0012d688(angle)`, about the look-at point. Four rules call it, confirmed (code):

- **Auto-follow** (`0x0012a400`), the default: let *a* be the angle between the camera's horizontal forward and the
  player's facing. Nothing happens below 22.5° or above 157.5°, so running towards the camera does not spin it. The
  rate is `(a − 22.5°) × 2.667` per second below 45° (0 to 60°/s), 60°/s from 45° to 135°, and above 135° it falls
  from 120°/s back to 60°/s at 157.5°. Each update turns by `min(a, rate × dt)` toward the facing. Confirmed (code).
- **Auto-centre option** (`0x00129f88`, used instead when the per-pad option bytes `0x0050b240` and `0x0050b248` are
  both set; they are 1 in the `level99` save used at runtime and 1 by default,
  [Feel](feel.md#details-behind-the-table)): nothing below 22.5°; from 22.5° to 90° the rate is
  `(a − 45°) × 2.444 + 45°` per second (negative below 26.6°, so the step is then a small turn the other way; 45°/s at
  45°, 155°/s at 90°); 200°/s (`3.4907` rad/s) from 90° to 100°; from 100° to 157.5° it falls linearly
  (`(157.5° − a) × 2.435 + 60°`) from 200°/s to 60°/s, unless the call's fourth argument is set, which keeps 200°/s up
  to 157.5°. That argument is the update's local at `sp + 0x1d4`, set at `0x0012b2ac`: 1 when there is one target, he is
  in a fight stance (`Human_IsInFightStance` `0x00228340`, state flags `0x3`) and he still counts for the cameras
  (`0x00123500`), else 0; confirmed (code). So a player squaring up gets the fast swing over the whole range. Beyond
  157.5° the rule turns only when the target's record has state flag 4 (`0x002265f0(target, 4)`, "has a target" in
  [Combat](combat/index.md#state-flags), inferred there; the same flag can stand in for "moving"). `a` is the angle
  between the target's facing (its rotation in the transform table) and the camera's own horizontal forward: vtable slot
  `+0x224` returns the orientation `+0x20`, whose y axis (`Quat_AxisY` `0x003363b0`), flattened and normalised, is the
  view as placed at the end of the previous update, toward the [aim point](#aim-point) `+0x240`, not the look-at point.
  The facing's y axis is used flattened but not normalised. The angle is `π/2 − atan(c / √(1 − c²))` of the cosine `c`,
  with an atan (`0x003356a0`, a range-reduced rational form) good to about 10⁻⁵° (inferred: one of its constants sits in
  memory Ghidra cannot read). Confirmed (code); the street's reads are in [In the street](#street). Each update turns by
  `min(a, rate × dt)` (`dt` = `+0x1a0`) toward the facing. The cosine of each threshold is computed with `0x004b8a70`
  (cosine, inferred from the thresholds' use).
- **When either rule runs** (`0x0012ae58`, the call at `0x0012bd80`): one target (`+0x444` = 1), the target passes
  `0x00123500` (not in states `0x180050000` of record word `+0x00`), no camera flags in `+0x460 & 0xffff0000`, nothing
  watched (`+0x320` = −1), no yaw from earlier steps this update, and no camera input in the last 0.334 s (`+0x368` =
  0). Inside `0x00129c78` (arguments read at the call, `0x0012bd30`-`0x0012bd84`), confirmed (code): the default rule
  needs "running": the target's gait `+0x1a8` is 4 or 5 with no blocking record flags (`0x00223a60`, `0x00223a98`). The
  auto-centre rule needs "**moving**": gait **2, 4 or 5** (walk, run, sprint; `0x00223a40` adds the walk), or state flag
  4 of the record; **not 0, 1 or 3**, so not while the body moves slower than a walk or at a jog's speed. It also needs
  `+0x474` = 1 (cleared on an update whose stick vector in the per-player record, `+0x00` / `+0x04`, points more than
  157.5° from +y, and set again at the start of any update whose gait is not 0, so it blocks only the updates with the
  stick pulled back that far; whether that vector is the camera-turned stick is not traced), `+0x455` = 0, no
  right-stick input, the top animation task's clip without descriptor flag `0x8000` (`0x00175be8`), none of the human
  flags `0x18003ff0`, and the collision bytes `+0x45b` and `+0x45d` clear: the collision step sets `+0x45b` when its
  main ray from the look-at point is blocked ([World collision](#collision)), so **auto-follow stops on the update after
  one in which the view was blocked**. `+0x45d` is a latch: it is set at `0x00132fa4` when the step's local "view
  blocked" (`sp + 0x364`, set at `0x001327a0` from the blocked local `sp + 0x368`, which `0x0013207c`, `0x001321e4` and
  the swing-away give-up `0x001325a4` set) is true, and `+0x45c` copies `+0x45b` the same way (`0x00132fb4`). Both are
  cleared by `0x00124778` (`0x00124980`) and at the end of the collision step (`0x00132fd0`-`0x0013314c`) on an update
  whose view is not blocked (`sp + 0x364` = 0) when either the camera is no longer held in (its wanted distance from the
  look-at point, `sp + 0xc0` to `sp + 0x20`, is within 10⁻⁵ of the distance the step allows, `sp + 0x348`), or the
  allowed distance plus 3% of that gap reaches the wanted distance the step started from (`sp + 0x34c`), or the zoom
  button was pressed this update (the stick step's flag, the step's stack argument `0x4c8`). Otherwise the wanted
  position is moved out to the allowed distance plus 3% of the gap and the latches stay. Here "allowed distance" is the
  distance from the last look-at point `+0x270` to `+0x2b0`, the point the step returned on the last update, and the 3%
  step is capped at the distance the step started from. While the view is blocked (`+0x45b` or the local set) the wanted
  position is instead drawn to the allowed distance plus **4%** of the gap, and the hold timer `+0x414` starts at 1.5 s
  if it is not running; on the clearing path it starts at 1.5 s (3 s while `+0x460` is set, 0.1 s with `+0x463` and a
  timed move). This is the final form of the rule (`0x00132f5c`-`0x00133250`, read in full). The **recovered distance**
  `+0x380` moves 10% of the way to the allowed distance at the end of every step (`0x00134a18`). Nothing else reads it:
  the constructor zeroes it and the activation sets it to the band's near edge, so it can be left out. Confirmed (code);
  the meaning of the locals is inferred. While the player runs, the leash keeps the wanted position at the band's far
  edge beyond what the walls allow, so the latches hold until he stops (inferred from the leash, step 10). So **one
  blocked update keeps auto-follow off until the player stops** ([Runtime checks](#runtime-checks); an old PCSX2 test
  that wrote `+0x45b` is in [How this was checked](#checked-follow)). The gaits explain what [In the street](#street)
  saw: no turn in the walk and run start clips (gait 0-1 while the walk start moves at 0.76 m/s, 3 in the run start's
  middle) or the landing clip (4.23 m/s, gait 3), and a turn during the run start's first five updates and the run
  stop's slower updates (gait 2).
- **Keep the target in view** (`0x0012e170(factor, range)`, called with 0.25 and `+0x3fc` for the human
  `CamSetSecondary` gives, `+0x320`, and with 0.4 in one fight case): when the target's direction from the camera is
  more than `fov × factor` from the view's, the camera yaws 35% of the excess per update, at most 270°/s
  (`4.712` rad/s), toward it. With a range above 0 it acts only while the target is within the range and a ray
  (mask `0x200`) from the look-at point reaches it; `level99` passes 0, so no range and no ray. It runs only when
  nothing else turned the camera this update, `+0x463` and `+0x454` are clear, and it replaces auto-follow, which
  needs `+0x320` to be NilHandle. Confirmed (code).
- **The right stick** (rate `+0x358`) and the **heading target** (`+0x350`, step 15 above).

### Pitch {#pitch}

- The target pitch `+0x3b4` is 13° in `level99` (`CfgFollowCamera`).
- The **lower limit** `+0x3b0 = atan((1 − offset.z) / far)`, at least −20° (`0x0012d7a8`, run when the distance band
  moves); the target pitch is raised to it. Confirmed (code).
- The **upper limit** `+0x3ac` follows the zoom step (`0x001254f0`): 50° at the minimum distance, 40° above the
  default, and 30° at the default when `0x0050b19c` is 1 (50° otherwise). `0x0050b19c` is not an option: it is the
  **number of player cameras**, counted by `0x00122ed0` (written at `0x00123248`) over the camera slots from
  `0x005d9148` up to the player count (`*(0x0051489c) + 0x224`), so 1 means one player and the 30° limit is the
  single-player case. Beside it, `0x0050b198` is the number of split-screen views in use and `0x0050b1a8` /
  `0x0050b1aa` the views' grid (from `0x0050b1a0`). Confirmed (code). The same function sets the
  zoom distance `+0x400` to the minimum, maximum or default.
- Without input the pitch is driven back to the target at most 85°/s (step 16).

### Sprint zoom {#sprint-zoom}

While the player sprints, the camera pulls in to the minimum distance and lowers its target pitch to 7°, and both go
back 250 ms after the sprint ends. Confirmed (code) at the cited addresses; what old PCSX2 reads of the street save
showed follows the steps.

1. **Detecting the sprint** (in the update, `0x0012b310`-`0x0012b3f4`): the target's stored gait `+0x1a8` is 5
   with no blocking record flags (`0x00223a98`) → "sprinting" this update (a local, `sp + 0x1e8`). On the first such
   update of a sprint (`+0x36c`, the run time, still 0) the switch `+0x468` is copied to the arm byte `+0x467`.
2. **Latching** (in the update, between the right-stick step and the band's ease, `0x0012b504`-`0x0012b5d8`): while
   sprinting and armed, when the player's **brain** (`0x0021d408`) has no enemies (byte `+0x152`, the one `BrHasEnemies`
   reads) or the nearest of its up to 16 enemies (handles at `+0x164`, `0x004db5b0` with the squared distance of
   `0x00336ce0`, FLT_MAX `0x00548ad8` for none) is closer than **12 m** (squared distance < 144), `+0x467` is cleared
   and `+0x466` set; with `+0x466` set and `+0x448` 0, `+0x448` = 1. On the first update **not** sprinting with `+0x466`
   set: `+0x466` = 0 and `+0x448` = the game time + **250 ms**. (A time left in `+0x448` by an earlier sprint, as in the
   save, also lets the function run; it then has nothing to do until the next sprint.)
3. **The zoom function** `0x00128cf0(camera, sprinting, 0)` runs every update once the game time has passed `+0x448`
   (so at once for 1, after 250 ms for a time; call at `0x0012c5c8`).
    - **Sprinting**, with no other zoom's band saved (`+0x3c8` = 0): the first time, it saves the band's near edge in
      `+0x3e0`, the zoom distance in `+0x3e8` and sets the timer `+0x40c` to **0.5 s**; with one player camera
      (`0x0050b19c` = 1, [Pitch](#pitch)) it sets the wanted near edge `+0x34c` to the **minimum distance** (`+0x300`,
      3.0) and steps the zoom distance to the default (`0x001254f0`, which also sets the upper pitch limit to 30°);
      otherwise (two players) it leaves the band and sets `+0x3e0` to the maximum − 0.5 and `+0x3e8` to the default.
      It then saves the target pitch in `+0x3e4` and moves the target pitch toward **7°** (0.122173 rad): on the
      update the timer reads 0.5 nothing; then by `|7° − pitch| / +0x40c × dt` per update, which is a straight line
      arriving as the timer runs out (without a timer, 30°/s).
    - **Not sprinting**: `+0x34c` = the saved `+0x3e0`, `+0x3e0` = 0, the zoom distance back to `+0x3e8`, `+0x40c` =
      0.5 s; the target pitch moves back to `+0x3e4` the same way while the timer runs. Once both the band and the
      pitch are within 10⁻⁵ of their goals, `+0x448` = 0 and `+0x3e4` = −FLT_MAX: the zoom is over.
4. **The band's ease** (`0x0012aae0`, every update while `+0x34c` > 0): with `d` = `+0x34c` − `+0x32c` and `T` =
   `+0x40c`, the near edge moves by `d × |d| / T × dt` (or `d × 3.5 × dt`, `d × 4.5 × dt` with `+0x448` 0, when no
   timer runs), clamped at `+0x34c`; the far edge is the near edge + 0.5; when within 10⁻⁵ the edge snaps and `+0x34c`
   = −1. The zoom step follows the band's near edge as `CamSetFollowZoom` sets it ([Script
   calls](camera-levels.md#script-calls)): at or below `min + 0.4 × (default − min)` (3.72 m) the step is the default
   (30° with one player camera), at or below `default + 0.6 × (max − default)` (5.88 m) the maximum (40°), else the
   minimum (50°) (`0x001254f0`). Confirmed (code).

So the band moves 4.8 → 4.569 (`1.8² / 0.4667 / 30` = 0.231), 4.379, 4.221, … 3.216 over 14 updates, then 3.0 on
the 15th, when the timer's last float (about 1.5 × 10⁻⁸) makes the step reach the goal; the target pitch falls
6° / 14 = 0.4286° per update. The run matches this to 0.001 m: `+0x40c` read 0.4667 and the upper pitch limit 30° on
the first update at gait 5, the band and the target pitch (13° → 7°) moved as computed, and the way back began 8
updates (267 ms) after the run stop's first update with `+0x40c` at 0.4667 again, the band and pitch going back over
the next 14 updates; the upper pitch limit read 40° again from the 6th update of the way back. Confirmed (runtime),
run r-20261130-camera-street-band (start `street-end-run`, the scripted pad). The fields the trace does not hold
(`+0x34c`, `+0x466`, `+0x448`, `+0x3e4`, the saved zoom distance) were read once before the run records: [How this
was checked](#checked-follow).

`CamEnable(5, on)` (`Camera_EnableFeature`, `0x0011de58` → `0x00126a30`) sets the switch `+0x468`; turning it off
also clears `+0x34c`, `+0x3e4`, `+0x448`, `+0x466` and `+0x467`. The constructor sets it to 1 (it read 1 in the
save). Confirmed (code).

### Ledges {#ledge}

When the player walks off an edge, the camera turns to show the drop. Confirmed (code):

- **Who calls it.** `Human_StartFall` (`0x0023dc58`) calls `ReactToLedge` (`0x0012da20`) with the heading of the
  player's velocity (his facing when he is not moving), −1 and time 0, on his follow camera, only when: he is a
  player (`+0x1b0` ≠ −1), not jumping (state `0x400000000`), the number of players equals the number of views
  (`0x0050b198`), he is on the camera's target list, the current camera is the follow camera (type 2), and a world
  ray straight down from his body point (vtable `+0x9c`) raised by his height (vtable `+0x5c`) and moved **0.75 m**
  along that heading, as long as the height + 1.5 m, hits nothing: there is a drop ahead.
- **`ReactToLedge(heading, −1, time, camera)`** does nothing unless the camera has a target, the target has state flag
  `0x800000000` (falling), and the stick has been still for 0.334 s (`+0x368` = 0). Then:
    1. The heading target `+0x350` = the heading. When the target does not hold flag 6 and moves at least
       `walk + 0.18 × (run − walk)` speed, that is all: the camera simply turns to face the way he is going.
    2. Otherwise (walking, or slower) it looks for the open side: two rays along ± the heading's sideways direction,
       **9.5 m** long, from the target's x, y at the height `+0x208`, and again from a point 1 m along the heading
       dropped by a 5 m ray to its hit − 0.3 m. If the room to the left is smaller than to the right the heading is
       turned by **−92°**, else by **+92°** (`0x3fcd87ad` = 92° in radians), and wrapped to 0-2π: the camera swings
       round to look along the edge from the side with more room.
    3. The target pitch is saved in `+0x3d4` (if not already saved) and set to the **upper pitch limit − 5°**, so the
       camera looks down over the edge; `+0x448` = 0, `+0x3e4` = −1.7 × 10³⁸.
    4. The timer `+0x40c` = time, **0.35 s** when 0 (always from `Human_StartFall`).
- **Afterwards**: the turn runs as any heading target (update step 15) and the saved pitch is put back when the
  player no longer has state flag `0x1800000000` (step 3), so after he lands.
- **The second argument** −1 is read only as the heading target's timer fallback: unused here (inferred from that being
  its only read).

**Landing** (`Human_Land` `0x0023e090`, confirmed (code)): when a player lands with a vertical speed below **−1.5
m/s**, his player camera's shake slot `+0x15c` is called with (human, level, 1): level **1** above −14.9 m/s (no
damage), **2** from −14.9 to −20.5 m/s (fall damage), **3** below −20.5 m/s (a fatal fall). For the follow camera
that is `0x001263e8`, the follow camera's [shake](camera/index.md#shake) (only for a human on its target list), so the
levels are the shake's levels 1-3; the last argument 1 (`+0x1d7`) lets the shake move the view, not only the rumble
([Shake](camera/index.md#shake)).

### Height hold {#height-hold}

The height hold drops a raised camera under an overhang (a beam, an awning's edge, a bridge's underside) and keeps it
there instead of following the leash's height. Confirmed (code) in `0x0012ae58` (`0x0012bf14`-`0x0012c078`) and
`0x0012a7d8`; the player-terms reading is inferred from the rays' heights. Below, `feet` = `+0x378` − the offset's z
(`+0x208`), where `+0x378` is the look-at height, refreshed every update while not holding and frozen while holding; `H`
is the probe height of update step 1 (2.0 m; with a target 1.9 m × his scale, changed in some animations, not traced);
the near plane is the camera's vtable `+0x5c`.

- **Probe** (update step 12): runs while the main ray did not block last update (`+0x45b` = 0) and the held position
  `+0x260` is higher than `feet` + `H` − 0.5 m (1.4 m for a normal-sized player): a ray with mask `0x200` from the
  wanted position's x, y at the height `feet` + `H` + 0.75 m + the near plane, level toward the look-at point
  (`0x00336da8`), as long as their distance in plan (`0x00336d68`). Confirmed (code).
- **Entering** (`0x0012a7d8`, called with `feet`, `feet` + `H` and a table of two heights at `0x00548ad0`): needs a
  hit more than 10⁻⁵ along the ray, on a steep face (its normal's |z| under cos 53.13° = 0.6, `0x005d91cc`), while not
  holding. The face's plane goes to `+0x220` and the hit point to `+0x230`. The same level ray is then cast lower,
  at `feet` + **2.395 m** and then `feet` + **2.148 m**: forward, and when that is clear, backward from its far end.
  The first height clear both ways is taken. If both hit, a last try at `feet` + `H`; if that hits either way there
  is no hold. Otherwise the hold starts: `+0x453` = 1 and `+0x324` = the height − the near plane − `+0x378`, so
  step 12 eases the wanted position's height to that height less the near plane. Confirmed (code).
- **In player terms**: the camera stands higher than the player's head, something steep sits between it and the
  look-at point about 0.75 m above head height, and there is clear space 2.0-2.4 m above his feet: the camera comes
  down into that space and stays there.
- **Leaving** (`0x0012c048`): when the slope flag `+0x460` is set, the probe did not run or hit nothing, or (holding)
  the wanted position is no longer in front of the stored plane (its distance in plan under 10⁻⁵): `+0x453` = 0 and
  the plane is cleared. So the hold also needs the probe ray to keep hitting something every update. Confirmed (code).
- **While holding**: update step 12 eases the height and step 11 (the pitch toward its target) and the 85°/s pitch
  return of step 16 are skipped.

### Aiming {#aiming}

While the player aims a throw (`+0x454`, update step 1), `Cam_Follow_AimView` (`0x00128678`) runs every update,
confirmed (code):

- On the first update the wanted near edge `+0x34c` is saved in `+0x3cc` and set to **0.8 m**, so the camera comes
  in close; the upper pitch limit becomes **50°** and the lower one max(−20°, the angle of (0.075 − offset z) /
  maximum distance), and the old look-at point is copied to `+0x240` and `+0x270`.
- The look-at point is the aim origin (player record `+0x5750`) moved 0.05 m toward the aim target (`+0x5760`).
- **Heading target**: the heading from the player's body point raised by the look-at offset to the aim target,
  **−15°**, with no timer, so the camera turns there at once.
- **Pitch override**: when the view's pitch is more than `fov × 0.1875°` from the pitch toward the aim target, the
  override `+0x354` = that pitch clamped to the limits (reached at 10°/s, update step 16), and the yaw rate is raised
  by up to 3 × its value (`× (1 + 3 × min(1, (off − fov × 0.1875°) / (fov × 0.3375° − fov × 0.1875°)))`).
- The lag is 0.8 (update step 18). When aiming ends see update step 13.

### World collision {#collision}

`0x00130990` (about 3,000 lines decompiled) runs after the camera's wanted position is known. Confirmed (code) for the
calls and constants; the overall reading is inferred from those calls and constants:

- **Materials it ignores**: at `0x00130a5c` it copies a list from `0x00548ab0` to `sp + 0x40`: **30 `LOW_FENCE`,
  122 `RAILING`, 107 `CHAINLINK_NOCLIMB`**, ended by 1. Every `CollisionMesh_RayCast` of the step passes it as its
  fourth argument, the materials to skip (`0x001311a8`, `0x001312e0`, `0x00131730`, ...). So the camera sees
  through low fences, railings and unclimbable chain-link. Confirmed (code).
- **A height ray** (`0x00130c28`) straight down from the look-at point (`0x00511770`, (0, 0, −1)), as long as the
  look-at offset plus 0.5 m (1.9 m), mask `0x200`. Only a hit on a face whose normal's `z` lies from 0.6
  (`0x005d91cc`) up to cos 15° (a slope between 15° and 53.13°, tested at `0x00130c44`-`0x00130c64`) calls
  `Cam_Follow_SlopePitch` (`0x0012f3e0`); flat ground and steep faces leave the pitch offset (`+0x3a4`) as it is.
  `0x0012f3e0` has two cases, picked by the dot product of the view direction (look-at point to the wanted position)
  with the slope's normal: below −cos 87° (the camera on the uphill side) and above cos 87° (the downhill side);
  within 3° of across the slope it does nothing. Each case casts its own `0x200` ray along the reversed normal, at
  least 6 m long, from a height above the look-at point (the up case's from the caller's height, the down case's
  1.45 m less the look-at offset `+0x208`), and acts only when that ray hits a face within 0.5° of the first normal:
  it then sets `+0x460` and eases `+0x3a4` 10% per update toward an angle from the slope (the up case toward the
  slope's angle, the down case toward half that scaled by the dot product, opposite in sign), or sets it to 0 when
  a second direction the caller passes (its `t0` argument) lies on the wrong side of the face. Confirmed (code) at
  `0x0012f3e0` for the cases, rays and constants; which way each case tilts the view is inferred from the signs.
- **The main ray** (the cast at `0x001311b4`, the recast at `0x001312e4`): from the look-at point toward the wanted
  position, its full length, with mask **`0x200 | 0x800 | 1`** (`| 1` only with one target). Through the [ray cast's
  rules](collision.md#ray-cast) that skips triangles with type bit 9 (`0x200`), and **tests disabled triangles too**
  (mask bit 0); one-sided faces are hit only from their front. When the hit is a disabled triangle (flag bit 0 clear,
  and not `0x800`) and either the camera of the last update (`+0x1e0`, the position copied at the end of each update) is
  not in front of its plane (by less than 0.001 × (1 + the plane normal · the direction from the last look-at point
  `+0x270` to it)) or the look-at point is less than **0.5 m** in front of it, the ray is cast again without mask bit 0,
  so the disabled triangle is ignored; a hit sets `+0x45b` (which latches auto-follow off until the player stops,
  `+0x45d`, [Heading](#heading)) and its distance becomes the limit the rest of the step works from. When that ray hits
  something that is not a ceiling (normal `z` above cos 150°), a second ray (`0x001314d0`) from the camera of the last
  update to the look-at point checks whether the obstacle is between them; if so (and the latch `+0x479` is not −1), the
  main ray is cast again from a point moved along the view by `0.8 / tan(3 × probe angle)` and that distance is added to
  its hit. Confirmed (code) for the masks, the 0.5 m and the recast; the meaning of the second ray inferred from its
  start point.
- **Side probes** (casts from `0x00131744`): the main ray turned about the vertical through the look-at point by **3, 2
  and 1 × the probe angle** to each side (the loop counts down from 2), each as long as the main ray, with the same mask
  and the same disabled-triangle recast. The probe angle is 7° at the near edge of the distance band down to 4° at the
  far one (`7° − 3° × t`, `t` the position in the band). The free angle found on each side is limited to 3 × the probe
  angle. A table of fractions 1.0, 0.7, 0.5, 0.3 and 0.15 (`0x00548b70`) is copied to the stack beside them
  (`0x0013106c`) but never read: no other instruction in `0x00130990` touches that copy (confirmed (code); a leftover).
  After the swing the step keeps the two free angles in `+0x42c` and `+0x430` (0 for a side with nothing in the way,
  `0x00132be4`-`0x00132c04`), for the next update's centring test below.
- **Swinging away**: when one side is clearly freer (the two differ by more than 7.5°), the camera yaws toward it by 20%
  of the needed angle per update. When the view is fully blocked it turns toward the target direction by the angle
  between them, at most **dt × 480°/s** (`8.377581` rad/s); the latch `+0x479` records the first direction (1 for a
  positive turn, 2 for a negative one) and, when the needed turn reverses, becomes −1: the turn is given up (0), the
  player's position is kept in `+0x2c0`, and the camera pulls in to the hit instead. `+0x479` is cleared when the view
  is not fully blocked (inferred from the branches that clear it). Confirmed (code) before `0x001325cc`.
- **Centring in a gap** (`0x001320fc`-`0x00132198`, confirmed (code)): when both sides are blocked and the probe hits
  are uneven (the farthest hit lies beyond the nearest and short of the full ray) the 7.5° rule is not used. Instead,
  while the innermost probe on one side or the other hits short of the full ray and **both** free angles have changed by
  more than 0.1° since the last update (`+0x42c`, `+0x430`), the swing for this update is
  `+0x428 × 0.75 + (a − b) / 2 × 0.25` (`a` the `+0x430` side's free angle, `b` the `+0x42c` side's), stored back in
  `+0x428`: an eased turn toward the middle of the opening (inferred from the two sides' angles: a player walking down
  an alley). When only one side changed, or neither, it does not turn. `+0x428` is written only here and zeroed by the
  constructor.
- **While a hand-over is queued** (`+0x47c` set, [update step 21](#update)) the main ray, the side probes and the
  swing away are skipped (`0x001313b0` jumps to `0x00132060`), so the short turn before a mini-game or mugging shot is
  not held back by walls. Confirmed (code).
- **What moves the camera, in order** (confirmed (code) at the addresses cited; the step works on a copy of the
  wanted position `C`, from the look-at point `L` along the unit direction `u` = (`C` − `L`) / |`C` − `L`|):
    1. The swing away (above) turns `C` about `L`.
    2. **Pull-in** (`0x001327f0`-`0x00132a20`), when the main ray or the side probes are blocked: `C` = `L` + `u` × the
       **nearest hit distance among the main ray and the six side probes** (the probes are as long as the main ray, so a
       face met at a slant by a probe can be nearer than the main ray's hit). With only side probes blocked and `+0x471`
       clear, the distance is instead the farthest probe hit, or, when that is nearer than last update's allowed
       distance, last update's distance moved toward it by 2 × `+0x1a0` (the time step, inferred from its other uses) of
       the gap. `C` is then moved off the hit's plane, and off a second probe plane if there is one, until it is `m` in
       front of it, with `m` = min(near plane × (1 − `n` · (−`u`)), **0.01 m**): almost nothing for a face met head-on.
    3. **Creep out** (`0x00132f5c`-`0x00133250`, [Heading](#heading)): when `C` is now farther from `L` than the
       allowed distance of the last update, it is put at that distance plus 4% of the gap (blocked) or 3% (clearing).
       A pull-in nearer than last update's distance stands at once. Confirmed (code).
    4. `Camera_PushOutOfHumans` (`0x00122728`) when `C` is more than min(`+0x300`, `+0x32c`) or 1 m from `L`.
       Confirmed (code).
    5. The aim point `P` work, including both radius-1.0 sphere pushes ([The aim point](#aim-point) step 3, and again
       in `0x0012f858` after it raises `P`): those pushes move `P` (or `+0x240` with two targets), **never `C`**.
       Confirmed (code).
    6. **Raise when blocked** (helpers, below) lifts `C`'s height only; its plan distance is unchanged.
    7. The **wall push** (below), only while `+0x464` is set: the one sphere push of the camera itself, radius the
       near plane + 10⁻⁵.

  So the distance a blocked view leaves is the nearest of the seven hits, less up to 1 cm; the near plane is not kept
  clear of the face unless the wall push runs. In the street run above the camera came to rest 0.25 m in front of the
  disabled panel; a slanted side probe meeting the panel nearer than the main ray fits that (inferred). (The sway
  `+0x3f8` is the sprint's, at most 0.028 m: [The aim point](#aim-point) step 2.) The [aim point](#aim-point) gets its
  own 1.0 m push. **Wall push** (only while `+0x464` is set, set by [choose a clear heading](#collision-helpers); one
  view per player; the final position's distance in front of a near-vertical face, `|n.z|` < cos 10°, under 1.05 × the
  near-plane radius, or the main ray blocked): a sphere push of the near-plane radius, then the camera is moved off the
  plane to that radius, the wanted and held positions are reset to the band's near edge on the line from the look-at
  point, `+0x45b` is cleared, the side factor on the side the camera is turning toward (inferred from the turn's sign)
  is set to −1 and the other to 1 ([right stick](camera-stick.md#right-stick)), and the lag becomes max(lag, 1): the
  next update takes the position at once. Confirmed (code) from `0x0013464c` to `0x00134a18`.
- **The lag it chooses for the next update** (`+0x388`), in this order, confirmed (code) from `0x00132a24`:
    1. **0.27** when the main ray was blocked (`+0x45b`), or when the full-block turn was given up (`+0x479` = −1)
       and `+0x471` is clear; **0.27 − 0.05 × s** when `+0x471` is set (set when a given-up turn finds one side
       open), `s` being the nearer side probe's free distance as a share of the probe length (0 to 1); else
       **0.22**.
    2. Back to **0.22** when the main hit is a ceiling (normal `z` below cos 150°) and a slope pitch `+0x3a4` is set.
    3. When neither `+0x45b` nor `+0x471` is set, the new value is reached only by **0.5% per update** from the old
       one (`old + (new − old) × 0.005`), so after a block the lag drifts back from 0.27 to 0.22 over a few seconds.
       Otherwise, when the camera moved and no timed heading target runs, it is scaled by
       `min(1, d × 0.2222) × 0.7 + 0.3`, `d` the free distance in front (so 30% of it at 0 m, all of it from 4.5 m).
- **Side factors** `+0x434` / `+0x438` are set to 1 at the end of every collision step except after the wall push
  above. They are not eased.
- **Recovered distance** `+0x380` eases toward the distance the probes allow by 10% per update; nothing reads it
  (inferred from the field's readers), so it can be left out.
- **No final line-of-sight test**: the position the step returns is used as it is (update step 20).

#### The step's helpers {#collision-helpers}

Confirmed (code) at each function; where the reading of a direction or a gate is not certain it says so.

- **Slope pitch** (`0x0012f3e0`, called at `0x00130c8c`). The height ray (down from the look-at point, the offset +
  0.5 m long) must hit a slope between **15° and 53.13°** (normal `z` from cos 15° down to 0.6, `0x005d91cc`). With
  `h` the horizontal direction from the look-at point to the camera, `d` the 3D one, and `n` the slope's normal:
    - **Camera uphill** (`h · n` < −cos 87°): a ray from the look-at point's x, y at feet + max(offset / 4, 0.25 m),
      along −`n`, as long as max(the camera's distance in plan, 6 m), mask `0x200`. If it hits the same plane (normals
      within 0.5°), `+0x460` = 1 and, when `d · n` < 0 (the camera below the slope's plane), the target is
      `asin(−d · n)`; `+0x3a4` moves 10% of the way toward it but never past it (`min`); otherwise `+0x3a4` = 0.
    - **Camera downhill** (`h · n` > cos 87°): the same ray from feet + 1.45 m; on the same plane, `+0x460` = 1 and,
      when `d · n` > 0, the target is `−asin(d · n) × (d · n) / 2`, eased 10% (`max`); otherwise 0.
    - **Use** (`0x00130c94`-`0x00130ef4`): while `|+0x3a4|` > 10⁻⁵ the wanted, held and last-wanted positions are
      turned about the look-at point by `+0x3a4` round the camera's horizontal side axis (a pitch), and the turned
      height is kept in `+0x3a0`; when `+0x460` was not set this update the offset first decays 10%. So on a slope
      the camera is raised off the uphill ground and lowered a little toward downhill ground (the sign inferred from
      the two cases). `+0x460` also ends the height hold, bounds the stick's target pitch (update step 16) and picks
      the 0.22 lag under a ceiling.
- **Tilt over camera obstacles** (`0x0012ec50`, before the collision step). The objects listed at `0x00715280` are the
  **moving vehicles**: `WorldObject_Init` (`0x003918b8`, the call at `0x00391adc`) adds an object only when its type's
  kind byte `+0x86` is 29 (`TYPE_MOVINGVEHICLE`) and player 1's follow camera already exists (`Cam_GetFollow(0, 0)`); no
  other flag is tested. On the disc that is six object types (`dyn_coney_car_a`, `dyn_hearse`, `dyn_ridecart`,
  `dyn_rogues_car`, `dyn_s_train_kill_p`, `dyn_turnbul_bus`, [Objects](../references/objects.md)). `WorldObject_Delete`
  removes it, the follow camera's constructor clears the list, and a 32nd vehicle is not listed. They are boxes: their
  type's size (`+0x78`, `+0x7c`, `+0x80`) halved, at their position and rotation. A sphere of radius max(the near plane,
  the player's capsule radius) is swept from the look-at point to the wanted position against each
  (`Sweep_SphereOrientedBox`); the first hit `t` < 1 is used:
    - when `t` = 0 or the view runs within 10° of the object's −y axis (`cos 170°`), the camera **tilts over** it:
      with `D` the camera's distance, `h` its height over the look-at point and `top` the box top + 1.0 m over the
      look-at point, if `h` < `top` the target is `asin(h / D) − asin(top / D)` and `+0x3a8` eases 90% toward it
      (`max`), `+0x461` set;
    - otherwise the camera is **pulled in** to `t × D − near` along the line, and if that moves it away from the last
      camera position `+0x1e0`, only 30% of the way from there.
    - While `|+0x3a8|` > 10⁻⁵ the wanted position is turned by it about the look-at point round the view's side axis;
      without a tilt this update it decays 10% per update.
- **Raise when blocked** (`0x0012f858`, when the step pulls the camera in). `s` = clamp((m − dist) / (m − 1), 0, 1), `m`
  = max(minimum distance, 0.6 × near edge), `dist` the pulled-in distance: 0 at `m`, 1 at 1 m. For a wall hit (normal
  `|z|` < 0.6), not aiming, the target a player: the camera's height moves `s` of the way up toward feet + 2.0 + 0.085 m
  (feet + 0.5 m or the look-at height in states `0xe0c00` / `0x2000`, feet + 0.145 × scale with the last argument set;
  inferred from those states to be crouching), never down. Then with one target, the main ray blocked, no clear heading
  latched (`+0x463`) and no timed move (`+0x475`), **choose a clear heading** (below); then the height moves `s` of the
  way to that target − 0.05 m once more, applied to the aim point `P` (one target; `+0x240` with two), and `P` is
  sphere-pushed again with radius half of 2.0 (1.0 m; 0.5 m on one sway path), the same push as [The aim
  point](#aim-point) step 3. Its result goes to the step's push flag (`+0x45a`). The camera is not pushed here.
- **Choose a clear heading** (`0x0012fd20`). Only when the player is less than **1.8 m** in front of the blocking
  face, not aiming, not holding someone in front, and the allowed distance is under 9 m (or he is in a fight stance
  that counts, or has one of state flags `0x3800f0c00`). It sets `+0x462`, `+0x463` and `+0x464` (the wall push), and
  casts 11 rays (mask `0x201`) from the look-at point: along the face's normal, and turned about the vertical by ±30°,
  ±45°, ±60°, ±77° and ±82°, each `L / cos(angle)` long (`L` the allowed distance); each scores its free length, at
  most `L`. The best average of three neighbouring rays wins (ties go to the straight one), and `+0x43c` = that ray's
  heading − 180°: update step 9 then turns the camera there over 0.1 s. The three latches clear when neither the
  camera nor the look-at point is within **1.65 m** in front of the blocking face (end of `0x00130990`).
- **Sphere test** (`0x001303c8`, switch 1, off by default). A physics sphere of the near-plane radius at the camera
  is collided with the physics world; hits on object kinds 0xc-0xe, 0x10 and 0x1c are ignored (what they are is not
  traced). Any other hit puts the camera at the contact point plus the near plane along the contact normal, except
  on a box body, where the camera is moved along the view line over a timer `+0x410` (0.15 s when unset) to stay
  two near planes off the box's nearer face (inferred from the distance it keeps).

**At runtime** (stick magnitude 1.0, `level99` checkpoint 1 from its start spot, where the walls hold the camera at
1.85 m; a run needs a stick magnitude of at least 0.95, [method](../guides/research-workflow.md#driving-pcsx2)): the
wanted position stood at 3.50 m (the 3.0-3.5 m leash band's far edge) from the sixth update of the run; the camera
itself was 3.02 m from the look-at point and 0.55 m above it (10.4°) after 1.2 s of running and reached 3.5 m after
about 2.3 s; standing again it settled at 3.49 m and the 13° target pitch. Confirmed (runtime), run
r-20261130-camera-cp1-latch.

### Combat camera {#combat-camera}

While the player fights with a lock-on, the follow camera pulls in and frames the enemy. Confirmed (code) in the
update at `0x0012bb00`-`0x0012bbe8`.

- **When**: one target, the target is player 1, the player is pad-controlled (per-player `+0x1b`), and
  `0x00233c50` holds: the mode `0x00510228` is not 0 (1 by default; `CfgAutoCloseMode` sets it, no script calls it),
  one player, the player rides nothing (`+0xc4`), and the player has a fight target (`0x00226e60`) with record flags
  `0x8` and `0x4` both set (L1 held at a target; with mode 2, also any update in the lock-on movement state
  `0x00241b90`). Confirmed (runtime), run r-20261130-camera-combat-l1 (the library state `pedestrian-grab`, scenario
  `combat_camera_l1`, L1 held facing the pedestrian): `+0x46f` 1 two updates after the press, 0 on the first update
  after the release. In `level99_combat.lua`'s sparring L1 is disabled
  (`EnableCommand(player, 6/8, 0)`) and the camera stayed off.
- **On entry** (`+0x46f` set): the band's wanted near edge is saved in `+0x3cc` (the sprint zoom's saved edge if
  one is held, else a wanted edge in progress, else the near edge) and set to **2.4 m**; unless `+0x3d0` holds a
  pitch, the **target pitch becomes 15°**. The band eases by `d × 4.5 × dt` per update (no timer, [Sprint
  zoom](#sprint-zoom) step 4), so 4.8 → 4.44, 4.134, 3.874, …, 2.4 in about 50 updates (to 0.001 m in run
  r-20261130-camera-combat-l1); the zoom step follows it (30° below 3.72 m).
- **Each update while on**: `0x0012e9a8` takes the enemy's point (its position plus half its [body point](#body-point)
  `+0x4e0`, the hips in the body's frame, not turned by his heading, so about 0.5 m up; an object's position + 0.5 m)
  and the angle at the look-at point between the camera's horizontal view and the direction to the enemy; outside
  25°-29° it yaws by `(angle − 27°) × 0.455` toward 27°; the turn is capped at 640°/s (`11.17` rad/s) when the enemy is
  more than 29° off, not when it is under 25°. So **the enemy is held 27° off the view's centre**, beside the player.
  This counts as this update's turn: auto-follow and keep-in-view do not run. Confirmed (code).
- **On exit**: the wanted near edge is set back to the saved `+0x3cc`, which is cleared; the band eases back the same
  way (2.4 → 2.76, 3.066, …, 4.8 in the same run). **The target pitch stays 15°** until the next `CameraReset` or
  `CfgFollowCamera` (still 15° 218 updates later in that run).
- Shakes started while it is on are 0.66 as strong, and the pad's rumble thresholds are lowered by a quarter
  ([Shake](camera/index.md#shake)).

### Runtime checks {#runtime-checks}

Traces in `level99` checkpoint 1 (loaded with the `load-checkpoint` recipe, then attached to), Rembrandt, read once
per update with the scripted pad; each bullet names its run. "Wanted position" is `+0x250`, the camera's own position
`+0x10`.

- **Position lag.** With the player moved 2 m away in one write, the gap between the camera and its wanted position
  shrank by a factor of 0.78 per update once the wanted position had settled (0.226, 0.176, 0.137, 0.107, 0.084 m),
  with `+0x388` reading 0.220: 22% per update (confirmed (runtime), run r-20261130-camera-cp1-stick-lag). `+0x388` was
  0.156 standing at the start spot (pulled in by a wall) and climbed to 0.228 within 0.5 s of running into the open,
  the 0.5%-per-update drift of [World collision](#collision) (confirmed (runtime), run r-20261130-camera-cp1-latch).
- **Leash band.** While running, the wanted position stays 3.50 m from the look-at point (the band's far edge);
  standing, it stays wherever it was inside the band (3.00 m at the start). At the start spot the camera itself is
  pulled in to 1.85 m by the walls and recovers to 3.5 m over about 2.3 s of running. Confirmed (runtime), run
  r-20261130-camera-cp1-latch.
- **Right stick yaw.** Full deflection right (raw x = 255): the wanted position turns by exactly 5.00° per update
  (150°/s) from the first update; the camera's own yaw follows with the position lag, reaching about 5° per update
  after 0.4 s, and coasts for a few updates after release. The 0.334 s hold timer `+0x368` read 0.301 (one update
  counted down) while the stick was held. Confirmed (runtime), run r-20261130-camera-cp1-stick-lag.
- **Right stick pitch.** Full deflection up: `+0x3b8` = 85°/s; the pitch target `+0x3b4` stopped at the upper limit
  `+0x3ac` = 30°, which is the one-player (`0x0050b19c` = 1) case at the close zoom (zoom step 4.8). The view's pitch
  eased from 13° to 30° behind it. Confirmed (runtime), run r-20261130-camera-cp1-stick-lag.
- **Why auto-follow can stay off: the blocked-view latch.** From the start spot (left stick 100 % up for 35 updates,
  then 70 % up and 70 % left, then released) `+0x45b` was 1 from the start through the 14th update of the run, while
  the walls held the camera in, and 0 after. `+0x45c` and `+0x45d` were 1 from the start and stayed 1 through the run
  until the player, slowed to a walk against a wall, was nearly stopped (update 128 of 200). The camera's wanted
  position turned 0° of its own on every update while they were set (its angle about the new look-at point, before and
  after the update), except −2.4° on the update `+0x45b` cleared. So a blocked view at the start of a run keeps
  auto-follow off until the player stops. In the street the run starts in the open, nothing is latched, and the rule
  turns. Confirmed (runtime), run r-20261130-camera-cp1-latch; the older reads that showed the rule turning once the
  latches were written to 0 are in [How this was checked](#checked-follow).

### In the street {#street}

Traces from the street saves (in `level99`'s world, [Feel comparison](feel.md)), Rembrandt, the camera read every
update while a scripted pad played; each bullet names its run. The per-pad option bytes `0x0050b240` / `0x0050b248`
were 1 (the auto-centre rule) and `0x0050b19c` was 1: confirmed (runtime), run r-20261130-camera-street-band.

- **Band and distance.** The leash band was **4.8-5.3 m** (`CfgFollowCamera`'s default 4.8 and + 0.5), the hard band
  as described (far edge + 0.35 m): the camera stood 5.30 m from the look-at point, 5.49 m walking and 5.65 m
  running, at pitches of 13°, 12.6° and 11.1°. Confirmed (runtime), run r-20261130-camera-street-band.
- **Auto-follow runs.** The wanted position turned about the look-at point by the auto-centre rule's rate
  (`(a − 45°) × 2.444 + 45°` per second above 22.5°, 200°/s from 90° to 100°, falling to 60°/s at 157.5°) when `a` is
  the angle between the player's new facing and the camera's view at the start of the update (its position then to its
  look-at point); the per-update check against the turn rate it writes is below. When it turns at all is set by the
  gaits ([Heading](#heading)); an older, wider read is in [How this was checked](#checked-follow). Because the stick is
  turned by the camera, a stick held 90° to the side makes the player run in a circle. **Which camera turns the stick**
  (confirmed (code)): `Pads_Update` (`0x001454a8`, step 2 of [`Humans_Update`](tasks.md#humans-update), before the
  locomotion; the cameras update last) builds the matrix from the player camera's orientation (vtable slot `+0x224`, the
  `+0x20` that faces the aim point) as left by the previous update, stores it at `0x005ddc90 + player × 0x10`, and
  `Pad_Update` (`0x00144fb0`) turns the stick `(x, y)` by its x and y axes and restores the stick's length (reversed
  while `+0x455` is set). The stored quaternion is reused instead only while the follow camera's `+0x473` is 0; the
  constructor, `Cam_Follow_Deactivate` and a stick at rest set it to 1, and only the co-op view change (`0x001276a0`,
  its third argument) can clear it. So in one-player play the stick's frame is exactly the orientation the auto-centre
  rule measures `a` from. Inferred check, with the locomotion's turn ([Characters](characters-locomotion.md#locomotion),
  18° limit, ease to 2.0 rad, carry 0.8; steady step = 5 × 18° × ease(`e`)): at the run's circle the original turns
  6.37° an update, so `e` = 90° − 76.6° + 6.37° = 19.8° before the step, and the rule gives 6.47° (194°/s), near the
  196°/s measured below. **The circling rate** (slot 1, the stick held to the side for 120 updates after 30 updates
  straight up; rates averaged over updates 100-158; confirmed (runtime), run r-20261130-camera-street-circle-walk, the
  walk; confirmed (runtime), run r-20261130-camera-run-circle, the run; confirmed (runtime), run
  r-20261130-camera-street-circle-diag, the diagonal):

  | Stick | Gait | Player's turn | Rule's turn about the look-at point | Leash drag | `a` |
  | --- | --- | --- | --- | --- | --- |
  | 35 % sideways | walk, 1.63 m/s | **143°/s** | 127°/s | 16°/s | 77° |
  | 100 % sideways | run, 7.80 m/s | **196°/s** | 122°/s | 73°/s | 74° |
  | 70 % / 70 % (a full diagonal) | run (gait 4) on 44 of the 59 updates, gait 3 on 116-130; 6.92 m/s on average | 62°/s | 18°/s | 45°/s | 35° |

  "Rule's turn" is the wanted position's rotation about the **new** look-at point (what the auto-centre rule adds;
  the leash moves it only along that line), "leash drag" the rotation of the old wanted position from the old to
  the new look-at point (the target's sideways move); they add up to the camera's turn, and the player's facing
  turns with the camera, `a` steady. The 122°/s and 127°/s an earlier reading gave as the circling rate are the
  rule's share alone: the original circles at **196°/s** at a run. The `a` in that table is measured to the
  look-at point, which is why the rule's turn came out 3-10°/s above the formula. The rule measures `a` against the
  camera's orientation, which faces the aim point. Re-recorded (the `run_circle` scenario, with the
  orientation `+0x20`, the aim point and the turn rate `+0x360` that `0x0012d688` writes): with `a` taken from the
  previous update's orientation and this update's facing (−sin h, cos h) for the heading h, the formula gives the
  written rate to 0.1°/s on every update except two on the 90° boundary itself. At the run's steady circle that `a` is
  76.6° (122.2°/s), while the view to the look-at point gives 74.0°: the aim point sits 0.17-0.40 m off the look-at
  point. Confirmed (runtime), run r-20261130-camera-run-circle.
- **Sprint zoom.** From the first update at the sprint gait the band's near edge went 4.8 → 4.569, 4.379, 4.221,
  4.085, 3.968, 3.863, 3.770, 3.686, 3.607, 3.533, 3.462, 3.391, 3.315, 3.216, 3.0 (the far edge 0.5 more), and the
  target pitch `+0x3b4` fell by 0.4286° per update from 13° to **7°**: both over 14 updates. In the sprint the camera
  settled 4.70 m from the look-at point at a pitch of 5.2°. Both went back the same way over 14 updates, starting
  8 updates after the run stop began (the body at about 2.5 m/s). A run (gait 4) did not change them. Confirmed
  (runtime), run r-20261130-camera-street-band.
- **Right stick.** Yaw at 30, 60 and 100 % to the right (raw x 189, 217, 255): 74.8, 106.7 and 150.0°/s applied to
  the wanted position from the first update, as the table above gives. Pitch up at 100 %: the target rose 85°/s to
  the upper limit **40°** and stayed there after release. Confirmed (runtime), run
  r-20261130-camera-street-right-stick.
- **Look-at height after a climb's rise** (slot 8, the feet rising 1.28 m onto a trash can and 2.69 m onto a roof):
  the look-at point moved **20 % of the way** to feet + 1.4 m per update for 4-7 updates, then covered the last
  0.5-0.6 m in 2 updates, so the view's pitch stayed at 3.6° or more. Confirmed (runtime), run
  r-20261130-camera-trashcan-climb.
- **Fences.** Through a running fence climb (slot 7, material 30) the camera stayed 4.9-5.4 m away while the fence stood
  between it and the player (confirmed (runtime), run r-20261130-camera-fence-climb), and passed through the fence
  afterwards without pulling in: its collision does not see that fence, because every ray of the collision step excludes
  its material ([World collision](#collision)). Nor did a **disabled** two-sided panel of `level99`'s mesh pull the
  camera in (triangles 26 and 27, material 91, flags `0xf442`: bit 0 clear, 4.06 m wide and 2.65 m tall across the run's
  path at `y` = 31.17, read from the save's RAM); slot 7 has 8 disabled triangles (that panel, two of material 187
  `STOREDOOR_GLASS`, four of material 2 `GLASS`) and slot 1 none, while every triangle on the disc is enabled, so the
  game switched them off ([Collision](collision.md#chunks), `0x0034fba0`). The main ray tests disabled triangles but
  recasts without them when the look-at point is within 0.5 m of the plane ([World collision](#collision)), which is the
  case here (inferred from the recast rule; the panel's data and the disabled counts are confirmed (runtime), run
  r-20261130-camera-mesh-disabled-fence, and for slot 1 confirmed (runtime), run
  r-20261130-camera-mesh-disabled-street).

## In Coney {#coneys-implementation}

`src/camera/follow_camera.*` (`FollowCamera::update()`, `stepAim()`) is the follow camera, stepped after the human by
`src/human/player.*`; `src/camera/follow_collision.*` holds its rays against the collision mesh. How each step is built,
its stand-ins and Coney's choices: [Engine: camera, the follow camera](../engine/camera.md#follow); the long fall's
former difference: [Coney's long falls](../engine/camera.md#long-fall-coney).

- **The landing update after a long fall** differs ([the open question](#q-long-fall-landing)).
- **Climbs and fences**: a camera that jumps on every climb is missing the aim point's and the look-at point's eases
  ([Climbs](#climbs)); the face that once pulled Coney's camera in 0.19 m behind the player at slot 7 is the disabled
  panel of [In the street](#street).
- **The height hold**, the slope case, the takeover, aiming and two targets are not built ([Engine:
  camera](../engine/camera.md#follow)).

## Open questions

- **The circling rate** (answered): the original circles at 196°/s at a run and 143°/s at a walk (runs
  r-20261130-camera-run-circle and r-20261130-camera-street-circle-walk); the 122°/s and 127°/s first given were the
  rule's share ([In the street](#street)). The rule's `a` is measured from the camera's orientation, which faces the aim
  point. Measured that way, the formula matches the turn exactly.
- **The sprint zoom** (answered, [Sprint zoom](#sprint-zoom), with its gates: no enemies or the nearest within 12 m,
  and `0x0050b19c` the number of player cameras).
- **The collision step** (answered, [World collision](#collision)): the table of fractions is never read, and the side
  angle history (`+0x428`-`+0x430`) drives the centring in a gap.
- **The combat camera's 0.4 keep-in-view** (answered): `0x0012e170(0.4)` keeps the player's brain target (brain
  `+0x124`) in view while he is in a fight stance that counts for the camera and no
  secondary target is watched ([update step 9](#update)).
- **Teleports** (answered): `Teleport` / `TeleportToFlag` do not touch the cameras. Confirmed (code): neither
  `Object_Teleport` (`0x00385bb8`) nor `Object_TeleportToFlag` (`0x00385db0`) calls the camera code. Neither do the
  human's set-transform slot (`Human_SetTransform` `0x0023d440`: pair break, ground ray, brain heading, "moved" marks
  `+0x1b3` and `+0x54` bit `0x40000000`) or slot `+0x14c` (`Human_ResetMotion` `0x0023f158`: velocities and turn
  zeroed, transform re-applied), and the only reader of `+0x1b3` is `Human_GetNavPolygon`. So the follow camera sees
  only the target's new position. Its look-at point follows a move of more than 0.8 m at 20% of the gap per update
  ([update step 5](#update)), and once the held position is more than 1.3 × the maximum distance from the look-at
  point (or 30 m above or below it), step 7 puts it behind the player as `CameraReset` does, with one player camera
  only. A script that wants a cut calls `CameraReset` itself (inferred: the camera's path for a long move follows from
  those two steps; not seen at runtime). Coney builds both steps and no longer cuts after a placement
  ([Placing a human](teleports.md#camera)).

### The landing update after a long fall {#q-long-fall-landing}

In the last one or two updates in the air Coney's view tips up to
43-68°, while the original's stays where it was ([Long falls](../engine/camera.md#long-fall-coney)). Inferred from the
traces; what the original's follow camera does on the landing update is unread.

## How this was checked {#checked-follow}

The old PCSX2 reads of this page predate the run records. The claims they once backed are graded above on the code;
what each read showed is kept here with its method.

- **`level99`'s values**: PCSX2 2.9.94, `level99` checkpoint 1, the follow camera object read over PINE: the
  `CfgFollowCamera` values of the field table, and band 3.0 / 3.5, zoom step 4.8 and upper pitch limit 30° in every
  checkpoint 1 state.
- **The aim point's lead**: the same reads gave 0.363 m standing and 0.365 m running between the look-at point and the
  aim point.
- **The blocked-view latch**: slot 1, stick 100 % sideways: the rule turned 110-129°/s every update at gait 4; with
  `+0x45b` written to 1 before each of 21 updates it turned 0 on each of them, and 129°/s again on the next.

- **Auto-follow in the street, the wide read** (2026-10-05, the street saves): the wanted position's turn matched
  the auto-centre rule within 5°/s on average from 30° to 90° over 656 updates of walks, runs, sprints and turns; just
  above 22.5° it turned slightly the other way, as the rule's negative rate says. It turned while walking, running,
  sprinting and in the air, and not while standing, during the walk and run start clips or during the landing clip
  436. The 2026-11-30 runs re-checked the walk and run circles only. The same read gave the walk's circling rate for
  the stick at 60 % and 80 % as at 35 %.
- **The sprint zoom's other fields** (the street saves, before the run records): `+0x34c` read 3 on the first update
  at gait 5; `+0x466` was 1 from then until the run stop's first update, when `+0x448` became that time + 250 ms; 8
  updates later `+0x34c` read 4.8, and on the 15th update of the way back `+0x448` read 0 and `+0x3e4` −FLT_MAX. The
  saved zoom distance `+0x3e8` was 6.6 (the maximum). The 2026-11-30 street-band run did not trace these fields.
- **The look-at height in a jump**: during a jump the look-at point followed the feet directly (slot 8, 2026-10-05).
- **Auto-follow at checkpoint 1, not seen** (2026-10-04): running at 7.8 m/s with the facing held 63-78° from the view
  for 1.5 s, the wanted position turned only as the moving look-at point dragged it, with the auto-centre option on
  and with `0x0050b240` written to 0 (the default rule), although every gate of [Heading](#heading) readable over PINE
  passed (`+0x444` = 1, record words `+0x00` and `+0x08` zero, `+0x460` = 0, `+0x320` = −1, `+0x368` = 0, `+0x455` = 0,
  `+0x474` = 1, the run clip's descriptor flags 0).
- **The latch written to 0** (2026-10-06): the latch run from the start spot with `+0x45c` and `+0x45d` written to 0
  before every update: they came back while `+0x45b` was 1, stayed 0 after, and once the stick went diagonal the wanted
  position turned 0.6-1.6° per update of its own (18-47°/s), the auto-follow rule at work. The same read had `+0x45b` at
  1 for the first 19 updates and the latches clearing on the second update after the player stopped. The 2026-11-30
  run (r-20261130-camera-cp1-latch) did not write the latches.
- **The run's distance at checkpoint 1** (2026-10-04): after 1.2 s of running the camera was 3.16 m from the look-at
  point and 0.70 m above it (−12.8°); the 2026-11-30 run from the start spot read 3.02 m and 0.55 m at that time.
- **The 40 m fall by eye**: a PCSX2 frame at 56 updates, 14 m above the street, showed the horizon and the buildings
  (the screenshot method below); the 2026-11-30 runs did not repeat it.

**Several heights**, how it was done (a recipe for `coney-tools pcsx2`): the scenario's `setup` adds `rise` to the
player's transform height (`tf(player) + 0x8`, `f32`) at frame 5, once; for a single frame, launch the scenario's
patched state copy with `pcsx2 launch`, pause through the debug server, write the scripted pad's rest bytes
(`0x005de3aa`-`0x005de3af`: `ff ff 80 80 80 80`), find the player's transform as the entry of the table at `0x00714b00`
(0x20 each) whose position is the trace's first row (entry 2 in slot 1), add the height at `+0x8`, and
`pcsx2_frame_advance` two frames per update before `pcsx2_screenshot`.
