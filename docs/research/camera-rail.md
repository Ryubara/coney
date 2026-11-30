---
kind: topic
system: camera
owns:
  ranges: ["0x0013b118-0x001421b8"]
  functions: ["0x0011d180"]
---
# Camera: rail cameras

Verified against: `SLUS_212.15` (NTSC-U); runtime claims cite run records.

## Summary

A rail camera slides along a line of points a level script lays down while it frames the player, in the chases of
`level2`, `level3` and later levels and in the Armies of the Night levels. The camera manager and the blends are on
[Camera](camera/index.md); the script functions that set a rail up on [Script helpers and the
levels](camera-levels.md#fn-script).

## Map {#original-structure}

`Cam_Rail`, `0x0013b118`-`0x001421b8` (inferred from the class order of [Camera](camera/index.md#original-structure)).

| Behaviour | Function | Section |
| --- | --- | --- |
| Set up a rail; its reset | `0x0011cce8` `Camera_SetupRail`, `0x0013b2b8` `CamRail_Reset` | [Rail cameras](#rail) |
| The update | `0x0013d010` `CamRail_Update` | [Rail cameras](#rail) |
| Mode 0: the place on the rail | `0x0013d6b0` `CamRail_UpdatePosition` | [Rail cameras](#rail) |
| The leading modes 1 and 2 | `0x0013e708` `CamRail_PlaceLeading` | [Leading](#rail-leading) |
| Mode 3, the Armies levels | `0x0013dcc8` `CamRail_PlaceMode3` | [Mode 3](#rail-mode3) |
| Keeping the targets in frame | `0x00140d68` `CamRail_KeepTargetsInFrame` | [Frame](#rail-frame) |
| Collision | `0x00140830` `CamRail_Collide` | [Collision](#rail-collide) |

### `Cam_Rail` (type 9) {#fn-rail}

[Rail cameras](#rail).

## Data

The rail camera's fields are given with the steps that use them ([Rail cameras](#rail)).

## Behaviour

### Rail cameras {#rail}

A rail camera (type 9, one per player, `Camera_GetPlayerRail` `0x0011fbb0`) slides along a polyline of up to 16
points while it frames its targets: the chases of `level2`, `level3` and 17 later levels. Confirmed (code) at the
addresses cited; the bindings' arguments are on [Cameras](../references/bindings/camera.md#camsetuprail).

**Set-up.** [`CamSetupRail`](../references/bindings/camera.md#camsetuprail) (`Camera_SetupRail` `0x0011cce8`) names the
camera, adds the human to the camera target list (`CameraTargets_Add(human, 1)`), sets the field of view, near and far
planes (far at most 150) and the look-at offset (`+0x320`, its z also the start of setting 9), then `CamRail_Reset`
(`0x0013b2b8`): no points (`+0x350` count, `+0x352` current segment), mode 0 (`+0x3ed`), the distance, setting 3 and 4
targets 0, the height target −1 (off), the angle targets off (−FLT_MAX), all ease times 0, the field-of-view target the
current one, and switches 7 and 8 back on. [`CamAddRailPoint`](../references/bindings/camera.md#camaddrailpoint) appends
points (`+0x1e0`, 16 bytes each). The camera does nothing until a script makes it current
(`CameraMakeActive(rail, seconds, nil, player)`). Confirmed (code).

**Settings.** [`CamModifyRail(setting, value, seconds, player)`](../references/bindings/camera.md#cammodifyrail)
(`Camera_ModifyRail` `0x0011d228`) stores a target and an ease time; every update `CamRail_EaseValue` (`0x0013f930`)
moves each current value toward its target by `(target − current) × dt / time left` and takes the frame's time off,
so the value arrives linearly in `seconds` (0: at once). Confirmed (code), as is the table.

| Setting | Target / time / current | Unit | Used by mode 0 as | Evidence |
| --- | --- | --- | --- | --- |
| 0 | `+0x378` / `+0x3a8` / `+0x3c8` | m, 0 = off (negative stored as 0) | the most the camera stays from its target point in plan | confirmed (code) |
| 1 | `+0x37c` / `+0x3a4` / `+0x358` | m, negative = off; the placements read it only above 0, so 0 is off too | the most the camera stands above the first target's feet | confirmed (code) |
| 2 | `+0x374` / `+0x3a0` / the lens | degrees, negative ignored | field of view | confirmed (code) |
| 3 | `+0x380` / `+0x3ac` / `+0x360` | m | the target point's shift along the rail | confirmed (code) |
| 4 | `+0x384` / `+0x3b0` / `+0x364` | m | the look-at point's further shift along the rail | confirmed (code) |
| 5 | `+0x388` / `+0x3b4` / `+0x368` | degrees, below −360 = off | switches the rail to mode 3 (`0x0013fac8`) and is that mode's view pitch ([mode 3](#rail-mode3)) | confirmed (code) |
| 6 | `+0x38c` / `+0x3b8` / `+0x3d0` | | eased (`0x0013d35c`) but never read: nothing else touches `+0x3d0` after the constructor | confirmed (code) |
| 7 | `+0x390` / `+0x3bc` / `+0x3d4` | m | not read by modes 0-2; in mode 3 the margin the keep-in-frame step (`0x00140d68`, at `0x00141814` and `0x001418b8`) keeps each target inside the view's two side planes, in place of the target's radius (a player's scale × 0.5) | confirmed (code) |
| 8 | `+0x394` / `+0x3c0` / `+0x36c` | degrees, below −360 = off | a fixed pitch for the look-at (below) | confirmed (code) |
| 9 | `+0x398` / `+0x3c4` / `+0x328` | m | the look-at offset's height above the targets | confirmed (code) |

Settings 0 and 1 start from the camera's present distance and height when they are switched on from off, and a
height set negative eases back to the present height before it switches off. Setting 2 eases the lens itself.

**One update** (`CamRail_Update`, `0x0013d010`, skipped when the frame time is 0; confirmed (code)), in order:

1. Ease the settings (above) and the lead (`+0x35c` toward `+0x370`,
   [`CamLeadRail`](../references/bindings/camera.md#camleadrail)).
2. **Targets** (`CamRail_GatherTargets`, `0x0013b7b8`): only entries 0 and 1 of the shared target list
   (`0x005d91a8`, up to 4) are read, players or not, in order (`+0x340`, `+0x344`, count `+0x348`). A resolved entry
   is kept at once when switch 3 is on, or when switch 12 is on, the rail is in mode 0 and switch 8 is on (both
   default on); otherwise it must pass `Camera_HumanCounts` (`0x00123500`: not down or dead, and not cuffed unless
   unlock 6/15 and an item count say so), which has no player test, so a standing non-player counts. With switch 3
   on, unless player 0's current camera is type 5 or (one player camera, or as many views as cameras) and both view
   flags are set, each rail keeps only the entry of its own player index (none when the list is shorter). When the
   count grows, `+0x3e5` and (not in mode 3) `+0x3e7` are set and the split timer is armed. None: the update stops
   here. So a one-player list [player 1, Diego] with switch 3 off gives two targets, the player first. Confirmed (code).
3. **The target point** (`CamRail_UpdateTargetPoint`, `0x0013bad0`) `P` = the plain mean of the targets'
   transform-table positions (their feet), each weighted equally.
   In mode 0, with `d` the current segment's direction flattened to the ground plane and normalised (confirmed (code)):
   - the look-at point starts as `P`; `P.z` += the offset's z (setting 9);
   - setting 3 non-zero: `P` += `d` × setting 3, and the look-at point = `P` + `d` × setting 4;
   - setting 3 zero, one target: the look-at point += the whole offset `(x, y, z)` when setting 4 is 0, else its z and
     then `d` × setting 4;
   - setting 3 zero, two targets: the look-at point = `P`.

   In modes 1-3 `P` += the offset and the look-at point = `P` (with two targets, modes 1 and 2 first pull `P` back
   toward the camera when the targets are spread wider than the camera's distance to them). With a split screen
   (`0x0050b1a4` = 0 and the view's `+0x44` ≠ `+0x48`) settings 3 and 4 and the offset's x and y are halved.
   In modes 0-2, unless `+0x3e8` is set or the first target has a state flag of `0x1c00000000` (jumping or falling,
   tested first, `0x0013c010`; then neither point is damped), `0x0013bfe0` then
   **damps** `P` and the look-at point toward last frame's values. With `Δ` = new − old, `h` its length in plan and
   `dz` its rise (the rise tests are skipped when the segment's plan length squared is under 10⁻⁵, `0x0013c06c`):
   `dz` > 0.5 → old + `Δ` × 0.5, then its z keeps only a quarter of its rise; else `h` > 1 → old + `Δ` × 0.25;
   else `dz` > 0.1 → with `f` = 1 − 1.875 (`dz` − 0.1), old + `Δ` × min(2`f`, 1), then its z keeps `f` of its
   rise; else `h` > 0.4 → old + `Δ` × (1 − 1.25 (`h` − 0.4)); else no damping. While `+0x3ec` is 1 the look-at
   point moves only 40% of the way each frame, until it arrives (then `+0x3ec` = 0). Confirmed (code).
4. **Placement** by mode (`+0x3ed`): 0 `CamRail_UpdatePosition` (`0x0013d6b0`, below), 1 and 2 `CamRail_PlaceLeading`
   (`0x0013e708`, set by `CamLeadRail`: the camera stands the lead ahead of or behind the target's place on the
   rail, [below](#rail-leading)), 3 `0x0013dcc8` ([below](#rail-mode3)). Confirmed (code).
5. Split-screen extras (`0x0013cf20`, only with two player cameras); a timer at `+0x3e0` fades the co-op flash,
   alpha 225 on both colour controllers' byte `+0x1b4` ([Two players](camera/index.md#two-players)); then the camera's
   distance to `P` is kept at `+0x3d8` and the flags
   `+0x3e5`, `+0x3e7`, `+0x3e8`, `+0x3e9` cleared. Confirmed (code).

**Mode 0 placement** (`CamRail_UpdatePosition`):

1. Unless the camera is **held** (`+0x3e4`), choose the segment (`CamRail_ChooseSegment`, `0x0013fba0`): the rail
   point nearest `P` (3D) starts the segment, the last point giving the last segment (a tie between two points takes
   the later one only when `P` projects inside its segment); then, when `P` projects inside that segment
   (0 ≤ t ≤ length) it stays, else it moves to the previous or the next segment, whichever `P` projects inside. A
   change of segment sets a blend `+0x3cc` = 0.1. Confirmed (code).
2. **Project** `P` on the segment (`CamRail_ProjectOnSegment`, `0x00140308`): `Q` = the foot of the perpendicular,
   clamped to the segment's ends. With setting 0 on, when `Q` is farther than it from `P` in plan, `Q` moves toward
   `P` (in plan) until it is exactly that far: the camera leaves the rail to stay within reach. Confirmed (code).
3. While the blend is on, `Q` = camera + (`Q` − camera) × blend and the blend is multiplied by 1.05 a frame
   (`0x0013d7c4`); it ends (0) when the unblended step `Q` − camera is under 1 cm in plan (its square under 1e-4,
   `0x0013d7ec`) or the grown blend reaches 1, and on that last frame `Q` stays unblended (the blended point is kept
   only at `0x0013d814`, while the blend goes on): a soft hand-over between segments. Confirmed (code). `Q` += the
   vector at `+0x330`, which is always zero: only the constructor (zero, `0x0013b25c`) and `CamRail_CopySettings`
   (`0x0013b358`, the store at `0x0013b3d0`) write it (mode 3 also subtracts it, `0x0013e4a8`). Confirmed (code).
4. **Height**: with setting 1 above 0 (`0x0013d838`: exactly 0 is off), `Q.z` is lowered to the first target's
   feet + setting 1 when it is higher (a ceiling, it never raises the camera). The first target is entry 0 of the
   gathered list (`+0x340`, read at `0x0013d848`): the first kept entry of the shared list, so player 1 on a
   [player, Diego] rail. The camera stands at `Q`. Confirmed (code).
5. **Look-at**: with setting 8 on, the look-at point is replaced by the point 6 m from `Q` toward the targets in plan,
   raised by 6 × tan(setting 8). The camera then faces the look-at point.
6. **Ends**: when `Q` (after setting 0's pull, the blend and the height ceiling, so a camera they move off the end
   point does not hold) is the rail's first point on segment 0 and the look-at point lies behind the rail's start, or
   else `Q` is the last point and the look-at point lies beyond the end, the hold `+0x3e4` is set (`0x0013dafc`).
   `Q` counts as at the point within 10⁻⁵ m in 3D; behind and beyond are along the end segment in plan, and the
   look-at point tested is `+0x300`, the one `CamRail_Update` keeps as made, before the damping and step 5
   (`0x0013d464`; the tests `0x0013d97c`-`0x0013daec`). The test also writes that end point over the camera's saved
   start position (`0x0013d9c4`, `0x0013da80`), unless `+0x3e8` then copies the current place over it
   (`0x0013db10`), which is `Q` already (the camera was placed there at `0x0013d894`). Held, `P` and the look-at
   point go back to their values at the start of the update (on an update with `+0x3e8` set, the freshly made ones:
   `CamRail_Update` saves them, `0x0013d45c`-`0x0013d488`) and the camera takes that saved position (`0x0013db3c`),
   so it stands on the end point, then faces the look-at point again. This hold lasts one update: step 7 clears it.
   So while the look-at point is past an end the camera stays on the end point and `P` and the look-at point do not
   move on. Confirmed (code).
7. **Collision** (`0x0013dbbc`-`0x0013dc1c`): when the camera is held (by step 6 or by `CamLockRail`), or with
   switch 3 off, switch 8 on and two or more targets, `CamRail_CollideTwoTargets` (`0x00140708`) runs and the hold
   is then set back to its value at the start of placement. Otherwise `CamRail_Collide` (`0x00140830`) runs for the
   first target ([below](#rail-collide)); it does not touch the hold. Confirmed (code).

**The hold** (`+0x3e4`, confirmed (code) at the addresses cited):

- **Mode 0 held** at the start of placement (the value reaches `CamRail_UpdatePosition` as its fifth argument, `t0` =
  `+0x3e4` ≠ 0 at `0x0013d498`): steps 1-6 are skipped. The camera's position, orientation, `P` and look-at point are
  put back to their values at the start of the update (last update's), the camera faces the look-at point and the
  frustum is rebuilt. Step 7 then runs `CamRail_CollideTwoTargets`: when a target is out of frame (`0x00140ad0`) it
  pushes the targets back into the frame (`0x00140d68`, [below](#rail-frame)); a held camera is not put back, it stays.
  The hold is written back as 1, so a `CamLockRail(true)` lock lasts until `CamLockRail(false)`. Confirmed (code).
- **`CamLockRail(on, player)`** (`Camera_LockRail`, `0x0011d180`) writes `on` into the hold of player `player`'s rail
  camera, a negative player read as player 0; only -1 (the default) then writes the other players' too, up to the
  player count (game state `+0x224`), and only when player 0 has a rail camera. A player with none is skipped.
  Confirmed (code) at `0x0011d180`. `CamSetupRail`, `CamAddRailPoint`, `CamLeadRail` and `CamModifyRail` read their
  player the same way, a negative one as player 0: confirmed (code) at `0x0011cce8`, `0x0011d098`, `0x0011cf70` and
  `0x0011d228`. In level60's play the hold read 1 after `CamLockRail(1)` and after
  `CamLockRail(1, -5)`, 0 after `CamLockRail(nil)`, and stayed 1 through `Rail1()` (`CamSetupRail` and its points)
  and `CameraMakeActive`: confirmed (runtime), run r-20261122-level60-570-bindings.
- **Every writer**: the constructor (0, `0x0013b1fc`); `Camera_LockRail` (`0x0011d180`, the script's value);
  `CamRail_CopySettings` (`0x0013b358`, the copy at `0x0013b498`: player 1's, so a joining player inherits his lock);
  the mode 0 ends test (1) and step 7 (the start value); mode 3 (1, below). `CamRail_Reset` (`0x0013b2b8`),
  `CamRail_Activate` (`0x0013b508`), `CamSetupRail` and switching modes never write it: a lock survives `CamSetupRail`
  and `CameraMakeActive`. Confirmed (code).
- **Modes 1 and 2** (`CamRail_PlaceLeading`, `0x0013e708`) never read it: a lock does not stop them. Confirmed (code).
- **Mode 3** (`0x0013dcc8`) sets it when the camera reaches the rail's first or last point (squared distance under
  10⁻¹⁰, `0x0013e260`, `0x0013e2ec`) and, while it is set, no longer moves along the rail toward the target: the
  camera keeps its position and its look-at point, still reframing (`0x00140d68`) and shaking. Mode 3 never clears it,
  so a mode-3 camera that reaches an end stays there until `CamLockRail(false)` (inferred from the list of writers).

<span id="rail-collide"></span>**Collision** (`CamRail_Collide`, `0x00140830`, confirmed (code))
does no world or physics test.
Its one caller is mode 0 (`0x0013dc18`). Let `A` be the first target's position in the transform table
(`0x00714b00` + index × `0x20`) plus the look-at offset `+0x320`, and `B` his position as copied at the start of
his own update (human `+0x10`, vtable `+0x9c`) plus the same offset. The helper `0x004dbb68` then acts by switch 2
(`+0x3e6`):

- **Switch 2 off** (the default): the camera keeps its distance from `P`. With `m` = max(2, 0.4 × (camera z − `P`.z)),
  when the camera is nearer than `m` to `P` in plan, it moves along the current segment's direction by `m` minus
  that distance: toward the segment's end, or toward its start when it is within `m` of the end (segment length −
  `m` ≤ its distance from the segment's first point). One step, with no easing or timer; it can leave the camera
  still nearer than `m`. The player is not moved. The camera then faces the look-at point and the frustum is rebuilt.
- **Switch 2 on** (`level83_c5_apartment.lua`): the **player** is kept at least 2 m in plan from the vertical planes
  through the previous, current and next segments. Each plane is unbounded, built from the segment and world up,
  with its positive side the one `B` is on. In turn, when `A` is nearer than 2 m to a plane on that side, `A` is
  pushed along the plane's normal to 2 m (plus 10⁻⁵). If any plane pushed, the player is placed at `A` minus the
  offset with his current rotation (`Human_SetTransform` `0x0023d440`, his vtable `+0x6c`). When he is jumping or in a
  long fall (state flags `0x400000000` or `0x1000000000`) he is landed first (`Human_Land` `0x0023e090`). The camera
  is neither moved nor turned. Confirmed (code).
- `CamRail_Collide` also builds a vertical plane 2 m in front of the camera along its level forward and passes it
  with a 0.3 m margin. The helper uses that plane only for a rail in modes 1-3 (it would push `A` to 0.3 m beyond
  it), which never call `CamRail_Collide`: the 0.3 m and 2 m have no effect.

<span id="rail-frame"></span>**Keeping the targets in frame** (confirmed (code) at the addresses cited). Two helpers,
reached only through `CamRail_CollideTwoTargets` (mode 0, step 7) and mode 3's placement (`0x0013e088`). Planes are the
camera's frustum planes from `Camera_BuildFrustum` (`0x00120c50`), read through vtable `+0x174(i)`, normals inward:
0 left, 1 right, 2 near, 3 bottom, 4 top, 5 far. For each target, `A` is his transform-table position (feet) plus the
look-at offset `+0x320`, `B` his start-of-update position (human `+0x10`) plus the same offset, and `r` his radius:
a player's scale × 0.5, or for a non-player (`+0x1b0` = −1) his capsule radius (`Human_GetCapsuleRadius`).

- **`CamRail_TargetsInFrame`** (`0x00140ad0`) is a test, one pass over the targets: false as soon as one has
  `n · A − d < r` for plane 0, 1 or 3 (left, right, bottom; never the top), or, with switch 2 (`+0x3e6`), for the
  vertical plane 2 m in front of the camera along its forward axis. The 0.3 its caller passes is the radius only when
  its last argument is 0; `CamRail_CollideTwoTargets` passes 1, so the targets' own radii are used and the 0.3 is
  dead. Confirmed (code).
- **`CamRail_CollideTwoTargets`** (`0x00140708`): when that test fails and the camera is not held, the camera's
  position, orientation, target point `P` (`+0x180`) and look-at point (`+0x2f0`) go back to their values at the start
  of the update and it faces the look-at point again (frustum rebuilt); held or not, it then calls the keeper. The
  camera is never pulled back or up. Confirmed (code).
- **`CamRail_KeepTargetsInFrame`** (`0x00140d68`) **moves the targets, not the camera**: one pass, one correction of
  each kind per target, no loop. Before it, `zmax` / `zmin` are the highest and lowest of all the targets' feet and
  start-of-update heights, and `zmax` += max(offset z `+0x328`, 1 m). Per target, in order
  (confirmed (code) unless marked):
    1. With switch 2 on: in mode 0, the same 2 m push off the previous, current and next segments' vertical planes as
       `CamRail_Collide` ([above](#rail-collide)); in modes 1-3, `A` is pushed beyond the plane 2 m in front of the
       camera by `r`.
    2. **Sides**: if `A` is within the margin of the left plane (else the right; only one per update), its move
       from `B` is split into the part along the plane's normal and the rest; the normal part becomes the margin
       (+ 10⁻⁵) inside the plane, and the rest is cut short by a ray from `B` (mask `0x200`, as long as the rest + the
       margin) so it stops the margin before a wall. The margin is `r`, or setting 7 (`+0x3d4`) in mode 3.
    3. **Bottom** (both callers pass this on): when `A` is within `r` of the bottom plane it is moved as the sides
       move it, with the bottom plane's normal and `r` as the margin: the part of the move along the normal becomes
       `r` (+ 10⁻⁵) inside, the rest is cut short by a ray from `B` as long as the rest + `r`. The function also builds
       a point the camera's distance along the normal and its plane, but overwrites both before reading them (the ray's
       origin is written over that plane's slot): confirmed (code) at `0x00140d68`.
    4. **Line of sight**, when any step moved him (or in mode 3 on player 0's current camera while `+0x3e5` is
       set): a ray (mask `0x200`, plus bit 0 in mode 3) from the point 2 m in front of the camera, at `A`'s height
       (the camera's in mode 3), toward `A`, as long as min(that distance, 0.7 × the far plane) + 3`r`; on a hit `A`
       is put `r` (along the face's normal) before the face. Hit or not, `A`'s height becomes that ray's starting
       height (its own height before the steps, or in mode 3 the camera's 2 m point's): the hit writes only x and y,
       and the height is written after it. Confirmed (code) at `0x00140d68`.
    5. When a step moved him or the ray hit: `A` − offset is his new place; his height is found by a ray straight down
       from `zmax`, `zmax − zmin + 1` m long, and set to the hit + 0.01 m (kept when nothing is hit). If he is jumping
       or in a long fall (state flags `0x1400000000`) he is landed (`Human_Land(1, 1)`) and his height moves only 30%
       of the way. He is placed there with his current rotation (`Human_SetTransform`, vtable `+0x6c`).

  In level60's first fight (`P1.CamLock01`) the original held the rail camera at x −122.95 (y 39.5, z 3.7) with the
  player at x −123.44, y 24.37; with the stick held toward −x the player walked on to x −126.18 and stayed there, at
  the right edge of the held view, while the fight went on: confirmed (runtime), run
  r-20261122-level60-570-frame.

  So on a two-target rail every target, **non-players included** (`level5`'s Diego), is pushed back inside the left,
  right and bottom edges of the view and kept out of walls between him and the camera; the camera only stops.

<span id="rail-mode3"></span>**Mode 3 placement** (`CamRail_PlaceMode3`, `0x0013dcc8`; confirmed (code) at the
addresses cited unless marked). `CamModifyRail(5, angle)` at or above −360 sets the mode (`+0x3ed` = 3) and the angle
(`0x0013fac8`); below −360 it goes back to mode 0. Only the five Armies of the Night levels (`level60`-`level64`) use
it, each with `CamSetupRail("rail", player, 22, {0, −0.25, 1.25}, 0.5, 90)`, then `CamModifyRail(5, −7, 0)` and
`CamModifyRail(7, 0.5)`; their gang scripts (`level60_mothers`, `level61_hihats`, `level63_orphans`,
`level64_riffs`) later set setting 7 to −10 or −15 (a survey of the disc's scripts, values only). The mode's pieces:

- **The angle is a pitch.** The look-at point `+0x2f0` is always put 2 m from the camera in plan and
  2 × tan(angle) above it, so the camera looks at a fixed pitch: −7° in those levels, looking down. The camera
  itself stays on the rail (setting 1 aside, below); nothing raises it.
- **Start**, once, on the first update after `CamRail_Activate` (`0x0013b508`; its store at `0x0013b544` sets `+0x3e7`;
  the update clears it at its end, `0x0013d678`, and `CamRail_GatherTargets` sets it again only outside mode 3,
  `0x0013b9a0`): the base speed `+0x1a4` = 1 m/s; `P` = the targets' mean (`CamRail_UpdateTargetPoint`), segment chosen
  and `P` projected (`CamRail_ChooseSegment`, `CamRail_ProjectOnSegment`); the camera is placed at that point `Q`; the
  look-at point at 2 m from `Q` toward `P` in plan, at the pitch; the goal `+0x310` = the look-at point. `+0x3ea` = 1
  when the first target stands to the left of the segment's direction (z of the cross product > 0). Switching setting 5
  on later does not restart: the next start is the next activation. Confirmed (code).
- **The pitch's start.** While setting 5 is off its current value is the lowest float; switched on, the update first
  sets it to the camera's present pitch (`CamRail_PitchToPoint`, `0x0013f9b0`) and then eases it to the angle over
  the time given (0 s in the Armies levels). An activation (`0x0013b508`) sets it, the field of view and the lead,
  height, distance, shifts and fixed pitch at their targets at once and zeroes their times (not the look-at height
  or setting 7). Confirmed (code).
- **Projection in mode 3** (`0x00140308`): along the segment **in plan** (the plan distance divided by the plan
  length of the segment's unit vector, so the height follows the rail), and clamped only before the rail's first
  point and past its last; on an inner segment the point may run past the segment's end. Setting 0's reach is
  applied in mode 0 only. Confirmed (code).
- **Each later update**, with at least one target (none: the camera keeps its place, still shakes and faces the
  look-at point):
    1. **Which target.** With two or more, the one **farthest back** along the current segment's direction (smallest
       signed distance of his feet from the segment's start along it); with one, entry 0.
    2. `CamRail_KeepTargetsInFrame` (`0x00140d68`, [above](#rail-frame)) moves the targets back into frame, with the
       margin setting 7 and the line of sight from the 2 m point while `+0x3e5` is set (the update a target joined).
       Mode 3 passes `+0x3ea` and its negation in `a2` / `a3`, but the keeper overwrites both registers before
       reading them (`0x00140dd0`-`0x00140dd4`): `+0x3ea` is dead. Confirmed (code).
    3. `P` (`+0x180`) = that target's feet + (0, 0, offset z `+0x328`): only the offset's height; in mode 3 the
       mean and the damping of update step 3 are replaced.
    4. **Goal.** Segment chosen for `P`, `P` projected to `Q'`; the goal = `Q'` + 2 m toward `P` in plan, at the
       pitch. It is taken (`+0x310` = goal) only when it lies **ahead** of the look-at point along the segment's
       direction (plan dot product > 0): the camera never goes back along the rail.
    5. **Ends.** On segment 0, a camera within 10⁻⁵ m of the first point, or on the last segment within 10⁻⁵ m of the
       last point, sets the hold `+0x3e4` ([the hold](#rail)). Inferred from this rule: a camera that starts clamped at
       the first point holds at once, so these levels must start the player ahead of it.
    6. **Move**, when the goal was taken, the hold was off at step 4 and is still off: with `v` = the target's
       **stored velocity** (`Task_GetVelocity` `0x003a1f00`: the task's `+0x30`, zero while its flags `+0x54` have
       `0x600`; for a human what the locomotion writes, so 0 while a clip alone moves the body, and not the move
       made by a push) along the segment's direction in plan, the look-at point moves toward the goal by
       min(0.4 × the gap, (max(`v`, 0) + 1 m/s) × `dt`). So it moves 1 m/s faster than the target goes forward,
       never more than 40% of the gap in one update. The segment is then chosen again for the moved look-at point
       (so it **crosses joints** on its own) and the camera = the look-at point projected on the rail. Confirmed (code).
    7. **Segment blend.** While `+0x3cc` > 0 (set to 0.1 by a change of segment): the camera =
       old position − `+0x330` + `+0x3cc` × (new − old), and `+0x3cc` × 1.15 each update, until it reaches 1 or the
       step is under 0.3 m in plan (then the new position is taken at once). `+0x330` is always zero (only the
       constructor and `CamRail_CopySettings` write it), so the subtraction does nothing.
    8. The look-at point is put again 2 m from the camera in plan, toward where it was, at the pitch.
    9. Without a move (no goal ahead, or held) the goal is set to the look-at point and the camera keeps its place.
- **Finish**: `+0x2e0` = the position; with setting 1 above 0 the height is capped at the first target's feet +
  setting 1; the camera is placed; the shake (`0x00121298`, given the look-at point `+0x2f0`) moves the look-at
  point, so it turns the view; the camera faces the look-at point (`Mat_LookAt`) and the frustum is rebuilt.
  Confirmed (code).

So the Armies levels' camera trails the hindmost fighter along a one-way rail at a fixed downward pitch, catching up
at his forward speed + 1 m/s, and pushes everyone back inside the view (0.5 m inside the sides; with −10 or −15
during the gang fights, inferred from the sign: up to that far outside, so the side push stops).

<span id="rail-leading"></span>**Leading placement, modes 1 and 2** (`CamRail_PlaceLeading`, `0x0013e708`, set by
[`CamLeadRail(lead, seconds, ahead)`](../references/bindings/camera.md#camleadrail); confirmed (code) at the cited
addresses unless marked). `s` = +1 in mode 1 (ahead), −1 in mode 2 (behind); the lead is `+0x35c`. The target point
`P` comes from update step 3 as in mode 0 (mean, offset, damping); the hold is never read.

1. **Segment.** `CamRail_ChooseSegment(P)` as in mode 0, then, when `P`'s plan distance from the segment's start is
   more than the segment's plan length, step forward while `P` lies beyond the next point along the segment (plan
   dot product > 0, up to the last segment); then step back while `P` lies before the segment's start.
2. **Foot and lead point.** `u` = the segment's direction in plan; `F` = start + `u` × (`P`'s plan distance along
   it), at the start point's height; `B` = `F` + `s` × lead × `u`. With two or more targets, `B` moves on by `s` ×
   the farthest any target's feet are ahead of `P` along `u` (positive values only; in mode 2 the first pass never
   adds one, as decompiled, so trailing adds nothing there).
3. **Lead point's segment.** The same forward and back steps for `B`, measured along `P`'s segment's `u` throughout
   (not each new segment's), the forward steps going on only while `B`'s plan distance from the new segment's start
   is still more than its plan length. If they change the segment, `F` and `B` are worked out again on the new one
   (the farthest-ahead target added again, in either mode) and `B` is the mean of the old and new `B`: the camera
   does not jump at a joint. The new `F` is kept for step 4's end test (`0x0013f0c0`); step 5 still uses the first
   (`0x0013f418`). Confirmed (code).
4. **Rail point.** `t` = `B`'s plan distance from the segment's start ÷ the segment's plan length, a **length**
   (the plan length of `B` − start, never negative) and not clamped on an inner segment. So a lead point
   before the start gives the same `t` as one that far after it: in mode 2 with `P` less than the lead past the
   first point, the camera stands (lead − `P`'s distance) **past** the start, mirrored, not before it; and with `P`
   up to the lead behind the start, lead + that distance past it. Ends: on segment 0 with `P` more than the lead
   behind the start, `t` = 0 (the first point); on
   the last segment, unless `P` is still before the last point and `F` is at least the lead from it, the camera
   takes the last point (`t` = 1). `C` = the 3D lerp of the segment's points by `t`, so the height follows the rail.
5. **Switch 7** (`0x0050b2ac`, default 1, set to 1 again by every `CamSetupRail`, `0x0013b2b8`): when on, the
   camera leaves the rail: `X` = `P` + (lead + the farthest-ahead extra) × the plan direction from `F` (the foot on
   `P`'s own segment) to `C`, at `C`'s height (`0x0013f410`-`0x0013f498`). So it stands exactly the lead ahead of
   (or behind) the target in plan, beside the rail point. Off, `X` = `C`, on the rail. `level54_park` turns it off
   (`CamEnable(7, nil, 0)`). Confirmed (code).
6. **Collision**, only when `X` ≠ `C`: a world ray (`CollisionMesh_RayCast`, mask `0x200`) from `C` toward `X`; on a hit
   `X` is pulled back toward `C` to stop short of the face (by max(0.5, 2 × the value of vtable slot `+0x5c`) plus that
   value; inferred from the slot's use elsewhere to be the near plane), and a second ray back from `X` can shorten it
   again. Then `P` is pushed out of the world by a 0.5 m sphere (`CollisionMesh_SpherePush`) and the look-at point
   `+0x2f0` = `P`. With the switch off the look-at point is update step 3's.
7. **Finish**: `+0x2e0` = `X`; with setting 1 above 0, `X`'s height **is set** to the first target's feet +
   setting 1 (a fixed height here, not mode 0's ceiling); `Camera_PushOutOfHumans` (`0x00122728`, 3 m); placed;
   faces the look-at point; with `+0x3e8` set, the position and orientation are copied to the caller; frustum; with
   two or more targets `CamRail_CollideTwoTargets` (`0x00140708`, [frame](#rail-frame)). While a shake runs the
   view is faced again after it and `+0x3ec` = 2; on the update it stops `+0x3ec` goes 2 → 1, so the look-at point
   eases back at 40% an update (update step 3). Confirmed (code).

Levels calling `CamLeadRail` (survey of the disc's scripts, values only): `level2` (3 m), `level9` (4 m),
`level51` chapters 8 and 9 (12 m, ahead), `level54` and its `alley` / `park` scripts (7 and 8 m, `ahead` false,
and the chase's own `chase.CUR_LEAD_DIST`), `level81_chase` (14 and 15 m), `level84_chase` (12 m, ahead).

**In `level3`'s chase** ([`level3`](scripting.md#level3)) the rail runs straight along y = 349 at z = 29.97, beside the
rooftops the player runs along; the main framing (setting 3 = −8, 4 = 6, 0 = 5.5, 1 = 4, 9 = 2, field of view 78°)
puts the camera 8 m behind the player along the rail, at most 5.5 m from him in plan and 4 m above his feet, looking
at a point 2 m behind him and 2 m up. Inferred from the code above with the script's values.

## In Coney {#coneys-implementation}

`src/camera/rail_camera.*` and `src/camera/rail_frame.*` (`RailCamera::update`, `keepTargetInFrame`) port the rail
camera for player 1; its stand-ins, marked in the code and tracked by issues [#1017](issue:1017), [#956](issue:956) and
[#1406](issue:1406): [Engine: camera, rail cameras](../engine/camera.md#rail).

## Open questions

None known beyond the stand-ins the engine page lists.
