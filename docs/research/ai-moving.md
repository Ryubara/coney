---
kind: topic
system: ai
owns:
  functions: [
    "0x002221e0", "0x00243848", "0x0024fbf8", "0x00250708", "0x00250760", "0x00251070", "0x002510a8", "0x00251188",
    "0x002511c8", "0x002513a8", "0x00251680", "0x002516d0", "0x002516f0", "0x00251710", "0x00251718", "0x00251768",
    "0x002517b0", "0x00251820", "0x00251890", "0x00251a00", "0x00251a70", "0x00253068", "0x00253118", "0x00253170",
    "0x00253190", "0x002531b8", "0x002531c0", "0x00253268", "0x00253350", "0x00253398", "0x002533b8", "0x00253480",
    "0x002534a8", "0x002534c0", "0x002534d0", "0x00253528", "0x00253538", "0x00253560", "0x00253598", "0x002535c0",
    "0x00288cc8", "0x00289010", "0x00289138", "0x00289ed0", "0x0028a248", "0x0028aac0", "0x0028ab28", "0x0029a8c0",
    "0x0029aa88", "0x0029b4b8", "0x0029b6d8", "0x0029e5d8", "0x0029eb38", "0x002fb9e8", "0x002fc158", "0x002fc330",
    "0x002fc420", "0x002fc560", "0x002fc5c0", "0x002fcd90", "0x002fcf50", "0x002fcff0", "0x002fd068", "0x002fd128",
    "0x002fd158", "0x002fd4e8", "0x004eef40",
  ]
---
# AI moving: gaits, path planning, routes and steering {#moving}

Verified against: `SLUS_212.15` (NTSC-U); runtime claims cite run records or, for the older ones, How this was checked.

## Summary

An AI human walks, runs and sprints to where its goals send it, round the walls and fences of the level and round
the people in its way, and in a fight shuffles round its target. It never touches a stick: a goal or action writes a
heading, a speed and an aim point into the brain, and the human's control turns that into movement. This page is that
movement: the gaits and their speeds, the turn limits, the move action and its corner speed, the fight's footwork
(MoveMelee), path planning over the level's path data, following a route with its climbs and jumps, the neighbour
sectors, the steering round other humans, giving way and the waypoint queues.

How it works, in a paragraph: a move action asks for a route only when the straight line to its point is not walkable
on the path polygons; A\* over the level's route nodes gives one, which the follower walks waypoint by waypoint,
skipping what it can see past, climbing and jumping on the links that say so. Each update the steering may bend the
walk round the human most in the way, and the corner speed slows a runner before a turn too tight for his gait.

What this page is not: the brain and its goals are on [AI humans](ai/index.md); the human's own locomotion, clips and
speeds on [Characters](characters-locomotion.md#ai-locomotion); the level's path data on [Level
loading](level-loading.md#path-data); holes, waypoint claims and jump legs on [AI pathing](ai-pathing.md).

## Map

| Behaviour | Function | Section |
| --- | --- | --- |
| A gait's speed, the speed control | `0x0028aac0` `Brain_SetMoveGait`, `0x00243848` `Human_UpdateControl` | [Gaits and speeds](#ai-gaits) |
| The turn limit | `0x002213d8` `Human_MaxTurn` | [Turning](#ai-turn) |
| Moving to a point | `0x002fb9e8` `MoveAction_Init`, `0x002fc420` `MoveAction_Start`, `0x002fc5c0` `MoveAction_Update` | [The move action](#move-action) |
| Braking for corners | `0x002fc158` `MoveAction_CornerSpeed`, `0x002fcd90` `Move_CornerSpeedLimit` | [The corner speed](#corner-speed) |
| The fight's footwork | `0x002fcf50` `MoveToHumanAction_Init` | [MoveMelee](#move-melee) |
| Asking for a route, A\* and building it | `0x0029a8c0` `Route_Request`, `0x00251a70` `Route_AStar`, `0x002513a8` `Route_Build` | [Path planning](#path-planning) |
| The walkable line | `0x0024fbf8` `Nav_IsWalkableLine` | [Path planning](#path-planning) |
| Following a route | `0x0029aa88` `Route_Follow` | [Following a route](#route-follow) |
| Who stands round a human | `0x0029e5d8` `Sectors_Update` | [Neighbour sectors](#neighbour-sectors) |
| Steering round humans | `0x00289138` `Human_SteerAroundHumans` | [Steering](#steering) |
| Stepping aside | `0x0028a248` `Brain_PushAside`, `0x00289ed0` `Brain_GiveWayTo` | [Giving way](#giving-way) |
| Queues at choke edges | `0x00299778` | [Waypoint queues](#queues) |

The entry points are the move actions' Start and Update, which `Brain_RunActions` calls
([AI humans](ai/index.md#update-goals)), and `Human_UpdateControl`, the human's control. Confirmed (code) at
`0x0028fe28` and `0x00243848`.

### The path search's helpers {#path-search-code}

`0x002510a8`-`0x002535c0` (inferred from where the rows lie; each row is graded): the request slots, the node lists,
the open heap and the closed list that `Route_AStar` uses ([Path planning](#path-planning)).

| Address | Name | What it does | Evidence |
| --- | --- | --- | --- |
| `0x002510a8` | `NavNode_IsLinkBlocked` | Whether a node's link list holds a link to the given node with a negative cost (a blocked edge). | confirmed (code) |
| `0x00251188` | `PathRequests_Clear` | Clears the 32 path-request slots (0x110 bytes each, at 0x006cc340 downward). | confirmed (code) |
| `0x002516d0` | `PathNode_SetIndex` | Stores a node pointer as its index (offset from the node array 0x006ca21c / 32) at slot i of a list. | confirmed (code) |
| `0x002516f0` | `PathNode_GetAt` | The node pointer at slot i of a list (the node array 0x006ca21c + index x 32). | confirmed (code) |
| `0x00251710` | `Ptr_Set` | Writes a word: a one-line setter. | confirmed (code) |
| `0x00251718` | `PathNode_IsEdgeBlocked` | Whether the edge between list slots i and i+1 is blocked (NavNode_IsLinkBlocked). | confirmed (code) |
| `0x00251768` | `PathNodes_ResetParents` | Sets every path node's parent (+0x1c) to none (0xffff) before a search. | confirmed (code) |
| `0x00251820` | `Path_DistanceCost` | The A* cost of a distance: length x 16, as a u16. | confirmed (code) |
| `0x00251a00` | `PathNodes_ClearOpenMarks` | Clears the +0x18 mark of every node on the open list after a search. | confirmed (code) |
| `0x00253068` | `PathSearch_ResetCount` | Global 0x005105b0 = 0. | confirmed (code) |
| `0x00253118` | `PathSearch_InitLists` | Static initialiser: the open heap, the closed list and two small lists of the path search. | confirmed (code) |
| `0x00253170` | `PathSearch_StaticInit` | Calls PathSearch_InitLists(1, 0xffff). | confirmed (code) |
| `0x00253190` | `PathHeap_Construct` | Constructs the open heap (count 0). | confirmed (code) |
| `0x002531b8` | `PathHeap_Clear` | Count = 0. | confirmed (code) |
| `0x002531c0` | `PathHeap_Push` | Pushes a node on the binary min-heap keyed by the node's cost (+0x16), at most 1000. | confirmed (code) |
| `0x00253268` | `PathHeap_PopMin` | Removes and returns the cheapest node of the heap. | confirmed (code) |
| `0x00253350` | `PathHeap_Find` | The heap position of a node, or 0xffff. | confirmed (code) |
| `0x00253398` | `PathHeap_IsEmpty` | Count is 0. | confirmed (code) |
| `0x002533b8` | `PathHeap_SiftUp` | Moves a node whose cost dropped up the heap. | confirmed (code) |
| `0x00253480` | `PathList_Construct` | Constructs the closed list. | confirmed (code) |
| `0x002534a8` | `PathList_Get` | Entry i of the closed list. | confirmed (code) |
| `0x002534c0` | `PathList_Clear` | Count (+6000) = 0, last (+0x1772) = -1. | confirmed (code) |
| `0x002534d0` | `PathList_Add` | Appends a node to the closed list, at most 3000. | confirmed (code) |
| `0x00253528` | `PathList_Count` | The closed list's count. | confirmed (code) |
| `0x00253538` | `PathPair_Construct` | Constructs a three-short record (zeroed). | confirmed (code) |
| `0x00253560` | `PathPair_Clear` | Zeroes the three shorts. | confirmed (code) |
| `0x00253598` | `PathCursor_Construct` | Constructs a two-short record (zeroed). | confirmed (code) |
| `0x002535c0` | `PathCursor_Clear` | Zeroes the two shorts. | confirmed (code) |

## Data

| Field | Meaning | Evidence |
| --- | --- | --- |
| brain `+0x110` | the heading to move along, written by the move actions (`MoveAction_Update` `0x002fc5c0`) | confirmed (code) |
| brain `+0x114` | the speed asked for, through `Brain_SetMoveSpeed` (`0x0028ab28`); `Brain_SetMoveGait(brain, 0)` (`0x0028aac0`) stops | confirmed (code) |
| brain `+0x90` / `+0x118` | the point aimed at and its radius (`MoveAction_Update` `0x002fc5c0`) | confirmed (code) |
| brain `+0xa0` | the steering state ([Steering](#steering)) | confirmed (code) |
| brain `+0xe0` | the route state ([Following a route](#route-follow)) | confirmed (code) |
| brain `+0x284` | why the last move failed: 1 no polygon or route, 2 or 4 an edge, 3 stuck (`MoveAction_CheckStuck` `0x002fc330`) | confirmed (code) |

The human's control (`Human_UpdateControl` `0x00243848`) moves him from those fields: speeds, turn limits, start and
turn clips are on [Characters](characters-locomotion.md#ai-locomotion). Confirmed (code) at `0x00243848`. The sector
record is under [Neighbour sectors](#neighbour-sectors).

## Behaviour

### Gaits and speeds {#ai-gaits}

An AI never writes a stick: a goal or action sets the brain's move speed `+0x114`, usually from a **gait**, and the
human's control turns that into velocity ([Turning](#ai-turn), below for the speed). Confirmed (code) at the
addresses cited.

- `Brain_SetMoveGait(brain, gait)` (`0x0028aac0`): speed = `Human_SpeedForGait(human, gait)`, 0 for gait 0;
  `Brain_SetMoveSpeed` (`0x0028ab28`) stores any speed directly (FollowFormation, DevilRun, RunCarrot set speeds
  between gaits).
- `Human_SpeedForGait` (`0x0022ae40`, jump table `0x0055bec0`) reads the human's anim record (`+0xd4`) speeds
  ([Speed classes](characters-classes.md#speed-classes)) without the `+0x3a4` multiplier; a human with no anim record
  gets 0.
- `Human_GaitForSpeed` (`0x00221760`) maps back: 5 at or above the sprint speed, 4 at or above the run, 3 the jog, 2
  the walk, else 0. The move action and the steering use it to tell standing from moving.

| Gait | Name | Record field | Rembrandt (m/s) |
| --- | --- | --- | --- |
| 0 | stand | - | 0 |
| 1 | sneak walk | `+0x16c` | 1.585 |
| 2 | walk | `+0x170` | 1.629 |
| 3 | jog | `+0x174` | 4.857 |
| 4 | run | `+0x178` | 7.801 |
| 5 | sprint | `+0x17c` | 10.245 |
| (stance) | fight-stance walk | `+0x164` | 3.429 (clip 380; 372 for an AI with turn boost ≤ 0, [brain bytes](ai-gangs.md#brain-boosts)) |

The speeds are each class's own clip speeds; Rembrandt's were read at run time ([Characters](characters/index.md)). What
a civilian's move looked like in a run: [How this was checked](#runtime-civilian-move).

**The gait each goal asks for** (the gait argument of its move actions; confirmed (code) at each Process):

| Gait | Goals |
| --- | --- |
| the script's argument | MoveToFlag (1), MoveToFlagNetFlag (3), MoveToUseFlag (4), MoveToPosition (5), MoveToHuman (6), TravelPath (`0x38`), Wander (`0x3a`), DestroyItem, DestroyCar, Patrol (`0x73`) |
| 2 (walk) | pedestrians and their flags (`0x69`, PedFlag, AreaWalker, Hooker, Peddler), StandIdle, Mark, Scout, PathScout, Backoff, Ring, StandGround, Confront, CopPatrol, CopInteract, CopperGuardArrested, BigThrower's hold, the walk back of HoldPosition |
| 3 (jog) | ChaseSupport (3 m), GetItem within 3 m of the object, BigThrower, StationaryShooter's return, Hide near the leader |
| 4 (run) | EngageEnemy, [GoalRiot](ai-scripting.md#riot), Investigate, Respond, RiotCop, Tag, GrabTarget, Mace, Grabber, BigDefender, LeftTurf (back into the turf), FollowAndAttack / FollowAndDefend beyond reach, the Melee goal's GetItem |
| 5 (sprint) | Scatter, RunFromTrain, CallGang, Hide away from the leader; EngageEnemy after a running target while stamina is above 50 % ([Sight](ai-fights.md#sight)) |
| chosen | Shadow: the leader's gait (2 at first, 3 beyond 50 m); AvoidEnemies: 5, or 4 below 50 % power, or the goal's own; FollowFormation and FollowObject: a speed between walk and 1.25 × sprint ([follow](ai-gangs.md#warrior-follow)); Spectate: 2, or 4 when the watched man runs |

**Speed control** (`Human_UpdateControl` `0x00243848`, the non-pad branch), each update, with `v*` = brain `+0x114`:

1. `Brain_UpdateGait`; a gait change rebuilds the human's move anims.
2. The wanted speed `w`: wounded and `v*` > 0.1 → the walk speed; in the fight stance and `v*` > 0.1 → the stance
   walk (`+0x164`), else 0; otherwise `v*`, at most 25 m/s. Running faster than the run speed with a held object of
   kind 4 or 6 **drops it**, except an object of type class 6 whose `+0x5a` is 0.
3. **Starting** (current speed 0, `w` > 0): unless the anim set's kind is 3 or 7 or its `+0x18` is 4, the human's
   action becomes 6 (a run start) when `w` ≥ the run speed, 8 instead with the start boost `+0x0c` above 0, or 5
   (the walk start) when `w` is exactly the walk speed; the first update's speed is min(`w`, 2 m/s).
4. **Accelerating**: + 8 m/s² × the step (0.267 m/s per update at 30 Hz), or + 32 m/s² (1.067 m/s per update) while
   more than 2 m/s short, never past `w`.
5. **Slowing**: − 32 m/s² (1.067 m/s per update) down to `w`. Diego and Vargas (classes `0x77`, `0x78`) running or
   sprinting with `w` = 0 stop at once with action 9 (a stop clip).
6. **Far away** (detail level `+0x333` 2 or more, [The enemy scan](ai-fights.md#enemy-scan)) and no held flag of `0x310c0880`:
   velocity = `w` along brain `+0x110`, and the heading is **set** to `+0x110` at once (no turn limit, no clips).
7. Otherwise the turn ([Turning](#ai-turn)). **Stopped** (`w` = 0): when the heading error is above 15° and no
   flag is held, a turn on the spot starts (`Human_StartTurnOnSpot`, the clip is [Human](characters/index.md)'s); within
   15° nothing turns. A rear grabber turns at twice the limit and walks.

### Turning {#ai-turn}

Confirmed (code) at the cited addresses unless a line says otherwise.

A human with no pad (per-player `+0x1b` = 0) is moved by `Human_UpdateControl` (`0x00243848`, the default control
`Human_SetUpdateControl` `0x00227c48` installs), not by the stick code (`Human_PlayerLocomotion` `0x00240e38`). Each
update it turns the human's heading toward brain `+0x110` by at most `Human_MaxTurn` (`0x002213d8`), **linearly**:
the eased turn of `CfgTurnRate` (`0x00510308`-`0x00510310`) is read only on the pad path, in the air and while
grabbing, so it does not apply to the AI. While moving faster than a jog, a large heading change may instead start a
turn clip (`0x0025c5b8`, [Human](characters/index.md)); the switch `0x005104e8` is 1. Confirmed (code).

`Human_MaxTurn` picks one word of a pair at `0x005101b0` ([Movement
constants](characters-locomotion.md#movement-constants)): the player's word for a pad human whose brain is not dead, the
**AI word** otherwise. In order:

| State | Pair | AI word per update | Boost applies |
| --- | --- | --- | --- |
| turn-limited (two human flags) | fixed | 4° or 6° (both kinds) | no |
| wounded | `0x005101b0` × 0.25 | 0.375° | no |
| grabbing, blocking or ducking | `0x005101b0` | 1.5° | no |
| sprinting (gait 5) | `0x005101b8` | 2.5° | yes |
| running (gait 4) | `0x005101c0` | 4° | yes |
| jogging (gait 3) | `0x005101c8` | 6° | yes |
| fight stance | `0x005101d8` (AI word `0x005101dc`) | 24° | no |
| held flags `0x1000080` | `0x005101b8` × 0.25 | 0.625° | no |
| otherwise (walk, stand) | `0x005101d0` | 12° | yes |

"Boost applies": the gait rows go through `Human_GetTurnRateForGait` (`0x002212d0`), which multiplies the AI word by
the [turn boost](ai-gangs.md#brain-boosts) `+0x0b` (× (b + 1), or ÷ (1 − b) when negative); the other rows do not. At 30
Hz a walking AI turns 360°/s, a running one 120°/s, unboosted. Confirmed (code); the AI words are `.data` values that
`CfgSetTurnRates` does not change: it writes only each pair's first (player) word, so its sixth argument is the
player's stance turn (`0x005101d8`), and an AI's is always `0x005101dc`'s 24°
([Characters](characters-locomotion.md#ai-locomotion)). The rows are tested top down, so a wounded AI turns 0.375° per
update even in a fight stance.

### The move action {#move-action}

Confirmed (code) at the cited addresses unless a line says otherwise.

Vtable `0x00542f20`, confirmed (code) at the addresses cited. `MoveAction_Init` (`0x002fb9e8`) takes the radius, the
point, the gait (its speed goes to `+0x40`), an option bit, a start delay, an object to face (`+0x3c`, 0 for none) and
a "flag kind `0x12`" bit.

- **Start** (`0x002fc420`; Ghidra has no function there): done (2) when `0x00223b70` holds or the human is within
  0.1 m. Otherwise it resets the avoidance state (`0x002890a8`), writes the point and radius to brain `+0x90` /
  `+0x118` and asks for a route ([Path planning](#path-planning)): none needed → it steers straight at the point;
  none possible → done (2).
- **Update** (`0x002fc5c0`), each update:
    1. Done when `0x00223b70` holds or the abort bit is set; wait while the human is busy or an avoidance wait runs.
    2. Every 30 updates (offset by the human's index), with a route: when the final point is in sight
       (`0x002221e0`), drop the route and go straight.
    3. With a route: done within the radius; aim at the route's current waypoint ([Following](#route-follow)).
    4. **Dynamic obstacles** (`0x00414188`, 4 records of `0x150` at `0x006f3a10`): a blocked segment → speed 0 and
       a 1000 ms wait.
    5. Every 31 updates (counter `+0x4d`) the **current aim** (the route's waypoint, or the destination without a
       route) must still pass `Human_CanWalkStraightTo` (`0x002221e0`), else done (2) with `+0x284` left at 0, so the
       goal plans again. Done (2) when the aim is within 1 m in plan, more than 1.5 m away in 3D, the human is not
       airborne (`0x00227f90`) and the direction to the aim lies within 20° of straight up or down (a point on a
       floor above or below). Confirmed (code) at `0x002fc854`-`0x002fc984`.
    6. **Steering** round other humans ([below](#steering)) may replace the aim by a detour point (radius 0.3).
       Steering is not reached on every update; see "The speed and the legs" below.
    7. Heading = the direction to the aim, or to the object `+0x3c` when set; write `+0x90`, `+0x118` and `+0x110`.
    8. **Speed**: with an object to face, the gait's speed. Otherwise turn on the spot (speed 0) while stopped and
       more than 30° off; else the **corner speed** ([below](#corner-speed)): `+0x0c` while the squared distance to
       the aim is at least the braking distance² `+0x48`, else `+0x44`, never above the gait's speed.
    9. **Stuck** (`MoveAction_CheckStuck` `0x002fc330`): while the asked speed is above 0 a counter (`+0x4e`) counts
       updates (speed 0 resets it); on the 61st, less than 0.2 m covered since the saved point, measured in **3D**
       (`Vec_DistSq`, height included), → brain `+0x284` = 3, done; else the point is saved again and the count
       restarts. A climb up a slope counts its height. Confirmed (code). An AI walking a heap too steep for floor
       is not braked by its wall slides and covers about 1.1 m per 60 updates there
       ([Characters](characters-ground.md#slopes)), well clear of the test.
- **The speed and the legs** (confirmed (code) at `0x002fc778`-`0x002fc7a8` and `0x002fc988`-`0x002fc998`):
    - **Where the speed comes from.** Just before the route step, the update takes its speed: the steering override
      (`+0x34`) while its count `+0x32` is non-zero, else the action's own `+0x40`. That one value goes by pointer to
      `Route_Follow`, which may change it, then to the steering (step 6), and as the cap to the corner speed
      (step 8).
    - **When the override's count drops.** Only at the start of the steering call. An update that returns before
      step 6 does not use one up.
    - **Route_Follow's result.** With a route, any result but 1 ends the update there, before the steering, and is
      the action's result. It returns:
        - 0 while held at a claimed node within 2 m ([Steering](#steering) step 15);
        - 0 on each update of a climb leg (`Route_ClimbLeg`: trying, or once the climb starts), and 2 after 31
          failures;
        - 0 or 2 for a jump or drop leg (`Route_StartJumpLeg`);
        - 0 for a charge (`Route_SmashLeg`);
        - 2 for a refused link;
        - 0 when `Route_TryClimbNear` starts an early climb.
    - So **steering never runs on climb, jump or charge legs**, nor while held at a node. It runs on walked legs
      (kinds 1, 2 and `0x10`) and on the walk up to a climb. Once a climb has started (`+0x12` = 0), the climb itself
      holds the human (step 1's busy test, inferred from the climb's held flags).
- Brain `+0x284` says why a move failed: 1 no polygon or no route, 2 or 4 an edge it cannot take, 3 stuck.
- **Nothing keeps a move going between actions** (confirmed (code)). `Brain_UpdateGoals` (`0x0028fbb0`) starts
  every think with `Brain_StopMove` (`0x0028ac18`): speed `+0x114` 0 (`Brain_SetMoveGait(brain, 0)`) and heading
  `+0x110` = the human's facing; only a move action's Update (step 7 above) writes `+0x90`, `+0x110`, `+0x118` and
  the speed back, each update. **Abort** (`0x002fc560`) sets the abort bit, ends the avoidance (`0x00289108`) and
  frees the route (`0x0029aa20`); it writes none of the move fields, and **destroy** (vtable `+0x24`, `0x004eef40`)
  is empty. So when a move is replaced (by `MoveToFlagGoal_Resume` (`0x002da550`), which clears the actions and then
  calls `Human_DropTarget` (`0x00226f70`), which only clears the target) the human is asked to stand for every think in
  which the new action is still counting its start delay: `Action_Update` (`0x002f9e48`) takes the time since the
  brain's previous think (`+0x30`) off the delay, the first time too, and returns before the class's Update while
  any is left. `GoalMoveToFlag`'s delay is `Random_IntRange(0, 250)` ms, so a draw within one update (about 33 ms)
  starts the move in the same think with no gap, and a longer one leaves up to 7 thinks at speed 0; the control
  slows a walk to rest in two updates and restarts it at once at the walking speed
  ([Characters](characters-locomotion.md#ai-locomotion)).

### The corner speed {#corner-speed}

How fast a routed AI may take the next corners. Confirmed (code) at the addresses cited; not measured.

- **When** (the move action's speed step): recomputed when the counter `+0x4c`, which counts down each update, runs
  past 0, or when the aim has moved more than 0.07 m (squared 0.005) from the aim saved at `+0x20` at the last
  recompute. After a recompute the counter is 10 when the first corner's speed is above 0, else 0, and the aim is
  saved. So about every 11 updates while moving, and at once when the waypoint changes.
- **The points** (`MoveAction_CollectPoints` `0x002fbd18`, at most 3): the human's position; the steering's detour
  point when one is running (brain `+0xc4`); then the route's waypoints from the current one, **claiming each**
  ([Waypoint claims](ai-pathing.md#route-claims)): a waypoint entered by a kind-4 or `0x80` link stops the list before
  it, one entered by a link whose flags are exactly `0x10` or `0x40` is the last one listed; then the destination when
  there is room.
- **The two corners** (`MoveAction_CornerSpeed` `0x002fc158`), with *v* the human's speed (`+0x1ac`) and *c* the
  move's speed cap:
    - corner 1 is points 0 → 1: when they are more than 0.35 m apart (squared 0.1225), `+0x0c` =
      `MoveAction_TrialSpeed(v, c, points 0 and 1)`, else `+0x0c` = *c*;
    - corner 2 is points 1 → 2 (only with 3 points, and when more than 0.35 m apart): `+0x44` =
      `MoveAction_TrialSpeed(v, +0x0c, points 1 and 2)`, else *c*;
    - **the braking distance**: when `+0x44` < `+0x0c`, with *t* = (`+0x0c` − `+0x44`) / 32 (the time to shed the
      difference at 32 m/s², the AI's braking rate), *d* = `+0x0c` × *t* − 16 *t*², and `+0x48` = *d*². Otherwise
      `+0x48` = 0 (the second corner's speed is never used).
- **`MoveAction_TrialSpeed(v, trial, from, to)`** (`0x002fbef0`):
    1. the human's right vector (his facing crossed with up, `0x00511740`), and
       `Move_CornerSpeedLimit` (`0x002fcd90`): the radius of the circle tangent to the facing at *from* through *to*
       (`Math_CircleRadius2D`), the speed whose per-update turn at that radius is the gait's turn step
       (2*R* sin(ω/2) × 30), stepping the gait down while a lower gait allows as much; the trial is the smaller of
       that and *trial*, but at least the walking speed;
    2. sub-steps per output point *k* by the current speed *v*: 4 above 7 m/s, 5 above 5, 6 above 3, else 7; times
       (2 × detail + 1); the output points number 10 − detail (the detail level `+0x333`);
    3. `Human_SimulateMove` (`0x0022aae8`) plays the walk toward *to* one update at a time: the speed moves toward the
       trial (−32 m/s² × 1/30 down; +8 m/s² × 1/30 up, +24 more while over 2 m/s short; from rest it starts at
       min(trial, 2)), the heading turns toward *to* by at most the gait's turn step (`Human_GetTurnRateForGait`,
       boost included), and the human moves speed/30 along it; it records a point every *k* sub-steps and stops early
       once the heading is within 0.005 rad of the direction to *to* or *to* is within one step;
    4. each recorded point must have an area and a clear line to the next (`Nav_FindArea`, `Nav_LineClearWithin`
       `0x0024f718`); a failure lowers the trial by 1 + 0.75 × detail and simulates again, until it is at or below
       the walking speed, which is then returned; the first trial that passes is returned.

So a running AI brakes for a tight corner by the time the arc would leave the path polygons, and starts braking for the
second corner at the distance a 32 m/s² stop needs.

### The move-to-human action (MoveMelee) {#move-melee}

Confirmed (code) at the cited addresses unless a line says otherwise.

Type 2, `MoveMelee` (vtable `0x005431e0`), made by `MoveToHumanAction_Init(near, far, action, brain, human, delay,
limit)` (`0x002fcf50`): the fight's footwork, which keeps a distance band from one human. The fight goal's approach,
[the reposition](ai-fights.md#fight-reposition), Spectate and Backoff use it. Confirmed (code) at the addresses cited.

Fields: `+0x0c` the human's handle, `+0x10` / `+0x14` near² / far², `+0x18` the side counter, `+0x1c` the radial
counter, `+0x20` the time limit (made absolute at Start), `+0x24` "no stance" (class `+0x11b` 6 or 7,
`Brain_IsKind6Or7` `0x002fd128`), `+0x25` the saved turn boost.

- **Start** (`0x002fcff0`): the limit becomes now + limit; a "no stance" human leaves the fight stance; the turn
  boost is saved. **Abort** (`0x002fd068`, never refused): a "no stance" human turns to face the human; the turn
  boost is restored.
- **Update** (`0x002fd4e8`), each update, with `d²` the squared distance:
    1. Done (2) while the mover is in a standing reaction, or when the human is no longer up.
    2. With the radial counter at 0 and the limit not passed: `d²` < near² → counter −10 (back off); `d²` > far² →
       +10 (close in), and when also within the mover's far melee range (`+0x140`) the turn boost is raised by one
       (with conditions on the two facings, the human's state and held objects).
    3. With the side counter at 0 and the limit not passed, the side (`MoveMeleeAction_PickSide` `0x002fd158`): 2 →
       side counter +10 (circle one way), 6 → −10 (the other way), both clearing the radial counter; 8 → none.
    4. The move direction: radial counter > 0 → toward the human, gait 4 (run; 2 for "no stance"); < 0 → away
       from him, gait 2; each update the counter steps one toward 0. A side counter adds ±1 × the mover's right
       vector (gait at least 2) and steps toward 0 likewise.
    5. **Done** when `d²` lies in the band, the side counter is 0 and |radial counter| < 6. After the time limit,
       done once both counters are 0.
    6. Brain `+0x110` = the heading of the move for a "no stance" human; otherwise the heading **to the human**
       (confirmed (code), the store at `0x002fd9b4`), so he turns to face him at the stance rate while the stance
       walk strafes him along the move. The aim point `+0x90` = his position + 2 × the
       move direction, radius 0; brain `+0x11c` (strafe) = not "no stance"; the gait goes to `Brain_SetMoveGait`.
- **The side** (`0x002fd158`, from the mover's [sector record](#neighbour-sectors), at most 1 s old): keep circling
  while the sector the mover is heading into is free; else prefer whichever of sectors 2 and 6 (beside the human) is
  free and less crowded (`Sectors_GetCost`: flags + 2 × humans); with both free, the side by the human's flag
  `0x10000`. When the two sides cost the same: straight in (8), unless the human is grabbed from the rear or grabbing
  from the rear; then, when the human is a threat, circle toward his back (sector 4, or 0 for a rear grab), raising
  the turn boost by one when the mover is one of his active attackers.

So a waiting attacker backs off over 10 updates when too close, runs in over 10 when too far, and circles 10 updates
at a time to a free side, facing his man.

#### The callers' bands {#move-melee-callers}

Every caller passes its own near and far distance and time limit. Confirmed (code) at the cited callers, which are
all among `MoveToHumanAction_Init`'s 31 callers; `d` is the distance to the human, *near* and *far* the mover's melee
ranges (brain `+0x13c`, `+0x140`), *r* the human's capsule radius, *reach* the attack kind's reach.

| Caller | Band (near to far) | Limit | In Coney |
| --- | --- | --- | --- |
| `FightGoal_TryGrab` `0x002b3360`, the grab's step in beside a man held from behind; and the heavy object's step into the kind's reach | 2*r* to max(*reach*, 2*r* + 0.1 m) | 1500 ms | the step in is ported; the heavy object's rules are not built |
| `FightGoal_TryGrab`, a strike on a downed man (kinds 12, 13) that a friend holds down | 0.6 × *near* to that + 1 m | 1500 ms | not built |
| `FollowPlayerGoal_Process` `0x002de7c0`, fight mode, the target within the range (in 3D: the squared distance against the range squared, `0x002deb68`) | range + 0.5 m to range + 1 m (a back-off) | 3000 ms | ported ([fight mode](ai-gangs.md#warrior-follow)) |
| `FollowAndAttackGoal_Process` `0x002bc198`, unarmed: a target that cannot be chased, after a failed move, or a chasable one while brain flag `+0x2d3` is clear (set on a new target, or once more than five of these updates came after a failed move or with the target on fire; this band clears it); out of sight or 30 % of the time | *d* + 5 m to *d* + 6 m (a back-off) | 3000 ms | a plain move to 0.9 × *far*; the other 70 % shuffle (`ShuffleAction`, 2000 ms) is not built |
| `FollowAndAttackGoal_Process`, armed (a throwable or a kind 4 or 6 object in hand), out of sight, the target not chasable | *d* + 5 to *d* + 6 m when he stands higher, else *near* to *far* | 2000 ms | not built |
| `BigBrawlerGoal_Process` `0x002e8f78`, engage: the man he was after has his actions blocked | *near* to *near* + 1 m, then sound 15 (`PlaySoundAction`) and a 1000 ms wait | 2000 ms | a plain move to *near*, 1000 ms |
| `BigBrawlerGoal_Process`, fight: out of the kind's reach | 2*r* to max(*reach*, 2*r* + 0.1 m) | 1000 ms | a plain move to the far end |
| `BigBrawlerGoal_Process`, fight: the attack check refuses | 2*r* to 0.95 × *near* | 1000 ms | not built |
| `MeleeGoal_ProcessTarget` `0x002ae2e8`, turf and may approach, beyond 1.1 × *far*, the chase refused | 2 × *far* to that + 1 m, then a 100 ms wait | 4000 ms | not built (Coney always allows the chase) |
| `MeleeGoal_ProcessTarget`, armed, out of sight, the target not chasable | *d* + 5 to *d* + 6 m when he stands higher, else *near* to *far* | 2000 ms | not built |
| `Melee_Reposition` `0x002ae028`, mode 1 (out of sight, or by the draw) | as the line above (the higher test only out of sight) | 2000 ms | not built: Coney's Melee runs a plain move to 0.9 × *far* when it may not approach, where the original picks up a weapon, throws, or repositions |
| `Melee_Reposition`, mode 2 | *d* + goal `+0x14` to that + 1 m, `+0x14` then raised by 10 | 3000 ms | not built |

`ConfrontGoal_Process` (`0x002e4388`, the goal type `0x3c` that `TacticConfront` gives) and `HoldFlagGoal_Process`
(`0x002b98f0`) are not among the callers: the confront goal walks its leader to the other gang's leader (a move action,
gait 2) and keeps its members in his formation, and the hold-flag goal pushes a fight goal (1000 ms) on the best enemy
it can walk to in a straight line, else goes back to the flag. Coney's confront goal and hold-flag goal, which close on
their target with the plain move, stand in for both.

### Path planning {#path-planning}

Confirmed (code) at the cited addresses unless a line says otherwise.

The route request (`0x0029a8c0`), with its state at brain `+0xe0` (`+0x04` the route, `+0x08` the waypoint radius,
`+0x0c` a state, `+0x10` the waypoint index, `+0x14` an edge mask). Confirmed (code). It plans over the level's
[path data](level-loading.md#path-data): the **polygons** are the walkable areas, the **C records** the graph's
**nodes** and the **D records** its **edges**. A D record on node N naming node M is the step **M → N** (A\* expands
from the destination, and the follower reads the link from the waypoint before on the waypoint's own records,
`0x00251070`); inferred from both readers. Most links come in pairs, but a jump down is one-way (`level99`: node 184
on the ground holds a kind-4 link from 395 on a roof 4 m up, and 395 none back).

**The edge mask** (`u16` route state `+0x14`, brain `+0xf4`) is **`0xff`** for every human: the route state's
initialiser (`0x0029a388`) sets it, nothing in the move action or `GoalMoveToFlag` changes it, and the goals that do
change it put `0xff` back in their End. So a scripted move admits every link kind on the disc (1, 2, 4, 8, `0x10`,
`0x80`); only `0x100` is outside it. Confirmed (code) at the writers. The other writers: `0x13` in the Start of the
goals at `0x002aafd0` and
`0x002c1470`, `0xbf` (no `0x40`) after a failed move in `0x002ab4b8`, and `| 0x100` for a Warrior (brain type 3) in
`GoalHide`'s Start (`HideGoal_StartMask` `0x002cc908`) and, in `FollowFormationGoal_Start` (`0x002dfe30`), for a
Warrior on the levels whose level-table id (`+0x04` of the `0x84`-byte entry) is `0xe`, `0x33`, `0x34` or `0x52`.
Confirmed (code).

**Mask bit `0x100` is not a link kind.** No D record on the disc has it (the counts below), so it admits nothing. What
it does is switch off the [ClimbFilter](#path-planning) extra costs in the edge cost and the `0x80` re-search in step
5: a Warrior hiding, or following on those four levels, takes climbs at their plain distance. Confirmed (code) at
`0x00251890` and `0x002511c8`; the disc count is a check of the files.

**The link kinds on the disc** (NTSC-U, all 64 `.lev` files' path data, counts only, [a disc check](#disc-link-kinds);
"one-way" is a D
record with no record of the same kind back). The meanings are inferred from the geometry and the follower's handlers:

| Kind | Links | One-way | Length in plan | Height change along the step | Meaning |
| --- | --- | --- | --- | --- | --- |
| 1 | 238,422 | almost none | median 3.3 m | ±9.4 m at most, median 0 | walked |
| 2 | 2,126 | 64 | median 0.64 m | −1.5 to +3.2 m | walked (a short joint, often between two areas; no code treats it apart from 1) |
| 4 | 5,890 | 5,372 | median 0.8 m, at most 15.9 m | 91 % go down, median −1.6 m | jump or drop ([Jump legs](#route-jump)) |
| 8 | 982 | none | always 1.0 m | always 0 | climb over a fence or wall: a pair of nodes 1 m apart, one each side |
| `0x10` | 746 | none | always 1.4 m | always 0 | a door; every one has the avoid bit set in the file |
| `0x80` | 4,730 | all | always 0.8 m | median +1.4 m | climb up onto a ledge; its way back is a kind-4 drop |

No link on the disc has `0x40` or `0x100`; the charge kind `0x40` is given at run time by a breakable door or pane
([Objects](objects.md#nav-links)). Polygon `s16 +0x02` (summed into the area's first path at load) is non-zero in
1,257 of the 1,754 areas, 1,251 of which own route nodes; 60 areas own nodes but have 0 there, so a request between
two areas refuses them (inferred from the request's test: "on the graph").

1. Find the human's polygon (`Human_GetNavPolygon` `0x00247958`, cached at human `+0x1b4` with its point at `+0x2b0`;
   fallbacks `0x002505b0`, `0x0024e218`; see [A point in a hole](ai-pathing.md#path-holes)). None → `+0x284` = 1, fail.
2. **Straight line first**: when the walkable-line test (`0x0024fbf8`, below) passes from the human's position
   (`+0x2b0`, at its own height) to the point with the mask 0, no route is made and the action steers straight
   (`0x0029a8c0`, the route request). Confirmed (code).
   The destination's area is then `Nav_FindArea` (`0x00250708`) of the point itself, with **no fallback**: none →
   `+0x284` = 1 and the request returns 2 (the move action ends at once).
3. Otherwise both ends must be in one polygon, or both polygons must be on the graph (polygon `s16 +0x02` ≠ 0;
   inferred from the request's test). Each end's node is the nearest of its polygon's nodes (the A record's count and
   first index)
   that it reaches in a straight line (`0x00251150` → `0x00250e98`, `0x0024f290`), trying up to 30 by distance.
4. **A\*** (`Route_AStar` `0x00251a70`), from the destination's node to the start's, so the parent links read in
   walking order. Confirmed (code):
    - **Before**: every node's parent (C `+0x1c`) is set to none (`0xffff`, `PathNodes_ResetParents`); the open heap
      and the closed list are emptied. The first node gets g 0, h, f = h and no parent.
    - **The open list** is a binary min-heap of node indices keyed on f (C `+0x16`), at most **1000** entries
      (`PathHeap_Push`; a sift-up moves a parent down only while the new f is strictly smaller, so equal f keep the
      older entry above). **The closed list** holds at most **3000** nodes (`PathList_Add`). Either one full ends
      the search as a failure.
    - **A step**: pop the lowest f, append it to the closed list, save its g and write `0xfabc` into its g (that
      value marks "closed"). If it is the start's node, the search is over. Otherwise, for each of its D records in
      file order, skip the neighbour when its g reads `0xfabc` (closed), when the record's flags (low 16 bits of the
      word) share nothing with the mask, or when the new g (below) is **65000 or more** (`0x005105a4`; the cap is on
      the running total, not on the edge). A neighbour already on the heap with a g no larger than the new g is
      skipped too. Otherwise its g, parent and h (`Nav_Heuristic` `0x002517b0`) are written, f = g + h, and it is
      sifted up (already on the heap) or pushed (a node off the heap is pushed whatever its old g says).
    - **Costs** are `u16` in 1/16 m. A distance is the **3D** distance between the two nodes' positions × 16,
      truncated to an integer (the heuristic too).
    - **The new g** (`Nav_EdgeCost` `0x00251890`) = the expanded node's g + the step's cost, saturating at `0xffff`
      (so a saturated total is always over the cap). The step's cost, in this order:
        1. *c* = 3D distance × 16 (truncated);
        2. only while `0x0051059c` = 1 (the script's `ClimbFilter(on)`, `Climb_SetFilter` `0x002511b8`) and the mask
           lacks `0x100`, **one** of: + 200 when the record's flags have 8; else + 320 when they have `0x80`;
           else + 80 when they have 4, unless they also have `0x40` and the avoid bit is set (then nothing);
        3. add 1600 when the record's avoid bit (bit 31) is set;
        4. add 40 × *u* − 8 when *u*, the use count (C `+0x1f`) of the **expanded** node, is not 0 (nothing when it is
           0). The expanded node is the one the step enters in walking order (the record lives on it), so this
           spreads AIs over parallel routes.

      Each addition wraps at 16 bits; only the final sum with g saturates.
    - **The end**: the search fails on an empty heap. When it reaches the start's node, that node's g is put back, and
      the chain of parents is counted: a chain of **129 nodes or more fails** (a route holds at most 128 node
      indices: `0x110` bytes less the count and the three words at the end). Then, success or failure, every node on
      the closed list gets g = 0 (`PathNodes_ClearOpenMarks`), the start's node included.

   "Fails at 128 nodes" is therefore the **route's length**, not the open list: a search may visit up to 3000 nodes.
5. `Route_Find` (`0x002511c8`) retries a failed search with `mask | 0x8c` only when the mask (without `0x100`) is not
   `0xff`, so never for the default mask. When `0x0051059c` ≠ 0, the (possibly widened) mask has `0x80` and lacks
   `0x100`, and the route found steps over a `0x80` link, it searches again without `0x80`, with the cap
   `0x005105a4` set for that search to the f (C `+0x16`) of the first route's first node and put back to 65000 after.
   It then keeps the second route only when its first node's g (C `+0x18`) is lower than the first route's first
   node's g. Confirmed (code). Both g values are read after the second search, and every node on a found chain was
   closed and so has g = 0 by then: the comparison is 0 < 0, and **the first route (with its `0x80` climb) is always
   kept** (inferred from the code; not seen at run time).
6. **Building** (`Route_Build` `0x002513a8`; a pool of 32 routes of `0x110` bytes at `0x006ca250`, taken from slot 31
   down; `+0x00` the count, then up to 128 `s16` node indices, `+0x104` the start's node, `+0x108` the last node,
   `+0x10c` the destination's area). Confirmed (code):
    - **Leading cut** (only when `0x005105a0` = 0; no code writes it, so always): from the start's node, move the
      route's first node along the parents while the walkable line (mask 0) from the start point to the next node
      passes; it may stop on the destination's node.
    - **Shortcuts**: from each node *a* in turn, the nodes 2, 3, 4 and 5 ahead are tried, but never the route's last
      node; the farthest of them whose D records name *a* (a link from *a* into it, of any kind and whatever the mask)
      becomes *a*'s next node. It moves on to the new next node and stops when it or the node after it is the last.
    - **Trailing cut**: while more than one node is left, drop the last node when the walkable line passes **from the
      destination point** (in the destination's area) to the node before it. The line runs from the destination,
      not toward it.
    - Each node's use count (C `+0x1f`) is raised; freeing the route (`0x00251680`) lowers it.

The polygons come in **areas**, an outline and its holes ([Path data](level-loading.md#path-data)); the human's
polygon and a node's polygon are an area's first path. **Path flag 8** (`u16` at polygon `+0x48`, bit 3) takes a
polygon out of every test below, so an opened door's hole stops cutting the area. Confirmed (code) at the addresses.

- **The walkable-line test** (`0x0024fbf8`, arguments: the start's polygon, the two points, a polygon-flag mask). It
  reads no collision geometry: only the hazard spheres below and the path polygons. Confirmed (code):
    1. Refused when a **hazard sphere** blocks the segment (`0x00221f80`, below).
    2. It crosses the segment with every edge of the start area's polygons (the outline and its holes, the list from
       polygon `+0x20`) whose `u16` flags at `+0x48` have neither 8 nor any bit of the mask and whose box meets the
       segment's. The crossing is in plan (`0x0024e938`: x and y only, z is interpolated), at segment parameter t in
       [0, 1], and a crossing at exactly t = 1 is ignored. Edges come from the slab lists when the polygon has them,
       else all. It keeps the **nearest** crossing. No such polygon at all → refused.
    3. No crossing: it passes when the end point's area (`0x00250708`) is the start's.
    4. A crossing: the end point needs an area. Its polygons are crossed the same way, keeping the **farthest**
       crossing, and the line passes only when the two crossing points are within 0.02 m (dist² < 0.0004): the
       segment leaves one area where it enters the next. Any edge in between, a hole's included, refuses the line.
- **What blocks a line at a fence** is the fence's **hole** in the path polygons, not its collision: the test reads
  only the polygons (above). An opened door's hole gets flag 8 ([Objects](objects.md#nav-links)) and drops out; the
  fence's never does. A test that treats the area as the union of its polygons (a hole counted as walkable) lets the
  line through. `level99`'s fence shows it ([How this was checked](#runtime-fence)).
- **The hazard spheres** (`0x00221f80`, confirmed (code)): 64 records of `0x40` bytes at `0x0065ff50`, `+0x00` the
  centre, `+0x10` / `+0x20` its box (min / max), `+0x30` (r + 0.3)², `+0x34` (r + 0.8)², `+0x38` a word (0 from the
  only adder), `+0x3c` in use; their count is `0x00510170`, cleared at level start (`0x00217f68`). The test runs only
  when the count is non-zero and `0x0051057c` is non-zero (1 in the ELF's data; no code writes it). A sphere blocks
  the segment P → Q when its box meets the segment's box (x, y and z), the segment passes within r + 0.8 m of the
  centre in 3D (`0x00336d28`, squared distance to the nearest point of the segment), and the segment heads at it:
  (Q − P)/|Q − P| · (P − C)/|P − C| < −0.707 (within 45°). The points are tested at their own heights; there is no
  lift above the ground. `0x002198b8(r, word, centre)` adds one (and marks the route links within r of it to be
  avoided, `0x00253078` → `0x00252c90`: bit 31 of every D record whose edge passes within r + 0.3, counted so overlapping
  spheres release it only once), and `0x002199c0` removes one. The only adder is `0x003a5a90`, called by the fire
  particle types (`0x003c40a0`, and `0x003c8b28` from `0x003ca050`, [Particles](particles.md)) with r random in 0.5 to
  0.75 m: an AI's straight line refuses to run into a fire. That fires are the only source is confirmed (code) from
  the single call site; a run found none in `level99` ([How this was checked](#runtime-hazards)).
- **A node in a straight line** (`0x0024f290`, the end-node search's test): refused when a hazard sphere blocks it
  (`0x00221f80`) or when the segment crosses an edge of any of the area's polygons without flag 8 or the mask (0
  there).
- **A point's area** (`0x00250708`): `Nav_FindAreaCandidate` (`0x00250760`) casts one ray through the world's
  collision (`WorldManager_RayCast`, `*0x005147c4`) from **0.4 m above** the point, straight down, **4 m long** (so
  it finds ground down to 3.6 m below the point). No hit, or no path data, → no area. Otherwise it walks the area
  list (`0x00510588`, then each first path's `+0x24`) and takes the first area whose first path has its `u16 +0x4a`
  equal to the hit's **area byte** (hit record `+0x2e`: the collision triangle's byte `+0x09`,
  [Collision](collision.md)), whose box widened by 0.35 m holds the point in plan, whose `s16 +0x00` (vertex count) is
  1 or more and whose flags lack 8. Then the inside test `0x0024ea60` over its polygons, skipping flags 8 and `0x10`.
  Confirmed (code). The first triangle the ray meets decides: a point on a walkway finds the walkway's byte, and a
  point under one finds the ground's unless the walkway is less than 0.4 m above it.

`0x00251d28` is a second A* search that stops at the first node beyond a distance outside a cone of
directions, skipping bit-31 edges; its one caller places spawned humans out of sight ([The search](ai-gangs.md#spawner-search)).

#### A point in a hole {#path-holes}

Confirmed (code) at the cited addresses unless a line says otherwise.

The point-in-a-hole test and its fallbacks are on [AI pathing: a point in a hole](ai-pathing.md#path-holes).

### Following a route {#route-follow}

**The route state** (brain `+0xe0`): `+0x00` the brain, `+0x04` the route, `+0x08` the waypoint radius, `+0x0c` the
state (1 jumping, 2 dropping, 3 climbing, 4 climbing a `0x80` ledge, 5 finished), `+0x10` `s8` the waypoint index,
`+0x11` "move on now", `+0x12` "the leg is new", `+0x13` the climb's failed tries, `+0x14` the edge mask, `+0x16`
"held at the node", `+0x17` the skip counter. Confirmed (code) at the readers below.

**`Route_Follow`** (`0x0029aa88`), called by the move action every update it is not busy (step 3 of
[the move action](#move-action)), in order. Confirmed (code):

1. State 5 → return 2 (the route is over). Otherwise the state is set back to **0** on every call (so a jump, drop
   or climb state lasts only until the next call after the human is free again).
2. **Skip check**: unless "move on now" is set, the skip counter counts calls; on the call where it was already 6 (the
   **7th**), `Route_SkipReachable` (`0x0029b4b8`) tests the current waypoint and, when it may be skipped, sets "move on
   now"; the counter goes back to 0.
3. **Moving on**: with "move on now" set, `Route_Advance` (`0x0029b6d8`): "the leg is new" = 1, the flags and both
   counters cleared, the index + 1, then while waypoints are left, each that `Route_SkipReachable` passes is skipped
   too; the first that is not becomes current: unless the leg into it is of kind 4, the human's claims are released
   (`Nav_ReleaseClaims`, [below](ai-pathing.md#route-claims)); the radius becomes 0.25 m; brain `+0x90` = its point,
   `+0x118` = 0.25. Past the last waypoint the route is freed (`RouteState_Release`) and `Route_Follow` returns 1 (go
   on straight to the destination).
4. **The legs**: *in* = the flags of the link from the previous waypoint to the current one (0 at index 0), *out* =
   from the current one to the next (0 at the last).
5. **Claims and busy links** (only at the detail level `+0x333` < 2): claim the current waypoint's node
   (`Nav_ClaimWaypoint`, with *out*); when it is granted, the *out* link and then the *in* link must not be busy (kind
   4: `Route_IsLinkBusy` `0x0029a3f0`; else kind `0x80`: `0x0029a6c8`; other kinds are never busy). Refused or busy →
   "held" = 1 and, when the human is within **2 m (3D)** of the waypoint's point, the aim is that point with radius
   0, the move is stopped (`Brain_StopMove`) and `Route_Follow` returns 0. Granted and free → "held" = 0.
6. **A new leg** (index > 0, "the leg is new" = 1): *in* has 8 or `0x80` → the climb handler; else *in* has 4 → the
   jump handler; else, when the link's avoid bit is set, `0x40` → the charge, any other → refused (brain `+0x284` = 4
   for `0x10`, else 2) and return 2; otherwise "the leg is new" = 0. The climb and jump are tested **before** the avoid
   bit, so a climb or jump link with the avoid bit is still climbed or jumped.
7. When *out* has 8 or `0x80`, `Route_TryClimbNear` (`0x0029b9b0`, the fast climber's early climb) decides the
   result; otherwise 1 (keep walking to the waypoint).

**`Route_SkipReachable(i)`** (`0x0029b4b8`): only when the link into waypoint *i* (a kind-1 link for *i* = 0) and the
link out of it both have kind 1 or 2 (flags & 3), and *i* is not the last waypoint. Then it passes when the human can
walk straight to waypoint *i* + 1's node (`Human_CanWalkStraightTo` `0x002221e0`, from where he stands). Confirmed
(code). There is a turn test that never refuses: when the leg into *i* (from *i* − 1's node to *i*'s) is longer than
5 m (3D), the code compares the cosine between two unit vectors with cos 135° (−0.707), but both vectors are that
same leg (`0x0029b56c`-`0x0029b654` subtract the same two node positions twice), so the cosine is 1 and the skip goes
ahead. Confirmed (code) from the disassembly. A port must not add a turn limit here.

**When the straight line is tested** (confirmed (code); each call is the walkable-line test of
[Path planning](#path-planning) with the mask 0):

- **Asking for a route** (`0x0029a8c0`): from the human's position to the point; passing means no route at all.
- **Skipping a waypoint** (`0x0029b4b8`, every 7th call and when `0x0029b6d8` moves on): waypoint *i* + 1 is tried
  from where the human stands (`0x002221e0`), and only when the links into waypoint *i* and out of it are both of
  kind 1 or 2 (word & 3); the first waypoint counts as reached by a kind-1 link. So a waypoint at either end of a
  climb, jump, door or charge link is never skipped, and the human walks to it whatever the line test says.
- **Dropping the route** (the move action's update, every 30 updates, [The move action](#move-action)): when the
  final point passes `0x002221e0`, the route is freed and the human goes straight.
- **Building the route** (`0x002513a8`, calls at `0x00251494` and `0x002515e8`): leading nodes the start reaches,
  and trailing nodes from which the destination is reached, are dropped.

`0x002221e0` first asks the trains: unless brain `+0x2e0` equals the current game time (`*(0x0050b734) + 0x48`),
`Trains_IsPathClear` must pass ([ObjStartTrain](../references/bindings/world.md#objstarttrain)); then the
walkable-line test from the human's polygon (`0x00247958`) and its position in the position table (`0x00714b00`).

**Link kinds.** A leg's kind is the D record that steps from the waypoint before to the current one (`0x00251070`);
the follower reads it on the update after `0x0029b6d8` moves on (route state `+0x12` = 1), at waypoint index > 0.
Confirmed (code) at `0x0029ad04`-`0x0029adb8`:

| Leg's kind | What the follower does | Handler |
| --- | --- | --- |
| 8 or `0x80` | a **climb** (8 over a fence or wall, `0x80` up onto a ledge; [the kinds on the disc](#path-planning)) | `0x0029b848` |
| 4 | a **jump** (route state 1) or a **drop** off the edge (state 2), [Jump legs](#route-jump) | `0x0029baa8` |
| any, avoid bit (31) set, `0x40` | the **charge** at a breakable door or pane ([Objects](objects.md#nav-links)) | `0x0029bca0` |
| any other, avoid bit set | refused: brain `+0x284` = 4 for kind `0x10` (a closed door), else 2; the move ends | |
| 1, 2, `0x10` (an open door) | walked | |

The **climb** (`0x0029b848`): each update it aims at the waypoint (brain `+0x90`, heading `+0x110`, `+0x11c` = 1),
turns the body to it (`0x0021b100`) and calls `Climb_TryStart` (`0x002826f0`), the player's own climb
([Characters: Climbing](characters-traversal.md#climb)): the forward probes must find a climbable face. On success the
route state `+0x0c` = 3 (kind 8) or 4 (kind `0x80`), brain `+0x11d` = 1, and the clips play; otherwise it runs on at
gait 4 (`0x0028aac0`) and tries again, giving up (move done) after 31 failed updates (counter `+0x13`, cleared when the
waypoint changes). When the **next** leg is 8 or `0x80`, a human with flag `0x2` (human `+0xe0`, a fast climber,
`HuSetFastClimber`) whose gait (human `+0x1a8`) is above 3 starts the climb early, within 4.5 m (3D) of the **next**
waypoint (`Route_TryClimbNear` `0x0029b9b0`): on success the state is 3, the route moves on at once
(`Route_Advance`), brain `+0x11d` = 1 and "the leg is new" = 0.

**How a climb ends** (confirmed (code)). A climb that starts sets the brain's arrival flag `+0x11d` itself. While the
climb clips play, the human is busy and the move action returns at its first test, so nothing else runs. On the first
update after the climb, `MoveAction_Update` finds `+0x11d` set (`0x002fc674`), clears it, and asks the route to move
on (`0x0029aa78` sets "move on now"); `Route_Follow` then puts the state back to 0 and `Route_Advance` makes the
waypoint after the climb's far node current. The climb's far node (the waypoint the climb leg entered) is passed
without being walked to: the climb itself carried the human over it. The arrival test `Brain_CheckMoveArrival`
(`0x0023f9d0`) only ever sets `+0x11d` (when it is 0 and the front action is a move); only the move action clears it,
and when a steering detour is running the flag ends the detour (`0x00288ad0`) instead of moving the route on.

#### Waypoint claims {#route-claims}

Confirmed (code) at the cited addresses unless a line says otherwise.

The 40-entry claim table (the nearer of two humans on a node goes first) is on [AI pathing: waypoint
claims](ai-pathing.md#route-claims).

### Jump legs {#route-jump}

Confirmed (code) at the cited addresses unless a line says otherwise.

The jump and drop legs of a route are on [AI pathing: jump legs](ai-pathing.md#route-jump).

### Neighbour sectors {#neighbour-sectors}

Each human has a record of who stands round him in eight 45° sectors. The fight's footwork
([MoveMelee](#move-melee)), the grab and snap tries, [the steering](#steering) and giving way all read it.
Confirmed (code) at the addresses cited, except where marked. Code index: [Neighbour sectors](ai-code.md#sectors).

**The record**: 60 records of 0x48 bytes at `0x006e8318`, one per human slot (`Sectors_GetOwner` `0x0029e470`
maps back). Per sector *k* (0-7), 8 bytes at `+8k`:

| Offset | Type | Meaning |
| --- | --- | --- |
| `+0` | handle | the **nearest human** in the sector (the null handle when none) |
| `+4` | u16 | **flags**: 1 someone within 1.5 m, 2 someone very close (below), 4 no walkable line out (a wall), 8 a free player near |
| `+6` | u8 | 1 while the wall probe has still to run |
| `+7` | u8 | **how many** humans stand in the sector within 1.5 m |

Then `+0x40` holds the owner's heading at the last refresh and `+0x44` that time (ms). The distance is not kept: it
exists only while the record is rebuilt. `Sectors_Construct` (`0x0029e250`) clears the handles. `Sectors_Reset`
(`0x0029e2b0`, also called from `Brain_Init`) zeroes the heading and time and sets every probe byte.

**Sector numbering** (`Sectors_SectorOf` `0x0029eb10` → `Human_GetSectorOf` `0x0029eb38`): take the bearing of the
point from the owner minus the owner's heading, wrapped to [0, 2π). **Sector *k* is centred on *k* × 45°**, with
edges at ±22.5° (0.3927 rad), so 0 is straight ahead. Both angles are the game's headings (`Vec_HeadingFromTo` and
`Quat_Heading` inside `Heading_RelativeTo` `0x00386798`), which grow from `+y` toward `+x`, clockwise seen from above
and toward the human's right ([Characters: Step control](characters-locomotion.md#step-control) gives the proof). So the
index rises **clockwise**: 2 is his right, 4 behind, 6 his left. Confirmed (code). A bearing exactly on an edge goes to
the lower index on the right half (0 to π) and to the higher index on the left half. A port whose headings grow
anticlockwise (the turn angle θ about `+z`, minus the game's heading) must number the sectors the other way round, or
negate its bearings first; otherwise every "first try *s* + 1" below leans the wrong way.

**Refreshing** (`Brain_GetSectors(brain, maxAge)` `0x0028fe90` → `Sectors_Update` `0x0029e5d8`): the record is
rebuilt when now ≥ `+0x44` + maxAge; otherwise it is returned as it is. Callers pass 1000 ms (MoveMelee, the
steering, the fight goal's re-target and grab tries) or 500 ms (giving way). A rebuild:

1. Stores the owner's current heading at `+0x40` and gives every sector the null handle, count 0 and probe byte 1.
2. Lists up to 60 humans within **1.5 m** of the owner, in every direction, each with his **squared** distance
   (`Humans_FindAhead(1.5, …, mask 1)` `0x002274a8`). Despite its name this is a plain radius search round a point.
   It takes every human slot whose word at `0x00715390` has bit 1 set, except the owner. There is no state check,
   so downed and busy humans count.
3. Each listed human raises his sector's count by one. The nearest in each sector becomes its handle.
4. The flags are rewritten from the nearest human's squared distance *d²*: *d²* < 1.5 → **3** (bits 1 and 2,
   within 1.22 m); otherwise *d²* < 2.5 → **1**. Every listed human is within 1.5 m (*d²* ≤ 2.25), so in practice:
    - bit 1 means "someone in the sector";
    - bit 2 means "someone within 1.22 m";
    - an empty sector gets 0, which also clears bit 4.

   (The thresholds look like metres compared against a squared distance. What is described here is what the code
   does.)
5. **Bit 8** is set only when the owner is an AI (human `+0x1b0` = −1). It marks a nearby player who is not already
   part of this fight (inferred from the tests below). Each player human is checked (game state `+0x228`, count
   `+0x224`). Bit 8
   is set in the player's sector when all of these hold:
    - he is not busy (`Human_IsBusy`);
    - he is within **5.5 m** (30.25 squared);
    - he is not the owner's target (brain `+0x124`) and not the target of the owner's target;
    - his own target is neither the owner nor the owner's target.
6. Sets `+0x44` = now.

**The wall probe** (`Sectors_ProbeWall` `0x0029e4b0`) runs lazily, at most once per sector per rebuild, and only
when a reader needs it (the probe byte is 1):

- **The point**: 1.5 m from the owner's position at heading `+0x40` + *k* × 45°, at the owner's height (the
  direction is flat, inferred from `Vec_FromHeading`).
- **The test**: bit 4 is set when `Human_CanWalkStraightTo(owner, point, 0)` (`0x002221e0`) fails. This is not a
  physics ray. It fails in two cases:
    - a train's path is in the way, unless the owner's brain is already near a train;
    - there is no walkable straight line on the navigation mesh (`Nav_IsWalkableLine` from the owner's polygon,
      [Path planning](#path-planning)).
- **After the probe** the probe byte is 0. Only the next rebuild clears bit 4. `Sectors_ResetHeading` (`0x0029e2e8`,
  used only by BigThrower) re-arms the probes with a new heading but keeps an old bit 4.

**Readers** (`0x0029e980`-`0x0029eb10`):

| Function | Answer |
| --- | --- |
| `Sectors_IsBlocked` `0x0029e9c8` | true at once when bit 2 is set; otherwise probe, then any of bits 2, 4 or 8 (a very close human, a wall or a free player) |
| `Sectors_IsFree` `0x0029ea48` | none of bits 1, 2 or 8; then probe, and no wall |
| `Sectors_IsWall` `0x0029ea10` | probe, then bit 4 |
| `Sectors_GetCost` `0x0029e980` | probe, then flags + 2 × count |
| `Sectors_AllClear` `0x0029eaa0` | no sector has bit 1 or 2 (no human within 1.5 m at all) |
| `Sectors_IsHeldBy` `0x0029ead8` | whether the given human is the nearest in a sector |
| `Sectors_TurnWay` `0x0029ec90` | +1 or −1, the shorter way round from one sector to another |

**A point in a sector** (`Sectors_GetPoint(distance, out, record, k)` `0x0029e350`): the owner's position plus
*distance* along his **current** heading + *k* × 45° (not the stored `+0x40`), at his height (inferred from
`Vec_FromHeading`, as
for the probe). The steering passes 1 m ([Steering round humans](#steering), the standing case). The other caller is
`Human_DropCarried` (`0x00232c60`).

**Giving way** (`Brain_GiveWayTo` `0x00289ed0`, reached only through `Brain_PushAside` `0x0028a248`) is the
standing side: [Giving way](#giving-way). The steering is **not** one of its callers: it handles a standing blocker
with a detour ([Steering](#steering), case 0) and never asks him to move. Confirmed (code) by the cross-references.

**The blocker test** (`Steering_FindBlocker(state, list, n, myPos, myDir, myStep, outFrac)` `0x00288cc8`) runs over
the list from `Humans_FindAhead`: every human within min(2 `L`, 10 m) of the walker, in any direction
([Steering](#steering)).

1. Skip the walker's target (brain `+0x124`) and anyone behind him: the dot product of the walker's unit move
   direction with the offset to the other human is below 0.
2. Predict the other human's step:
    - a player: his facing × 0.75 × his speed `+0x1ac`;
    - an AI: toward his brain's aim point `+0x90`, of length min(the distance to it, 0.75 × his brain speed
      `+0x114`) (`Steering_ClampStep` `0x00288f40`).
3. Let *r* be the relative step: my step − his. A ray from my position along *r*, of length |*r*|, is tested against
   a **disc of radius 0.63 m** round him (`Steering_RayHitsHuman` `0x00289d68`; 0.3969 = 0.63²). There is no hit
   when:
    - he is farther than |*r*| + 0.63;
    - he lies behind the ray;
    - the ray misses the disc.

   Otherwise the result is the hit distance *t*, measured to the disc's edge.
4. The blocker is the human with the smallest *t* / |*r*|. That fraction is also returned. So the test sweeps a circle
   along the relative motion over one step; it is not a corridor or a cone.

### Steering round humans {#steering}

Confirmed (code) at the cited addresses unless a line says otherwise.

`Human_SteerAroundHumans` (`0x00289138`) bends a [move action](#move-action)'s walk round the one human most in the
way. `MoveAction_Update` (`0x002fc5c0`) calls it every update with the steering state (brain `+0xa0`), the move's
speed for this update, its **aim point** (the next path point, in and out), its destination (action `+0x10`) and its
arrival radius (action `+0x2c`). Confirmed (code) from the disassembly of `0x00289138`-`0x00289d60` (the decompiler
drops several arguments) unless marked; not checked at run time. The names of the cases are ours.

**The state** (brain `+0xa0`; helpers on [AI code: steering](ai-code.md#brain-steering)):

| Offset | What |
| --- | --- |
| `+0x00` | the **held point**: the point stored by the last successful detour, used as the aim between decisions |
| `+0x10` | the predicted **contact point** of the last decision (C, step 10) |
| `+0x20` | the brain |
| `+0x24` | the human being avoided (non-zero = avoiding; `Steering_SetAvoiding` also raises the brain's turn boost) |
| `+0x28` | u8, updates since the last decision; `Steering_Clear` sets 255, which forces a decision on the next update; a move's Start seeds it with the human's index (below) |
| `+0x29` | u8, slow decisions in a row (step 5); a move's Start seeds it with the human's index too |
| `+0x2a` | enabled |
| `+0x2b` | u8, decisions since the detour was taken (step 6) |
| `+0x32` / `+0x34` | u16 updates left / the **speed override** (`Steering_SetSpeed(speed, n)`) |
| `+0x3c` | the detour's **score** (below) |

**A move's Start** (`Steering_ResetAvoidance`, `0x002890a8`, from the move action's Start) clears the held point to
the origin, turns avoiding off, sets the score to −1e9 and `+0x2b` to 0. It writes the low byte of the human's
**index** (human `+0x92`, his slot in the position table) into **both** `+0x28` and `+0x29`; it is not a node.
Confirmed (code). It forces no decision as such: step 2 compares the old counter with 3 × the detail level, so the first
call decides when the index is at least that (always at detail level 0), and a human with a lower index waits the rest.
So the humans' decisions are staggered by index. The slow counter starts at the index as well, so the first × 10 of
step 5 comes after 16 − index slow decisions, or on the first one for an index of 15 or more.

**Speed overrides.** `Steering_SetSpeed` only stores a speed and a count of updates; the count drops by one at the
start of every call. While it is non-zero the move action takes `+0x34` as its speed instead of its own (action
`+0x40`, read at `0x002fc778`), and the brain's move speed `+0x114` follows from that (`Brain_SetMoveSpeed`). So an
override acts from the next update on, for n updates.

**One call**, in order (P my position, s my speed, human `+0x1ac`):

1. Not enabled, or brain `+0xec` set (inferred from the queue's writes: held in a [waypoint queue](#queues)) → return 0.
   Human `+0x333` above
   2 → avoidance off, return 0.
2. **Between decisions**: the counter `+0x28` is read, stored back plus one, and the **old** value compared with 3 ×
   human `+0x333` (with `+0x333` = 0 it decides every update). Below it: when avoiding, aim := held point and return
   1, else return 0.
3. **A decision**: counter 0, score := −1e9. When avoiding the arrival radius counts as 0, and if s is a standing
   gait (gait 0, below 0.5 m/s) aim := held point and return 1.
4. Within 1 m of the destination (squared distance ≤ 1) → return 0.
5. **Look-ahead.** L = 0.75 × the move's speed (the distance covered in 0.75 s). While that speed is below 4 the
   counter `+0x29` counts up (stored plus one), and when the new value reaches 16, L is × 10 once and the counter
   goes to 0; at 4 or more it goes to 0. `Humans_FindAhead` (`0x002274a8`) lists up to 60 humans within
   **min(2L, 10) m** of P, in every direction, not counting me. The distance is 3D, x, y and z squared summed
   (confirmed (code) at `0x00227518`-`0x00227530`), so a human on a ledge above or a floor below can fall outside it
   while inside it across the ground. A search of 3 m from `Humans_ListSeen` stored 22.6 (4.75 m) for a human 4 m up
   and 2.6 m off across the ground (confirmed (runtime), run r-20261128-find-ahead-3d). Coney measures in 3D too, and
   lifts the 60 past 60 humans (rule: every human in reach, [Crowd rules](../engine/crowd-rules.md#lists)).
6. **Expiry.** When avoiding, `+0x2b` counts decisions. It is read, stored back plus one, and the **old** value
   compared: while it is below 4 × trunc(11 − s) (s my human's speed `+0x1ac`, `Float_ToUInt`), the walk heads for the
   held point instead of the aim; otherwise `Steering_Clear` ends the detour, which sets `+0x2b` back to 0. Only
   `Steering_Clear`, `Steering_ResetAvoidance` and `Steering_Reset` write 0 there. `Steering_TryDetour` does
   **not**, so a new detour taken while avoiding keeps the count of the old one. It counts only on decisions while
   avoiding. Confirmed (code) at `0x0028935c`-`0x0028938c`.
7. **My step.** D = the unit direction from P to that point, in plan (z = 0); S = D × min(L, its distance − the
   arrival radius).
8. **The blocker.** `Steering_FindBlocker` (`0x00288cc8`): of the listed humans, skipping my target (brain `+0x124`)
   and anyone behind (D · (B − P) < 0), the one whose 0.63 m disc (`0x00289d68`) a ray from P along the relative step
   (S minus his predicted step) hits first. His predicted step is his facing × 0.75 × his speed when his brain
   `+0x04` is 0 (inferred from brain type 0: a player), else `Steering_ClampStep(0.75)` toward his aim (below). It
   returns him and
   **t** = the hit distance ÷ the relative step's length: the fraction of the 0.75 s step at which the two touch
   (1e9 for none; [the ray test](#neighbour-sectors)). No blocker → when avoiding aim := held point and return 1, else
   return 0.
9. When I lead a formation (human `+0x1a4`) and he is one of its followers, his own steering gets the gait-0 speed for
   5 updates (`Steering_SetGait`, so he stops); this call goes on.
10. **Keep the old detour?** When avoiding and the stored contact point `+0x10` is nearer to P than the new one
    (|t × S|), aim := held point and return 1. Otherwise `+0x10` := **C = P + t × S**, where I would meet him.
11. **Vectors**, all in plan and of unit length unless said: B his position; Q his predicted point, B + his facing
    (`Quat_AxisY`, 1 m) when his brain `+0x04` is 0, else his brain's aim point `+0x90`; N = (B − P) normalised, the
    bearing to him; H = (Q − B) normalised, his heading; **E = D × my up axis** (`Quat_AxisZ`), that is (Dy, −Dx):
    perpendicular to my move, 1 m long. Two dot products choose the case: **b = D · N** (how straight ahead he is)
    and **h = D · H** (how alike our headings are), against **cos 30°, cos 50° and cos 45°**.
12. **Right of way**: I have it when s is above his speed (human `+0x1ac`), or equal and my human's address is the
    lower.
13. **Standing** (case 0): his brain `+0x04` is 0 and his speed below 0.05; or his brain's move speed `+0x114` is ≤ 0;
    or his steering override is active (`+0x32` ≠ 0) with a speed ≤ 0.
14. **The case** otherwise, tested in this order:

    | b (bearing) | h (headings) | Case |
    | --- | --- | --- |
    | ≥ cos 30° | < −cos 45° (coming at me) | 1, head-on |
    | ≥ cos 30° | > cos 45° (same way) | 2, overtake, only with right of way; without it return 0 (follow) |
    | cos 50° to cos 30° | \|h\| > cos 45° | 2 |
    | ≥ cos 50° | \|h\| ≤ cos 45° (crossing) | 3, crossing |
    | < cos 50° | ≥ cos 45° (same way, off to the side) | none: without right of way the speed is 0.75 × s for 15 updates; return 0 |
    | < cos 50° | < cos 45° | 3 |

15. **Same route node** (cases 0-3): when both brains follow a route (the route state at brain `+0xe0`: `+0x04`
    non-zero for both) and **I am held** (my route state's `+0x16` set, below), and `RouteState_CurrentNode`
    (`0x0029b248`) is the same node for both, the speed is **0.75 × his speed** for 5 updates; return 1, aim
    unchanged.

    Route state `+0x16` is the **held** flag of `Route_Follow` (`0x0029aa88`). At detail level below 2, each update
    claims the current waypoint (`Nav_ClaimWaypoint`). If it holds the claim and the next or the current leg is a
    jump or run-climb (link bits 4 or `0x80`), it also checks that the link is free (`0x0029a3f0`, `0x0029a6c8`).
    - **0 back** (another human keeps the node, or is on the link): `+0x16` = 1. Within 2 m of the waypoint he
      stops there (brain `+0x90` the waypoint, speed 0, `Brain_StopMove`), and the follower returns 0.
    - **Non-zero back**: `+0x16` = 0.
    - `RouteState_Init` and `Route_Request` clear it, and at detail level 2 or more it is left as it was.

    So step 15 slows me behind a human at the node I am queued for. Confirmed (code) at `0x0029ab94`-`0x0029acfc`
    and `0x00289864`-`0x002898d4`. That the link checks return 0 for "taken" is inferred from this use.
16. **Yielding** (cases 1-3): without right of way and with the contact within 3 m (|t × S|² < 9), cases 1 and 3 stop
    (speed 0 for 1 update) and case 2 matches his speed for 5 updates; return 1, aim unchanged.
17. **The detour point X**:
    - **Case 0** (he stands): X = B + σE, σ = −1 when E · N ≥ 0, else +1: **1 m from his centre, perpendicular to
      my move, on the side of him that my line passes**. aim := X and `Steering_TryDetour(X)`; on success return 1.
      Otherwise k = `Sectors_SectorOf(me, X)`: X's sector **relative to my own facing**. My human's vtable `+0xac`
      fills a transform (position `+0x00`, rotation `+0x10`), and `Heading_RelativeTo` (`0x00386798`) takes the
      heading from my position to X less my heading (`Quat_Heading` of my rotation), wrapped to 0-2π. Then
      `Human_GetSectorOf` (`0x0029eb38`) maps it to 0-7, sector *k* centred on *k* × 45°. k' = (k + 4) mod 8.
      X' = his position + 1 m along **his live facing** (his rotation in the position table, `0x00714b10`) +
      k' × 45° (`Sectors_GetPoint` `0x0029e350`, with his sector record, refreshed when older than 1,000 ms, naming
      him). So k is measured in my frame and applied in his. No stored heading is used. Confirmed (code) at
      `0x002899a4`-`0x00289a24`. `TryDetour(X')`, and on success
      aim := X'. Return 1 either way (the aim stays X when both fail).
    - **Cases 1 and 2**: X = C + σρE. ρ = +1 when B is on E's side of my line (`Steering_SideSign`, E · (B − P) ≥ 0),
      else −1; σ = +1 when my segment P → aim crosses his B → Q (`Segment_Intersect2D`, `0x00337308`), else −1. So
      **1 m sideways from where we would meet**, away from his side, or towards it when our paths cross (he is
      moving over to the other side).
    - **Case 3**: X = B + `Steering_ClampStep(0.75 t)` + σE, σ = −1 when H · E ≥ 0, else +1. `Steering_ClampStep(f)`
      (`0x00288f40`) is his unit direction to his aim (his brain `+0x90`) × min(his brain `+0x114` × f, his distance
      to it). So **where he will be when we meet, then 1 m to the side he comes from** (behind him).
18. **Corner check** (cases 1-3): when s minus `Move_CornerSpeedLimit(s, brain, A, P, X)` is more than 1, the speed
    is 0.75 × s for 1 update; return 1, no detour. Here s is my human's speed `+0x1ac` and A my rotation's x axis
    (`Quat_AxisX`, the side axis: forward is local y). `Move_CornerSpeedLimit` (`0x002fcd90`), confirmed (code):
    1. **R** = `Math_CircleRadius2D(P, X, A)` (`0x003375d0`): the radius of the circle through P and X whose centre
       lies from P along A, so the circle tangent to my facing at P. With *d* = X − P in plan, R = |d| / (2 |d̂ · A|).
       It is 0 when X = P or when d̂ · A = 0, which is X dead ahead or behind.
    2. For a gait *g*, the speed that turn allows is v(g) = 2R · tan(ω(g) / 2) / (1/30). Here ω(g) is the turn per
       update (`Human_GetTurnRateForGait`, `0x002212d0`): 0.0436 rad (2.5°) at gait 5, 0.0698 (4°) at 4, 0.1047
       (6°) at 3 and 0.2094 (12°) below, times the AI's turn boost (brain `+0x0b`: b + 1, or 1 / (1 − b) when
       negative). 1/30 is `0x005102cc`. So it is the speed whose per-update chord, turning at that rate, stays on the
       circle.
    3. g₀ = `Human_GaitForSpeed(s)` (`0x0022aeb0`: 0 below 0.5 m/s, else the gait whose speed is nearest), and
       v = v(g₀), **not** capped by g₀'s speed. When v ≥ s: return s.
    4. Otherwise step down. Keep *best* = v, go to g − 1, stop below gait 1, and compute v' = min(the gait's speed
       `Human_SpeedForGait`, v(g)). Go on while v' ≥ *best*, taking v' as the new best; stop at the first gait that
       allows less.
    5. Return min(s, best). It never returns 0 as "none fit": the result is the best of the tried gaits, and 0 only
       when R = 0 (or s ≤ 0).

    So the check fires when the detour bends harder than my speed allows by more than 1 m/s.
19. Otherwise `Steering_TryDetour` (`0x00289010`): when the human can walk straight to the point
    (`Human_CanWalkStraightTo`) and `Ground_ProbeBelow` does not return 1. `Ground_ProbeBelow` (`0x00249050`) casts a
    ray from 0.1 m above the point straight down for 2 m, with mask 0, and returns 1 only when it hits a triangle
    with flag bit 4 (`0x10`, the result's `+0x2c`), the bit the ground snap passes on as "under cover"
    ([Collision: triangles](collision.md#triangles)). A point with no ground within 2.1 m, or on any other surface
    first, passes. So it rules out detour points on those 1,052 marked triangles, not drops; what bit 4 marks is
    inferred from the ground snap's use of it. When both tests pass, avoiding := the blocker, score := t and
    held point := the point; then aim := X. Return 1 either way. **Note:** in cases 1-3 the point checked and held is
    the **aim the move passed in**, not X (`a2` is the aim at `0x00289cfc`), so X steers only the deciding update and
    the human then heads for the held aim until the next decision; case 0 checks and holds its own point. Inferred to
    be a slip in the original; a faithful port keeps it.

**The score `+0x3c`** is t, the fraction of the 0.75 s step at which the two would touch (smaller is sooner). It is
−1e9 at every decision and after `Steering_Clear`, t once a detour is taken, and 0 after `Steering_EndAvoid`. Nothing
in this function or its helpers reads it: a new detour is weighed against the held one by the contact points'
distances (step 10). Who reads it is not traced.

**The return value**: 0 = no steering, the move keeps its own aim; 1 = steering, and the aim may have changed. On 1
the move action recomputes its direction to the aim and uses an arrival radius of **0.3 m** (brain `+0x118`) for
this update instead of its own; either way the aim goes to brain `+0x90` (`0x002fc9a0`-`0x002fca98`).

`Brain_GiveWayTo` (`0x00289ed0`) and `Brain_PushAside` (`0x0028a248`) are the standing side of it: an AI standing in
a mover's way steps into a free 45° sector round it ([Giving way](#neighbour-sectors)).

### Giving way {#giving-way}

Confirmed (code) at the cited addresses unless a line says otherwise.

A standing AI in a mover's way steps aside one sector (45°) with a **GiveWay** action. Confirmed (code) at
`Brain_GiveWayTo` (`0x00289ed0`) unless marked. The step itself, its clips and how it ends are on the Human side:
[Characters: Step control](characters-locomotion.md#step-control).

**Entry.** `Brain_PushAside(mover, stander, point, step)` (`0x0028a248`) is the only way in. The mover's path is the
line through `point` along `step`. Its seven callers, confirmed (code) at the call addresses:

| Caller (call) | When | mover, stander | point, step |
| --- | --- | --- | --- |
| `Route_IsLinkBusy` (`0x0029a3f0`, call `0x0029a66c`) | a route follower about to take a jump leg (link bit 4) | the follower, the first blocker | his position, unit(waypoint *i* − waypoint *i* − 1) |
| `Route_IsJumpLinkBusy` (`0x0029a6c8`, call `0x0029a86c`) | a route follower about to take a climb leg (link bit `0x80`) | the follower, the first blocker | his position, unit(waypoint *i* − his position) |
| `Gang_ClearWayForLeader` (`0x002942c8`, call `0x002945bc`) | the Warriors' follow tactic, on its timer | the gang leader, each member in his way | the leader's position, his forward |
| `WarriorBrain_Think` (`0x003052f0`, call `0x00306004`) | a Warrior getting out of the way, every 12 thinks | the Warrior, the nearest gang mate | the Warrior's position, his forward |
| `SaveHumanGoal_Process` (`0x002b8ad8`, call `0x002b9368`) | a rescuer within 1 m of the downed human, touching someone | the rescuer, the human he touches | the goal point, unit(goal point − rescuer) |
| `Brain_GiveWayTo` (`0x00289ed0`, call `0x0028a100`) | no free sector (below) | the stander, a neighbour | the stander's position, the original step |
| `Action_GiveWay` (`0x002fe4b0`, call `0x002fe544`) | the script's `ActGiveWay`, for a stander with fewer than 8 queued actions | the other human, the stander | the other's position, his forward |

The answer (yes or no) is used only by `Brain_GiveWayTo`'s own recursion; every other caller ignores it.

**The two route legs** (`Route_Follow` `0x0029aa88`). For a follower with detail level `+0x333` < 2 whose claim on the
current waypoint *i* holds (`Nav_ClaimWaypoint`), the leg out of *i* (to *i* + 1) is tested first, then the leg into
*i* (from *i* − 1), each only when its link has bit 4 (`Route_IsLinkBusy(route, leg end, 1)`) or bit `0x80`
(`Route_IsJumpLinkBusy(route, leg end, 1)`). A 0 (blocked, or a refused claim) marks the route `+0x16`; within 2 m of
waypoint *i* the follower then holds there at speed 0 (`Brain_StopMove`) for this update. Both tests return 1 when clear:

- the jump leg looks for humans within 1 m in plan of the segment from waypoint *n* − 1 to *n* and within 2 m in
  height (`Humans_FindNearSegment(1.0, 2.0, …)`, `0x002278a8`); of those, only one within 4 m in plan of the follower
  and ahead of him (dot with his forward ≥ 0) counts;
- the climb leg looks for humans within 0.5 m (3D) of waypoint *n* (`Humans_FindAhead(0.5, …)`), with no distance or
  ahead test.

The first found who is friendly (`Brain_IsFriendly` `0x00290230`), not cuffed and not knocked out decides: his front
action a `MoveTo` (type 1) with a speed `+0x114` above 0 → blocked, no push (he is moving anyway); otherwise, with the
third argument 1 (always, from `Route_Follow`) → `Brain_PushAside` as in the table, and blocked. Others are skipped.
A pushed blocker steps aside on a later update, so the follower waits at least one update.

**The leader's way** (`Gang_ClearWayForLeader(angle, gang)`). Its only caller, `WarriorFollowTactic_Process`
(`0x00311638`), passes **40°** on its timer: due every 1000 ms (250 ms while the leader holds an object), and 5 ms after
a call that pushed someone. Nothing happens unless the gang has a leader whose stored gait `+0x1a8` is below 3
(walking, not jogging). Each of the gang's 16 member slots (gang `+0x48`), other than the leader, is pushed when:

- his top goal is not GetItem (`0x2c`), DestroyItem (`0x2d`) or Tag (`0x5a`);
- he is within 6 m (3D) of the leader and inside the leader's 40° cone (the unit direction to him dotted with the
  leader's forward ≥ cos 20°), or within 1 m in any direction;
- he has no script handler (`Human_HasScriptHandler` `0x0021d570`: a handler at `+0xe8` or the prompt flag `+0x1b2`),
  his brain's `+0x2e5` (sparring) is clear, and he is not the leader's target (leader brain `+0x124`);
- his action queue is empty, or its front action is neither a `MoveTo` (1) nor a `GiveWay` (12).

Then his actions are cleared (`Brain_ClearActions`, result ignored) and `Brain_PushAside(leader, him, leader's
position, leader's forward)` runs; the function returns 1 when anyone was pushed.

**A Warrior making room** (`WarriorBrain_Think`, step 9 under [The Warriors](ai-brain-types.md#think-warrior)). On the
thinks where
step 9 runs, after the blocked-ray turn (whether or not that turned him): the nearest member of his gang
(`HandleArray16_Nearest` on gang `+0x48`, excluding himself) is pushed when he is not busy, his actions are not
blocked (`HumanRecord_AreActionsBlocked`), he is within 1 m, he has neither a Scatter (`0x37`) nor a HoldPosition
(`0x36`) goal and his action queue is empty. Mover: the Warrior; point: the Warrior's position; step: his forward.

**A rescuer's way** (`SaveHumanGoal_Process`, state 1: within 1.1 × the near range `+0x140` of the goal point). In the
fight stance with no queued action: farther than 0.75 m from the goal point, an enemy (`Brain_PickBestEnemy`) is fought
off first; else, farther than 1 m, he moves closer (gait 2, turn boost + 1). Within 1 m,
`Human_CapsuleOverlaps(rescuer, downed)` names what his capsule touches (inferred from the arguments: not the downed human).
A human who is not a threat (`Brain_IsThreat`) has his actions cleared; when that
works, `Brain_PushAside(rescuer, him, goal point, unit(goal point − rescuer))` and the rescuer queues a `Nothing`
action of 1500 ms. When the clear is refused, the rescuer turns to face him and plays anim action `0x21`. A threat
becomes the target and is fought off. A world object in the way is handled by the object branch (not a push).

`Brain_PushAside` checks the stander's brain flags `+0xcc`, then calls `Brain_GiveWayTo`:

- bit 1 set: the stander is already giving way, and the answer is yes;
- bit 2 or bit 4 set: the answer is no;
- otherwise it sets bit 4 on both brains for the call, so the recursion below cannot loop, and clears it after.

**The tests**, all needed, else no:

1. The stander's brain **type** `+0x04` is not 0 (not a player's brain), or its "dead" byte `+0x09` is set. Confirmed
   (code) at `0x00289f1c`-`0x00289f2c`.
2. **Neither is a threat to the other.** `Human_IsThreatTo` (`0x00222a48`) must be false both ways. It is
   `Brain_IsThreat` on the two brains ([Characters: Step control](characters-locomotion.md#step-control) gives the exact
   test).
3. **The stander is idle under its control.** `Human_IsIdleUnderControl` (`0x00225390`) needs these:
   - the control is `Human_UpdateControl` or the step control;
   - no state bit of `0x7bf9e1f3ff0`;
   - no held flag.

**Which way.** All angles are relative to the stander's facing `f` (`Quat_Heading` of its transform-table rotation)
and wrapped to 0-2π. `Human_GetSectorOf` (`0x0029eb38`) gives the sector, 0-7, each 45° wide and centred on k × 45°,
rising clockwise, toward his right ([Sector numbering](#neighbour-sectors)):

1. The mover's path is the line through `point` and `point + step`. `Line_ClosestPoint` (`0x00336e08`) gives the
   point `c` on that **infinite** line nearest the stander: `a + d · dot(p − a, d)`, with `d` the unit direction.
2. `s` is the sector of the heading from `c` to the stander: straight away from the path.
3. The sector of the mover's own heading is also computed, and `Sectors_TurnWay` (the shorter way round) is called
   with both. Its result is unused (confirmed (code): the return value is dropped).
4. The stander's sector record is refreshed when it is older than **500 ms** (`Brain_GetSectors(brain, 500)`,
   [AI code: Neighbour sectors](ai-code.md#sectors)).
5. Sectors are tried in the order **s, s+1, s+2, s−1, s+3, s+4, s−2**, modulo 8. That is seven of the eight; s−3 is
   never tried. The first **free** sector wins. `Sectors_IsFree` (`0x0029ea48`) needs no near human (flags `0xb`
   clear) and no wall: the sector is probed on first use and bit `0x4` must stay clear.

**A free sector.** All queued actions are popped (`Brain_ClearActions`; when one refuses, the answer is still yes but
nothing is queued). Then a GiveWay action is allocated:

- heading **f + sector × 45°**;
- the mover as the human to look at;
- a start delay of `Random_Int(125)` = **0-124 ms**;
- the **boost flag**: set when the mover is a pad player (`+0x1b0` ≠ −1) whose stored gait `+0x1a8` is 3 or more,
  so the stander **dashes** away from a jogging or running player, and steps for anything slower.

`GiveWayAction_Init` (`0x002fe568`) sets brain `+0xcc` bit 1 while it lives. A distance from the mover to the point
is computed and not used.

**No free sector.** For the same seven sectors, in order, the human in each sector (when any) is asked to make room:
`Brain_PushAside(stander, that human, the stander's own position, step)`. The first yes ends the search with yes.
So a crowd can ripple outwards, at most one level deep per call because of bit 4. With no yes, the answer is no.

### Waypoint queues {#queues}

Confirmed (code) at the cited addresses unless a line says otherwise.

20 records of 0x90 at `0x006cde30` (mask `0x006ce970`), updated after the brains (`0x00299778`); inferred from the
layout: queues at
choke edges. `0x00299538` lays up to 6 points one metre apart along the edge (`+0x00`, 16 bytes each; count `+0x88`)
between its endpoints `+0x60` / `+0x64`, with 6 humans at `+0x68` and their "settled" flags at `+0x80`. Each update,
humans whose brain `+0xec` is 1 or 2 keep their point and the others are reassigned (`0x00299a08` when there are more
humans than points, else `0x00299b50`), then up to 5 passes swap pairs whose paths cross. Confirmed (code).

## In Coney

- **Routes** (`world::PathMap`, `RoutePlanner`): the path data decoded ([Path data](level-loading.md#path-data)), the
  inside test, the walkable-line test, the request (the human's polygon, the straight line, the ends' nodes within 30
  tries), A\* from the destination's node with the edge costs and the 65000 cap, the retry with `0x8c` and the jump
  detour, and routes from a pool of 32 with the leading, shortcut (4 ahead) and trailing cuts and the nodes' use
  counts. A brain gets the level's planner from `Brains::setPlanner` (the play mode gives one from the level file's
  path data, `PlayScenery::pathMap`); with none, every move goes straight.
- **Moving** (`MoveAction`, `RouteFollower`): straight when the line is walkable, else the route's waypoints (0.25 m,
  moving on when reached and every 6th call, skipping what is in a straight line); the straight re-check every 30
  updates; the turn on the spot beyond 30° while standing; the corner speed; the stuck test; brain `+0x284`
  (`Brain::moveFailure`). A human its brain drives moves by the AI's own rules (`human::Human::aiLocomote`, the player's
  locomotion unchanged): a constant turn step by gait (12° walking or standing, 6° jogging, 4° running, 2.5° sprinting,
  0.375° wounded) times the turn boost plus one, or divided by one minus a negative boost (`Brain::setTurnBoost`,
  [`+0x0b`](ai-gangs.md#brain-boosts)), with no easing; a speed that starts at the asked speed up to 2 m/s, gains 8 m/s²
  (32 while more than 2 m/s short) and loses 32 m/s²; a wounded human asked to move walks. The move's corner speed
  predicts the turn with the same steps. **Stand-in**: a standing human more than 15° off turns at the standing step
  instead of playing turn clips 395-398. `Brain::update` clears the move first (`Brain::stopMove`, as `Brain_StopMove` starts
  `Brain_UpdateGoals`), so the human follows only what this update's goals and actions wrote. In a fight stance (the
  fighter locked onto a target) a human no pad drives runs `Human::aiCombatWalk`
  ([An AI's locomotion](characters-locomotion.md#ai-locomotion)), and so does a player whose pad a script took
  (per-player `+0x1b` clear, his brain set dead), so a script's turn steers a player locked on a foe, as the workouts'
  GoalMoveToFlag at the heavy bag needs ([Workouts](workouts.md#coney)): the facing turns to the brain's heading
  at the AI's own stance
  word (24°, `human::aiStanceTurn`, which the player's tuning does not change) whenever the move asks for a speed, at
  the standing step (the stand-in above) when it stands more than 15° off, and 0.375° whatever the speed when wounded;
  the feet go along the line to the move's point (`Brain::setMoveAim`, `+0x90`) at the combat-walk speed (the walk when
  wounded) when it asks for more than 0.1. With no move the human keeps its facing: it does not track its target. The
  move-to-human action aims 2 m along its way, as `MoveMelee` does. The fight goal's reposition, its moves into a kind's
  reach and its refused grab's step back queue the band-keeping move (`MoveToHumanAction` with a near and a far
  distance, since 2026-11-22): its radial and side counters, the side pick and the turn boosts as [above](#move-melee),
  facing the target while the stance strafes the feet toward the aim. The fight goal's stance (`Brain::setFightStance`,
  its step 11) hands the brain's target to the fighter as the target of its lock-on movement (`Fighter::setAiStance`),
  handed again whenever the brain's target changes (a re-target, a displacement from a full slot list, a forget),
  so the AI control walks the stance, or stands in the fight idle with no move, whatever the lock-on settings' range,
  and the human counts as in the fight stance (`Fighter::inFightStance`); **stand-in**: only while the fighter waits
  (the reposition), an attacker's stance staying the lock-on settings' as before; before, a waiter beyond that range
  went back to the locomotion's idle, whose fade holds `0x10000000` for 5 updates, and `Human_IsFreeForFidget` refused
  his taunt. **Stand-ins**: settled in the band, the human turns to its target (the move's heading, at speed 0), for the
  stance's own facing (without it the `level5` bosses kept whatever facing their last attack left and the pad-driven
  boss-fight disc test lost the fight); "in a standing reaction" is a reaction goal on top and "up" is
  `Brain::fightable`; the band and the directions are across the ground; a tie between two free sides goes by the
  brain's handle; the stance is left when the fight goal ends, where the original's next goal leaves it; the callers
  [listed above](#move-melee-callers) whose band is not ported use the plain move to one distance. EngageEnemy's
  stop turns the human to its target with the 0.3 s body turn (`Human::turnToFace`), not with the move. Only a pad's
  human faces its target every update. Before (found 2026-10-11) the stance faced the target, so a move that had to turn
  first asked for speed 0 for good: `level5`'s Vargas, sent to his flag by his BigBrawler with the player beside him,
  stood at his 67 % cap. Tests: `repo:tests/ai/move_action_test.cpp` ("locked onto a target, ..." and the cases after
  it). Every search uses the mask `0xff`; a leg of kind 8 or `0x80` is a climb: the human runs at the waypoint (gait 4)
  and tries the player's climb start toward it each update (`PlayerRecord::climbToward`), giving up after 31 failed
  updates; a leg whose avoid bit is set is refused, but for a charge. `level99`'s Vermin climbs his fence this way.
- **Neighbour sectors** (`Sectors`, `repo:src/ai/sectors.h`, `Brain::sectors`): eight 45° sectors per brain (0 ahead,
  rising anticlockwise in Coney's headings, the mirror of the game's clockwise order: **to fix**; an edge goes
  to the lower index on the left half), rebuilt when the caller's age (1000 or 500
  ms) has passed: each human within 1.5 m counted, the nearest kept, the flags from his squared distance (3 below 1.5,
  1 below 2.5), the free-player flag 8 for an AI within 5.5 m; the lazy wall probe 1.5 m out at the stored heading along
  the path data's walkable line; the readers (blocked, free, wall, cost, all clear, held by, the turn way) and the
  point in a sector. **Coney choices**: a record never built is always rebuilt (the original's clock is far past 0);
  a player is busy for flag 8 when not standing or with a busy record bit; with no trains, the probe's train test
  never fails.
- **Steering round humans** (`repo:src/ai/steering.h`, [Steering](ai-moving.md#steering)): every move action update,
  after the route's aim and outside climb, jump and charge legs, `steerAroundHumans` finds the blocker (the 0.63 m disc
  against the relative 0.75 s step) and passes a standing one 1 m beside him, steps 1 m aside from the contact head-on
  or overtaking (overtaking only with right of way), goes round behind a crossing one, or yields (stop for an update,
  match his speed, or 0.75 × for a same-way human off to the side); of two humans heading for the same route node the
  one held there follows at 0.75 × the other's speed. A steered aim is reached within 0.3 m; speed changes go through
  the state's override, which the move takes in place of its gait's speed from the next update. The held detour point
  is the move's own aim, as in the original. The detour raises the turn boost by one while it lasts; a move's start
  clears it, with the score, the detour's decision count and the slow counter seeded with the human's index. The
  corner check is `Move_CornerSpeedLimit` as traced (the circle tangent to the facing through the point, 2R tan(ω/2)
  per update for each gait, stepping down while a gait allows as much), and `Steering_TryDetour` refuses a point whose
  first ground within 2.1 m below is a triangle with flag `0x10` (`groundProbeBelow`). The sector a standing AI gives
  way into is chosen (s, s+1, s+2, s−1, s+3, s+4, s−2 from straight off the mover's path, in a record at most 500 ms
  old). **Coney choices**: the detail level is 0, so a decision is made every update; a speed tie goes to the lower
  brain slot, and the brain's slot stands for the human's index; the mover's line for giving way is unbounded.
  **Stand-in**: with no waypoint claims (`Nav_ClaimWaypoint`), "held at the node" (route state `+0x16`) is read as
  "he is nearer the shared node than I am", the human the claim would keep. **Left out**: the waypoint claims and
  queues.
- **Giving way** (`repo:src/ai/give_way.h`, [Giving way](ai-moving.md#giving-way); the step in
  `repo:src/human/step_control.h`, [Characters: Step control](characters-locomotion.md#step-control)): `pushAside` (yes
  while a GiveWay lives, no inside another push-aside, both brains marked for the call) and `giveWayTo` (an AI's or a
  "dead" brain, no threat either way, the stander idle under his control); the first free sector gets a `GiveWayAction`
  on the facing + sector × 45° after 0-124 ms, dashing (turn boost + 1) from a player at a jog or faster, else the human
  nearest in each sector is asked in turn. `TakeStepAction` stops the move and enters the human's step control, which
  waits while he is busy, then plays one clip (the fight stance's shuffle while locked on, the step, or the dash with a
  boost) holding `0x80000` and turns him to its end facing over half of it; the action ends with the clip. The script's
  `ActGiveWay` asks a human with fewer than 8 actions to give way to the other along his facing. Callers so far:
  `ActGiveWay` only. **Coney's readings**: the side clip is the one toward the heading (so a step to the left plays the
  left clip); the step's heading goes to the step control directly, not through the brain's heading; grabbed, grabbing
  or in a hold stand for the step's refusing state bits `0x180f3ff0`. **Coney choice**: every abort is the polite one. A
  finished action is aborted before it is freed (`Action_AbortAndDestroy`), so the boost goes back in Abort alone.
  **Stand-ins**: the 2 s look at the mover (no head look-ats); the push sphere stays on during the step; a Warrior's
  `+0x2e5` mode in the threat test; brain flag
  `+0xcc` bit 2. **Left out**: the other callers (the route's busy links, `Gang_ClearWayForLeader`,
  `WarriorBrain_Think`, `SaveHumanGoal_Process`).
- **Disc check (NTSC-U, counts only):** `coney_tests "[disc][routes]"` decodes all 64 levels' path data; 42,373 of the
  43,234 route nodes lie inside the polygon that owns them. Of 500 seeded pairs of `level99`'s 415 nodes, 32 are a
  straight line, 269 routed (3,208 route nodes), 34 refused (a polygon off the graph), 162 not linked at all over
  the default mask's links, none lost by the search, and 3 lost at the ends (the check has no ground probe, so a node
  over another floor finds the wrong polygon). Of 300 seeded pairs of linked nodes on each of `level80`, `level87` and
  `level99`, the search finds every one but `level80`'s two routes of more than 128 nodes.

**Coney choices for moving.** The inside test counts an edge going down in y as +1 (the sign under which the route
nodes lie in their polygons; the clockwise polygons then contain nothing). A polygon's A record takes the next nodes
in order (the counts add up to the C records in every file; `+0x08` does not always hold the running index).
The search holds 1000 nodes open and 3000 closed, fails a route of more than 128 nodes and costs a step as the
original does ([Pathing: status and fixes](ai-pathing.md#pathing-fixes), items 1 and 2). `0x0051059c` is 1 and
`0x005105a0` 0. An end off every polygon counts on the nearest within 1 m and takes its nearest node; the shortcut
takes any edge that links back. The walkable line crosses every edge of the two areas rather than the slab lists',
finds the start's area from the point, and has no hazard spheres (Coney has no fire to add them). A point's area
(the walkable line's ends and the request's start and end polygons) is found on the ground as
[`0x00250760`](ai-moving.md#path-planning) does, with the collision triangle's **area byte** as the "ground's collision
byte" (the material byte finds no area under `level80`'s upper walkway, where the area byte finds the walkway's) from a
ray 10 m down; an area whose box holds the point but whose polygons do not is passed over, and with no ground found the
area is looked up in plan. A start standing in a hole of the path polygons (an obstacle's padded footprint: `level87`'s
checkpoint 4 start
is in a 2.3 × 1.7 m hole of flags 7) plans from the point its human's polygon would come from
(`RoutePlanner::navPoint()`): the nearest point on an edge of its candidate area within 20 m (the first edge under
0.18 m ending the look), else the first of eight probes 1 m out that an area takes in; the walkable-line tests from
such a start run from that point too, and the body is not moved. A destination in a hole fails the request. **Coney
choices**: a probe keeps the point's height and finds its area by the ground probe (no drop to the collision, no ray
test), and with no edge in reach there is no edge point. `level87`'s checkpoint 4 start plans from a diagonal probe
1.41 m out; before, every line from it, and so every route, failed. A climb leg's climb
that has ended moves the
follower on past the leg's waypoint (the original's step there is open). The fast climber's early start is built
(`ai::earlyClimbDue`): on a walked leg whose next leg is a climb, a human with flag `0x2` at the run or sprint tries
the climb toward the climb's far waypoint while within 4.5 m (3D) of it, and when the climb starts the route moves on
onto the climb's leg; the climb probes measure along a unit direction (`Human::tryClimb`), so a brain's request, the way
to its waypoint, no longer scales the face's distance. Before (issue #232), a fast climber ran on to the climb's near
waypoint, too close for the running climb ((r1 + r2) × 0.4), and ran into the fence for the leg's 31 tries; `level99`'s
Vermin then climbed standing, 85 updates. The corner speed looks only at the waypoints up to the first whose leg on
has bit `0x4` or `0x80` (`RouteFollower::cornerPoints`, `MoveAction_CollectPoints` `0x002fbd18`), so a run-up to a
jump keeps its gait's speed (issue #104). The charge (`0x40`), the link's clear test and the waypoint claims are not
built. A jump leg (kind 4) takes
its take-off and landing points, the drop or the arc and the 1.5 m landing test as above; the brain does not run while
the human is airborne, so the move notices the landing by the human's landing count, and the arc counts as having
reached the landing point when it lands within the waypoint radius plus one update's travel at the launch's plan
speed (the original tests the arrival in the air, every update).
A corner is the turn at the next two waypoints, simulated as an arc at the gait's turn rate
from the waypoint, the trial falling by 1 m/s; the braking distance is 0.5 s at the first corner's speed, within which
the slower of the two corners' speeds is used. A move clears `+0x284` at its start and waits while the human is busy
(`Human_IsBusy`). The look-at's turn value is kept, not read; no turn is ever refused its abort.

## Open questions

- **The band move's reaction and "up" tests**{#q-band-reaction}: `MoveMeleeAction_Update` (`0x002fd4e8`) ends in a
  standing reaction (`Human_IsInStandingReaction`) and when its human is not up (`Handle_IsUp`); Coney reads a
  reaction goal on top and `Brain::fightable`. Which states each covers (a held man, a man getting up) decides
  whether a waiter circles on round a grabbed target; read both functions and compare in a grab.
- **The band across the ground**{#q-band-ground}: the original's band test and directions are 3D (`Vec_DistSq` of
  the two transforms); Coney's are across the ground. They differ only on slopes and stairs; a fight on stairs in
  PCSX2 would show whether a waiter's band shifts.
- **The tie between two free sides**{#q-band-side-tie}: the side pick breaks a tie between two free sides by bit
  `0x10000` of the mover's handle; Coney's handles are numbered otherwise, so it uses the brain's handle's lowest
  bit. Which side the original's waiters take there needs its handle layout.
- **The AI fight stance**{#q-ai-stance}: the original keeps the stance as the human's state (`0x1`/`0x2`), entered
  and left by goals (`Human_EnterFightStance` `0x0022fe80`, `Human_LeaveFightStance` `0x0022fef0`, 80 callers);
  Coney keeps it as the target of the fighter's lock-on movement, set by the fight goal only while the fighter waits
  in the reposition and left at the goal's end; taken for an attacker too, as the original does, it changed the
  WAR PARTY's pace (no Orphan knocked out in 6,000 updates), which wants the stance's effect on the attack choice
  and the AI control read first. The other goals' calls are not ported.

- **The polygon flag `+0x02`**{#q-polygon-graph}: what sets it in the level files (non-zero for most areas with route
  nodes, [Path planning](#path-planning)), and the goals that search with the mask `0x13` (`0x002aafd0`,
  `0x002c1470`). Reading the level files' writer, or the tool that made them, is the way in.
- **The level ids of the `0x100` mask**{#q-mask-levels}: whether the level-table ids `0xe`, `0x33`, `0x34` and `0x52`
  are `level14`, `level51`, `level52` and `level82` ([follow](ai-gangs.md#warrior-follow)); the level table's names
  answer it.
- **The inside test's sign**{#q-inside-sign}: which edge sign the inside test counts +1, and what the clockwise
  polygons (most of them, nearly all with polygon flag 1 or 2) are for if they contain nothing.
- **Vermin's fence clips**{#q-fence-clips}: which climb clips Vermin's fence plays (tall or short fence, standing or
  running); a clip trace of the climb would show it.
- **Vermin's window jump**{#q-window-jump}: what stopped Vermin's route jump at the `level99` window (x 47.76, by the
  panes at x 47.40) in the window-jump state, and whether a normal play-through clears it first; no run has seen a
  jump land on its point.
- **The steering score**{#q-steering-score}: who reads the detour's score `+0x3c` ([Steering](#steering)); a search for
  loads of brain `+0xdc` would find it.

## How this was checked

### The civilian's move {#runtime-civilian-move}

PCSX2 2.9.94, the `civ_fight` and `civ_approach` scenarios of [AI humans: runtime
checks](ai/index.md#how-this-was-checked): the
civilian's per-player stick magnitude stayed 0 through its move and move-to-human actions; only the attack action wrote
a stick (1.0, for throws). From 8 m behind the player it turned on the spot (clip 398), started the run (414), ran (410)
at 7.80 m/s and at 1.29 m charged (`0x20`). Closer, the move-to-human action walked it in the fight-stance clips
372-380 at about 2.3 m/s.

### Vermin's fence {#runtime-fence}

PCSX2 2.9.94, from the path data of a `level99` state at checkpoint 3, over the straight line Vermin's
`GoalMoveToFlag` asks for, (47.49, 42.97) to (46.30, 20.22); both ends lie in the street's area, whose outline is
polygon 0. The segment crosses two holes of that area: a 4-vertex hole of flags 7 spanning x 44.14 to 50.61 and
y 24.38 to 25.19 (the climbable fence, 6.5 × 0.8 m) at t = 0.78 and 0.82, and the hole of fence door 2 (x 44.93 to
49.50, y 30.79 to 31.56, flags 7) at t = 0.50 and 0.54. The nearest and farthest crossings are metres apart, so the
line is refused and a route is made.

### The hazard spheres {#runtime-hazards}

In the same checkpoint 3 state the sphere count `0x00510170` was 0, so `0x00221f80` returned 0 at once.

### The link kinds {#disc-link-kinds}

Disc check, NTSC-U: the counts of [the link kinds](#path-planning) were made over all 64 `.lev` files' path data on
2026-10-11.
