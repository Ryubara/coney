---
kind: topic
system: camera
owns:
  ranges: ["0x0011b770-0x0011e1b0"]
---
# Camera: the script helpers and the levels' calls

Verified against: `SLUS_212.15` (NTSC-U); runtime claims cite run records.

## Summary

The functions the camera script bindings call, and what the camera calls of `level99` (the tutorial) and `level95` (the
clubhouse hub) do, with the hub's door walks and its first visit's opening timed at runtime. The bindings' arguments are
on [the camera bindings](../references/bindings/camera.md); the cameras the calls set up are on their topic pages
([Camera](camera/index.md#original-structure)).

## Map {#original-structure}

### Script helpers {#fn-script}

The functions the camera bindings call ([camera bindings](../references/bindings/camera.md)), `0x0011b770`-`0x0011e1b0`.
Confirmed (code).

| Behaviour | Function | Section |
| --- | --- | --- |
| `CameraMakeActive` | `0x0011b770` `Camera_MakeActiveByHandle` | [Blends](camera/index.md#blends) |
| `CamSetupFollow`, `CfgFollowCamera` | `0x0011bfa8` `Camera_SetupFollow`, `0x0011c0b8` `Cam_ConfigureFollow` | [Setting up](camera-follow.md#setting-up) |
| `CamSetFollowZoom`, `CamSetFollowAngle`, `CamSetFollowHeading` | `0x0011c470` `Camera_SetFollowZoom`, `0x0011c3b8` `Camera_SetFollowPitch`, `0x0011c2f0` `Camera_SetFollowHeading` | [Script calls in `level99`](#script-calls) |
| `CamTarget` | `0x0011c270` `Camera_TargetList` | [Script calls in `level99`](#script-calls) |
| `CameraCreateLocked` | `0x0011bc48` `Camera_CreateLocked` | [Locked cameras](camera-scripted.md#locked-cameras) |
| `CamSetupRail` and the rail calls | `0x0011cce8` `Camera_SetupRail` | [Rail cameras](camera-rail.md#rail) |
| `CamSetupPoizo` and the path calls | `0x0011c9e0` `Camera_SetupPoizo` | [Path cameras](camera-scripted.md#path-cameras) |
| `CamUseDeathCamera` | `0x0011daa8` `Camera_UseDeathCamera` | [Death camera](camera-death.md#death-camera) |
| `CamEnable` | `0x0011de58` `Camera_EnableFeature` | [Switches](camera/index.md#switches) |

## Data

Nothing of its own: the helpers write the fields of the cameras they set up ([Camera](camera/index.md)).

## Behaviour

### Script calls in `level99` {#script-calls}

Every camera call of `level99.lua`, `level99_combat.lua`, `level99_lesson1.lua`, `level99_lesson2.lua` and the
`global.lua` helpers they reach (read from the scripts' bytecode; the bindings: [mission 1
coverage](../references/bindings/mission1.md)). Confirmed (code) at the cited functions.

| Call (where) | Effect |
| --- | --- |
| `CameraCreateFollow("follow", player)` (`AddCameras`) | `CamSetupFollow` + `CfgFollowCamera(3, 6.6, 4.8, 13, 65, 0.1, {0, 0, 1.4}, 0.2)` ([Setting up](camera-follow.md#setting-up)): band 3.0-3.5 m, zoom step 4.8, upper pitch limit 30° |
| `CameraMakeActive(MainCam, 0)` then `CameraReset(MainCam)` (`AddCameras`) | current at once; then placed behind the player at 3.0 m, pitch 13° |
| `CamEnable(3/4, false)` (combat setup), `true` again (lesson 1) | no effect with one player ([Switches](camera/index.md#switches)) |
| `CamTarget(1, MainCam, player)` / `CamTarget(0, …)` (lesson 1) | removes the player from the shared target list, later adds it back. The follow camera takes its targets from the list's first two entries and falls back to its last target (`+0x31c`) when the list is empty (`0x001282a0`), so with one player nothing changes |
| `CamSetFollowZoom(1)` (lesson 1 setup; lesson 2 after `DealerPoizo` and the dealer's respawn) | **band 4.8-5.3 m**, zoom step 6.6, upper pitch limit 40° |
| `CameraCreateLocked(name, pos, fov, heading, pitch, 0, 0.1, far)` + `CameraMakeActive(name, 0)` | a cut to a [locked camera](camera-scripted.md#locked-cameras) (nine in the tutorial: fov 50 or 65, far 72.6-150) |
| `CameraReset(MainCam)` + `CameraMakeActive(MainCam, 1)` | back to the follow camera, placed behind the player, with a **1 s blend** ([Blends](camera/index.md#blends)); after `VerminWait` with 0 s, a cut |
| `CamSetFollowAngle(-10)` (lesson 2 `P3.BreakFence`, between the reset and the blend) | target pitch −10° clamped to the limits, so the lower limit `atan(−0.4 / 5.3)` = **−4.3°** (the camera looks up at the fence); reached at once; it stays until the next `CameraReset` (after `DealerPoizo`) |
| `CamSetSecondary(Teacher.Vermin, 0, p)` / `(NilHandle, 0, p)` (lesson 2, both players) | keep Vermin in view ([Heading](camera-follow.md#heading), factor 0.25, no range) instead of auto-follow; NilHandle ends it |
| `CamEnable(0, false/true)` (lesson 2 `P3.Player2Jumps` … `P3.VerminJumped`) | right stick and zoom buttons off while the camera watches Vermin's jump |
| `CamEnable(9, false/true)` (lesson 2 `P3.DealerHit` … `P3.CheckForFlash`) | power-move cameras off while the dealer respawns |
| `ScreenQueueEffect(2, 1)` / `(3, 1)` around `VerminCar`, `PedCam`, `ClimbPoizo`, `JumpCam`, `VerminFencePoizo` | letterbox in / out over 1 s ([Screen effects](../references/screen-effects.md)); `VerminWait`, `FenceCam` and `DealerPoizo` have none |

`CamSetFollowZoom(preset, player = −1)` (`0x0011c470`), for each player's follow camera (or one): the look-at point is
snapped (`0x00127d48`, its previous values set to it, so no ease), then the band is moved so that its near edge is
the preset distance (kept 0.5 m deep, clamped to `[min, max]`, and saved in `+0x344`/`+0x348`), the lower pitch limit
recomputed from the new far edge, and the zoom step set to the next preset: **0** → near edge the minimum, step the
default (30°); **1** → the default, step the maximum (40°); **2** → the maximum (band max − 0.5 .. max), step the
minimum (50°). With two player cameras 0 acts as 1. The camera itself is not moved: the leash drags it into the new
band over the next updates. Confirmed (code) at `0x0011c470`; with `CfgFollowCamera`'s arguments ([Setting
up](camera-follow.md#setting-up)) that is 3.0 / 3.5 m, step 4.8 and 30° from the set-up, and 4.8 / 5.3 m, step 6.6 and
40° after `CamSetFollowZoom(1)`. Old PCSX2 reads saw both ([How this was checked](#checked-levels)).

`CamSetFollowAngle(degrees)` (`0x0011c3b8`): snaps player 0's look-at point, then for every follow camera sets the
target pitch to `degrees` clamped to `[+0x3b0, +0x3ac]`, turns the view to it at once (the wanted, previous and own
positions all set to the result) and clears the sprint latch `+0x466`. Confirmed (code).

`CamSetFollowHeading(degrees)` (`0x0011c2f0`, 14 calls in `level5`, `level80` and `level87`, all after a scene:
170-200, once 0) is **relative to the target's facing, not a world heading**. It snaps player 0's look-at point and
calls `Cam_Follow_PlaceBehind(degrees, −1)` (`0x00124f38`) on every follow camera, the same placement as
`CameraReset` with 180 (above). `Cam_Follow_PlaceAtHeading` (`0x001250a8`) builds the direction `D` = the first
listed target's forward (`Quat_AxisY` of its transform-table quaternion, `0x00714b10` + index × `0x20`; world +y
when there is no target) turned by `degrees` about **−z** (`Quat_FromAxisAngle` `0x00335ea0` uses the axis
(0, 0, −1) at `0x00511710`), so a positive angle turns **clockwise** seen from above, as the characters' headings do.
The camera's orientation is turned so that its backward axis lies along `D`, then the camera is put at the look-at
point + distance × `D` and pitched to the target pitch. So 180 stands it behind the player looking where he faces,
190 behind and 10° round to his left (clockwise from his facing, seen from above), 0 in front looking at his face.
Confirmed (code).

In detail, confirmed (code):

1. Player 0's follow camera: the look-at point is snapped (`0x00127d48`) and copied to the previous look-at points
   `+0x240` and `+0x270`.
2. For each player's follow camera, `Cam_Follow_PlaceBehind(degrees, −1)` (`0x00124f38`), the same call as
   `CameraReset`'s:
    - **Distance**: the current one (`+0x3e0`, the sprint zoom's saved edge, when it is set; else the camera's distance
      from the look-at point, `+0x260` to `+0x180`) clamped to the band `[+0x32c, +0x330]`, then rounded to a preset: at
      most `min + (default − min) / 2` → the minimum (zoom step the default); at most `default + (max − default) / 2` →
      the default (zoom step the maximum); else the maximum − 0.5 (zoom step the minimum). The **band** is moved to
      that distance .. distance + min(0.5, max − min), and the lower pitch limit follows (`0x001250a8` with its last
      argument 1).
    - **Heading**: `degrees` is **relative to the target's facing**, not a world heading: the target's forward (the
      y axis of its transform-table rotation, `0x00714b10`) is turned by `degrees` about **−z** (`Quat_FromAxisAngle`
      `0x00335ea0` uses the axis at `0x00511710`, (0, 0, −1)), so a positive angle turns clockwise seen from above;
      the camera is put on that side of the look-at point: 180 is behind, 90 on the target's right, −90 on his left.
      With no target in the list the world's +y is turned instead.
    - **Pitch**: the view is turned to the **current target pitch** `+0x3b4` (the target pitch is not reset).
    - The camera is placed at the look-at point − forward × distance (the held position `+0x260`), and the wanted
      `+0x250`, last-update `+0x1e0` and allowed `+0x2b0` positions are all set to it (no lag, no collision memory);
      `+0x46b` is set for one update (it keeps the next update's lag from running).

`Cam_Follow_SetHeading` (`0x001255f8`, which stands the camera at the band's near edge and runs a 1/60 s update) is
not this binding's: only the activation step and the co-op view change call it.

### Script calls in `level95` {#level95-calls}

Every camera call of `level95.lua`, `level95_clubhouse.lua`, `level95_coney.lua` and `level95_workout.lua` (read from
the scripts' bytecode, as for `level99`). The hub plays the same follow camera at every checkpoint. Confirmed (code):

| Call (where) | Effect |
| --- | --- |
| `CameraCreateFollow("follow", player)`, `CameraMakeActive(follow, 0)`, `CameraReset(follow)` (`AddCameras`, from `RunLevel`) | as `level99`: `CfgFollowCamera(3, 6.6, 4.8, 13, 65, 0.1, {0, 0, 1.4}, 0.2)`, band **3.0-3.5 m**, zoom step 4.8, upper pitch limit 30°, behind the player |
| `CamSetFollowZoom(0)` (`SetupClubhouseEnvironment` from `StartLevel`, and `SetupConeyEnvironment`) | band stays at the minimum, 3.0-3.5 m: unlike `level99` from checkpoint 2 (4.8-5.3 m) |
| `CamSetFollowAngle(10)` (`StartTheWalk`, after `StartDoorWalk`; `FinalStartLevel`, the opening walk's callback, run by `WalkFinish` after `ExitDoorCam`) | target pitch **10°**, reached at once; any later `CameraReset` puts back the configured 13° (`ExitDoorCam` is also the door trigger's message-4 handler) |
| `CameraCreateLocked("Door1EnterCam" … "Door5EnterCam", …)` (`SetupClubhouseEnvironment`) | stored as `env.Doors[1..5] = {door, cam}`; the previous `env.Doors` cams are `CamDelete`d first; field of view 50, far 50 |
| `CameraCreateLocked("Door1LeaveCam" … "Door5LeaveCam", …)` (`SetupConeyEnvironment`) | the same table for the outside; far 90. Only `env.FinishLeaveClubhouse` calls this set-up, so no `*LeaveCam` exists until the player first leaves the clubhouse |
| `StartDoorWalk`: `CameraMakeActive(WalkTable.cam, 0)` when `WalkTable.cam` is set, else `CameraReset(MainCam)` | a cut to the door's locked camera, or the follow camera put behind the player at the start flag |
| `StartDoorWalk`, leaving only, with a second player: `CamEnable(3, false)`, `CameraReset(MainCam)` | switch 3 is the two-player view rule ([switches](camera/index.md#switches)): nothing with one player |
| `ExitDoorCam(flag, human)`: `CamEnable(3, true)`, `CameraMakeActive(MainCam, 0.75)`, `CameraReset(MainCam)` | back to the follow camera, behind the player, with a **0.75 s** blend; ignored when `human` is given and is not a player; with a flag it also clears the flag's message-4 handler and turns its sphere off |
| `CameraSetClipping(MainCam, 0.1, 50 / 90 / 350)` | far clip 50 in the clubhouse, 90 on Coney Island, 350 in one scene set-up |
| `CamEnable(0, true / false)` (`ActivateWarchief` / `DeactivateWarchief`) | right stick and zoom buttons on / off around the warchief menu |
| the clubhouse menus' locked cameras (`MenuCam`, `name`, `options`, `replay`, `rumble`, `exit1`, `Radio`, `Cleon`, `Ajax`, `Vermin`, the workout's three) | cuts at fields of view 50-70, far 50 (299.6 for one workout shot) |

So in the hub the follow camera stands **3.0-3.5 m** from the look-at point (the hard band 2.80-3.85 m) at a 10° target
pitch after the opening walk (13° after a later reset), with the upper pitch limit 30°.

#### The door walks {#door-walks}

A door walk is one scripted walk of the player through a clubhouse door, with an optional locked camera. Confirmed
(code), from the bytecode of `level95.lua` (functions `PrepareDoorWalk`, `StartDoorWalk`, `WalkFinish`, `SkipWalk`,
`SkipWalkFinish`, `ExitDoorCam`, and the anonymous `env.FinishEnterClubhouse` / `env.FinishLeaveClubhouse`):

1. **`PrepareDoorWalk(enter, loc, callback, cam)`** only fills the global `WalkTable`: `loc`, `enter`, `start` and
   `term` (`fWchiefStart[loc]` and `fWchiefEnd[loc]` when `enter` is true, else `fRoamStart[loc]` and
   `fRoamEnd[loc]`), `door = env.Doors[loc].door`, `callback`, and `cam` (the fourth argument, unchanged).
2. **Who calls it**, three places:

    | Caller | `enter` | `loc` | `callback` | `cam` |
    | --- | --- | --- | --- | --- |
    | `StartLevel` (the level's opening, when unlock 6/3 is not set and `LoadLight` is false; otherwise `DoQuickMap` and no walk) | 2 | `WCLoc` (5 on a first visit, while unlock 6/4 is not set) | `FinalStartLevel` | **nil** |
    | `env.FinishEnterClubhouse` (30 ms, or 5 s while `env.BuildCac`, after `env.EnterClubhouse`) | true | `env.flagIndex` | nil | `env.Doors[env.flagIndex].cam`, a `DoorNEnterCam` |
    | `env.FinishLeaveClubhouse` (30 ms after `env.LeaveClubhouse`, the message-0 handler of each `fClubexit_N` flag, the door's action prompt) | false | `env.flagIndex` | `coney.CheckTutorial` | a `DoorNLeaveCam` |

    The two `env` callers first run `SetupClubhouseEnvironment` / `SetupConeyEnvironment`, which make the cams, so
    the cam handed over is the fresh one. `StartLevel` passes **no camera**: the opening walk has no door shot.
3. **`StartDoorWalk`** (from `StartTheWalk` 100 ms after `StartLevel`, or straight after `PrepareDoorWalk` in the `env`
   callers unless `LoadLight` is set): teleports the player to `start`, cuts to `cam` (or, with no cam,
   `CameraReset(MainCam)`), registers `SkipWalk` as the skip callback, opens `door` to −90°, and gives the player
   `GoalMoveToFlag(player, term, 2, 0, 0, 0.5, 0, true)` (a walk, gait 2, to within 0.5 m, then facing the flag). It
   sets `SetMsgHandler(term, 8, "WalkFinish")`. On the opening walk `StartTheWalk` then sets `CamSetFollowAngle(10)`.
4. **What ends it**: the flag's message 8, which the move-to-flag goal sends **once** when the player is inside its
   radius (0.5 m) and turned within 15° of the flag's heading ([ai.md](ai-scripting.md#move-to-flag) End, `0x002da4a0`);
   the goal plans again each time a move ends short of the radius, which is not a new walk. Or the skip button:
   `SkipWalk` teleports to `term`, resets the follow camera and 100 ms later (`SkipWalkFinish`) calls `WalkFinish`.
5. **`WalkFinish(flag, human)`** first clears the message-8 handler and the skip callback, so it runs once; at the
   end it sets `WalkTable = nil`. Its camera step, only when `WalkTable.cam` is set:
    - **entering**: `ExitDoorCam(flag, human)` at once: the 0.75 s blend back to the follow camera, reset behind
      the player.
    - **leaving**: the `DoorNLeaveCam` stays on. `TriggerSphereCfg(term, true, r, 0, 200)` with r = 1 m (with a
      second player: 3, 2, 2.5, 1.5, 2 m for doors 1-5) and `SetMsgHandler(term, 4, "ExitDoorCam")`: the blend
      back starts when the player walks out of that sphere (message 4 is "left or died",
      [TriggerSphereCfg](../references/bindings/world.md#triggerspherecfg)).

    Then it closes the door, gives control back (`ActivateWarchief`, a 0.5 s fade effect 3) and calls `callback`
    (`FinalStartLevel` on the opening walk: `CamSetFollowAngle(10)` again).

So the opening walk of `level95` is played on the **follow camera**: no `DoorNEnterCam`, no blend, no switch change;
the camera is reset behind the player at the start flag, pitched to 10° and follows the walk. The walk happens once:
the script has one `StartTheWalk`, scheduled once, and it sets itself to nil after running.

#### At runtime in the clubhouse {#level95-runtime}

Reference numbers for the clubhouse's follow camera. Confirmed (runtime), run r-20261130-camera-level95-opening: from
the library state `fence-run-jump` (`level99`) with the `scripted-pad`, `right-stick` and `call-brains` patches, the
`load-checkpoint` recipe loaded `level95` (`SetCheckPoint`, then `MenuLoadLevel`, [Front end](frontend.md)), and the
scenario `level95_opening` read the player and the follow camera every update once control returned after the opening
(below):

| Moment | Camera |
| --- | --- |
| standing after the opening walk, feet at (−184.92, 95.46, −194.38) | 3.50 m from the look-at point (feet + 1.4 m), pitch **10.0°**, band 3.0-3.5 m, hard band 2.80-3.85 m, upper pitch limit 30°, lag 0.22 |
| walking, left stick 50 % straight up (raw y 47), about 1.6 m/s | the distance grows to **3.69 m** and the pitch drops to 9.5° while he walks; back to 3.50 m and 10.0° about 0.5 s after he stops |
| right stick 50 % right for 1.0 s, player still | the view turns clockwise at about **91-96°/s** (the formula gives 96.5°/s), about 96° in all; during the turn the distance dips to **3.42 m** and the pitch rises to 10.24°, both back within 0.5 s of letting go |
| a run, left stick 100 % up for 1.0 s, in the open | the camera stands **3.85 m** away (the hard band's far edge) while he runs, pitch 8.3°, and is back at 3.50 m and 10.0° about 0.5 s after he stops |

#### The first visit's opening, at runtime {#level95-first-visit}

The same load (the profile of slot 7 has not done the hub tutorial, unlockable `(6, 4)` locked, so `WCLoc` is 5),
recorded from the moment the level starts. Headings are the game's (`Quat_Heading`, clockwise from +y,
[Maths](maths.md)); a recorder heading (2 atan2(q.z, q.w), anticlockwise) is 360° less this. Times are game time from
the level's start (`*(0x0050b734) + 0x48`, which the load sets back to 0) and updates at 30 a second; the player was
read every update from 4.65 s on (confirmed (runtime), run r-20261130-camera-level95-opening: the library state
`fence-run-jump`, the `load-checkpoint` recipe for `level95`, then the scenario `level95_opening` attached). What
each step is comes from the scripts (`level95.lua`: `StartLevel`, `StartTheWalk`, `StartDoorWalk`,
`FinalStartLevel`, and the `tutorial` table's `RunTutorial`, `ShowANewItem`, `StopWalk` and `Setup`), confirmed
(code) for the bytecode.

Before the run's first read the script does this, in order (confirmed (code), `level95.lua`): `AddWarchief` makes the
player at `fWchiefStart_1` (−188.6, 95, −194.3); `StartLevel` sees the tutorial locked, installs
`tutorial.RunTutorial` as the message-3 handler of the box `vbTutorialStart`, sets `WCLoc` to 5, prepares the door
walk and schedules `StartTheWalk` 100 ms on; `StartDoorWalk` teleports him to `fWchiefStart_5` (−185.2, 112.7,
−193.7, heading 182°), resets the follow camera, takes control away (`DeactivateWarchief`) and gives him **walk 1**,
`GoalMoveToFlag(player, fWchiefEnd_5, walk, 0.5 m)` to (−185.5, 107.2, −193.8), heading 182°, with `WalkFinish` as
the flag's message-8 handler; `WalkFinish` ends in `FinalStartLevel`, which, the tutorial being locked, gives
**walk 2**, `GoalMoveToFlag(player, fWchiefEnd_1, walk, 0.5 m)`. The times and positions an older read gave for
these steps are in [How this was checked](#checked-levels). From the run:

| Game time (update) | What happens |
| --- | --- |
| about 7.65 s (230) | he enters the volume box `vbTutorialStart` (centre (−187.8, 98, −194.1), size (6, 4, 4); entered at y ≈ 102, so the size is a half-extent, inferred from that entry point): `tutorial.RunTutorial` gives the **same** `GoalMoveToFlag` again (its Resume clears the running move; the new move action waits a random 0-250 ms first, the brain asking for speed 0 meanwhile, [AI](ai-moving.md#move-action)); in the run he slowed to gait 1 for 4 updates there (7.65-7.79 s) and walked on, and it starts the tutorial text and shots |
| 11.76 s (353) | walk 2 ends at (−184.92, 95.47), 0.47 m from `fWchiefEnd_1` (−184.9, 95, −194.3), inside the goal's 0.5 m radius: **12.2 m** in 7.5 s, facing 178° (the game's clockwise heading; the recorder's 182° is anticlockwise) |
| 11.79-12.02 s (354-361) | the goal's face-the-flag turn (`faceFlag` true; facing 178°, he is 89° off the flag's 89°): a turn action at the standing 12° per update, which ends within 15°, at **97.6°** (recorded as 262.4°); then the goal arrives, its End sends the flag message 8, and `tutorial.StopWalk` (the flag's message-8 handler, installed by `RunTutorial`) flushes the player's goals and removes the handler; he stands |
| **24.67 s (740)** | brain "dead" back to 0: **control returns** (`ActivateWarchief`, at the end of the tutorial's last item) |

The tutorial (`ShowANewItem`, rescheduled after each item's time) is seven items, one skipped: item 1, 4.5 s, the
text `LEVEL95.ACT[11]` on the follow camera; items 2-5, 2.5 s each, a cut (blend 0) to the locked cameras `name`,
`options`, `replay` and `rumble` with the flags `fVermin` and `fMenu` flashing; item 6 is not defined and is
skipped; item 7, 2.5 s, the `exit1` camera on `fClubexit_4`. That is **17.0 s**; then a cut back to `MainCam` (no blend
and no reset) and `ActivateWarchief` (`BrDead(player, false)`, right stick on). From the box at about 7.6 s that
gives about 24.6 s, as seen (24.67 s).

So in the original the opening has **two walks**: the door walk to `fWchiefEnd_5` and one walk to `fWchiefEnd_1`
(12.2 m), which the tutorial's second `GoalMoveToFlag` continues rather than restarts, and which ends as walk 1 does:
arrival inside the radius, the turn to the flag's heading (to within 15°), message 8 (the walks from the script,
confirmed (code); walk 2's end from the run, confirmed (runtime), run r-20261130-camera-level95-opening). Control
comes back **about 25 s** after the level starts (24.67 s in the run).

## In Coney {#coneys-implementation}

`src/scripting/camera_bindings.*` makes the camera bindings real on `src/camera/cameras.*`; which ones, and Coney's
readings: [Engine: camera, the script calls](../engine/camera.md#script-calls).

- **The repeated `level95` walk** in Coney is open ([q-level95-walk](#q-level95-walk)).

## Open questions

No open question about the helpers themselves.

### Coney's repeated `level95` walk {#q-level95-walk}

Which cause makes Coney play the opening walk three times. A repeated walk means `StartDoorWalk` runs three times or
the walk does not end on the first message 8. Since the script starts the walk once ([The door walks](#door-walks)),
the speculative causes are Coney sending message 8 before the turn to the flag's heading, the `env` callers firing at
the level's opening as well, or the scheduled function running more than once. A walk 1 that ends at y 108.1 after
3.7 m is 0.9 m from `fWchiefEnd_5`, outside the 0.5 m radius, so the original would not send message 8 there (inferred
from the goal's radius). Found by logging message 8 and the calls of `StartDoorWalk` in a Coney run of the level.

## How this was checked {#checked-levels}

The older clubhouse reads (PCSX2 2.9.94, `level95` loaded from slot 7 by the two writes `MenuLoadLevel` makes: the level
index 29 to mode 8's `+0x20`, `0x005e5db0`, and 3 to `W_GameState + 0x14c`; the camera `*0x005d9158` read over PINE
about every 0.1 s) also gave zoom step 4.8 and a lower pitch limit of −6.58° standing, and a run into a wall after 0.5 s
that held the camera at 3.85 m after he stopped, although the wanted and held positions (`+0x250`, `+0x260`) were 3.50 m
away (the cause not traced). The same load, with the player read every one or two updates from the level's start, gave
the first visit's steps before the 2026-11-30 run's first read (game time from the level's start; not repeated, since
the run attaches 4.65 s in):

| Game time (update) | What the read showed |
| --- | --- |
| 0 | the player standing at `fWchiefStart_1` |
| 0.10 s (3) | teleported to `fWchiefStart_5`, facing the flag's 182°, brain "dead" (`+0x09` = 1) |
| 0.43-0.70 s (13-21) | turning in place towards the end flag |
| 0.73 s (22) | walk 1 starts (gait 1, then 2 from 1.23 s), straight down −y at about 1.6 m/s |
| 4.07 s (122) | stops at (−185.48, 107.63): 5.07 m walked, 0.43 m short of `fWchiefEnd_5`, inside the 0.5 m radius |
| 4.17 s (125) | turned to 177.4° (within 15° of the flag's 182°): message 8, so `WalkFinish` runs between 4.10 and 4.27 s |
| 4.27 s (128) | walk 2 starts at once |

The old PCSX2 reads of `CamSetFollowZoom`'s band predate the run records: the `level99` checkpoint 1 states read band
3.0 / 3.5 m, step 4.8 and 30°; a run left to itself from the state `l99-warriors-fight-start` until lesson 1, and the
street saves, read 4.8 / 5.3 m, step 6.6 and 40°.
