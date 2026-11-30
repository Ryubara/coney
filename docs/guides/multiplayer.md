# Network multiplayer

The design of Coney's networked multiplayer, and what of it is built. It is the [Online
multiplayer](../roadmap.md#online-multiplayer) milestone, which the maintainer started on 2026-10-20. The original
has no network play, so nothing here reimplements the original: none of this code carries an `@orig` tag, and the
game offline runs exactly as before. This page is kept current: a change to the protocol, a layer or a plan updates
it in the same commit.

The architecture this builds toward (the original's own two-player co-op online, then dedicated and scripted
servers), what every subsystem must sync and the checklist every engineer follows are on [Network
architecture](network-architecture.md).

**Built:** the platform-neutral library `coney_net` (bit stream, transport interface, loopback and link conditioner,
protocol, the server and client sessions with their handshake, keep-alive and timeouts), the ENet transport, and the
game's side: hosting and joining from the debug menus' Network page or the command line ([In the game](#in-the-game)),
and the guest's pad as the host's pad port 2 ([Player two](#player-two)); the network ids and the replicated-field
tables ([Network ids](#net-ids)); and [snapshots](snapshots.md) of humans, delta-compressed against acknowledged
baselines within a 1,200-byte budget; and [the client's world](client-world.md), the jitter buffer and the blends that
draw a client's humans from them; the host's game's humans in those snapshots, sent to the guest every step;
[game events](#events), what the host's game makes its players see or hear (a sound, a particle start, a HUD message,
a scene or a movie) sent to the guest at its step; [level loads, checkpoints and the loading barrier](#levels), the
session's side of a level change, a checkpoint restart, a mid-level join and a movie's wait; and the proof of it
without a person: the [state digest](#digest),
[two processes](#two-processes) over ENet in CI and [replays](#replays); and [the client
game](client-world.md#client-game) (`--net-view`), a guest that runs no game of its own and draws the host's level and
humans from the snapshots it decodes through its own follow camera, presents the host's game events and draws the HUD
of its own player slot.
**Next:** the layers under [The plan](#plan).

## The model {#model}

- **A listen server.** One player hosts: the server runs inside the host's own game, which simulates the one true
  game, and the other players join it as clients. No separate server program yet; the session code does not need
  one, so a dedicated server later is a front end, not a rewrite.
- **Server-authoritative.** Only the server simulates. A client sends what its pad does, never where its character
  is; the server applies it on the step it belongs to and sends the result back. A client cannot move another
  player, teleport or decide a hit.
- **Input up, snapshots down.** Clients send **input commands**: the pad samples of each step, tagged with the step
  number, several recent steps per packet so a lost packet costs nothing. The server sends **snapshots**: the state
  of the entities a client needs, quantized, delta-compressed against the last snapshot that client acknowledged,
  each entity named by a network id.
- **The client shows the past, smoothly.** A client keeps a short jitter buffer of snapshots and draws the world
  interpolated between two of them, slightly behind the newest, and runs its own follow camera on the human its player
  slot follows (snapshots carry no camera, [The client's camera](client-world.md#client-camera)). Client-side
  prediction of the local player comes later; until then the local player shows the server's round trip.
- **Fixed steps, no clock.** The network code counts time in the game's fixed steps (30 a second,
  [The play tick](../research/tasks.md#tick)) and, where it needs nanoseconds (latency, round trip), in the elapsed
  time the main loop already measures with its frame pacer. It never reads a clock itself (the `no-real-clock`
  pre-commit check covers `src/net/` as it covers the rest of `src/`), so a test drives it frame by frame.
- **Single-threaded.** The main loop polls the network without blocking, once a frame, beside the pad. No network
  thread, no locks.

## The layers {#layers}

| Layer | Where | What it does |
| --- | --- | --- |
| Bit stream | `src/net/bit_stream.h` | bits, varints, zig-zag, quantized floats, strings; strict reads |
| Transport | `src/net/transport.h` | the interface every packet goes through: connect, listen, send with a delivery kind, poll |
| Loopback | `src/net/loopback_transport.h` | an in-memory network for the tests: several machines in one process |
| Link conditioner | `src/net/link_conditioner.h` | latency, jitter, loss, duplicates and reordering in front of any transport |
| Protocol | `src/net/protocol.h` | the messages, their ids and exact encoding, the protocol version |
| Link quality | `src/net/link_quality.h` | round trip and loss from the sessions' own pings |
| Sessions | `src/net/net_server.h`, `net_client.h` | the handshake, slots, keep-alive and timeouts of each side |
| Network ids | `src/net/net_id.h`, `net_id_table.h` | the server's ids for replicated things, and each side's table from ids to its own handles |
| Field tables | `src/net/replicated_fields.h` | each replicated kind's fields: their encodings, bits and ranges |
| Snapshots | `src/net/snapshot.h` | each client's humans as deltas against what it acknowledged, within a budget ([Snapshots](snapshots.md)) |
| The client's world | `src/net/jitter_buffer.h`, `client_world.h` | the decoded snapshots played a delay behind the newest, blended, and each human's pose from its layers ([The client's world](client-world.md)) |
| The game's humans | `src/net/game_humans.h` | the server's humans as snapshots take them: their state read from the game, their ids |
| State digest | `src/net/state_digest.h` | a hash of the replicated state at a step; the first difference; the digest files |
| Session record | `src/net/session_record.h` | a host's record of port 2's pad and the session's events, and its replay |
| Level loads | `src/net/level_barrier.h` | the host's level and checkpoint, who has loaded it, the load and movie time-outs ([Levels](#levels)) |
| Game events | `src/core/game_events.h`, `src/net/event_channel.h` | the one call the game raises what its players see or hear through, and those events' way to a client ([Game events](#events)) |
| ENet | `src/platform/enet_transport.h` | the transport over UDP |

`coney_net` is platform-neutral: no socket, no ENet and no operating-system code, the same rule as the rest of
`src/` ([AGENTS.md](repo:AGENTS.md), Layout). ENet is used only in `src/platform/`.

## Bit stream {#bit-stream}

Every message is written with `BitWriter` and read with `BitReader`. Bits are packed least significant first into
bytes, and the last byte is padded with zero bits. What it offers:

- whole numbers of 1 to 32 bits (`writeBits`, and byte, 16- and 32-bit shorthands);
- **varints**: 7 bits and a "more follows" bit per group, so a sequence delta or a count under 128 costs 8 bits;
  signed ones zig-zag mapped (0, -1, 1, -2, ...) so a small negative number is as cheap;
- **quantized floats**: a value clamped to a range and rounded to `bits` bits, ends exact, within half a step; a
  position in a 2 km level to 1 cm needs 18 bits a coordinate instead of 32;
- exact 32-bit floats and length-prefixed strings with a maximum length.

Writing our own state cannot fail: a value out of its range is a programmer error (`CONEY_ASSERT`). **Reading is
strict**, since the bytes come from the network: every read returns `std::expected`, a read past the end is
`Truncated`, a varint over 64 bits or a string over its limit is `Invalid` (checked before allocating), and
`finish()` refuses trailing bytes and set padding bits.

## Transport and delivery {#transport}

`Transport` is what a socket library must offer, as an interface: `listen`, `connect`, `send(peer, delivery,
bytes)`, `advance(elapsedNs)`, `poll()` (never blocks), `flush`, `disconnect`, `boundPort` and byte and packet
totals. Connections are named by a `PeerId` the transport never reuses. Events are Connected, Disconnected and
Received.

### Delivery {#delivery}

| Delivery | Guarantee | Used for | ENet |
| --- | --- | --- | --- |
| ReliableOrdered | exactly once, in order among reliable packets | handshake, Bye; later game events, mission state | `ENET_PACKET_FLAG_RELIABLE`, channel 0 |
| UnreliableSequenced | at most once; one older than a packet already delivered is dropped | Snapshot | no flag, channel 1 |
| Unreliable | at most once, any order | Ping, Pong, InputCommands (each repeats the steps before it), InputTiming, SnapshotAck | `ENET_PACKET_FLAG_UNSEQUENCED`, channel 1 |

An unreliable packet too big for one datagram also gets `ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT`: without it ENet
resends a big unreliable packet's fragments reliably, so a lost snapshot fragment would stall the channel instead of
costing one snapshot.

### Loopback {#loopback}

`LoopbackNetwork` and `LoopbackTransport` are an in-memory network: transports on one network connect to each other
by a name and a port, as machines on a real one do, so a test runs a server and several clients in one process with
no socket. A packet goes straight into the other end's queue: no loss, no delay, in send order. Connecting where
nobody listens, or to a full listener, fails as a refused connection does.

### Link conditioner {#link-conditioner}

`LinkConditioner` sits in front of any transport and makes what this end **sends** arrive late (latency, plus jitter
drawn per packet), never (loss), twice (duplicates) or out of order (a packet held back a further delay). Conditions
on one end add their latency to the round trip once; set both ends for a symmetric link. The delivery contracts
hold under it: a reliable packet is only delayed and never overtakes another reliable one (a real transport resends
what is lost, which looks like delay), and a sequenced packet that would arrive after a newer one is dropped. It
draws from its own seeded xorshift generator, **never from the game's random numbers** (`GameRandom`), so network
conditions never change the game, and a test's conditions are the same on every run. The tests use it in front of
the loopback; the Network page will put it in front of ENet.

## Protocol {#protocol}

Each message is one packet: a message id byte, its fields, zero padding to a whole byte. `kProtocolVersion` (now 13)
changes with any change to a layout or a meaning; a test pins the encoding byte for byte so a change cannot slip in
unnoticed.

| Id | Message | Direction | Fields | Delivery |
| --- | --- | --- | --- | --- |
| 1 | Hello | client to server | magic `CONY` (32 bits), protocol version (16), player name (string, 32 bytes at most) | reliable |
| 2 | Welcome | server to client | player slot (8), step rate in Hz (16), server name | reliable |
| 3 | Reject | server to client | reason (8): version mismatch, server full, bad name; server's version (16) | reliable |
| 4 | Bye | either | reason (8): quit, timed out, protocol error, did not load the level in time (since version 8) | reliable |
| 5 | Ping | either | sequence (varint, 32 bits at most) | unreliable |
| 6 | Pong | either | the Ping's sequence | unreliable |
| 7 | PadInput | retired: one step's pad (version 2 only); the id is never reused | | |
| 8 | InputCommands | client to server | the newest step (varint, 32 bits at most), the number of pads less one (3 bits), the newest step's pad, then each older step's "same pad" bit or pad (below); since version 3 | unreliable |
| 9 | InputTiming | server to client | the client's lead (zigzag varint, 32 bits at most), the target lead (8); since version 3 | unreliable |
| 10 | Snapshot | server to client | the humans as a delta against an acknowledged snapshot ([The packet](snapshots.md#packet)); since version 4 (version 7 added each player slot's HUD entries, [HUD state](snapshots.md#hud-state); version 9 the HUD's standing state, [The HUD's standing state](snapshots.md#hud-standing); version 13 the human each player slot drives, a field of its HUD entry; version 14 the radar's blips, [The radar's blips](snapshots.md#hud-blips)) | unreliable, sequenced |
| 11 | SnapshotAck | client to server | the newest snapshot decoded (varint); since version 4 | unreliable |
| 12 | EventBatch | server to client | a step's game events of one delivery ([The batch](#event-batch)); since version 5 (version 6 added a sound's instance, SoundStop and SoundMove) | reliable, or unreliable for one-shots |
| 13 | LoadLevel | server to client | the load (varint, from 1), the reason (8: change, restart, join), the checkpoint (16), the level name (string, 32 bytes at most, only letters, digits, `_` and `-`); since version 8 ([Levels](#levels)) | reliable |
| 14 | LevelLoaded | client to server | the load it has loaded (varint, not 0); since version 8 | reliable |
| 15 | MissionEnd | server to client | the load (varint, not 0), the outcome (8: passed, failed, quit); since version 8 | reliable |
| 16 | MovieDone | client to server | the step of the movie's MovieStart (varint), skipped (1 bit); since version 8 | reliable |
| 17 | MovieBegan | client to server | the step of the movie's MovieStart (varint); since version 10 ([Levels](#levels)) | reliable |

**A pad** is connected (1 bit) and, only when connected, the button word (16 bits, the PS2 layout of `core/pad.h`),
the four raw stick bytes (right x, right y, left x, left y) and, for each of the 12 pressure bytes, a bit saying
whether it is above 0 followed by the byte when it is. A pad with nothing held costs 61 bits; a disconnected one, 1
bit, and decodes as a pad at rest. In InputCommands each older step's pad is one bit when it is the same as the step
after it, which it mostly is, so four steps of a held pad cost hardly more than one. A pressure flagged as above 0 but
written as 0, an older pad written in full that is the same as the step after it, and pads for steps below 0 are
refused, so each message has one encoding.

**Decoding is strict.** An unknown id or enumerator, the wrong magic, a short packet, a name over its limit or
trailing bytes is an error, and the receiving session closes the connection with Bye (protocol error). The one
exception keeps versions apart cleanly: Hello's magic and version keep their place in every version, and a Hello of
another version decodes to its version alone, so the server can always answer "version mismatch" rather than
misread it.

A player name is 1 to 32 printable ASCII characters (space to tilde), not all spaces.

## Sessions {#sessions}

`NetServer` and `NetClient` are the state machines over a transport. Each step, the main loop calls `receive()`
before the simulation step (every waiting event and message, then the step's timeouts) and `send()` after it (the
pings that are due, then a flush), and `advance(elapsedNs)` once a frame.

**The handshake.** The client connects and sends Hello. The server answers in this order of what the player can do
about it: another protocol version (Reject, version mismatch), a bad name (Reject, bad name), no free slot (Reject,
server full), else Welcome with the lowest free slot (1 to `maxClients`; the host is player 0) and its step rate,
and reports the player Joined. After a Reject the server closes the connection; the reason travels in the Reject.
The server accepts two transport connections more than it has slots, so a player over the limit still hears
"server full" rather than nothing.

**Client states:** Idle, Connecting, Handshaking (Hello sent), Connected (Welcome received), Disconnected, with why:
left, unreachable, timed out, rejected (and the reason), the server closed it (and its Bye reason), connection lost,
protocol error. A client can connect again after a session ends.

**Keep-alive and timeouts, in steps.** Each side pings the other every 6 steps (5 a second at 30 Hz) once joined and
answers every Ping with a Pong. Defaults:

| What | Steps | At 30 Hz |
| --- | --- | --- |
| Ping interval | 6 | 0.2 s |
| A joined peer silent for | 300 | 10 s |
| No Welcome (client) or no Hello (server) within | 150 | 5 s |

A side that times the other out says Bye (timed out) and closes; the server reports the player Left. A Bye from a
client is reported as Left with its reason; a connection the transport drops with no Bye as Left with
`connectionLost`.

### Link quality {#link-quality}

`LinkQuality` measures each connection from the sessions' own Ping and Pong, so the figures are the same over ENet
and over the loopback: the round trip smoothed as TCP does (the newest answer weighs an eighth), the newest round
trip, and the loss: of the last 32 pings, those at least 8 pings old that were never answered. Late, duplicate and
forged answers are ignored.

## ENet {#enet}

[ENet](http://enet.bespin.org) 1.3.18 (MIT) is the UDP transport, approved by the maintainer on 2026-10-20. It is
fetched at the tag's commit by `cmake/deps.cmake` and compiled from its C files into a static library, as Dear ImGui
is, linked by `src/platform/` alone ([Building and testing](building.md#enet)). It gives reliable and sequenced
channels, fragmentation, resends and its own connection timeouts.

`EnetTransport` polls with no wait. ENet keeps its own time for its resends and timeouts, the one clock in network
play Coney does not feed; `advance()` is ignored. A server listens on every interface by default; the tests listen
on 127.0.0.1 only, so no desktop firewall asks about the test program. The default port is **27615** (UDP).

**Closing without losing the Bye.** ENet throws away a peer's packets not yet handed to the program when that peer's
close arrives, so a transport destroyed straight behind the Bye lost it, and the other game read a player who quit as
one whose connection was lost (seen on the Network page's log, 2026-10-21). So a session that ends never takes its
transport with it: `NetPlay` keeps the transport and its link conditioner going, serviced once a step and never
waited on, until `Transport::closed()` says every connection is gone (after the far end acknowledged what was sent
before the close), for at most 15 steps (`NetPlay::kCloseSteps`, half a second; Coney's choice), then destroys it,
which closes what is left at once. Hosting again on the port a closing host still holds closes that host at once. At
the end of a run, after the last frame, `NetPlay::shutdown()` does the same with a short real wait: at most half a
second (`kQuitWaitNs`) of the time the wait it is given reports (a `FramePacer` at 100 frames a second in the game, a
fixed step in the tests), and only while something is closing.

## In the game {#in-the-game}

`NetPlay` (`src/platform/net_play.h`) is network play in the running game: it owns the session (a `NetServer` when
hosting, a `NetClient` when joining), a fresh transport per session with a link conditioner in front, and the
settings. Its figures and simulated network are `net::NetStatus` and `net::NetSimulation` (`src/net/net_status.h`).
The Network page (`src/debug/pages_net.cpp`, [The debug menus](debug-menu.md#pages)) is defined over
`debug::NetControls` (`src/debug/net_controls.h`), so it needs no platform code, as the Audio page over
`AudioControls`; `NetPlayControls` (`src/platform/net_play_controls.h`) turns `NetPlay`'s own API into it, on the debug
tools' side ([The debug tools and the game](building.md#debug-tools)), so a build without the debug tools still has
network play.

**The main loop.** `FrameHooks` (`src/gamemodes/game_mode_stack.h`) has `beforeStep` and `afterStep`, called around
every due step, a step the pause holds included, so a paused host keeps its players. Network play receives in
`beforeStep`, before the step's pads are read, so a guest's pad that has arrived is in the same step's samples; it
sends and flushes in `afterStep`, so a step's result leaves in the same frame. Its time is the
frame time the frame pacer measured, passed on once a frame; in test mode, which has no clock, each step passes a
fixed 1/30 s, so a run is the same every time.

**The Network page:** the status line; Player name (also the server's name when hosting), Port (default 27615; 0 is
any free port) and Address (`ADDR` or `ADDR:PORT`); Host (every interface), Join and Disconnect; the ping (plotted
as `Network/Ping (ms)`; a host shows its slowest player's), the loss, bytes and packets sent and received; the
players with their ping and loss; a **Simulate network** submenu (latency, jitter, loss, duplicates, reordering on
what this game sends, live); and a log of what happened, also printed as `net:` lines.

**The command line:** `--host [[ADDR:]PORT]`, `--join ADDR[:PORT]` (with `--net-view` for [the client
game](client-world.md#client-game)) and `--net-name NAME` ([Running Coney](running-options.md#network-play)).

## Player two {#player-two}

A guest plays the host's game as **player 2 on pad port 2**: their own player 1 pad, sampled by their game each step, is
what the host's game reads on port 2, exactly as a second pad plugged into the host's machine would be. Nothing in
the game knows the pad is remote, so whatever a second local pad does, a remote one does too, and gameplay stays the
original's.

- **Two ports, one remote player.** The PS2 has two pad ports, and the original reads only pad records 0 (port 1) and
  4 (port 2, first multitap slot) (confirmed (code) at `0x001454a8`, [Pad record](../research/frontend.md#pad-record)),
  so its games have two players at most. A host therefore takes one remote player (`ServerConfig::maxClients` 1 in
  `NetPlay`); a second is told the server is full. The guest holds slot 1, which is port 2. Port 1 is always the host's.
- **The path of a pad.** On the guest, `NetInput` (`src/platform/net_play.h`) sits between the debug menus' input gate
  and the mode stack: port 1 as the guest's game reads it (never their debug menu's input, which the gate keeps) goes to
  the session, which sends it in its [input commands](#input-commands) at the end of the step, numbered by the guest's
  step. On the host the server's input buffer plays each of the guest's steps on a step of its own, and the host's
  `NetInput` puts that pad on port 2. On a link with no delay a press reaches the host's game two of the host's steps
  after the one in which the guest's game saw it (one to arrive, one of buffer delay); over a network, add the one-way
  delay.
- **The host's own port 2** plays while nobody has joined, and again once the guest leaves; while they are joined it is
  set aside (Coney's choice: one pad per port).
- **Until the guest's first step plays**, port 2 reads unplugged; a guest with no pad plugged in sends an unplugged
  pad, and port 2 stays unplugged.
- **A stalled link lets go.** When no new step has come for more than 15 steps (half a second;
  `InputBufferConfig::holdSteps`), port 2 reads plugged in with nothing held and the sticks centred, rather than
  holding the last buttons until the 10 s timeout drops the player (Coney's choice). The next step takes over again.
- **What a second pad does in Coney today.** The front end's two-player screens read port 2: the Story's number of
  players (`PM_NumPlayers` and its "player 2 press START"; the main menu first counts the connected pads,
  [Profile manager](../research/frontend.md#profile-manager)) and the Rumble mode's (`RM_NumPlayers`, No 2nd
  Controller, Choose Gangs' second side). In play, the original lets a second pad join when `CfgMultiplayerJoin`
  allows it: `GameState_SyncPlayers` (`0x0041a460`) makes the gang's next Warrior player 2 and calls the multiplayer
  callback ([level99](../research/scripting.md#level99)). Coney has one player in play so far
  (`PlayerState::multiplayerCallback` is kept, not called), so a remote pad 2 joins a level only once that two-player
  sync is built; nothing in network play has to change for it.

**Compared with the original** (2026-10-21). In the original, PCSX2 2.9.129 (the PCSX2-MCP fork) with a DualShock 2
on port 2 and both driven through the debug server's pad: from a cold boot, both pad records read connected
(`+0x4c` of records 0 and 4 at `0x005dd810`); STORY shows 1 PLAYER : 2 PLAYER; 2 PLAYER and cross shows "Player 2
press the START button"; START on port 2 goes on to the Profile Manager. Confirmed (runtime). Coney, a host on the
disc (`--skip-movies`, an input script on port 1) and a guest joined over ENet on 127.0.0.1 whose `--pad-pipe` pad
pressed START: the host went `PM_Mode`, `PM_NumPlayers`, then `PM_Profile` after the guest's START, showing the same
three screens; the host alone went from `PM_Mode` straight to `PM_Profile`. The network carrying the pad has no
counterpart in the original.

## Input commands {#input-commands}

A guest's pad travels as **input commands**: every step, its client sends that step's pad and the pads of the steps
before it (`ClientConfig::inputSteps`, 4), tagged with the newest step's number, unreliably. A lost packet costs
nothing as long as one of the next three arrives, since each carries its steps again; a repeated step is played
once, and one that comes after its turn is dropped.

The server keeps a **buffer** per player (`net::InputBuffer`, `src/net/input_buffer.h`) and each step, after
receiving, plays the next of the player's steps from it, so each of the guest's steps is played on exactly one of the
host's, in order, whatever order the packets came in. Its rules (`InputBufferConfig`, Coney's choices):

- **A delay.** It plays one step (`delaySteps`) behind the newest step that has arrived: a packet up to one step late
  still comes in time. The first step to arrive sets it; until a step plays, port 2 reads unplugged.
- **A missing step** (lost from every packet that carried it) plays the step before's pad again: a held button stays
  held.
- **A stall.** When nothing new has come, the last pad holds and the buffer waits rather than skipping the step, so
  the delay grows by one; the steps still on their way play late, but they play.
- **Too far behind.** When more than `delaySteps` + `slackSteps` (3) steps wait, it skips the oldest and plays
  `delaySteps` behind the newest again, so a long stall does not leave the guest's input late for good.
- **Letting go.** No new step for more than `holdSteps` (15) lets the pad go ([Player two](#player-two)).

The Network page's Players line shows each player's lead (steps waiting: the delay when all is well) and the steps
lost (missing or skipped) since they joined.

### Input timing {#input-timing}

With each Ping (5 a second) the server sends the player an **InputTiming**: their lead and the lead it wants (the
delay). The guest's game then runs its clock a little fast or slow (`NetClient::clockSpeedPercent()`): at 102 % while
the lead is below the target, so its steps, and their commands, come a little sooner; at 98 % while it is over the
target by more than one, so they stop waiting longer than they need to; at its own speed in between
(`ClientConfig::clockNudgePercent`, 2). Two percent is a step gained or lost in 50, too little to see. The guest's
FrameClock takes it as a speed, as it takes the Time page's (`FrameClock::setSpeed()`), and test mode never applies
it: there a joined guest keeps step with the host instead ([Two processes](#two-processes)). This is Overwatch's way
of keeping commands arriving just in time ([Network architecture](network-architecture.md#input)), with the clock's
speed nudged. The Network page's Input timing line shows it on the guest.

## Network ids {#net-ids}

Nothing crosses the wire as a pointer, a pool index or a script handle ([Network
architecture](network-architecture.md#net-ids)). Each replicated thing has a **`NetId`** (`src/net/net_id.h`): a
16-bit slot and a 6-bit generation, 22 bits on the wire; generation 0 is "no id", for a field that names nothing.

The server's **`NetIdAllocator`** gives the ids. One allocator serves every kind of thing in a session (65,536 slots
at most), so a snapshot names a thing by its id alone. A slot is free, live or retired:

- `allocate()` gives a new live id: the slots never used first, in order, then the released ones, oldest released
  first, so a slot rests as long as it can before it comes back. Its generation is one more than last time (63 wraps
  to 1, never 0).
- `retire(id)` marks the thing gone. Its slot is not free yet: a client may still name it in a command or hold it in
  an older snapshot.
- `release(id)` frees the slot once every client has acknowledged the removal. A repeated or stale acknowledgement
  is refused and changes nothing, since acknowledgements come from the network.

So an id is reused only with a new generation, and a late packet's old id never names the slot's new thing. The
allocator is plain data with no clock and no randomness: the same calls give the same ids.

Each side keeps a **`NetIdTable<Handle>`** (`src/net/net_id_table.h`) from ids to its own handles and back, one per
kind of handle: on the server the handles the game already has (a human's `Human*`, a brain's `Brain*`, a world
object's script handle), on a client the things it made for the server's ids. The server's `assign()` gives a thing
its id (allocating one the first time) and `retire()` takes it away. A thing two tables name (a human by its `Human*`
and its `Brain*`) gets one id through `assignShared()` and loses it through `retireShared()`, whichever table reaches
it first. A client's `bind()` refuses what a packet could
get wrong (no id, a slot bound in another generation that was not unbound first, a handle with an id already), and
every lookup by an id of another generation answers nothing. A table is walked in id order, never by handle value,
so every machine walks it the same way.

### Field tables {#field-tables}

Each kind of replicated thing (a human, a world object, a car) has a **field table** (`src/net/replicated_fields.h`):
its fields' names, encodings, bits and ranges, declared once so the snapshot encoder, its decoder and the tests read
one definition, as Quake 3's `netField_t` tables do. `writeField()` and `readField()` encode one field through the
[bit stream](#bit-stream); a kind's fields are indexed by its enum (`HumanField`, `WorldObjectField`, `CarField`).

| Encoding | On the wire | Round trip |
| --- | --- | --- |
| Bool | one bit | exact |
| Integer | the distance from the range's start, in `bits` bits | exact; a read over the range is refused (Invalid) |
| Float | quantized onto the range (`quantize()`), clamped | the ends exact, the rest within half a step |
| Angle | radians wrapped onto one turn, quantized to `bits` bits | within half a step around the circle; -pi and pi are one angle |
| Exact | a float's own 32 bits (an infinity, NaN or -0 sent as 0) | exact; a word that is not a finite number is refused (Invalid) |

| Kind | Fields | Bits in full |
| --- | --- | --- |
| Human | position (3 x 18 bits, -1,024 to 1,024 m, under 8 mm a step), heading (10 bits), health and its maximum (16 bits each, -32,768 to 32,767: the original's s16 numbers, which a lethal hit takes below 0, [Characters](../research/characters/index.md)), four animation layers, as many as `AnimTaskStack` shows at once ([A human's state](snapshots.md#human-state)): each one's clip (12 bits), playhead (10 bits, a share of the clip) and gait value (10 bits, 0 to 4, for a walk or run blend), and each older layer's fade under the one above it (10 bits), then grounded, knocked out, the hidden move style and his character (10 bits, a Character List index plus one: [A human's character](snapshots.md#character)) | 267 |
| World object | position, heading, door opening (10 bits), state (a byte), broken, hidden | 84 |
| Car | position, heading, speed (12 bits, -64 to 64 m/s) | 76 |
| Player HUD (by slot, not id) | rage and its maximum (16 bits each, the s16 range), raging, the banner's blue-grey, the score (25 bits), the money (16 bits), the four item counts (8 bits each), SELECT shows the panel, knocked out, the camera ignores the stick ([HUD state](snapshots.md#hud-state)) | 110 |
| HUD player (element 0 to 3) | attached, the banner (8 bits), shown, may show, forced up, the flash frames (16 bits), the prompt hidden, the cycle on, its frames, blink and two icons (16 bits each), the radar on, its tint (1 bit) ([The HUD's standing state](snapshots.md#hud-standing)) | 96 |
| HUD counter (elements 4 to 8) | kind (2 bits), bar width, value and target (Exact), shown | 99 |
| HUD bar (elements 9 to 12) | shown, fill (Exact), gradient, the colour (4 x 8 bits), width and height (Exact) | 130 |
| HUD gauge (element 13) | its end icon and track (24 bits each, sprite words), value, minimum and maximum (Exact) | 144 |
| HUD score row (elements 14 to 19) | score (24 bits), the colour (4 x 8 bits) | 56 |
| HUD stopwatch (element 20) | the time, ms (24 bits) | 24 |
| HUD settings (element 21) | the HUD shown, the prompt at the clubhouse's place, the radars' script switch, their rest and full-speed radius and zoom scale (Exact) | 99 |
| HUD blip (by slot, 0 to 127) | type (4 bits, 0 to 12), icon (10 bits), size (16 bits, 0 to 16), the colour (4 x 8 bits), flashing, blinking, icon lock, marked, marking, dot shown, the human it follows (22 bits, a network id's number), has place and the place (3 x 14 bits) ([The radar's blips](snapshots.md#hud-blips)) | 133 |

The ranges are Coney's choices. Four are stand-ins, marked in the code, for the game's side of snapshots to settle: the
positions' fixed bounds around the origin (in place of each level's own), the clip as an anim id under 4,096 (or the
game's own hash), the world object's state byte and the car's speed range. A snapshot sends a thing's changed fields
only, so a walking human's delta is 86 bits, under 11 bytes ([What a scene costs](snapshots.md#costs)), under the 15 to
25 bytes [the budget](network-architecture.md#snapshots) allows for it. `fieldWord()` and `fieldValue()` give a field's
bits as a number and back, which is what a snapshot compares and sends. `validateFields()` checks a table (named fields,
different names, bits 1 to 32, an Exact field's 32, ranges that fit their bits), and the tests check every table with it.

## Proof without a person {#proof}

Network play is checked by the automated tests alone ([Testing](testing.md)): two games as two processes, compared
by a hash of what they hold.

### The game's humans in the snapshots {#game-humans}

Each step, after every human's update, the play mode captures the level's humans into a `net::GameHumans`
(`PlayLevelMode::shareHumansWith()`, beside the `--trace-humans` rows), and after the HUD's step each player slot's
HUD state and the HUD's standing state (`GameHumans::captureHuds()`, [HUD state](snapshots.md#hud-state), [The HUD's
standing state](snapshots.md#hud-standing)), while something needs them: a session (hosting
or joined, from the command line or the Network page, from the step after it opens) or `--digest` or `--net-replay`
(`NetGame::afterStep()`). Offline play captures nothing and holds no ids. For each brain, in slot order, its human's
replicated state (`net::replicatedState()`: the feet, heading, health and its maximum, the four animation layers of
its `AnimTaskStack` with each clip, playhead, gait value and fade, on the ground, knocked out or wounded, and the
character the play mode draws him as, [A human's character](snapshots.md#character)) as the field table's words, and a
network id it keeps while it lives. A human gone from the brains has its id retired, and a level
that ends clears them all. Hosting, `NetPlay` sends the joined guest a snapshot of them after every step
(`NetServer::sendSnapshots()`, numbered by the host's step counted from 0).

With no session, nobody can still name a retired id, so they are released after each step (and turning capture off
releases them all); ids come from slots never used first, so a release changes no id until all 65,536 slots have been
used. In a session they stay retired, as the removals' acknowledgements are not built yet; a human that finds no free
slot is left out of the snapshots rather than stopping the game. Humans are told apart by address, so a human removed
and another made at the same address in one step would keep the old one's id. Nothing checks that a level never does
this; the words sent would still be right, only the id would carry the old human's history. The `GameHumans` belong to
the run's `NetGame`, which `coney` opens before its play modes and its session, so it outlives every mode that
captures into it.

### The state digest {#digest}

The **state digest** (`src/net/state_digest.h`) is a 64-bit FNV-1a hash, fed a byte at a time least significant
first so every machine gets the same value:

- of the **humans**: their count, then each in id order, its id and its 24 field words. Words, not values, so a
  guest's decoded state and the host's compare exactly, quantization included;
- of the **pads** a step played, port 1 then port 2: plugged in, and only when it is, the buttons, sticks and
  pressures.

`--digest FILE` writes a line a step, `digest STEP HUMANS COUNT PADS` (the step in decimal, the digests as 16
lowercase hex digits), offline as well as hosting. `--digest-net FILE` writes a line per snapshot without the pads: a
host's for what each snapshot it sent leaves the guest holding (`SnapshotSender::holding()`), which is the whole state
only when the budget let every human in; a guest's for each snapshot it decoded, by the host's step it shows.
`matchDigests()` compares a guest's lines with the host's by step (a guest may skip a lost or stale snapshot, never a
step the host did not send), and `firstDifference()` names the first human and field in which two holdings differ,
the dump that says what two digests disagree about. The Network page does not show the digest yet.

### Two processes {#two-processes}

`tests/support/net_pair_check.cpp` runs `coney` as separate processes and compares their files, as two ctest tests:

- **`coney.net.two_processes`**: a headless host on a free port of 127.0.0.1 (`--host 127.0.0.1:0`, the port read from
  its "hosting on port" line), then a headless guest that joins it, each with its input script
  (`tests/support/net_host.txt`, `net_guest.txt`: partial stick deflections and held buttons). It checks that every
  snapshot the guest decoded has the digest of what the host's left it holding (and that it decoded some), that the
  host played on port 2 each button the guest's script presses, and that the replay of the host's session record gives
  the host's digest on every step ([Replays](#replays)). The host stops for three seconds once the guest has joined
  (`--host-stall 3000`, which passes the host `--net-stall 3000`), as a machine under load can stall a process, and
  the guest's presses must all still reach it ([Keeping step](#keeping-step)).
- **`coney.net.offline_unchanged`**: the host's script offline and as a host nobody joins: the two digests are the same
  on every step, so a session changes nothing in the game, and the pads the offline run played are those the input
  script gives (`ScriptedInput`, read by the check itself), so networking puts nothing between the script and the game.
  A level played from the command line starts its script at the first frame of play (`DeferredInput`), so the check
  finds the step the script starts on: the pads unchanged before it, the script's on every step from it.
  The baseline is the script, not a committed digest file, so nothing needs refreshing when the game changes.

Without the disc (CI) the games have no humans, so the digests cover the pads and the snapshots' plumbing. With the
disc, `coney.net.two_processes_level99` and `coney.net.offline_unchanged_level99` (label `disc`, run by
[`ci disc-suite`](coney-tools-ci.md#disc-suite)) play level99, whose crew and gang are humans the snapshots carry;
level99 rather than the sandbox, which holds the player alone. There the guest starts once the host prints that the
intro movie is skipped (`--guest-after`), the level's first frame of play: the load before it can take longer than the
guest's whole run, and a guest that left during it was seen by the host as a lost connection. The level99 pair runs
with `--barrier`: the guest plays level99 too, so the host's [loading barrier](#levels) holds its steps from the
guest's join until the guest's game plays the level; the check asks for held steps in the record, and the replay holds
them. The checks print counts and hashes only.

The two games step on their own, so a test-mode run with `--host` or `--join` waits for each frame to take a real
1/30 s (`addNetPlayHooks()`), still one step a frame: unpaced, a host could end its run before the guest had joined,
or time the guest out by its step-counted timeouts. The host's 600 frames take twenty seconds, which leaves a guest
started under load ample time to join and play its script. A `--play-level` run's frames count from the level's first
frame of play and leave out the frames the loading barrier held (`NetGame::heldSteps()`), so a slow load of the
guest's never eats into the host's frames of play, and the replay, which holds the same steps, plays as many. Which of
the host's steps a guest's pad lands on depends on that timing, which is why the replay works from a record and not
from the guest's script.

#### Keeping step {#keeping-step}

In test mode a joined guest in the host's level runs a step only for a step of the host's (`NetPlay::takeHostStep()`,
asked by `addNetPlayHooks()`'s frame wait): the host sends a snapshot every step, and the guest takes a step once one
has come since its last, looking again every 1/30 s until one has. However many have come, it takes one step: a guest
that fell behind does not catch up in a burst, which would pile its steps up for the buffer to skip, and the buffer
waits for its late steps instead ([A stall](#input-commands)). Waiting is not stepping, so it drains what
arrives (`NetClient::drain()`) without counting toward its time-out. A guest that is not joined or is loading the host's
level steps freely, since the host holds and sends nothing then.

This is what made `coney.net.two_processes_level99` fail at random under the full suite's load (issue 1767): a
record with no button of the guest's on port 2. The guest's input commands carry one pad a step, and the host's
[input buffer](#input-commands) plays one a step; but when the host ran slower than the guest, or its process stalled
for a second or two, the guest's steps piled up, and the buffer, finding more than `delaySteps` + `slackSteps` (4)
waiting, skipped all but the newest. A press of the guest's script lasts a second (30 steps), so a stall of a second or
more over it dropped the whole press: suspending the host's process for two seconds out of every three and a half
reproduced it (the cross never played, the triangle 11 of its 30 steps). Out of a game the clock's nudge
([Input timing](#input-timing)) keeps the guest's commands in step over time, but test mode keeps one step a frame and
never applies it, so nothing slowed a guest that ran ahead. With the guest waiting for each host step, its steps never
pile up, so the buffer skips nothing, and every step of its pad plays.

### Replays {#replays}

`--net-record FILE` on the host writes, for every step, the pad its game played on port 2 (`pad STEP 0` unplugged, else
`pad STEP 1 BUTTONS STICKS PRESSURES` in hex) and each line of network play's log as `event STEP TEXT` (joins,
leaves). The remote pad is the only thing a session changes in the host's game, so `--net-replay FILE`, which plays the
recorded port 2 over the run's own pads with no session, with the host's input script and level gives the host's
`--digest` lines again, step for step. A step the [loading barrier](#levels) held is recorded as `hold STEP` after its
pad line, and the replay holds the same steps (`NetGame::holdsStep()`): the steps of the record and of the digest lines
are counted by the pads read, a held step included, so a held step has a number of its own and the replay reads the
same pads on the same steps. `net::SessionReplay` reads a record strictly (a malformed line, a step's pad recorded
twice or a step held twice is refused, naming the line) and ignores the events.

## Levels, checkpoints and the loading barrier {#levels}

The host's game is the story, and the guest plays in it ([Story](network-architecture.md#story)): when the host's game
loads a level, restarts it at a checkpoint or ends a mission, the guest's does too, and the host never steps a level the
guest has not loaded. The session's side is below, and how the running game calls it is [In the running
game](#levels-in-the-game).

**A load.** `NetServer::loadLevel(level, checkpoint)` (`NetPlay::loadLevel()` in the game) numbers the load (1, 2, ...
in a session) and sends each joined player a **LoadLevel**: the level's name, the checkpoint and why. The reason is a
**restart** when the level is the one already current (a retry after a failed mission, or the mission going on at its
next checkpoint), a **change** for any other level, and **join** for a player who joins a host already in a level: they
are sent the current load straight after their Welcome. The checkpoint travels in 16 bits and counts from 1, as the
original's does (`W_GameState + 0x33a`, confirmed (code), [Where a level puts the
player](../research/characters-players.md#level-starts)); a level name is at most 32 bytes (Coney's choice: the
original's level record keeps the name in 16, [The level record](../research/level-loading.md#the-level-record), and
Coney's own levels may be longer) of ASCII letters, digits, `_` and `-` only (`net::validLevelName()`): the original's
are named like `level34` ([Levels](../references/levels.md)), and a name off the network then can never be a path (no
slash, no dot) or hold a NUL or a control byte. A LoadLevel with any other name does not decode, and a host that orders
one asserts. The client keeps the newest order for its game (`NetClient::takeLevelOrder()`, a newer one replacing one
not yet taken) and is **loading** until its game calls `levelLoaded(load)`, which sends **LevelLoaded** at once.

**The barrier.** `LevelBarrier` (`src/net/level_barrier.h`, plain data in the server's steps) holds which joined players
are loading the current load. `NetServer::levelReady()` is true when none is, and `NetPlay::holdsStep()` says the host's
game must hold its next step until then: the server waits for every client before the level's first step. While a
player loads:

- they get **no snapshots and no events**: they are not in the level. Their first snapshot once loaded is a delta
  against the last they acknowledged; a player who joined mid-level has acknowledged none, so theirs is **full**, every
  human. On their side, a snapshot or a one-shot event batch that arrives while loading is from the level they are
  leaving and is dropped; a reliable batch keeps its place in the sequence;
- the keep-alive's 10 s silence does not drop them, since a game loading a level may run no steps until it has;
- a player still loading after `ServerConfig::loadTimeoutSteps` (1,800 steps, 60 s; Coney's choice, four times the
  original's 15 s preload budget of a story level, [The level record](../research/level-loading.md#the-level-record)) is
  **dropped** with Bye (did not load the level in time), so the host never waits for ever.

A LevelLoaded for an earlier load (overtaken by a newer order) is ignored; one for a load never ordered, or from a
connection that has not joined, is a protocol error. A LoadLevel or MissionEnd sent to the server, or a LevelLoaded,
MovieDone or MovieBegan sent to a client, is one too.

**The end of a mission.** `NetServer::endMission(outcome)` sends each joined player a **MissionEnd** with the current
load and the outcome (passed, failed, quit); the client keeps them for its game (`takeMissionEnds()`). What follows (the
restart or the next level) comes as its own LoadLevel. A **quit** is the host leaving the level by its own choice, on
any of the four screens the original leaves a level from ([Pause](../research/pause.md#leaving)): the pause menu's Quit
(to the menu, the hangout or the Rumble menu), the mission-failed screen's Quit and its To Hangout in `level95`, the
Rumble result screen's Rumble menu and Quit, and the Armies of the Night game-over screen's Quit. Each screen's mode
counts the quits it chooses (`quits()`, through `QuitCount`), `StartUpFlow::missionQuits()` adds them up, and the host's
game tells network play like any other end. A restart, a replay or a continue is no quit.

**A movie waits for every client.** A movie starts on the host as a MovieStart game event ([Game events](#events)); the
host's game calls `NetPlay::startMovie()`, which names the movie by the step it starts in, and every player who has
loaded the level is then **watching** it. Each client says when its own copy began (`NetClient::movieBegan(movieStep)`,
**MovieBegan**, sent only by a client whose game plays the movie too) and when it ended or was skipped
(`NetClient::movieDone(movieStep, skipped)`, **MovieDone**). The host goes on (`movieMayEnd()`) once its own copy has
ended (`endHostMovie()`) and every player watching has ended theirs. A player whose copy began is waited for to its
end, however long it plays, until it leaves or is dropped (the keep-alive's silence drops a machine that has gone, and
a player who leaves is no longer waited for). `ServerConfig::movieTimeoutSteps` (300 steps, 10 s; Coney's choice) is
the fallback for a player whose copy never began, because its game does not play the movie: the host gives up on that
player that long after its own copy ended, without dropping it. A client's skip shows as `movieSkipped()`: the host
then ends its own copy, as any pad's skip does in the original ([Story](network-architecture.md#story)), and the
MovieEnd event tells the others.

<span id="levels-in-the-game"></span>**In the running game.** `NetLevels` (`src/platform/net_levels.h`) joins network play
to the game session, which it sees through `LevelGame` (`SessionLevelGame` over whichever `GameSession` runs, a fake in
the tests). Both entry points set it up the same way (`addNetLevelHooks()`): it looks at the game once a step, after
network play's receive and before the step gate.

- **The host** (and an offline game, so that hosting later in the level tells the guests who join) reports each level
  load gameplay starts (`GameSession::levelStarts()`, a level change and a checkpoint restart alike) as
  `NetPlay::loadLevel()`, and each mission-complete and mission-failed screen as `endMission()` (passed or failed), and
  each quit (from the pause menu or one of the three result screens, above) as `endMission()` with the outcome quit.
  A step's mission ends are reported before its level load, so a quit to the hangout reaches the guest as the quit,
  for the load it ends, and then the hangout's LoadLevel. The level goes on the wire as its name,
  `net::levelNameOf()`: an original level's name as it is, a path such as a story mod's mission level
  (`levels/alley.clevel`, [Story manifest](studio/mission-mods.md#story-manifest)) as its file name up to the first dot
  (`alley`); a level with no such name is not sent, and the log says so. A guest cannot load a mod's level by that name
  yet: the mod's levels do not load in gameplay.
- **The step gate** holds a step while `NetPlay::holdsStep()` and the game is in a frame of play
  (`GameSession::inPlay()`): the host loads the level and plays its intro movie at its own pace and then waits at the
  level's first frame of play, the step the barrier is for. A held step reads its pads and runs nothing, as a paused
  one does.
- **The guest** takes the host's newest order each step and sends its game there with `GameSession::jumpToLevel()`,
  asked again each step while the game cannot take it yet (the level table is read with the front end's preloads). It
  answers `levelLoaded()` at the first frame of play of a load started since. A join order for the level and checkpoint
  its game already plays or loads (a guest started at the level itself) needs no second load and is answered once that
  load plays. The host's mission ends are noted in its log (`the host's mission ended: passed`). A **quit** takes the
  guest's game out of its level to the front end (`GameSession::leaveLevel()`, carried out between frames), as the
  host's quit to the menu leaves its own, and a LoadLevel that follows (a quit to the hangout) takes it on from there;
  each step the guest handles the mission ends before the host's level order, so the leave never overrides the load that
  follows it. An order of the level the host quit, taken or still held by the client, is dropped, and a load of that
  level still going is answered as loaded (the load is over), so the host's load time-out does not drop the guest, and a
  movie of that level the guest began or ended but has not yet told is dropped with it. A guest already at its front
  end has no level to leave, and nothing changes. A quit from any of the four screens is told and followed the same
  way.
- **Movies.** `MovieMode` tells network play of each of the game's own movies and asks it (`movies::MovieSync`,
  `NetLevels::movieSync()`). On the host a movie's start is `startMovie()` and its end or skip `endHostMovie()`; a
  guest's skip (`movieSkipped()`) ends a skippable movie as a pad's skip does, before its next frame; and once a movie
  has ended the mode stays, on black with the game clock still, until `movieMayEnd()`. A guest's own copy of a movie,
  when it starts and when it ends, is reported with `movieBegan()` and `movieDone()` (the begin first), naming the
  host's movie by the step its MovieStart came in (`NetClient::hostMovie()`, the newest MovieStart the guest
  received); a copy that begins or ends before the host's MovieStart arrives is reported when it does. A guest's copy
  of a movie the host never plays is never reported, and nothing waits for it. The other way round, a host movie the
  guest's game never plays is never reported as begun, so the host waits for it only until the movie time-out; one
  the guest's game plays is waited for to its end, past the time-out, so a guest still watching its copy never falls
  behind the host's next step. The debug menu's movies are the game's own and wait for nobody.

A guest started without `--net-view` still runs its own whole game: its level is the host's, but what happens in it
is its own, including the movies its own scripts play. With `--net-view` it runs [the client
game](client-world.md#client-game) instead, the `LevelGame` NetLevels follows the host with: it loads the level's scene
in one step, plays no movie and answers each of the host's at once.

## Game events {#events}

What the simulation makes a player see or hear, beyond the state snapshots carry, travels as **game events**: a sound, a
hit, a world object's sound, a line a human says, a particle start, an object breaking, a HUD message, an objective, a
tutorial hint, an interface cue, the music, the ambient loop, a scene or a movie starting or ending ([The networking
checklist](network-architecture.md#checklist), item 8). Before them these were direct calls from the simulation, which a
guest could neither see nor hear.

**The one call.** The simulation raises each through `coney::GameEvents::raise()` (`src/core/game_events.h`). It keeps
an event only while `NetPlay` hosts (`GameEvents::recording()`); offline, joined, or with no session, it drops it, so a
one-player game is unchanged and pays one test of a flag. An event names its human or object by script handle, never
by pointer. `NetPlay` owns the one `GameEvents` of a run, and `GameSession::setGameEvents()` hands it to the places the
simulation's effects pass:

| Where | Raises | How |
| --- | --- | --- |
| `coney::SoundEvents` (`src/gamemodes/sound_events.h`), the binding context's sound | Sound2D, Sound3D (each with the sound's instance), SoundStop, SoundMove, HumanSound (an animation sound, the held sound's stop, rage's start), Hit (an impact's materials), MusicStart, MusicStop, LoopStart, LoopStop, Speech, Command, SpeechStop | it wraps the game's sound: every call goes on unchanged, with what it returns, and the ones a player hears are raised first; a line or command only when it plays; a playing sound's stop and move as [A playing sound](#sound-instances) says |
| `coney::LevelObjectServices` (`src/gamemodes/level_object_services.h`), the world objects' sounds | Sound3D (a door's or a hit's sound), Cue (an object's cue, at its place), MaterialPair (a pane's, a prop's or a thrown object's impact and break) | before it passes the sound on to the audio's `ObjectSounds` |
| `coney::playHudCue()`, the cues gameplay plays on the HUD | Cue (for the player whose HUD it is; a revive's for every player) | a revive's and a flash's sound, a theft's stages |
| `effects::ParticleSystems::spawn()` | ParticleStart (type, place, turn, parent, colour, rectangle) | only the start asked for, not the systems that start makes in turn (a flash's puff, an explosion's parts), which a guest's own start makes again; a pane's shards (`spawnShard()`) raise one start each, up to 158 for a pane, without the size the pane gives each, so a guest's shards take the type's size |
| The bindings `HUDSetObjective`, `HUDRemoveAllGoalText` (slot 0 cleared: the objective `HUDSetObjective(0, "", 1)` raises, silent), `HUDSetAnnounceMsg`, `HUDSetTutorialText`, `HUDFlushTutorialText` and `HUDEnableGameTutorialText` | Objective, HudMessage, Hint | after the HUD has it |
| `PlayLevelSimulation::stepObjects()` | ObjectBreak: a prop that breaks (id 0), a car's glass (its hit effect's kind plus 1) | a prop's dust (particle starts) and sounds (material pairs) are their own events and its pieces are world objects of their own; a car's glass carries its kind, from which a guest makes its shatter and sound (no machine draws or plays them yet: `carHitEffects()` is the hook) |
| `PlayLevelMode::stepScenes()` | SceneStart, SceneEnd | the scenes playing (`SceneSystem::playingScenes()`) compared with the step before (`raiseSceneChanges()`) |
| `movies::MovieMode` | MovieStart (name, skippable), MovieEnd (name, skipped) | the debug menu's movies raise none |

**What raises none, and why.** The HUD's own cues (a message's, a hint's, the money count's) and the hints the HUD
gives itself follow from the HUD's state, which a guest's HUD is given (the messages, objectives and hints here, each
player's panel state in the snapshot: [HUD state](snapshots.md#hud-state)), so its own HUD plays them. A scene's
sounds and a movie's sound play from the scene or the movie, which travel as their start and end. The lock pick's
click plays nothing yet (it is counted).
The sound's settings (`enableAmbientEmitter()`, `setAmbientEmitterVolume()`, `setAmbientTrackVolume()`,
`setMusicVolume()`, and a script's `SoundPauseSound`) are lasting state, not a sound played: as events a guest who
joined later would never get them, so they belong with the state a guest is given, which carries none of the sound's
yet. The pause menu's and the mission-failed screen's `pauseSound()` pause this machine's sound under a menu each
player has his own of.

<span id="sound-instances"></span>**A playing sound.** A sound handle is local to each machine, so a sound's later stop
or move (`SoundHost::stopSound()`, `moveSound()` on the handle its start returned: a radio's track, through
GameplayMode's `HostSound`, and the radios' stop when the level goes) names the sound by an **instance** the host gives
it instead. While it records, `SoundEvents` numbers each sound it starts (`play2D()`, `play3D()`) from 1 and the start
carries the number (Sound2D's and Sound3D's `value`); it keeps the handle the sound returned under it. A stop of that
handle raises a SoundStop and lets it go; a move raises a SoundMove only when the place or the volume (to the
thousandth) changes, because a radio follows its own place every frame. A handle it did not start while recording (one
started offline, a start the sound refused, one stopped already) raises nothing. A sound that ends by itself is never
stopped, so each side lets go of the sounds that no longer play once it keeps 64. On the guest `coney::SoundEventPlayer`
(`src/gamemodes/sound_event_player.h`) plays the host's sound starts on its own sound and keeps the handle each gave
under the host's instance; the host's SoundStop and SoundMove act on that handle, and an instance it never started (a
lost start, one before it joined) is nothing to act on. `stopAll()` stops what it keeps when the session ends. A world
object's Sound3D (`LevelObjectServices`) carries instance 0: nothing stops or moves it. The stop and the move go
reliably, so a guest's radio never plays on, or stays where it was, after a lost packet; the start stays a one-shot.
The client game ([The client game](client-world.md#client-game)) makes the guest's `SoundEventPlayer`
(inside `ClientEventPlayer`, [The host's events](client-world.md#client-events)), and a guest that runs its own game
plays its radios with its own sound.

**Delivery.** One-shots (the sounds, hits, material pairs, cues, particle starts and breaks) go **Unreliable**: a lost
one is a sound nobody misses, and one resent late would play out of time. The music, the loop, the messages, the
objectives, the hints, the lines and commands said and stopped, the scenes and the movies go **ReliableOrdered**
(`reliableGameEvent()`), and so do a playing sound's stop and move. After each step `NetPlay` takes the step's events
and the server sends each joined player that step's batches (`NetServer::sendEvents()`, before the step's flush),
numbered by the host's step counted from 0 (`NetPlay::steps()`). A player who joins later gets none of the events
before. Each event's subject travels as the network id `NetPlay::setEventSubjectIds()` maps its handle to; until the
game's humans and objects carry ids in a session, none is set and every subject travels as no id.

**On the client.** `net::EventReceiver` (in `NetClient`) holds each decoded event until its step is asked for
(`NetClient::takeEvents(step)`, `NetPlay::takeArrivedEvents(step)`), then hands it over once, in step order and
within a step in the order it was raised (its ordinal), whichever delivery brought it. A repeated batch is dropped by
its sequence (one-shots remember the last 64); a one-shot whose step was already handed over is dropped as late; a
reliable event is handed over at the next take however late it comes; the events still held when a level ends are
dropped (`NetClient::discardEvents()`, `NetPlay::discardArrivedEvents()`), so none is handed over in the next level.
`net::toGameEvent()` turns an arrived event back into the event raised, without its subject (a client has no handle
for the server's ids yet). The client game takes
each event once when its playback reaches the event's step and presents it ([The host's
events](client-world.md#client-events)): the sounds, the music and the loop (`SoundEventPlayer` for the sounds, [A
playing sound](#sound-instances)), and the messages, objectives, hints and 2D cues on its HUD, which it also steps from
the HUD state the snapshots carry ([HUD state](snapshots.md#hud-state), `NetPlay::arrivedHuds()`; [The
HUD](client-world.md#client-hud)). The other kinds are counted and not presented yet.

**For the session record.** `coney::describe(const GameEvent&)` gives an event's one-line text (`sound3d id=0x22
value=1 at=1.500,-2.000,0.250`), the form a session record writes beside its `event STEP TEXT` lines.

### The batch {#event-batch}

`EventBatch` (message 12): reliable (1 bit), the sequence (a varint, from 1 per delivery and player), the server's step
(a varint), the number of events less one (8 bits, so 1 to 256), then each event: its kind (8 bits), its ordinal (a
varint, 16 bits at most), then only the fields its kind carries (`gameEventFields()`), in this order: the subject's
network id (22 bits), the id, value and extra (varints), the position (three exact 32-bit floats), the rotation (four
exact 32-bit floats, a quaternion), the text (at most 255 bytes). A sound is about 7 bytes. `EventSender` starts a new
batch past 256 events or 1,200 bytes. Decoding is strict: an unknown kind, an event of the other delivery, ordinals that
do not rise, sequence 0 or trailing bytes are refused, and a batch that repeats a held step and ordinal under another
sequence is a protocol error.

| Kind | Id | Fields |
| --- | --- | --- |
| Sound2D | 1 | id (the sound's hash), value (its instance; 0 none) |
| Sound3D | 2 | id, value (its instance; 0 none), position |
| HumanSound | 3 | subject, id (the `SA` id), value (0 animation sound, 1 the held sound's stop, 2 rage's start), position |
| Hit | 4 | subject, id (striking material), value (struck material), position |
| MusicStart | 5 | id (track), value (bit 0 looping, bit 1 system music), extra (fade in bars) |
| MusicStop | 6 | none |
| LoopStart | 7 | id (the ambient track) |
| LoopStop | 8 | none |
| ParticleStart | 9 | subject (parent), id (colour `0xRRGGBBAA`), value (rectangle), position, rotation, text (type) |
| ObjectBreak | 10 | subject, id (how), position |
| HudMessage | 11 | id (kind), value (flag), text |
| Objective | 12 | id (slot), value (mode shifted left by 1, bit 0 silent), extra (milliseconds), text |
| SceneStart, SceneEnd | 13, 14 | id (the scene) |
| MovieStart, MovieEnd | 15, 16 | value (skippable; skipped), text (name) |
| Speech | 17 | subject (speaker), value (1 cuts off his line), text (the line's sound name) |
| Command | 18 | subject (speaker), id (command), value (voice set plus 1, 0 unknown), extra (bit 0 interrupting, bit 1 cutting) |
| SpeechStop | 19 | subject, value (1 forced) |
| MaterialPair | 20 | id (material), value (the other), extra (volume in thousandths), position |
| Cue | 21 | subject (whose HUD; none for an object's, or for a cue every player hears), id (cue), value (1 at the position), position |
| Hint | 22 | id (0 queued, 1 the showing one cleared, 2 flushed, 3 the game's hints on or off), value (priority; on), text |
| SoundStop | 23 | value (the instance its start gave it) |
| SoundMove | 24 | value (the instance), extra (volume in thousandths, 1000 full), position |

A command travels as its id and voice set: which of the set's lines says it is the guest's own sound's choice, as the
host's sound chooses it outside the simulation.

## The client's camera {#client-camera-decision}

**Decision (#1333, 2026-11-23): a client draws its own player's view through its own follow camera, and snapshots
carry no camera.** Task 555 asked for the view "from the replicated camera", while the snapshots hold humans only and
the model above says the client runs its own follow camera; the two disagreed, and the second is what is built
([The client's camera](client-world.md#client-camera) is how). The reasons, from the code:

- **The follow camera runs from what a human replicates.** `camera::FollowCamera::update()` reads its target as a
  `camera::FollowTarget`: his feet and heading, whether he is in the air, whether he counts for the cameras (not
  knocked out, with health), his velocity and gait, and the right stick. A snapshot's human has each of them but two:
  the velocity is the move between two steps of the world, and the gait is its nearest of his character's gait speeds,
  as `Human::gait()` reads the velocity; the right stick is the client's own pad's. What the snapshots do not carry (the
  nearest enemy, the lock-on, a grab) is what the camera's combat and sprint rules read, and the rules for a view of
  one player work without it.
- **What the host reads of cameras stays on the host.** It simulates every player's camera because the simulation reads
  them (the spawners' unseen test, the split decision, the stick's frame: [Cameras](network-architecture.md#sub-camera)),
  and keeps doing so unchanged. What a machine then shows is presentation, so a camera entry in every snapshot would
  spend bytes on state the client rebuilds from what it already has, and would show a camera that turns with a player's
  right stick only after the stick has gone to the host and the result has come back, where the client's own camera
  answers its own stick on the step it is pushed.
- **A snapshot camera stays the answer for what a client cannot rebuild:** the host's scripted, scene and fixed cameras
  (the level's scripts run on the host only) and the camera's own set-up (`CfgFollowCamera`, `CamSetFollowZoom`). Each
  needs the host's camera state in the snapshot, with its protocol bump (the field table in
  [snapshots](snapshots.md), old versions refused in the handshake with its message), when built; an own camera for the
  follow shot does not stand in its way. Until then a guest keeps its follow shot while the host plays a scene.
- **Which human it follows is the one thing the snapshots add (#1654, protocol 13).** A client's camera needs to know
  which human its player slot drives, which no field of a human says (a human does not know a slot), so each slot's HUD
  entry names it ([HUD state](snapshots.md#hud-state), [The human followed](client-world.md#client-camera-human)); it
  is the player's, like the rest of the entry, and not a thing in the world.

The split-screen layout of two players on one display remains a presentation choice of each machine, as
[Cameras](network-architecture.md#sub-camera) says; a client's camera is the one player's, full screen.

## Testing {#testing}

Everything above `EnetTransport` is tested on the loopback, frame by frame with no real time, in `tests/net/`: the
bit stream's encodings and refusals, the loopback, the link conditioner's contracts and determinism, the protocol's
round trips, pinned bytes and refusals, link quality, and the sessions (handshake, slots, refusals, leaving, every
timeout, protocol errors, and the round trip and loss through a conditioned link). `tests/platform/
enet_transport_test.cpp` connects two ENet transports on a free port of 127.0.0.1, sends every delivery kind and a
fragmented packet, closes, checks that a transport kept going until `closed()` delivers its Bye before its close,
and runs the sessions' handshake over real UDP. `tests/platform/net_play_test.cpp` hosts
and joins between two `NetPlay`s on the loopback (by address, the figures, the simulated latency in the ping,
leaving and stopping, a leave over a slow link, a close that never completes, hosting again on a closing host's
port, shutting down, refusals, the guest's pad on the host's port 2 and the host's own port 2 around it, one remote
player at most); `tests/net/sessions_test.cpp` also covers the server's side of the pad (by slot, late, out of order
and repeated commands each played once on their own step, a lost packet's steps arriving in the next, a pad before
the handshake, letting go of a quiet pad, InputTiming and the client's clock following it);
`tests/net/input_buffer_test.cpp` covers the buffer's rules one by one; `tests/net/net_id_test.cpp` covers the
ids (reused only with a new generation, the order slots come back in, the generations' wrap, the wire form) and the
tables (a stale generation finds nothing, a client's refused binds, the walk in id order);
`tests/net/replicated_fields_test.cpp` round-trips every table's fields at their range's ends and middle and checks
the refusals, an infinite angle and the Exact encoding; `tests/net/snapshot_test.cpp`,
`tests/net/player_huds_test.cpp` and `tests/net/hud_standing_test.cpp` cover snapshots and each player's HUD and the
HUD's standing state in them ([Snapshots](snapshots.md#testing));
`tests/net/jitter_buffer_test.cpp` and `tests/net/client_world_test.cpp` cover the client's world, and what a client
draws against what the server had over a bad link, `tests/net/client_camera_test.cpp` the client's own follow camera
on the human its slot follows (including over the same bad link, [The client's world](client-world.md#testing));
`tests/net/protocol_test.cpp` pins
InputCommands' and InputTiming's bytes; `tests/net/state_digest_test.cpp` covers the digest (pinned, in id order,
moved by any change), the first difference, the digest lines and their comparison; `tests/net/game_humans_test.cpp`
reads synthetic humans' state and ids from their brains; `tests/net/session_record_test.cpp` covers the record's lines
and the replay; `tests/platform/net_game_test.cpp` covers `NetGame`'s refusals, its replay of port 2, its record
lines and its notes; `net_play_test.cpp` also checks the host's snapshots of its game's humans against the guest's digests,
and sends a host's events to its guest; `tests/net/event_channel_test.cpp` pins a batch's bytes, refuses broken ones,
covers the sender's batches and the receiver's repeats, late one-shots and order, and over the loopback hands every
kind of event raised on the server over once on the client at its step, with a clean link and with loss, repeats and
reordering; `tests/core/game_events_test.cpp`, `tests/gamemodes/sound_events_test.cpp` and the particle, HUD binding
and movie tests cover the one call and the places that raise (a sound's instance, its stop and move, and the guest's
`SoundEventPlayer` included); `net_play_test.cpp` also starts, moves and stops a sound on a host and checks that the
guest's own sound does each once, at the host's step; the [two-process checks](#two-processes) run `coney` itself;
`tests/gamemodes/game_mode_stack_test.cpp` checks that `beforeStep` comes before the pads are read;
`tests/net/level_sync_test.cpp` pins the level messages' bytes and refusals and runs a level change, a checkpoint
restart, a mid-level join with its full snapshot, a client that never loads dropped after the time-out, and a movie's
wait, skip and time-out (and the wait past the time-out for a copy that began) between a `NetServer` and its
clients on the loopback, and `net_play_test.cpp` the host's held
steps, the order a guest gets on joining and the movie's wait through `NetPlay`, and through `NetLevels` over two fake
games a level change, a checkpoint restart, a guest joining from the menus or already in the level, a guest that never
loads dropped, the mission ends, a host's quit and the guest leaving with it (from each screen, the host a real
start-up flow played from a pad script, `tests/support/flow_run.h`), a mod's level path and the movies' wait and skip;
`tests/gamemodes/pause_mode_test.cpp` counts the quits of the pause menu and the three result screens, and
`story_start_test.cpp` leaves a level
for the front end; `tests/movies/movie_mode_test.cpp` covers the movie player's side of the wait, and
`net_game_test.cpp` and `session_record_test.cpp` the held steps in the record and the replay;
`tests/debug/net_page_test.cpp` drives the Network page over a fake `NetControls`; and the `coney.hosts_headless` smoke
test runs `coney --headless --frames 3 --host 127.0.0.1:0`.

## The plan {#plan}

Each step is a pull request that builds and is tested on its own.

1. **Foundation** (built): this page, ENet, `coney_net` and its tests.
2. **The Network page and flags** (built): [In the game](#in-the-game).
3. **A second player** (built): the guest's pad on pad port 2 of the host's game ([Player two](#player-two)).
4. **Input commands** (built): the client's pads tagged with the step, the last few repeated in every packet, the
   server's buffer that plays each on its step, and the timing that keeps them coming in time
   ([Input commands](#input-commands)).
5. **Replicated players:** network ids and the field tables (built: [Network ids](#net-ids)), snapshots (built:
   quantized, delta-compressed against acknowledged baselines, [Snapshots](snapshots.md)), the client's jitter buffer
   and interpolation (built: [The client's world](client-world.md)), the game's humans in them (built: [The game's
   humans](#game-humans)), a client game mode that draws them (built: [The client game](client-world.md#client-game),
   each human with his own character, [A guest's characters](client-world.md#characters), and the guest's own follow
   camera, [The client's camera](client-world.md#client-camera), which follows the host's player 1 until the snapshots
   say which human each player slot drives). The state
   digest, two-process tests and replays (built: [Proof without a person](#proof)).
6. **AI humans, events, mission state:** the rest of what a client must see and hear: the game events (built: [Game
   events](#events)), each player's panel state and the HUD's standing state in the snapshot (built: [HUD
   state](snapshots.md#hud-state), [The HUD's standing state](snapshots.md#hud-standing); [The radar's blips](snapshots.md#hud-blips)),
   the AI humans and the mission state; level loads, checkpoints and the loading barrier (built: [Levels](#levels)).
7. **Prediction:** the local player predicted and corrected from the server's snapshots.
