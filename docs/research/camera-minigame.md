---
kind: topic
system: camera
owns:
  ranges: ["0x00136068-0x00139d68"]
---
# Camera: the mugging and mini-game cameras

Verified against: `SLUS_212.15` (NTSC-U); runtime claims cite run records.

## Summary

When the player mounts a man, steals a stereo or mugs someone, the view cuts from the follow camera to a shot of the
pair from a random angle and blends back when it ends. The follow camera's hand-over that leads into these shots is on
[Follow camera](camera-follow.md#update) (step 21).

## Map {#original-structure}

`Cam_Mini.cpp` and `Cam_Mug.cpp`, `0x00136068`-`0x00139d68` (inferred from the class order of
[Camera](camera/index.md#original-structure)).

### `Cam_Mini`, the mini-game camera (type 8) {#fn-mini}

`Cam_Mini.cpp`: the shots of the mount and stereo-theft mini-games ([Mini-game and mugging cameras](#mini-mug)).

| Behaviour | Function | Section |
| --- | --- | --- |
| Start a mini-game shot | `0x001361a8` `CamMini_Start` | [Mini-game and mugging](#mini-mug) |
| Place it | `0x00137670` `CamMini_PlaceShot` | [Shot tables](#mini-mug-shots) |
| The update and the way back | `0x00137808` `CamMini_Update` | [Mini-game and mugging](#mini-mug) |

### `Cam_Mug`, the mugging camera (type 7) {#fn-mug}

`Cam_Mug.cpp`, [Mini-game and mugging cameras](#mini-mug).

| Behaviour | Function | Section |
| --- | --- | --- |
| Start a mugging shot | `0x00137e08` `CamMug_Start` | [Mini-game and mugging](#mini-mug) |
| Place it | `0x00138078` `CamMug_PlaceShot` | [Shot tables](#mini-mug-shots) |
| The update and the way back | `0x00138b90` `CamMug_Update` | [Mini-game and mugging](#mini-mug) |

## Data

The fields are given with the functions that use them ([the generated list](camera/functions.md)).

## Behaviour

### Mini-game and mugging cameras {#mini-mug}

Both are per-player cameras made on first use; both start only from a single-view follow camera, return to it with a
0.3 s blend, and turn the follow camera to the shot's direction first (`Cam_Follow_TurnToMatrix`, `0x0012ded8`) so the
hand-back does not swing. The cut in is not immediate: the start queues the new camera as the follow camera's
hand-over (`+0x47c`, blend `+0x3c0`), the follow camera turns for **0.15 s** (its collision probes off), and only
then does the new camera become current, blending over **0.08 s** for a mini-game shot (0 for kind 1) or **0.15 s**
for a mugging (`CamMini_Start` `0x001363a4`, `CamMug_Start` `0x00137e08`). On the way back the mugging camera turns
the follow camera again (0.35 s, nothing queued; `CamMug_Update` `0x00138ec8`). Confirmed (code) at the cited addresses;
the shot tables' purpose (variety) is inferred from their several entries.

- **The mini-game camera** (`Cam_Mini`, type 8, `0x001361a8`) frames two humans (kind 0, the mount from
  `Player_UpdateMounting`) or a human and the stereo (kind 2, `StereoTheft_Start`); no caller passes kind 1. The shot
  is 3 m from a point on the first human (the mounting player's feet + 0.5 m, or the stereo + 0.3 m), at a yaw and
  pitch drawn at random from small tables; up to three draws are tested with a sphere sweep (`0x001374d8`, clear for
  at least 2.3 m), then a fixed shot (pitch 36°; 30° and yaw 25° for the stereo; 32° for kind 1)
  ([shot tables](#mini-mug-shots)). Each update turns it at up to 3 × its angle error per
  second to keep both in frame. The mini-game's end (`0x0022d1f8`) sets its done flag (`+0x258`), and the next update
  blends back. Confirmed (code).
- **The mugging camera** (`Cam_Mug`, type 7, `0x00137e08`, from `0x002729a8`) plays `vags/misc/mug_intro` as it cuts
  in. The shot (`0x00138078`) is 2.5 m from the pair (1.8 m when the world is in the way) at a random yaw and pitch
  from small tables. Each update (`0x00138b90`) eases the field of view to 50° over 0.33 s, turns at up to 135°/s to
  keep both humans framed and stays 3 m from other humans (`Camera_PushOutOfHumans`, `0x00122728`). When the mugger or
  the victim leaves the hold it stops the intro, plays `vags/misc/mug_outro` and blends back. Confirmed (code).

#### Shot tables {#mini-mug-shots}

The random draws use `Random_IntRange(low, high)` (`0x003353f0`, both ends included). Angles in degrees; "yaw" is a
turn about the vertical, "pitch" about the shot's side axis. Confirmed (code) at each function.

**Mount** (`CamMini_PlaceKind0`, `0x001363e8`; `+0x1e0` the mounting player), confirmed (code):

1. The point is his feet + min(max(offset z, 0), 0.5) m (+0.5 m with the usual offset), the distance 3 m
   (`+0x254`).
2. The base direction is his side axis: both sides are tested at 3 m (`CamMini_TestShot` `0x001374d8`, a sphere
   sweep from the point that must stay clear for at least **2.3 m**); the clear side wins, a frame-counter bit
   breaks a tie, and nothing is placed when neither is clear. Confirmed (code).
3. Up to three draws: pitch one of **10, 16.7, 27, 0, 22.5**, yaw one of **−22, 21, 0, 12, −14**. A draw of 0 and
   0 is placed without a test; any other is turned (pitch, then yaw) and tested. The fourth try is **pitch 36°, yaw
   0**; if that fails too the shot is not placed.

**Stereo theft** (`CamMini_PlaceKind2`, `0x00136f68`; `+0x1e0` the stereo, whose car gives the axes; confirmed (code)):

1. The point is the stereo's position + 0.3 m, the distance 3 m (tested for 2.3 m).
2. One roll of the dice per shot (`Random_Int(100)`): under 80 the yaw comes from all eight entries **10, −15, 90,
   30, 115, 60, 75, 48**, else only from the first two.
3. Each try also draws `+0x244` = 3-7° (a float range; its sign flipped on an odd frame counter; its use is not
   traced). The pitch is 0 for yaws under 21.5° or over 91.5°, else one of **17.1, 21.8, 28**.
4. Three tries, then a fixed **pitch 30°, yaw 25°**.

**Mugging** (`CamMug_PlaceShot`, `0x00138078`; `+0x1e0` the mugger, `+0x1e4` the victim; confirmed (code)):

1. The point is the mugger's position + the offset `+0x200`, whose height starts at **1.45 m**; the base
   orientation is the victim's turned 90° about the vertical (so the camera looks across the pair).
2. Pitch `+0x23c`: one of **0, 19, −5, 12.8, 7, −3** (draw 0-5); 19, 12.8 and 7 also raise the point by 0.14,
   0.11 and 0.075 m. Yaw `+0x238`: one of **−4.5, 4.5, 0, 8, −8, −13.5, 13.5** (draw 0-6), only the first five
   when the pitch is 15° or more.
3. Test: a physics sphere of the near-plane radius pushed **2.5 m** + near along the shot (object kinds 0xc-0xe,
   0x10 and 0x1c ignored) and a world ray (materials 30 and 122 skipped) must both stay clear for at least
   **1.8 m**; the camera goes to the ray's hit − the near plane, with the point raised by 2.5 × tan 5°.
4. Two tries: the drawn shot, then the plain one (victim turned 90°, no pitch or yaw); with neither the camera is
   not placed (`+0x24c` = 1).
5. A placed shot is **rolled** (a Dutch tilt), confirmed (code) at `0x00138078` and `0x00138b90`:
   - **The angle** (`+0x234`, radians): **15°** (0.2618), or **11°** (0.1920) when bit 0 of the game time in ms is
     set; then **negated** when bit 1 is set. The game time is the `GameTimer`'s `+0x48` (`0x0050b734`, read
     through its vtable `+0x34`, which returns `+0x48`), so the four cases (+15°, +11°, −15°, −11°)
     come from the shot's start time, about equally often. Confirmed (code).
   - **How it is applied**: the orientation is multiplied on the right by a rotation about the camera's own **+y**
     (its view axis; the constant `0x00511730` = (0, 1, 0, 1)), `q' = q ⊗ (0, sin(r/2), 0, cos(r/2))`, as the
     scripted roll is ([Scripted camera angles](camera-scripted.md#scripted-angles)): a positive angle tips the top of
     the picture toward its right. Confirmed (code).
   - **Held for the whole shot**: each update (`CamMug_Update`) rebuilds the orientation by looking from the eye at
     the aim point `+0x210` with the world's up (`Mat_LookAt` `0x00337028`, then `Mat_ToQuat` into `+0x20`),
     keeps that un-rolled orientation in `+0x220`, and applies the same roll again; the angle never eases. The
     shot keeps the tilt until the blend back to the follow camera (0.3 s). When the follow camera is in its
     state 2 (its vtable `+0x1ec`), it is first turned (`Cam_Follow_TurnToQuat`) to the shot's base orientation
     with **no roll** (the victim's facing turned 90°, then the shot's yaw `+0x238` and pitch `+0x23c`); the tilt
     goes away through the blend. Confirmed (code).
   - To draw it, a port needs only the camera's up from the rolled quaternion (`Quat_AxisZ(q)`), as for the
     scripted rolls.

## In Coney {#coneys-implementation}

Coney has no mugging or mini-game camera: issue [#144](issue:144).

## Open questions

None known.
