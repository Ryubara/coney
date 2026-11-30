---
kind: system
system: input
owns:
  functions: [
    "0x00144a08", "0x00144a80", "0x00144b88", "0x00144ba8", "0x00144bf0", "0x00144fb0", "0x001454a8", "0x00145698",
    "0x001463e0", "0x001467a8", "0x00148210",
  ]
---
# Input: pads and player commands

Verified against: `SLUS_212.15` (NTSC-U, SHA1 `e9cb2cc49aa046b9e494313dce2f5038ed17b2f4`).

## Purpose

This page indexes the `Device/ps2/` code that turns the two DualShock 2 pads into what the game reads: the `libpad`
state machine that brings a pad into analog and pressure mode, the pad queries over the 8-sample button history, the
Lua pad handlers, and the per-player record that turns buttons into **command ids**. What the commands mean and how
they are matched is on [Combat, Commands](combat/index.md#commands); the pad record and the per-frame pad update are on
[Front end, Pad record](frontend.md#pad-record) and [Input on the front end](frontend.md#input); the per-player record
is on [Characters](characters-locomotion.md#buttons). Every function from `0x00144a08` to `0x00148358` and from
`0x00149520` to `0x00149ef8` is listed here.

## Original structure

The code sits in `Device/ps2/`, between the stub at `0x001449e8` and `DS_PS2Device.cpp`'s stub `0x001485a8`, with
the `libpad` layer after the file systems (`0x00149520`-`0x00149ef8`). No string names its files, so the file is
inferred from position ([Source map](source-map.md)). Names are ours; evidence is confirmed (code) at the address
unless the row says otherwise.

### Pad queries {#pad-queries}

`pad` is a [pad record](frontend.md#pad-record); `cur` is the current button word, `prev(n)` the word `n` samples
back. The matchers of [the command tables](combat/index.md#commands) are the ones marked "table".

| Address | Name | Returns | Evidence |
| --- | --- | --- | --- |
| `0x00144a08` | `Pad_GetHistory(pad, n)` | `prev(n)`, `n` clamped to 7 | confirmed (code) |
| `0x00144a80` | `Pad_Pressed(pad, 0)` | `cur & ~prev(1)` | confirmed (code) |
| `0x00144b88` | `Pad_IsHeld(pad, mask)` | `cur & mask != 0` (table 1) | confirmed (code) |
| `0x00144ba8` | `Pad_IsNewlyReleased(pad, mask)` | none of `mask` down now, some down one sample back (table 3) | confirmed (code) |
| `0x00144bf0` | `Pad_IsNewlyPressed(pad, mask)` | some of `mask` down now and none one sample back (table 2) | confirmed (code) |
| `0x00144c38` | `Pad_PressedRepeatMask(pad, mask)` | newly pressed, or a d-pad direction in `mask` whose hold counter is 15 (the masked form of the menus' auto-repeat) | confirmed (code) |
| `0x00144ce0` | `Pad_TappedShort(pad, mask)` | newly released, and up in at least one of samples 2-7 back: a press of 1 to 6 samples (table 5) | confirmed (code) |
| `0x00144d60` | `Pad_TapOrHold4(pad, mask)` | newly released after 1 to 3 samples down, or down for exactly the 4th sample (table 6) | confirmed (code), from the instructions |
| `0x00144e50` | `Pad_HeldFrames(pad, mask)` | down in each of the last *N* samples (*N* = `0x0050b708`, [`CfgButtonHeldFrames`](../references/bindings/config.md#cfgbuttonheldframes)) and up in one of the samples *N* to 7 back (table 7) | confirmed (code) |
| `0x00144ef8` | `Pad_ComboHeld(pad, a, b)` | every button of `a` and `b` down now and not all of them one sample back (table 8) | confirmed (code) |
| `0x00144f48` | `Pad_ComboPress(pad, a, b)` | every button of `a` and `b` down now and not all of `b` one sample back (table 9) | confirmed (code) |
| `0x00144f98` | `Pad_SetCurrentButtons(pad, word)` | overwrites `cur`: the movie skip and `PlayerRec_ClearButtons` use it | confirmed (code) |
| `0x001476f0` | `Pad_GetPressure(pad, button)` | the pressure byte of a one-bit button mask, by the order table `0x0050b768` (right, left, up, down, triangle, circle, cross, square, L1, R1, L2, R2); 0 for other masks | confirmed (code) |

### Pads, handlers and the device hooks {#pads}

| Address | Name | Role | Evidence |
| --- | --- | --- | --- |
| `0x00144fb0` / `0x001454a8` | `Pad_Update` / `Pads_Update` | the per-frame update ([Input on the front end](frontend.md#input)) | confirmed (code) |
| `0x00145670` | `Pads_ResetStateMachines` | calls `0x00149ef8`: every `libpad` record back to its first state (`PM_Greet_Enter` calls it) | confirmed (code) |
| `0x00145698` | `Pad_SetLuaHandler(player, button, function)` | `PadSetHandler`: takes the pad index of the HUD's virtual pad (`HUD_GetVirtualPad`) for player `player != 0` when that pad record's player (`+0x42`) is the same, otherwise `player` itself as the pad index, and stores the script reference at `0x005dda90 + pad × 0x40 + 4 × b`, `b` the highest set bit of `button` | confirmed (code) |
| `0x00145780` | `Pads_SetDisconnectCallback(fn)` | stores `fn` in `0x0050b704`, called when a pad is pulled ([State machine](#libpad)); `Pads_Init` sets `Player_UnbindPad` (`0x0022a980`) | confirmed (code) |
| `0x00149520` | `Pads_Init` | `scePadInit`; for each of the 8 `libpad` records: clear, port `i >> 2`, slot `i & 3`, first state; pad records' `+0x42`, `+0x44` = −1; opens port 0 slot 0 and port 1 slot 0 with their DMA buffers (`0x005de3c0`, `0x005de8c0`); clears the 0x200-byte Lua handler table; sets the disconnect callback; one `Pads_Update` | confirmed (code); the `libpad` calls are inferred from their arguments |
| `0x00149668` | `Pad_SetVibration(record, on, strength)` | sets the small motor (`on`) and the big motor's strength in the `libpad` record, only when the pad belongs to a player and vibration is on in the options (`GameState_IsVibrationActive`); otherwise both 0 | confirmed (code) |
| `0x00149ef0` | `Pads_UpdateHook` | empty; `Pads_Update` calls it | confirmed (code) |
| `0x00149ef8` | `Pads_ResetStates` | the 8 records' state back to `0x001499e8` | confirmed (code) |

### The libpad state machine {#libpad}

Each of the 8 records at `0x005de3c0 + i × 0x140` holds the `libpad` DMA buffer, the state function at `+0x100`, port
`+0x104`, slot `+0x108`, connected `+0x10c`, the stick bytes `+0x110`-`+0x113` (left x, y, right x, y), the button
word `+0x114`, 12 pressure bytes `+0x116` and the actuator settings `+0x122`, `+0x128`. `Pad_Read` (`0x001498a8`)
steps it and copies the result into the [pad record](frontend.md#pad-record). The `libpad` entry points are unnamed
in Ghidra; their roles below are inferred from their arguments and the SDK's documented sequence.

| Address | State | What it does | Evidence |
| --- | --- | --- | --- |
| `0x00149770` | `PadPort_Step` | reads the port's state: disconnected → back to the first state and, if the pad belonged to a player (`+0x42` ≠ −1), calls the disconnect callback once; stable → connected; error → first state; then runs the state function | confirmed (code); the state numbers' meanings inferred |
| `0x001499e8` | first | asks the current controller id: digital (4) → `0x00149ab0`, DualShock (7) → `0x00149bc0`, else `0x00149a88` | confirmed (code) |
| `0x00149a88` | unsupported | neutral data, not connected | confirmed (code) |
| `0x00149ab0` | digital | when the pad has other modes, → `0x00149b08`; else unsupported | confirmed (code) |
| `0x00149b08` / `0x00149b58` | set analog / wait | asks for analog mode, locked; waits for the request, then starts over (the pad now reports 7) | confirmed (code) |
| `0x00149bc0` / `0x00149c30` | DualShock / wait | with actuators, sets their alignment (`+0x128`), waits | confirmed (code) |
| `0x00149c98` | pressure check | pressure mode available → `0x00149cf0`, else `0x00149e58` | confirmed (code) |
| `0x00149cf0` / `0x00149d38` | enter pressure / wait | enters pressure mode, waits | confirmed (code) |
| `0x00149da0` | read with pressure | buttons, sticks and the 12 pressure bytes; sends the motors | confirmed (code) |
| `0x00149e58` | read | buttons and sticks; sends the motors | confirmed (code) |
| `0x00149720` | `PadPort_ClearData` | sticks to 0x80 (centre), buttons and pressures 0, motors off | confirmed (code) |

So a pad that has only a digital mode gives no input (inferred from the digital state `0x00149ab0`, which goes to
the unsupported one when the pad has no other mode), and a DualShock 2 ends in pressure mode, which the sprint's
`CfgPlayerRunButton` option and [`Pad_GetPressure`](#pad-queries) read.

### Commands and the per-player record {#commands}

The script bindings are on [character bindings](../references/bindings/character.md); the tables and the matching
order on [Combat, Commands](combat/index.md#commands); the record (`0x00660f50 + i × 0x2c`) on
[Characters](characters-locomotion.md#buttons). The nine tables live at `0x005ddd10`-`0x005de130` with their counts at
`0x0050b740`-`0x0050b760`. Confirmed (code) for the addresses.

| Address | Name | Role | Evidence |
| --- | --- | --- | --- |
| `0x00145fa0` | `PlayerRecord_Init` | pad −1, not pad-controlled, both stick buffers 0, command cleared, input unlocked | confirmed (code) |
| `0x00146000` | `PlayerRecord_ClearCommand` | clears the current stick buffer, `+0x1c`, `+0x1d` and the command `+0x20`; with a pad, also the pad record's `+0x40`, `+0x41` | confirmed (code) |
| `0x00146058` | `PlayerRecord_ClearCommandThunk` | the same, from `Brain_InstallHandlers` | confirmed (code) |
| `0x00146078` | `PlayerRecord_Update` | flips the buffer; with a connected pad and pad control: copies the buttons, stores the stick's angle and length (π/2 and 0 when input is locked), passes `+0x1c`, `+0x1d` to the pad record (`+0x41`, `+0x40`), then `Commands_Match`; without a pad or pad control it calls `PlayerRecord_ClearCommand` instead | confirmed (code) |
| `0x001461e0` | `Commands_Reset` | `ResetCommands`: every entry of the nine tables to mask `0xff`, command 0 | confirmed (code) |
| `0x001463e0` | `PlayerCommand_EnableAllForHuman(human, on)` | `EnableCommands`: sets or clears the human's pad bit in the mask of every bound entry | confirmed (code) |
| `0x001467a8` | `PlayerCommand_EnableForHuman(human, id, on)` | `EnableCommand`: the same for the entries of one command | confirmed (code) |
| `0x00146b90` | `PlayerCommand_Remove(id)` | `DelCommand`: in each table, removes the first entry with that command and moves the rest down (the scan ends after a removal, so a second entry of the same command in one table stays) | confirmed (code) |
| `0x00147218` | `Commands_IsBound(id)` | whether a command id 1-57 is in any table (`AddCommand` checks it) | confirmed (code) |
| `0x00147640` | `PlayerRecord_ForceCommand(record, id, ms)` | the pending command `+0x24` and its end time `+0x28` (game time + `ms`) | confirmed (code) |
| `0x00147660` | `PlayerCommand_ForceForHuman` | `ForceCommand`: for a pad-controlled human and an id 1-57 | confirmed (code) |
| `0x00147738` | `PlayerCommand_IsEnabled(record, id)` | the record's pad bit in the mask of the first entry with that command; `HUD_Update` asks for `0xa` ([Crimes](crimes.md)) | confirmed (code) |
| `0x00147940` | `Commands_Match(record)` | the matcher ([Combat, Commands](combat/index.md#commands)) | confirmed (code) |
| `0x00147ef8` | `PlayerRecord_GetCommand` | `+0x20` | confirmed (code) |
| `0x00147f00` | `PlayerRecord_GetCommandOrPending` | `+0x20`, else `+0x24` (`PadSetHandlerEx`) | confirmed (code) |
| `0x00147f18` | `PlayerRecord_GetPressure(record, i)` | pressure byte `i` (0-11) of the record's pad | confirmed (code) |
| `0x00147f50` | `PlayerRecord_AnyButtonDown` | the pad's current button word is not 0 (`MessageBox_ClaimPad`) | confirmed (code) |
| `0x00147f98` | `PlayerRec_IsPadHeld(record, mask)` | `Pad_IsHeld` on the record's pad; 0 without a pad | confirmed (code) |
| `0x00147fd0` | `PlayerRecord_IsNewlyPressed(record, mask)` | `Pad_IsNewlyPressed` on the record's pad | confirmed (code) |
| `0x00148008` | `PlayerRecord_GetPadHistory(record, n)` | `Pad_GetHistory` on the record's pad (the button-tap mini-game) | confirmed (code) |
| `0x00148040` | `PlayerRecord_ClearButtons(record, mask)` | removes `mask` from the pad's current word, so a scene's start does not also act on the press | confirmed (code) |
| `0x001480a0` / `0x00148210` | `PadHandlerEx_Set` / its thunk | `PadSetHandlerEx`: keeps the script reference in `0x0050b73c` | confirmed (code) |

## Data

The pad record (`0x005dd810 + i × 0x50`) is laid out on [Front end, Pad record](frontend.md#pad-record), the `libpad`
records (`0x005de3c0 + i × 0x140`) under [The libpad state machine](#libpad) and the per-player record
(`0x00660f50 + i × 0x2c`) on [Characters](characters-locomotion.md#buttons). Confirmed (code).

## Behaviour

### The camera-turned stick {#turned-stick}

Step 2 of `Pad_Update` ([Input on the front end](frontend.md#input)) writes the pad record's `+0x00`/`+0x04`, the left
stick turned by the player's camera. `Pads_Update` (`0x001454a8`) hands `Pad_Update` a 4 × 4 matrix, `Quat_ToMatrix`
(`0x00336500`, rows the rotated axes) of one of these, confirmed (code):

- the quaternion kept at `0x005ddc90 + player × 0x10`, while the player's follow camera exists, is his base camera
  (`Camera_GetPlayerBase`) and its `+0x473` is 0 ([Camera, in the street](camera-follow.md#street)); confirmed (code);
- otherwise the player camera's orientation (its vtable slot `+0x224`), which is first copied into that slot;
  confirmed (code);
- the identity (`0x005117a0`) for a pad with no player; confirmed (code).

When `0x0050b198` differs from `0x0050b19c`, a pad that does not use its kept quaternion takes player 0's camera
(never the identity), and the slot it copies into is the one that camera names (its vtable slot `+0x27c`); the test
for the kept quaternion still asks about the pad's own player (`+0x42`) and reads his slot. Confirmed (code). A pad
with a player whose `Camera_GetPlayerCamera` is null gets no new matrix: `Pad_Update` is handed the stack buffer as the
previous pad left it (inferred from the buffer being written only in the two branches above; Coney uses the
identity there, a stand-in, see [Open questions](#open-questions)).
Confirmed (code) at `0x001454a8`; the loop runs for records 0 and 4 only (the `0x140`-byte stride of the `libpad`
records, four pad records).

The follow camera's `+0x473` is written in four places, confirmed (code): `Cam_Follow_Construct` (`0x00124778`, at
`0x001249f0`) and `Cam_Follow_Deactivate` (`0x001260e8`, at `0x00126354`) set it to 1, `Pad_Update` sets it to 1 for a
stick at rest (`0x0014522c`), and `Cam_Follow_OnViewCountChange` (`0x001276a0`) sets it to its third argument or 1,
only with two player cameras (`0x0050b19c` = 2). So with one player it is always 1 and the kept quaternion is never
reused: the stick is turned by the camera's orientation of the update before.

**At runtime** (confirmed (runtime), run r-20261115-pads-stick-frame, mission 1's yard): `0x0050b198` and `0x0050b19c`
were 1, record 0's `+0x42` 0, the follow camera player 0's base and current camera, `+0x473` 1 at rest and with the
stick held at (0.6, 0.4). Each read the kept quaternion was the camera's `+0x20` of one update before (the pads update
runs before the cameras'). With `+0x473` written 0 while the stick was held, the kept quaternion (−0.048316, 0.017879,
−0.346578, 0.936605) and the turned stick (0.7156380, −0.0886695) stayed the same for four reads while the camera
turned on; on letting go `+0x473` read 1 again and the kept quaternion followed the camera once more.

The step, at `0x001450a0`-`0x0014522c`, confirmed (code):

1. **No matrix, no step:** with a null matrix `+0x00`/`+0x04` keep their last values.
2. **The stick** is `(x, y)` = `+0x08`, `+0x0c` (the left stick, y up). When the pad belongs to a player (`+0x42` ≥
   0) whose player camera (`Camera_GetPlayerCamera`, `0x0011f9b0`) is his follow camera (`Cam_GetFollow(player, 0)`,
   `0x0011f9e0`, not null) and that camera looks behind (`+0x455`, [Looking behind](camera-stick.md#reverse)), both are
   negated. Confirmed (code).
3. **Its length** `L = sqrt(x² + y²)` (VU0, `vmul.xy`, `vaddy.x`, `vsqrt`).
4. **A stick off centre** (`L > 0`): `t = x × row 0 + y × row 1` (the `z` and `w` of the stick are 0, so rows 2 and
   3 add nothing); the turned stick is `t`'s x and y scaled by `L / sqrt(t.x² + t.y²)`, so it keeps the stick's
   length, or `t`'s x and y unscaled when that length is 0 (the camera's x and y axes both vertical). Written to
   `+0x00`, `+0x04`.
5. **A stick at rest** (`L` = 0): `(x, y)` is written unturned, and when the pad's player has a follow camera
   (`Cam_GetFollow` returns null for `+0x42` = −1) that camera's `+0x473` is set to 1, so the next `Pads_Update`
   takes the camera's orientation afresh. Confirmed (code).

The reader is `PlayerRecord_Update` (`0x00146078`): the stick's angle `atan2(+0x04, +0x00)` and its length, at most
one, go into the per-player record ([Commands](#commands)). Confirmed (code).

**At runtime** (confirmed (runtime), run r-20261029-pad-turned-stick, level99's street): the left stick at (0.6, 0.4)
with the kept quaternion (−0.10207, 0.05856, −0.49420, 0.86135) gave `+0x00`, `+0x04` = (0.6439977, −0.3244487):
rows 0 and 1 of that quaternion's matrix have the x, y (0.50467, −0.86331) and (0.83940, 0.49069), so `t` =
(0.63856, −0.32171), of length 0.71502; scaled to the stick's length 0.72111 it is the value read, within 1e-6. So
the rows are the standard rotation of the x and y axes by the quaternion (x, y, z, w), and the length is restored.

### The tapped-table quirk {#quirk}

`PlayerCommand_IsEnabled` scans table 5 (tapped) with `≤` its count, one entry past its end, where the
other tables use `<`. Confirmed (code) at `0x00147738`; the extra entry is the next table slot, unused (mask `0xff`,
command 0) unless table 5 is full (inferred from the tables lying end to end).

## Coney's implementation

Coney's pads are `src/core/pad.h` (`Pad`, the pad record and its queries), `src/core/pads.h` and
`src/core/pad_handlers.h`; the SDL layer replaces the `libpad` state machine and always reports an analog pad with
pressures. The command tables are not written yet.

The camera-turned stick ([above](#turned-stick)): `Pad::update` takes an optional `StickTurn`, the x and y of the
matrix's rows 0 and 1, the pad's player and three facts about his follow camera (he has one, it is his current
camera, it looks behind), and keeps the turned stick (`turnedX`, `turnedY`) and the player (`player()`, `+0x42`);
`Pad::turnStick` is that step alone. `Pads::update` samples both ports and turns each stick by the identity, as for a
pad with no player (the front end). In play, `PlayLevelMode` then calls `Pads::turnSticks` (through
`GameModeStack::turnSticks`) just before the player's update, as the original's pads update is step 2 of the humans'
update: it asks a `StickTurnCameras` for each record's player, his current camera and his follow camera, builds the
turn from the camera's orientation (rows 0 and 1 of `Quat_ToMatrix`, x and y) and keeps that orientation per player
slot, or reuses the kept one while the follow camera is the base camera and its flag is 0, takes player 0's camera
while the views differ, and tells the cameras of a stick at rest. `camera::PlayerStickCameras` answers for Coney's one
player: record 0 is player 0, his camera is the manager's current view, his follow camera keeps `+0x473`
(`FollowCamera::takesStickFrameAfresh`, 1 when made) and is taken as his base camera, nothing looks behind (Coney has
no reverse camera yet) and the views never differ. `human::Player` hands the pad's turned stick to the human's
record when a player's camera turned it: as the turned stick keeps the stick's length it is the stick rotated, so the
record's view is the one that turns the raw stick onto it (`turnedStickView`), and `stickIntent` then gives the angle
and length `PlayerRecord_Update` reads; the raw stick stays in the record for combat. A pad no camera turned (a test
that drives the player without the pads update) is still turned by the camera's view direction. A disconnected pad
centres the turned stick as well as the others (a Coney choice; the original leaves the record as it was).

## Open questions

- What a pad whose player has no current camera is turned by: `Pads_Update` passes its stack matrix as the previous
  pad left it, or whatever the stack held for the first pad (inferred from the unwritten buffer at `0x001454a8`).
  Coney uses the identity (a stand-in); no case in play is known where a bound player has no camera.

- The role of the pad record's `+0x44` (set to −1 with `+0x42`; `Player_UnbindPad` copies `+0x42` there before clearing
  it, so it may be the last player).
- The `libpad` state numbers 1-5 in `PadPort_Step` (inferred from the SDK, not read in the IOP module).
