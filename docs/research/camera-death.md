---
kind: topic
system: camera
owns:
  ranges: ["0x00123630-0x00123ea0", "0x00143918-0x00143ea0"]
---
# Camera: the death and win cameras

Verified against: `SLUS_212.15` (NTSC-U); runtime claims cite run records.

## Summary

The game-over shot looks straight down on the fallen player and turns slowly while it sinks toward him; Rumble Survival
uses it too. The win camera circles the winner of a Rumble. The win camera's behaviour is on [Rumble: win
camera](rumble.md#win-camera); the screen tint and blur on [Graphics](graphics.md#fade).

## Map {#original-structure}

The death camera's class, `Cam_Failed`, runs from `0x00123630` to `0x00123ea0`, and the win camera's, `Cam_Win`, from
`0x00143918` to `0x00143ea0` (inferred from the class order of [Camera](camera/index.md#original-structure)).

### `Cam_Failed`, the death camera (type 12) {#fn-failed}

| Behaviour | Function | Section |
| --- | --- | --- |
| Start the shot: `CamUseDeathCamera` | `0x0011daa8` `Camera_UseDeathCamera` | [Death camera](#death-camera) |
| Place it above the body | `0x001238a8` `CamFailed_Place` | [Death camera](#death-camera) |
| Turn and sink | `0x00123bf0` `CamFailed_Update` | [Death camera](#death-camera) |

### `Cam_Win` (type 13) {#fn-win}

[Rumble: win camera](rumble.md#win-camera).

| Behaviour | Function | Section |
| --- | --- | --- |
| Start and circle | `0x001439d8` `CamWin_Activate`, `0x00143c78` `CamWin_Update` | [Rumble: win camera](rumble.md#win-camera) |

## Data

The fields are on [The base camera object](camera/index.md#the-base-camera-object) (`Cam_Failed`).

## Behaviour

### Death camera {#death-camera}

`CamUseDeathCamera(human, ms, ms2)` (`0x0011daa8`) makes player 1's `Cam_Failed` (type 12) current at once, keeping the
camera it replaced (`+0x1e4`), tints the screen over `ms`, starts a blur after `ms2`, hides the HUD and removes the
overhead icons. It is the game-over shot's start (below) with the two times as arguments: the game-over shot is
`(6500, 1500)`, Rumble Survival passes `(7000, 100000)`. Confirmed (code) at the cited addresses, in order:

1. Nothing happens unless `human` resolves and the failed camera can be made (`Cam_GetFailed(1)`).
2. **View flags**: `0x0050b1e8` = 1 and `0x0050b1ec` = 0, player 1's and player 2's "view may show" flags
   (`0x00121e30`): player 1's view on, player 2's off. `Cameras_DecideViews` (`0x00121888`) sets both again on its
   next run (both 1 with one player; worked out from who still counts in co-op), so the write matters only until then
   (inferred from the two flags' meaning: in co-op it drops player 2's half of the screen at once).
3. Player 0's current camera goes to `+0x1e4`, and `Camera_MakeActive(0, failed, 0)` cuts to the shot. Its activation
   (`0x001236e0`) picks a target (the last target `0x005d91b8` when it is a player, else whichever player stands
   nearer the camera it replaced) and places itself. Confirmed (code).
4. It saves the screen tint (`+0x1f8`, the manager's target tint `+0x1c4`), the HUD state (`+0x1fc`), the ambience
   level (`+0x1f0`) and the music volume (`+0x1f4`).
5. **Target**: `CamFailed_SetTarget(failed, human)` (`0x00123888`) then sets `+0x1e0` = `human` and places the camera
   again (a new random heading). So `human` is the one the shot looks down on; the activation's pick is overwritten.
   Confirmed (code).
6. **Tint**: `ScreenFx_BlendTintTo(ms / 1000, 0x005fdeb8, 0xd0000014)` blends player 1's screen-effects manager
   (`0x005fdeb8`, the colour controller the death camera watches) from its current tint to `0xd0000014`, the same dark
   red at 81% as the game-over shot ([Rendering](rendering.md#tint)), over `ms` milliseconds. Confirmed (code).
7. **Blur pulse**: `ScreenFx_StartBlurPulse(ms / 1000, 0x005fdeb8, 0, ms2)` arms the same manager's blur
   ([Graphics](graphics.md#screen-effects)): its level stays 0 until `ms2` milliseconds have passed (`+0x204`, tested
   by `0x0018d1d0` against the start time `+0x208`), then rises to full over `ms` / 1000 s and holds. With Rumble's
   100000 the blur waits 100 s, so in practice the arena's death has the tint and no blur (inferred from that wait).
8. `HUD_Hide` with the mask of bits 6, 11, 21 and 22, then `Human_RemoveOverheadIcon` (`0x00227388`, message `0x15` to
   the icon at `+0x360`, [Crimes](crimes.md))
   for every player and for `human`. **Nothing is stopped**: no brain, pad or velocity is touched here.
   Confirmed (code).

**What undoes it.** Nothing in the camera code returns to `+0x1e4`: activation is its only reader. The shot stays
current until a script makes another camera active (`CameraMakeActive`); its deactivation (`0x00123ba0`) then releases
it. But `Camera_MakeActive` (`0x0011ee08`) **refuses** any switch while the player's current camera is type 12 and the
game state's `+0x14c` is 1 (a failure): during a mission failure the death camera cannot be replaced, only after the
state changes (the retry sets it to 0). Confirmed (code). The HUD and tint come back only in `MissionFailed_Toggle`
(`0x00155408`) on a retry from a checkpoint, and only when player 0's current camera is still type 12: the tint is set
back at once to the saved `+0x1f8`, the blur pulse is ended (`0x0018d058` with 0 s, reverse), and the HUD is restored
(`HUD_Restore`) when `+0x1fc` says it was shown. The saved ambience and music volume are not read back there (not traced
elsewhere).

The parts of the shot itself:

- **Target** (`0x001236e0`): the last target (`0x005d91b8`) when it is a player, else whichever player stands nearer
  the camera it replaced; `CamUseDeathCamera` then overrides it with its `human` (step 5). Confirmed (code).
- **Placement** (`0x001238a8`): the look-at point is the human's position; a ray straight up from it, near plane + 5 m
  long (mask `0x200`), gives the height: the camera sits that far above the body, less the near plane, looking
  straight down (a pitch of about −88°) at a random yaw (one of 36 steps of 10° from −180°). Confirmed (code).
- **Each update** (`0x00123bf0`): it turns about the vertical at 15°/s and sinks toward the body at 0.18 m/s, no nearer
  than 2.5 m, until player 1's screen-effects manager has faded out fully ([Fade](graphics.md#fade)); it then ends
  the blur pulse at once and stops moving. Confirmed (code).

**The game-over shot** (`Cam_GetFailed(1)` in the gameplay mode's update, `0x00158728`), confirmed (code) at the
cited addresses:

1. **When.** `W_GameState + 0x14c` is 1 (a failure: the players are out or busted,
   [Combat](combat-reactions.md#defeat)), the level is not an Armies level, the game-state flags `+0x152` do not have
   bit 2 (with it the countdown goes to 0 at once and the menu comes with no shot), and player 0's camera is not already
   type 12. In player terms:
   - **Armies levels** (`GameState_IsArmiesLevel`, levels 60-64) never get the shot: their failure counts down
     at most 90 updates (3 s, the same cap as a level completed) with the current camera still running, then
     pushes the Armies game-over (`ANGameOver_Toggle`) instead of `MissionFailed_Toggle`.
   - **`+0x152` bit 2 means a player fell out of the world.** Its only writer besides the level reset (0,
     `GameState_ResetForLevel`) is `Human_StateUpdate` at `0x002403ec`. When player 1's or player 2's human (handles
     `+0x228`, `+0x22c`) is more than 20 m below the collision mesh's lowest vertex
     ([Characters](characters-ground.md#ground)), it sets the failure reason to global string `0x13`
     (`MissionFailed_SetReason`, `0x001d1fb8`), `+0x118` = 0, `+0x14c` = 1 and `+0x152` = 2. It does this only while
     game-state `+0x150` has bit 2, which `GameState_ResetForLevel` sets (7) and nothing else writes: always, in
     practice (inferred from that single writer). That same update the countdown goes to 0 and the mission-failed menu
     is pushed: no shot, no tint, no wait.
   - The shot starts only while the failed camera does not yet exist (`Cam_GetFailed(0)` = 0); later updates of the same
     failure find it and skip the start. The slot `0x0050b170` is cleared again by `Cameras_ClearSlots` (`0x0011e9c0`,
     the store at `0x0011ea68`) and `Camera_Release` (`0x0011e440`, the store at `0x0011e7e0`), so each new level's
     failure gets a fresh shot (inferred from those two clears).
2. **Start**, once: `Cam_GetFailed(1)` makes the camera on first use (`0x0050b170`); player 0's current camera is kept
   in `+0x1e4`, and `Camera_MakeActive(0, failed, 0)` makes the shot current with **no blend** (a cut), which runs the
   activation above (target, then placement). It saves the screen tint (`+0x1f8`), the HUD state (`+0x1fc`), the
   ambience level (`+0x1f0`) and the music volume (`+0x1f4`), starts a **6.5 s** tint blend to `0xd0000014` (bytes red
   0x14, green 0, blue 0, alpha 0xd0: a dark red at 104/128, 81%, [Rendering](rendering.md#tint)) and a blur pulse (1500
   ms), hides the HUD and removes the overhead icons. Confirmed (code).
3. **Placement** (`0x001238a8`): the look-at point is the human's transform position (the feet); a ray straight up
   from it, near plane + 5 m long, gives the height (hit distance − near plane: **5 m** with nothing above); the
   camera is put that far above the feet, pitched **−88.28°** about its x axis (a half-angle of −0.7704 rad), then
   turned about its own forward axis, which points almost straight down, by a random multiple of 10° from −180°
   (`Random_Int(36)`): to the eye, a top-down shot at a random heading. Confirmed (code).
4. **Motion**, each update while rotating (`+0x1fe` = 1): it turns about its own forward (view) axis at turn rate
   (`+0x1ec`, 1) × **15°/s**, and its distance to the look-at point shrinks by **0.18 m/s** × the step, never below
   **2.5 m**; the camera stays on the view axis, so it sinks straight down toward the body while the picture turns.
   It stops (and starts the next screen pulse) once the screen effect's blend has finished (`+0x1d8` ≥ 1 and
   `+0x1dc` > 0 on `0x005fdeb8`). Confirmed (code).
5. **Length.** The level-end countdown is **180 updates** (6 s); cross with more than 10 left cuts it to 10 and
   speeds the tint blend up to 1/3 s. Each update the ambience level is lowered toward 0.7 (by 0.7 / (0.9 × the
   updates left)). At 0 the tint blend is finished, the ambience and music volumes are put back and the
   mission-failed menu (mode `0xc`) is pushed; leaving it for a retry puts the saved tint back and restores the HUD.
   Over a full 6 s the shot turns **90°** and sinks from 5 m to about **3.9 m**; the 6.5 s tint blend has not
   finished by then, so the stop in step 4 is not reached before the menu (inferred from the two lengths; the menu
   stops the gameplay update, so the shot then holds).

## In Coney {#coneys-implementation}

`src/camera/failed_camera.h` (`Cameras::startFailed()`) and `src/camera/win_camera.*`; Coney's readings and what is not
built: [Engine: camera, the death and win cameras](../engine/camera.md#death).

## Open questions

None known.
