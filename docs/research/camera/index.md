---
kind: system
system: camera
owns:
  ranges: ["0x0011b770-0x00143ea0"]
  functions: ["0x0041ab30", "0x0041ab60"]
---
# Camera

Verified against: `SLUS_212.15` (NTSC-U); runtime claims cite run records.

## Summary

The camera is what the player sees through: behind him in normal play, cut away to a fixed shot when a level wants one,
sliding along a rail in a chase, flying a path in a cut-away, and filming a finisher or a mugging from set angles. This
page is the system's own: the camera manager (the factory, the per-player slots, the camera stack and the update), the
base camera every class shares, the blends between cameras, the hand-over to and from scenes, two players' views, the
shake and slow motion. Each kind of camera is on a topic page: [the follow camera](../camera-follow.md), [the right
stick, looking behind and head look](../camera-stick.md), [the script helpers and the levels'
calls](../camera-levels.md), [rail cameras](../camera-rail.md), [locked, fixed, path, third-person and hood
cameras](../camera-scripted.md), [the death and win cameras](../camera-death.md), [the mugging and mini-game
cameras](../camera-minigame.md) and [the power-move camera](../camera-power.md). The lens (field of view, clip planes,
view window) is on [The streamed world](../world.md#player-camera).

In one paragraph: every camera is an object of one of fourteen classes that share the base `Cam_ICamera`. Each player
has a base camera (the one returned to) and a current camera, and one camera of each per-player kind made on first use.
`CameraMakeActive` makes a camera current, at once or through the blend camera, which moves linearly from the old view
to the new one. A cinematic scene pushes the current camera on a two-deep stack and gives it back, blended or cut, when
it ends. Each character step the cameras' update runs every player's current camera, which places itself and ends with
the base update: the frustum, a ground probe and the decision of which views show.

## Map {#original-structure}

`Camera/` (`0x0011b770`-`0x00143ea0`, [Source map](../source-map.md)): the script helpers, then the camera manager and
each camera class in turn, in the order of their vtables (`0x00535250`-`0x005378d0`, `0x2c0` bytes apart, 8-byte
`{delta, function}` slots). Function names are ours unless a class string gives them; every address below has the
same name and a plate comment in the Ghidra project. "Vtable `+0xNN`" is the slot whose function word is at that
offset (the call reads its delta at `+0xNN − 4`). Unless a row says otherwise its evidence is the code at that address.
Confirmed (code).

The researched functions of the whole system, with the page and the port of each, are listed on [Camera
functions](functions.md). The topics of the system, each with the functions it owns:

| Behaviour | Page |
| --- | --- |
| The camera manager, the base camera, blends, scenes, two players, shake, slow motion | this page |
| The follow camera: set-up, update, aim point, falls and climbs, heading, pitch, sprint zoom, ledges, height hold, aiming, world collision, the combat camera | [Follow camera](../camera-follow.md) |
| The right stick, the camera buttons, looking behind, head look | [Right stick](../camera-stick.md) |
| The script helpers; the camera calls of `level99` and `level95` | [Script helpers and the levels](../camera-levels.md) |
| Rail cameras | [Rail cameras](../camera-rail.md) |
| Locked, fixed, path, third-person and hood cameras; scripted camera angles | [Scripted cameras](../camera-scripted.md) |
| The death camera, the win camera | [Death and win cameras](../camera-death.md) |
| The mugging and mini-game cameras | [Mugging and mini-game cameras](../camera-minigame.md) |
| The power-move camera | [Power-move camera](../camera-power.md) |

Outside `Camera/`, the functions this page relies on:

| Address | Name | Role | Evidence |
| --- | --- | --- | --- |
| `0x00367580` → `0x00353818` | `ScenePlayCinematic` (binding) | starts a scene; stores `BlendCam` at the scene's `+0x94` | confirmed (code) |
| `0x0039d870` / `0x0039f450` | scene start / scene end | take the camera over, give it back | confirmed (code) |
| `0x001562c8` | cameras to the device | the lens and draw distance each frame ([The streamed world](../world.md#player-camera)) | confirmed (code) |
| `0x00233c50` | combat camera test | [Combat camera](../camera-follow.md#combat-camera) | confirmed (code) |
| `0x0041ab30` / `0x0041ab60` | slow motion on / off | the characters' step `0x005102cc` | confirmed (code) |

### The camera manager {#fn-manager}

`Cam_ICamera.cpp`: the factory, the per-player slots ([Globals](#globals)), the update, the camera stack and the
visibility tests, `0x0011e1b0`-`0x001204f0`. Confirmed (code).

| Behaviour | Function | Section |
| --- | --- | --- |
| Make a camera of a type | `0x0011e1b0` `Camera_Create` | [Types](#types) |
| Release a camera; fall back to the base camera | `0x0011e440` `Camera_Release` | [functions](functions.md#0x0011e440) |
| The cameras' update | `0x0011e878` `Cameras_Update` | [Globals](#globals) |
| Make a camera current, at once or blended | `0x0011ee08` `Camera_MakeActive` | [Blends](#blends) |
| The camera a scene returns to | `0x00120450` `CameraStack_Push`, `0x00120488` `CameraStack_Pop` | [Scenes](#scenes) |
| Can any player's camera see a point | `0x001202e8` `Camera_AnyPlayerCanSeePoint` | [functions](functions.md#0x001202e8) |

### The base class `Cam_ICamera` {#fn-base}

The base camera's own methods, the frustum, the views and the shake, `0x00120868`-`0x00123630`. Its fields are in
[The base camera object](#the-base-camera-object). Confirmed (code).

| Behaviour | Function | Section |
| --- | --- | --- |
| The base update: frustum, ground probe, views | `0x00120a30` `ICamera_FinishUpdate` | [The base camera object](#the-base-camera-object) |
| Which view each player shows | `0x00121888` `Cameras_DecideViews` | [Switches](#switches) |
| Lay out the views | `0x00122ed0` `Cameras_LayoutViews` | [Two players](#two-players) |
| Start and run a shake | `0x001210f8` `Cam_StartShake`, `0x00121298` `Cam_UpdateShake` | [Shake](#shake) |
| A level's camera reset | `0x00122b80` `Cameras_ResetLevel` | [Switches](#switches) |
| Push a camera point out of humans | `0x00122728` `Camera_PushOutOfHumans` | [World collision](../camera-follow.md#collision) |

### `Cam_Scene` (type 4) {#fn-scene}

| Behaviour | Function | Section |
| --- | --- | --- |
| The scene camera's update | `0x00142238` `CamScene_Update` | [Scenes](#scenes) |

### `Cam_Transition`, the blend camera (type 5) {#fn-blend}

[Blends](#blends).

| Behaviour | Function | Section |
| --- | --- | --- |
| Start a blend | `0x00143078` `CamBlend_Start` | [Blends](#blends) |
| The blend's update | `0x00143590` `CamBlend_Update` | [Blends](#blends) |

## Data

### Types {#types}

Every camera is one of fourteen classes; each class's vtable function word `+0x1ec` (the `+0x1e8` slot) returns its
type, confirmed (code) for all fourteen ([the list](../../references/cameras.md#type), with tags, vtables and sizes).
The factory `0x0011e1b0(type, name, player)` allocates types 0, 1, 4 and 0x10 afresh; for 2, 3, 5, 7 and 8 it calls a
getter that makes the camera on first use and keeps it (per player in `0x005d9158`-`0x005d918c`, or one in
`0x0050b16c`); for 0xc and 0xd it calls the getter with "do not make" and so only returns an existing one. Types 6,
9 and 0xb are never made by the factory, only by their getters. No class returns 10, 14 or 15. confirmed (code).

### Switches {#switches}

`CamEnable(switch, on, player)` (`Camera_EnableFeature`, `0x0011de58`) writes one of fourteen flags; a level's camera
reset `0x00122b80` sets them back (switches 1 and 13 to 0, the rest to 1), confirmed (code). The flags, scopes,
defaults and readers are on [the list](../../references/cameras.md#switch). What the readers show, inferred from the
code at the cited addresses:

- **Two-player views.** `0x00121888` decides each update whether each player's view is shown. With switch 3 on and
  two players, a view is kept only while its player still counts (`0x00123500`: 0 while `0x00227e60` holds for the
  human, and for one state of `0x00223b70` unless unlock 6/15 is set), so the other player gets the whole screen;
  switch 13 keeps both views. With switch 3 off both views always show. Switches 4 and 12 apply the same test to
  the follow and rail cameras' targets. Inferred from the code at the cited addresses.
- **Shake** (`0x00121298`): the shake amount drives the pad's rumble byte (pad record `+0x41`) in every case; the
  random view offset is added only while switch 6 is on. Inferred from the code at that address.
- **Right stick** (`0x00129050`): returns at once while `0x0050b1b0[player]` or switch 0 (`0x0050b1b8[player]`) is
  0, so neither the stick nor the zoom buttons act. Inferred from the code at that address.
- **Look-behind** (switch 11, `0x0050b23c`, confirmed (code) at `0x0012b4b4`): passed to `0x00129050` as its eighth
  argument (forced to 0 unless the player runs or sprints, and while he is tagging:
  [The right stick](../camera-stick.md#right-stick)). With it 0 the reverse-camera button
  (`0x0050b230`) never turns the view round, and a press on a button shared with the zoom counts as a zoom tap.
  `Human_SetWheelchairControl` clears it.
- **Power camera** (switch 9, `0x0050b1d4`, one flag for both players): read only by `Anim_FireFrameEvents`
  (`0x00101dd8`, at `0x00102da8`, `0x00102f84` and `0x00103274`), which ignores the power camera's begin (`0x39`),
  cut (`0x3a`) and add-shot (`0x3b`) events while it is 0; the end event (`0x3d`) does not read it. Confirmed (code).
  It is 1 from every level's camera reset (`Cameras_ResetLevel` `0x00122b80`) and nothing but `CamEnable` changes it:
  no option, cutscene state or player count. `level99_lesson2.lua` turns it off while the flash dealer respawns, and
  `level55_subway.lua` calls it too ([the list](../../references/cameras.md#cam-switch-9)). What the events do:
  [Power-move camera](../camera-power.md#power-camera).
- Switches 2, 7 and 8 are read only by the rail camera (type 9), which `level99` never makes; switch 7 lets the
  leading modes stand the camera off the rail, the lead from the target in plan
  ([leading](../camera-rail.md#rail-leading), confirmed (code)).
- Switches 3 and 4 change nothing with one player: both only gate the second player's view and target (`0x00121888`,
  `0x001282a0`; inferred from those two readers, which test them only for the second player). `level99` turns them off
  around its cut-aways and fights.

### Globals {#globals}

The camera manager's state, confirmed (code) at the functions cited ([The camera manager](#fn-manager)):

| Address | Meaning |
| --- | --- |
| `0x005d9148[2]` | each player's base camera, the one returned to (`0x0011f9c8`) |
| `0x005d9150[2]` | each player's current camera (`0x0011f9b0`) |
| `0x005d9158[2]` / `0x005d9160[2]` / `0x005d9168[2]` | each player's follow / rail / hood camera |
| `0x005d9170[2]` / `0x005d9178[2]` / `0x005d9180[2]` / `0x005d9188[2]` | each player's mug / mini-game / blend / power camera |
| `0x0050b16c` / `0x0050b170` / `0x0050b174` | the one path, death and win camera |
| `0x005d9190[2]`, `0x0050b180` | the camera stack (top index, −1 empty): the camera a scene returns to |
| `0x005d9198[4]` | objects registered with `CamRegisterObject`; message `0x12` goes to each (`0x00123428`) |
| `0x005d91a8[4]` | the shared target list (`CamTarget`); `0x0050b194` its count, refreshed each update |
| `0x005d91b8` | the last target (`CamGetLastTarget`), set by the view decision `0x00121888` |
| `0x0050b198` / `0x0050b19c` | views shown / player cameras, counted by `0x00122ed0` |
| `0x0050b1a0` / `0x0050b1a4` | split mode (`CamSetSplitMode`) / the mode in use (2 with three or more views) |
| `0x0050b1a8` / `0x0050b1aa` | the view grid: columns and rows (mode 0: 2 × 1, 1: 1 × 2, 2: 2 × 2) |
| `0x0050b1e8[2]` | per player: his view may show (`0x00121e30`) |
| `0x0050b200` | field-of-view scale when the screen splits (at least 40°) |
| `0x0050b204` / `0x0050b208` / `0x0050b20c` | game aspect, overlay aspect, overlay scale ([Graphics](../graphics.md)) |
| `0x0050b230` / `0x0050b234` | the reverse-camera and zoom buttons |
| `0x00715280[31]`, `0x0050b238` | the moving vehicles (kind 29) the follow camera tilts over (`0x0012ec50`); `WorldObject_Init` adds them |

The [switches](../../references/cameras.md#switch) sit beside them (`0x0050b1b0`-`0x0050b2b4`).

### The base camera object {#the-base-camera-object}

Confirmed (code) at the constructor and the functions cited, unless a line says otherwise.

Every camera class starts with `Cam_ICamera` (constructor `0x00120868`); the lens fields are also on [The streamed
world](../world.md#player-camera).

| Offset | Meaning | Constructor |
| --- | --- | --- |
| `+0x00` | vtable | `0x00535510` |
| `+0x10` | position (`float[4]`) | 0 |
| `+0x20` | orientation quaternion (x, y, z, w); rotates the camera's local axes into the world: +y is the view direction, +z up, +x right (see below) | identity |
| `+0x30` | name (15 characters) | |
| `+0x40` | the camera's handle (a slot from `0x3c` to `0x6b`) | |
| `+0x44` / `+0x48` | field of view, degrees / the one used (+ `0x0050b178`, halved in split mode 0) | 60 |
| `+0x4c` | aspect | `0x0050b204` |
| `+0x50` / `+0x54` / `+0x58` | near plane / own far clip / draw distance | 0.3 / 60 / 60 |
| `+0x5c`-`+0x68` | view window (`0x00120a98`) | |
| `+0x70`-`+0xc0` | six frustum planes (normal, distance), inward | |
| `+0xd0`-`+0x14c` | near and far corner points | |
| `+0x150` / `+0x17c` | bounding sphere centre / radius | |
| `+0x180` | look-at point | 0 |
| `+0x1a0` | the last update's `dt` | |
| `+0x1cc` | a script reference (`0x001221a0`, inferred: the end callback) | 0 |
| `+0x1d4` / `+0x1d5` | the ground under the view has type bit `0x20` / `0x10` (`0x00121720`) | 0 |
| `+0x1d6` | the view may show | 1 |
| `+0x1d8` | the player it belongs to (−1 none) | −1 |

**Axes.** Confirmed (code). Every camera class places itself with `Mat_LookAt` (`0x00337028`, eye, target), which
calls `Mat_LookAtUp` (`0x00337168`). That writes a row-per-axis matrix:

| Row | Axis | Value |
| --- | --- | --- |
| `+0x00` | local +x, right | normalise(forward × up) |
| `+0x10` | local +y, forward | normalise(target - eye) |
| `+0x20` | local +z, up | right × forward |

The up hint is world +z (`0x00511700`), or (1, 1, 1) normalised when the forward's z is beyond ±0.98; eye and
target within 0.005 m return 0 and leave the camera as it was. The rows' w and the matrix's position are zeroed.
`Mat_ToQuat` (`0x003365c8`) turns that matrix into the quaternion at `+0x20`. It treats the rows as the rotated
axes (x = (m12 - m21) / 4w with `m[row][col]`), so the quaternion maps local +y to the view direction. This is the
same convention as the [scene cameras](../scenes.md).

Class fields after `+0x1e0`, confirmed (code) at the constructors and setters:

| Class | Fields |
| --- | --- |
| `Cam_3rdPerson` (`0x230`) | `+0x1e0` target; `+0x1f0` angle quaternion; `+0x200` eased orientation; `+0x210` distance (5.1); `+0x214` height (1.8); `+0x220` look-at offset (0, 0, 1.5); field of view 50, near 0.5, far 75 |
| `Cam_Failed` (`0x200`) | `+0x1e0` the human; `+0x1e4` the camera before it; `+0x1e8` height (5); `+0x1ec` turn rate (1, × 15°/s); `+0x1f0`-`+0x1fc` values `CamUseDeathCamera` saves; `+0x1fe` rotating |
| `Cam_Fixed` (`0x210`) | `+0x1e0` offset added to the look-at point (`CameraCreateFixed`'s offset, w = 1); `+0x1f0` the **aim point**: `CamFixed_ComputeLookAt` (`0x00124000`) copies the new look-at point there, `CamFixed_SmoothLookAt` (`0x00124248`) damps it against last update's on its own, the shake moves it, and the camera faces it (`0x00124690`); `+0x200` target; `+0x204` snapped this update (no damping) |

## Behaviour

### Scenes take the camera and give it back {#scenes}

The rest of scene playback (records, roles, letterbox, skipping) is on [Scenes](../scenes.md).

`level99` starts with `SuperRunScene(IntroScene)` at checkpoint 1 ([Scripts](../scripting.md)); `IntroScene` is a table
(`SceneId` `l99_c1`, the humans and objects that take part, `ReturnFunc` = `P1.StartTraining`). The `global.lua`
helpers fill in defaults and call the engine. Confirmed (code) for the script (`global.lua`, read as bytecode) and the
engine at the cited addresses:

1. **`SuperRunScene(t)`** hides the HUD, clears the gang's wanted level, blacks the screen at once
   (`ScreenQueueEffect(1, 0)`), revives the scene's humans, and preloads the scene
   (`ScenePreload(id, "gPlayCutScene")`), keeping `t` in `tblScene[id]`.
2. **`gPlayCutScene(id)`** sets defaults: `Bars` true, `Delay` 0, and when `BlendCam` is not given, **`BlendCam` = −1
   and `FadeIn` true** (a given `BlendCam` sets `FadeIn` false). It joins each human to the scene (`GoalJoinCinematic`,
   or the animation / fixed-scene variants), adds the objects, and calls
   `ScenePlayCinematic(id, Delay, "PreCashTheWorld", Bars, not NoSkip, Looping, Freeze, BlendCam, Final, Chain)`.
3. **Scene start** (`0x00353818` → `0x0039d870`). When the scene has its own camera (scene data `+0x22`), a scene
   camera (type 4, `0x0011e1b0(4, …)`) is made or reused, given the current camera's view (slot `+0xac` → `+0xb4`),
   and **the current camera is pushed** on the camera stack (`0x00120450`; for a blend, locked or other wrapper camera,
   types 5-8, the camera inside it). The scene camera then becomes current at once (`0x0011ee08` with 0 seconds).
   A scene without a camera keeps the current one, saves its position (scene `+0x80`, the camera at `+0x90`) and
   moves it to the scene's anchor. Confirmed (code).
4. **While a scene camera is current**, `CameraMakeActive` for player 1 does not switch: it replaces the camera on the
   stack (`CameraStack_Pop` then `CameraStack_Push`), so the script changes what the scene returns to. The test in
   `Camera_MakeActive` (`0x0011ee08`) is the byte `0x0051489c + 0x410` non-zero, player index 0, and player 0's
   current camera of type 4. That byte is the **cinematic scene state** of [Scenes](../scenes.md) (start step 4: 0 → 1 →
   2 → 3, back to 0 at the end), so only a cinematic scene, not an in-game one, redirects the call. Confirmed (code).
5. **Scene end** (`0x0039f450`): the camera is **popped** (`0x00120488`), reset (slot `+0x13c`, as `CameraReset`) and
   made current with **`BlendCam` seconds**: above 0 the blend camera (type 5) runs between the scene camera and it;
   0 or −1 is a cut. In one game-mode case (the mode object at `0x0015e718` reporting 8) it first takes the scene
   camera's view, field of view and near plane. The scene camera is then released (`0x0011e440`) and **the cameras'
   update runs once with dt = 0.17 s** (`0x0011e878(0.17)`), so the follow camera settles before the next frame. A
   cinematic **given up** before it starts (`SceneTask_Abort`, `0x0039ec60`, after 10 s,
   [Scenes](../scenes.md#starting)) takes none of these steps: after placing the scene's humans and objects at their end
   poses it puts the kept camera of step 3 (task `+0x90`, when there is one) back at its saved position (task `+0x80`,
   through the camera's slot `+0x1bc`) and clears the pointer, then resets player 1's camera, and player 2's when there
   is one, through the same slot `+0x13c`, with no pop, blend or settling update.
   Confirmed (code) at `0x0039ec60`.
6. **The script's end callback** (`global.lua`, run when the scene ends) calls `ReturnFunc` (for the intro,
   `P1.StartTraining`), turns gang spotting back on unless `BlendCam` was 0, and with `FadeIn` fades the screen in over
   0.5 s (`ScreenQueueEffect(0, 0.5)`).

So the intro hands back to the follow camera with a **cut hidden by a 0.5 s fade-in**, the follow camera having been
reset and run for 0.17 s. After the intro the stack index `0x0050b180` is −1 and its slot 0 still holds the popped
follow camera: `CameraStack_Pop` (`0x00120488`) lowers the index and leaves the slot as it was. Confirmed (code); an old
PCSX2 read saw the same ([How this was checked](#checked)).

### Blends between cameras {#blends}

`CameraMakeActive(camera, seconds > 0)` makes the blend camera (type 5) current when there is a previous camera and
the new one is not itself a blend (`0x0011ee08` → `0x00143078`). Its update (`0x00143590`), each step, confirmed
(code):

1. Runs the destination camera's own update (and the source's, when it is another camera), so the follow camera keeps
   leashing to the player during the blend.
2. `t = min(elapsed / seconds, 1)`, elapsed counting by `dt`.
3. Look-at point = `lerp(start look-at, destination's look-at, t)`; orientation = a slerp of the start matrix toward
   the destination's by `t` (`0x00336a00`); position = `lerp(start position, destination's position, t)`, then pushed
   out of the collision mesh (`CollisionMesh_SpherePush`). The start values are the source's view when the blend
   began: linear in time, no easing. Confirmed (code).
4. The field of view is the destination's; a second lens value (slot `+0x20c`, inferred from its place beside the field
   of view to be the far clip) is `min(current, lerp(start, destination, t))`.
5. When `elapsed ≥ seconds`, the destination becomes current directly (`0x0011ee08` with 0 s), which runs its
   activation ([Setting up](../camera-follow.md#setting-up), step 4). Confirmed (code).

### Two players {#two-players}

With two player cameras (`0x0050b19c` = 2) the follow and rail cameras decide each update whether the players share one
view or split the screen. Confirmed (code) at `0x00126c40` and `0x0013c710`; the purpose of each test is inferred from
the values it compares:

- **Merging** needs both players inside the shared view, within 11 m of each other and neither colour controller
  fading; **splitting** follows when that stops holding. Either waits until its timer has run 0.72 s (follow,
  `+0x41c` / `+0x420`) or 0.5 s (rail, `+0x3dc`).
- On a change (`0x001276a0`) the views are re-laid out (`0x00122ed0`: one view, or the grid of the split mode), the
  band and zoom step re-applied for the new count, the target pitch set to 25°, and one or two updates later a short
  shake and a white flash (alpha 225, fading over 0.2 s) on the colour controller (`0x00126a88`). Confirmed (code).
- When the screen splits, each view's field of view is scaled by `0x0050b200` (at least 40°), and split mode 0 halves
  the view window's width ([The camera manager](#fn-manager)). Confirmed (code).

### Shake and rumble {#shake}

A shake is started on a camera through its vtable slot `+0x15c` (`0x001263e8` for the follow camera, `0x001210f8` in
the base) as `(human, level, view)`, confirmed (code). The last argument goes to `+0x1d7`: 1 lets the shake move the
view, 0 makes it a rumble only. The callers:

- a hit reaction (`Human_PlayReaction`, `0x0026a6d0`), with the attack's strength bits `(flags & 0x30) >> 4` as the
  level: on the attacker's player camera with view 1 (`0x0026a8fc` / `0x0026a924`), the level raised by one (at most 3)
  while the attacker has bit `0x80000` in his word `+0xe0` (raging, inferred from the same bit's meaning in
  [Rage](../combat-rage.md)); and, from strength 2, on the victim's camera with view 0 (`0x0026a988`): **the one hit
  only feels it in the pad**. Confirmed (code);
- rage start (`Human_StartRageMode`, `0x00236e90`): level 1, view 1 (confirmed (code));
- a landing (`Human_Land`, `0x0023e090`, under the follow camera above): view 1; Confirmed (code).
- the animation event of **type `0x20`** (`Anim_FireFrameEvents` `0x00101dd8`, at `0x0010354c`): level = the
  event's value, view 1, on a player's camera. The human is the clip's own unless he has a state of `0x82830`, when it
  is his foe or his grab partner (or the human of handle `+0xc4`); a target whose `+0xcc` kind is one of `0x77`,
  `0x78`, `0x6a`, `0x80`, `0xa0`, `0xa1`, `0xb2`, `0xb3`, `0x4d`-`0x4f`, `0xed` gives the shake back to the clip's
  human (the kinds' meaning not traced). Confirmed (code).

Levels: **1**: amplitude 0.5, 0.10 s, rumble base 0; **2**: 0.75, 0.15 s, `0x30`;
**3**: 1.0, 0.18 s, `0x60`; 0 stops it. The update (`0x00121298`, every camera kind): the amplitude eases 65% per
update toward the level's while its time lasts; the time counts down by `dt × min(1, 54 × step)` (so slower in [slow
motion](#slow-motion)); the pad's rumble byte (`+0x41` of the pad record) gets `255 × current / level amplitude` when
that exceeds `(base >> 2) + 0x28`, capped at `base + 0x60`. Confirmed (code).

**Slots and the view offset** (`0x00121298`, confirmed (code)). A camera keeps three shakes, slot `player + 1` (0 for
a shake with no human): level amplitude `+0x1a8`, time `+0x1b4`, current amplitude `+0x1c0`, rumble base `+0x1d0`.
While a slot's time is positive its current eases 65% toward the level; once the time is negative it decays × 0.6 per
update and is zeroed under 0.001; it is never above the level. When a slot's current reaches 0 the slot, the offset
and the pad's rumble bytes (`+0x40`, `+0x41`) are cleared. Each update, only in game mode 1, with `A` = min(the sum of
the currents, the largest level), the offset `o` (`+0x190`) is, per axis,

`o = A × (0.5 × o_last + 0.5 × (u − 0.5))`, with `u` a fresh uniform draw in [0, 1) (`Random_Unit`, `0x003354e0`, three
draws for x, y, z; confirmed (code)),

so each axis stays within ±`A` / 2 m and changes smoothly (half the last offset carried over). It is added only when
`A` > 0, `+0x1d7` is set and switch 6 (`0x0050b1d0`) is on. Each caller passes the point it moves: the follow camera
passes its **aim point** `+0x240` (`0x0012cf94`, just before `Mat_LookAt`), so its shake turns the view and does not
move the camera; with no point given the base adds it to the look-at point `+0x180`. Confirmed (code).

#### Shakes from the world: the passing train {#world-shake}

Set dressing shakes the cameras through **slot 0**, the slot of a shake with no human, with any amplitude and time, not
through the three levels. Two one-instruction methods of the base camera (every camera class keeps them, `0x00535510`
and `0x00535d50` alike): vtable `+0x1d4` (`swc1 f12, 0x1a8(a0)`) sets slot 0's level amplitude `+0x1a8`,
and `+0x1dc` (`swc1 f12, 0x1b4(a0)`) its time `+0x1b4`; the script-object helpers
`ScriptObj_SetCameraWorldShakeLevel` (`0x003a4608`) and `ScriptObj_SetCameraWorldShakeTime` (`0x003a4668`) call them on
a player's current camera. Neither touches the rumble base `+0x1d0` or the view switch `+0x1d7`. Confirmed (code).

**The train** (`part_train_sound`, `PartTrainSound_Update` `0x003db690`, [Script
types](../script-types.md#subway-train)): the sound object that travels with a subway or elevated train. While it is
within 60 m of a camera, each of its updates (every 5 updates there; every 60 when farther than 120 m) does, for every
view (confirmed (code)):

- level amplitude = **(60 − d) × 0.004237288** (= 0.25 / 59), `d` the distance in metres from that view's camera
  (vtable `+0x21c`) to the train sound, so 0 at 60 m and 0.25 at 1 m; **0.25** flat when within 1 m of any camera;
- time = **0.95 s**.

So nothing triggers it but distance: no script call, no sound event, no animation event. The shake then runs through
the usual update ([above](#shake)): the current amplitude eases 65 % a camera update toward the level, the time
counts down, and because the train re-arms the time every 5 updates (about 0.17 s) it never runs out while the train
is in range; the level follows the distance, rising as the train comes and falling as it goes. Once out of range the
last level holds for the rest of its 0.95 s, then the current decays × 0.6 an update to 0. The view offset is the
shake's own (each axis `A × (0.5 × o_last + 0.5 × (u − 0.5))`, so within ±`A` / 2 m, smoothed by half the last
offset), added to the follow camera's aim point, so **the view turns slightly; the camera does not move**. It needs
`+0x1d7` set (the camera constructor `0x00120868` sets it to 1; a shake started with view 0 clears it until the next
view-1 shake) and switch 6 on. Confirmed (code).

**No pad rumble**: `Cam_UpdateShake` (`0x00121298`) finds the pad of slot *k* from the player list only for *k* ≥ 1
(slot 0 keeps pad −1), so slot 0 never writes the rumble bytes. Confirmed (code).

**Runtime** (confirmed (runtime), run r-20261130-camera-train-shake: the library state `pedestrian-grab` in
`level99`, player standing, the player camera `*(0x005d9150)` read every update for 100 s, scenario `train_shake`).
`level99`'s subway (six `dyn_s_train_med_full` cars and the `part_train_sound`, moved by the scene `Coney_Sub1` or
`Coney_Sub2`; each run's return function schedules the next 30 s later) passed twice in that time, at game times 557.4 s
and 604.1 s (46.7 s apart: the scene plus the 30 s wait). Each pass:

- slot 0's level rose from 0.004 to a peak of **0.106** (the closest approach, 60 − 0.106 / 0.004237 = **35 m**) and
  fell back, with the time at 0.883-0.950 s throughout (re-armed every 5 updates); the train was within 60 m for about
  **3.2 s**, then the last level held for 0.95 s and decayed; about 4.2 s of shake in all;
- the current amplitude followed the level within one or two updates (0.0027 on the first update at a level of
  0.0041, then 65 % of the gap each update);
- the view offset (`+0x190`) stayed within **±0.027 m** per axis (the bound at the peak is ±0.053 m), changing every
  update (30 Hz);
- `+0x1d7` was 1, switch 6 (`0x0050b1d0`) 1, and the pad's rumble bytes (`0x005dd810 + 0x40` / `+0x41`) **0 on every
  sample**, with the pad's actuators enabled (`+0x4c` = 1). Confirmed (runtime), run r-20261130-camera-train-shake.

**The other world shakes** on slot 0 (confirmed (code), the arguments at the cited calls): `PartPelhamSubway_Update`
(`0x003da5c0`, the call at `0x003da744`) and `PartLevel2Subway_Update` (`0x003d9a48`, the call at `0x003d9bcc`) set a
level of **0.02** for **4 s** on each view's camera while within 30 m and 50 m of one; also
`PartExplosionScreenShake_Init`, `PartMotorbikeGang`'s message and update, `PartPlasterDrop_OnMessage`,
`SubPlasterDrop_Init` and `SubShk_Update` (arguments not traced).

### Slow motion {#slow-motion}

`0x005148a0` (`CfgFollowCamera`'s last argument, 0.2 in `global.lua`) scales **the characters' step**: an animation
event of type `0x2e` on a player's clip (`0x00101dd8`, one player only) calls `0x0041ab30`, which sets the step
`0x005102cc` to `0x005148a0 / 30` (1/150 s) and marks the player; type `0x2f` (`0x0041ab60`) unmarks it and, when no
player is marked, sets the step back to 1/30 s. Every character update then advances `dt` = 1/150 s, so humans,
animation and the cameras' character-step logic run at 20% speed while frames keep their rate. Confirmed (code).

**Which clips** (a survey of the disc's animation clips, counts only): 52 clip files (44 distinct names) carry the
pair, always one `0x2e` and one `0x2f`, 1 to 8 clip frames apart (4.4 on average), so a slow-motion moment is short.
They are all **finishing moves**: the grab power moves (`gen_grab_front_power*`, 18 files, plus 2 reactions) and the
mount power moves (`gen_mount_power*`, 16), the tandem attacks' ends (`gen_tandem*` and `samo_bo_tandem*`, 13 files,
one begin), the bottle smash (`bottle_smash_attacker`) and one boss counter (`bopp_bo_grab_counter_victim`, 2).
No rage, running or ordinary attack clip has one. Since the event fires only on a player's clip, a non-player's
finisher does not slow time. Inferred: counted from the clips' frame events, not read from the code.

The other writers of the step, confirmed (code): `HuSetSlowMo(fraction)` (`Human_SetSlowMo`, `0x0023b778`), step =
fraction / 30 for 0 < fraction < 1, else 1/30; and Luther's boss tactic: `BossLutherTactic_StartSlowMotion`
(`0x0030c8c8`) sets 1/60 s for 1 s of game time, then `BossLutherTactic_UpdateSlowMotion` (`0x0030c8f8`) 1/120 s for
4 s, then 1/30 s again.

**Game time does not slow down.** `GameTimer_Update` (`0x00145a10`) advances game time (`+0x40`, milliseconds `+0x48`)
by its own fixed step (`+0x4c`, 1/30 s) × its scale (`+0x50`, 1.0 from the reset; no other writer among the timer's
functions) every update and never reads `0x005102cc`. So everything timed in game milliseconds (the combat timers such
as stun and ground; the missions' and Luther's own timers above) keeps counting frames at 30 a second while the
characters move at 20%: a stun of 1 s ends after 30 frames, in which a slowed character has lived only 0.2 s (inferred
from the code; not seen at runtime). The cameras are not slowed either: `Humans_Update` runs `Cameras_Update`
(`0x0011e878`) with max(step, 1/30) (`0x00249b50`), so 1/30 s.

## In Coney {#coneys-implementation}

How Coney builds the cameras, its stand-ins and its choices: [Engine: camera](../../engine/camera.md). The camera
manager is `src/camera/cameras.*` (`Cameras`), for player 1 only: the cameras, which is current, the blend
(`CameraBlend`), the scene stack (`Cameras::beginScene()`, `endScene()`), the switches, the target list, the shake
(`camera::CameraShake`) and slow motion (`SlowMotion::stepSeconds()`).

- **One player camera**: `0x0050b19c` is 1 in Coney, which has no split screen ([Two players](#two-players)).
- **The shake from the world** (slot 0, the passing train) is not built: issue [#116](issue:116), [the world's
  shakes](#world-shake).

## Open questions

- **Slow motion's clips** (answered, [Slow motion](#slow-motion)): grab and mount power moves, tandem ends, the
  bottle smash and one boss counter.

## How this was checked {#checked}

The executable read is `SLUS_212.15` (NTSC-U, SHA1 `e9cb2cc49aa046b9e494313dce2f5038ed17b2f4`). A runtime claim
on this page that cites no run id predates the run records; it was made in PCSX2 and its method is here or beside
it:

- Most were made in PCSX2 2.9.94 on 2026-10-04 by reading the camera object over PINE in `level99`, checkpoint 1.
- Those of [In the street](../camera-follow.md#street) (2026-10-05) in the street saves of `level99`'s world, read every
  update while a scripted pad played ([Feel comparison](../feel.md)); the circling rate was re-measured that day and
  re-recorded on 2026-10-07 (the `run_circle` scenario).
- Those of 2026-10-06 from the `level99` checkpoint 1 state files' memory and a copy of slot 6 driven over PINE (L1
  held, no stick).
- [Long falls](../camera-follow.md#long-fall): the trace of 2026-10-10 (PCSX2 2.9.94) and the several heights of
  2026-10-20 (PCSX2-MCP 2.9.129), asked on [#111](issue:111); Coney's side was re-traced on 2026-10-21.
- The clubhouse walk ([At runtime in the clubhouse](../camera-levels.md#level95-runtime)) and the locked cameras' angles
  on 2026-10-07; the power camera ([At runtime](../camera-power.md#power-runtime)) on 2026-10-11; the passing train's
  shake on 2026-10-10.
- The scene hand-back after `level99`'s intro: the stack index `0x0050b180` read −1, its slot 0 still held the popped
  follow camera, and the follow camera was player 1's current and previous camera.
