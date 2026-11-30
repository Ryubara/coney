---
kind: topic
system: camera
owns:
  ranges: ["0x001204f0-0x00120868", "0x00123ea0-0x00124778", "0x00134b90-0x00136068", "0x00142260-0x00142f98"]
---
# Camera: locked, fixed, path, third-person and hood cameras

Verified against: `SLUS_212.15` (NTSC-U); runtime claims cite run records.

## Summary

The cameras a level script places: a locked camera that stays where it was put (the tutorial's cut-aways), a fixed
camera that turns to watch its targets, a path camera that flies a curve through points, a third-person camera behind a
target and a hood camera on a vehicle, and how a script's three angles turn into a camera's view. Rail cameras are on
[Rail cameras](camera-rail.md); the blends that reach and leave these cameras on [Camera](camera/index.md#blends).

## Map {#original-structure}

Five classes of `Camera/`, each a range of its own (inferred from the class order of
[Camera](camera/index.md#original-structure)): the third-person camera from `0x001204f0` to `0x00120868`, the fixed
camera from `0x00123ea0` to `0x00124778`, the hood and locked cameras from `0x00134b90` to `0x00136068`, and the path
camera from `0x00142260` to `0x00142f98`.

### `Cam_3rdPerson` (type 16) {#fn-3rdperson}

| Behaviour | Function | Section |
| --- | --- | --- |
| The third-person update | `0x001205e8` `Cam3rdPerson_Update` | [Fixed and third-person](#fixed-third) |

### `Cam_Fixed` (type 0) {#fn-fixed}

| Behaviour | Function | Section |
| --- | --- | --- |
| The fixed camera's update | `0x00124690` `CamFixed_Update` | [Fixed and third-person](#fixed-third) |
| The look-at point and its damping | `0x00124000` `CamFixed_ComputeLookAt`, `0x00124248` `CamFixed_SmoothLookAt` | [Fixed and third-person](#fixed-third) |

### `Cam_Hood` (type 11) {#fn-hood}

| Behaviour | Function | Section |
| --- | --- | --- |
| The hood camera's update | `0x00135138` `HoodCam_Update` | [Hood and third-person](#hood-third) |

### `Cam_Locked` (type 1) {#fn-locked}

[Locked cameras](#locked-cameras).

| Behaviour | Function | Section |
| --- | --- | --- |
| Angles to an orientation | `0x001353e0` `CamLocked_BuildOrientation` | [Scripted camera angles](#scripted-angles) |
| The locked camera's update | `0x00135680` `CamLocked_Update` | [Locked cameras](#locked-cameras) |
| Keep the listed humans in view | `0x00135ca8` `LockedCam_KeepHumansInView` | [Locked cameras](#locked-cameras) |

### `Cam_Spline`, the path camera (type 3) {#fn-spline}

[Path cameras](#path-cameras).

| Behaviour | Function | Section |
| --- | --- | --- |
| Start the path from a camera's view | `0x00142368` `CamSpline_Start` | [Path cameras](#path-cameras) |
| Fly the curve | `0x001426c0` `PoizoCam_Update`, `0x00142db8` `CamSpline_EvalCurve` | [Path cameras](#path-cameras) |

## Data

The class fields are on [The base camera object](camera/index.md#the-base-camera-object); the rest are given with the
functions that use them.

## Behaviour

### Locked cameras {#locked-cameras}

A locked camera (type 1, `CameraCreateLocked`) stays where it was put, looking along its heading and pitch. Its update
(`0x00135680`) places it, aims it at a point 3 m ahead along its forward, keeps it out of walls with a line-of-sight
test from its position, runs `0x00135ca8` and applies the [shake](camera/index.md#shake). Its orientation comes from
three angles in degrees, by the conventions of [Scripted camera angles](#scripted-angles). `0x00135ca8` does not track:
each human `CamLockLocked` lists (none in `level99`) that comes within 0.3 m of the view's left or right edge is pushed
back inside, an invisible wall at the frame's sides (confirmed (code)). The test point is 1.4 m above the physics body;
the camera's planes 0 and 1 (camera `+0x70`, inward normals; left and right inferred from their order) are tried in
turn, and the first one the point is within 0.3 m of pushes it to exactly 0.3 m inside; the sideways part of the step is
clipped by a world ray, and the feet are snapped to the ground (ray from 2.4 m up, 3.4 m long). Details in
[`CamLockLocked`](../references/bindings/camera.md#camlocklocked). Confirmed (code).

### Scripted camera angles {#scripted-angles}

`CameraCreateLocked(name, {x, y, z}, fov, heading, pitch, roll, near, far)` (binding `0x00365d38`: Lua arguments 4, 5
and 6 go to `+0x200`, `+0x204`, `+0x208`) and `CamAddPoizoPoint({x, y, z}, heading, pitch, roll, time, callback)`
(binding `0x00366e18`) take the same three angles in degrees and turn them into the camera's orientation quaternion the
same way: `CamLocked_BuildOrientation` (`0x001353e0`) and `CamSpline_AddPointAngles` (`0x00142ac8`) are the same code.
Confirmed (code) at both:

1. Three axis quaternions, each `(axis × sin(a/2), cos(a/2))` with `a` = angle × π/180 (`sinf` `0x004b8c40`,
   `cosf` `0x004b8a70`): `qh` about world +z (`0x00511700`) by the heading, `qp` about +x (`0x005116e0`) by the
   pitch, `qr` about +y (`0x005116f0`) by the roll. Confirmed (code).
2. `q = qh ⊗ qp ⊗ qr`, Hamilton products (the vector-unit sequence at `0x00135568` computes
   `(w1·v2 + w2·v1 + v1 × v2, w1·w2 − v1·v2)` with `qh` on the left, then the result times `qr`). With column
   vectors that is `R = Rz(h) · Rx(p) · Ry(r)`: the pitch turns about the camera's own right axis after the
   heading, and the roll about its own forward axis; the pitch is not about world x. Confirmed (code).
3. `q` (x, y, z, w) is stored at `+0x20` (and `+0x1f0` for a locked camera, the orientation it keeps). It maps the
   camera's local axes to the world ([Axes](camera/index.md#the-base-camera-object): +x right, +y forward, +z up), as
   `Quat_AxisY` (`0x003363b0`: `(2(xy − wz), 1 − 2(x² + z²), 2(yz + wx))`) reads it. Confirmed (code).

So, with `h`, `p`, `r` the script's angles:

| Axis | World vector |
| --- | --- |
| forward (+y) | `(−sin h · cos p, cos h · cos p, sin p)` |
| up (+z) | `(cos h · sin r + sin h · sin p · cos r, sin h · sin r − cos h · sin p · cos r, cos p · cos r)` |
| right (+x) | `forward × up`; with `r` = 0 it is `(cos h, sin h, 0)` |

- **Heading** 0 looks along world +y and **grows anticlockwise** seen from above (90 looks along −x). This is the
  opposite way round from the characters' headings and `Vec_FromHeading` (`(sin h, cos h)`, clockwise,
  [Maths](maths.md)): a camera heading `h` looks where a character heading `−h` faces.
- **Pitch positive looks up**, negative looks down: every `level99` locked camera that looks down at the street has
  a negative pitch (−2.7° to −27.7°).
- **Roll positive** tips the camera's top toward its right (+x). Of the 362 `CameraCreateLocked` and
  `CamAddPoizoPoint` calls in the disc's scripts (constant arguments), **7 pass a roll**, all locked cameras and all
  small: `level87`'s tag cameras `one` −0.1°, `ten` **−4.6°**, `eleven` 0.9°, `thirteen` 0.4°; `level95`'s two
  new-item shots 0.4°; `level84_final`'s `MercyCam` 0.4°. At 0.4° the horizon tips about 2 pixels across half the 640
  width (320 × tan 0.4°), so only `ten` shows clearly. The other rolls in the game: the **mugging shot's Dutch tilt**
  of 15° or 11° ([Mini-game and mugging cameras](camera-minigame.md#mini-mug)), and the follow camera's eased roll
  (`Cam_Follow_EaseRoll` `0x0012ac58`: `q` = orientation ⊗ (0, sin(r/2), 0, cos(r/2)), a turn about the camera's
  own +y, its view axis), whose target `+0x404` only the constructor writes (0), so it stays 0.
  Confirmed (code) for the roll's maths and `+0x404`; the counts are a survey of the disc's scripts.
- **What the view needs for a roll**: nothing beyond the camera's own axes. The original draws through the current
  camera's orientation quaternion (`+0x20`): the view matrix below takes **up = `Quat_AxisZ(q)`** with right and
  forward from the same `q`, so a roll tips the picture with no separate step. A port that rebuilds the view from
  the eye, the look-at point and the world's +z drops it; one that carries `Quat_AxisZ(q)` (or `q` itself) to the
  renderer keeps it. To see it, use `level87`'s camera `ten`.
- The locked update (`0x00135680`) then rebuilds the same orientation each frame: the eye is the position
  (`+0x1e0`, also `+0x10`), the target the eye + 3 m × `Quat_AxisY(q)`, the up hint `Quat_AxisZ(q)` (`0x00336458`),
  through `Mat_LookAtUp` (`0x00337168`) and `Mat_ToQuat`, so the roll survives (the default up hint of
  `Mat_LookAt` would drop it). Its look-at point is that target. Confirmed (code).
- The **view matrix** (world to camera) is the inverse of `[right, forward, up]` placed at the eye: camera-space
  `(x, y, z) = (right · (P − eye), forward · (P − eye), up · (P − eye))`, with +y the depth; the lens is on
  [The streamed world](world.md#player-camera).

**Runtime check** (confirmed (runtime), run r-20261130-camera-locked-level99: the library state
`breakable-fence-flash`, `level99` checkpoint 3, every locked camera object read from the handle table `0x006ebd38`
slots `0x3c`-`0x6b`). The angles at `+0x200`-`+0x208` are the script's; `+0x20` equals the formula above to 5 decimals
for all eight (an older read also made each one current through player 1's current-camera word `0x005d9150` and saw
its shot):

| Camera | Position | h, p, r | fov / far | Quaternion `+0x20` (x, y, z, w) | Forward |
| --- | --- | --- | --- | --- | --- |
| `VerminCar` | 60.925, 43.425, 2.146 | 151.47183, −11.52631, 0 | 65 / 107.3 | −0.02474, −0.09732, 0.96427, 0.24515 | −0.4680, −0.8609, −0.1998 |
| `PedCam` | 44.246, 39.242, 1.752 | 49.16566, −2.67624, 0 | 50 / 150 | −0.02124, −0.00971, 0.41589, 0.90911 | −0.7558, 0.6532, −0.0467 |
| `VerminWait` | 50.613, 43.172, 1.936 | 21.78949, −6.02318, 0 | 50 / 72.6 | −0.05159, −0.00993, 0.18874, 0.98062 | −0.3691, 0.9234, −0.1049 |
| `FenceCam` | 47.497, 37.941, 3.507 | 177.78334, −11.85450, 0 | 50 / 150 | −0.00200, −0.10325, 0.99447, 0.01924 | −0.0379, −0.9779, −0.2054 |
| `ClimbPoizo` | 64.084, 15.313, 9.375 | 143.57188, −27.69311, 0 | 50 / 150 | −0.07480, −0.22733, 0.92229, 0.30348 | −0.5258, −0.7124, −0.4647 |
| `JumpCam` | 57.213, −1.465, 6.173 | 88.01634, 0.31346, 0 | 50 / 150 | 0.00197, 0.00190, 0.69476, 0.71924 | −0.9994, 0.0346, 0.0055 |
| `VerminFencePoizo` | 25.282, 6.984, 2.012 | −90.95051, −3.46206, 0 | 50 / 150 | −0.02118, 0.02154, −0.71262, 0.70090 | 0.9980, −0.0166, −0.0604 |
| `BreakFencePoizo` | 23.674, 0.423, 1.087 | 178.03990, 4.13726, 0 | 50 / 150 | 0.00062, 0.03609, 0.99920, 0.01709 | −0.0341, −0.9968, 0.0721 |

All eight have near 0.1. In `level80` (checkpoint 1, the "Let's Go" tutorial) the current camera is `StartCam1`
((−194.746, 130.353, 2.699), h −163.123, p −3.893, fov 65, far 150): `+0x20` reads (−0.00498, 0.03360, −0.98860,
0.14666), the formula's quaternion (confirmed (runtime), run r-20261130-camera-level80-start; an older read had it
negated; both are the same rotation), and `level2`'s first camera `StartLock` ((453.389, 203.602, 15.861), h −111.904, p
−19.474) reads (−0.09469, 0.14013, −0.81663, 0.55182), the formula's to 4 decimals; confirmed (runtime), run
r-20261130-camera-level2-start. **Worked example**, `FenceCam` (`level99_lesson2`, checkpoint 3, the shot of Vermin
going over the chain-link fence):
`CameraCreateLocked("FenceCam", {47.497, 37.941, 3.507}, 50, 177.78334, −11.85450, 0, 0.1, 150)`. `qh` = (0, 0, sin
88.892°, cos 88.892°) = (0, 0, 0.99981, 0.01934); `qp` = (sin −5.927°, 0, 0, cos −5.927°) = (−0.10326, 0, 0, 0.99465);
`q = qh ⊗ qp` = (−0.00200, −0.10325, 0.99447, 0.01924), as read. Forward = (−sin 177.78° · cos 11.85°, cos 177.78° · cos
11.85°, sin −11.85°) = (−0.0379, −0.9779, −0.2054): south, 11.9° down. Up = (−0.0079, −0.2053, 0.9787), right =
(−0.9993, 0.0387, 0); look-at point (47.383, 35.007, 2.891), as read at `+0x180`. View translation (right, forward, up
rows times −eye) = (45.994, 39.622, 4.733). The frame looks down the alley at the fence from above head height; read
with the pitch's sign flipped it would look 11.9° up, over the fence into the buildings.

### Path cameras {#path-cameras}

A path camera (`CamSetupPoizo`, points added with `CamAddPoizoPoint` / `CamAddPoizoPointCam`) holds at most 8 points
and moves along a Catmull-Rom curve through them, slerping between the points' orientations; a point's time is the
time to the **next** point. Its update (`PoizoCam_Update`, `0x001426c0`) runs only while it is player 0's current
camera, so a script makes it active itself. Confirmed (code); details per call on
[Cameras](../references/bindings/camera.md#camsetuppoizo).

### Fixed and third-person cameras {#fixed-third}

- **The fixed camera** (type 0, [`CameraCreateFixed`](../references/bindings/camera.md#cameracreatefixed)) stands at
  one point and looks at the average of the humans on the shared target list plus an offset; its target is put on
  that list. Confirmed (code) at `0x00124690`.
- **The third-person camera** (type 16, [`CameraCreateThird`](../references/bindings/camera.md#cameracreatethird))
  sits a distance behind its target's facing, eased 10% an update toward it, a height above the look-at point and
  swung by an angle. Confirmed (code) at `0x001205e8`.

### Hood and third-person cameras {#hood-third}

- **Hood** (`Cam_Hood`, type 11, `CamSetupHood`): each update (`0x00135138`) it sits on its vehicle at the **mount
  offset `+0x200`** in the vehicle's frame (`0x00134d78`: x along the vehicle's x axis, y along its y axis, z added to
  the height; default **(0, 0.3, 1.7)**), looks at the mean position of the players that still count raised by the
  **look offset `+0x1f0`**'s z (`0x00134f08`, which reads `+0x1f8` only; default **(0, 0, 1.53)**), and steps its
  field of view toward the wanted one `+0x214` by at most `dt` degrees per update, so **1° per second**. Confirmed
  (code). `+0x214` is 60, set by the constructor and copied by `CamHood_CopySettings`; `CamSetupHood` sets the fov
  itself, not `+0x214`, so a script's 65° drifts back to 60° over 5 s (confirmed (code); the arithmetic, not seen at
  runtime).
- **Third person** (`Cam_3rdPerson`, type 16, `CameraCreateThird`): each update (`0x001205e8`) the look-at point is the
  target's position plus the offset (default (0, 0, 1.5)); the orientation eases 10% toward the target's; the camera
  stands `distance` (default 5.1) behind along it and `height` (default 1.8) up, swung by `angle` about the look-at
  point. Confirmed (code).

## In Coney {#coneys-implementation}

`src/camera/locked_camera.h` (`camera::keepInView()`, `camera::scriptedOrientation()`), `src/camera/path_camera.h`,
`src/camera/fixed_camera.*` and `src/camera/third_camera.*`; their readings and what is left out: [Engine: camera,
locked and path cameras](../engine/camera.md#locked) and [the fixed and third-person cameras](../engine/camera.md#rail).

## Open questions

None known.
