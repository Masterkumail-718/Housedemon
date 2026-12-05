# Saving Child Knowledge Graph

**Current version:** 0.15.3\
**Engine:** Unreal Engine 5.4.4  
**Working title:** Saving Child  
**Release title:** House Demon

## Gameplay relationships

```mermaid
flowchart TD
    Map["PrototypeHouse"] --> Player["First-person player"]
    Map --> World["House, doors and pickups"]
    Map --> Demon["House Demon"]
    Demon --> Patrol["Walk between six indoor destinations"]
    Demon --> Awareness["Tiered awareness meter"]
    Awareness -->|Meter full or standing proximity| Chase["Walk or run toward player"]
    Chase -->|Sight lost| LastSeen["Continue pursuit to the last sighting"]
    LastSeen -->|Player sensed again| Chase
    LastSeen -->|Arrived| Search["Shrinking walk and look checks"]
    Drop -->|Landing outside pursuit| Noise["Filtered noise events"]
    Movement -->|Grounded footsteps| Noise
    Noise --> Investigate["Walk to evidence"]
    Investigate -->|Arrived| Search
    Investigate -->|Retries exhausted| Patrol
    Investigate -->|Player detected| Chase
    Patrol -->|Door blocks route| DoorWait["Stop, request opening, and resume when clear"]
    Chase -->|Door blocks route or interrupts sight| DoorWait
    Investigate -->|Door blocks route| DoorWait
    DoorWait -->|Panel opens| DoorCross["Continue past the threshold"]
    Chase -->|Other floor or sustained large obstruction| ChaseRoute["Commit to a chase route"]
    ChaseRoute -->|Floor reached or direct approach clear| Chase
    Chase -->|Small obstruction| Chase
    Investigate -->|Movement stalls| Unstick["Try a short walkable recovery route"]
    Patrol -->|No reachable route| Unstick
    Unstick -->|Player sensed| Chase
    Unstick -->|Patrol route available| Patrol
    Search -->|Player detected| Chase
    Search -->|Search complete| Patrol
    Awareness -->|No sight, no chase, meter below 0.5| Pacing["Physical tricks or menace retreat"]
    Pacing -->|Eligible and cover is available| Peek["Walk to cover, peek, then withdraw"]
    Peek -->|Heard noise| Investigate
    Peek -->|Gate closes| Awareness
    Pacing -->|Sight or awareness reaches threshold| Awareness
    Chase -->|Close and visible| Capture["Demon close-up and blackout"]
    Capture --> Recovery["Relocate to a distant indoor patrol point and fade back"]
    Player --> Movement["Walk, look, jump, crouch, prone and sprint"]
    Player --> Interact["E interact"]
    Player -->|150 cm inside the front threshold| Entry["One-shot house entry"]
    Entry --> Exits["Slam front door and secure tagged exits"]
    Exits -->|Interact| Rattle["Spatial rattle and visual shake"]
    Exits -->|Cut sealed thresholds| ChaseRoute
    Player --> Slots["Five numbered inventory slots"]
    Player --> Pause["Pause menu"]
    Interact --> World
    Interact -->|Collect a pickup| Slots
    Slots -->|Select 1–5| Held["Animated held-item mesh"]
    Slots -->|Toss with Q| Drop["Physics pickup launched along camera aim"]
    Drop -->|Contacts demon capsule| Bounce["Physical bounce"]
    Drop -->|Collect again with E| Interact
    Pause --> Controls["Controls and sprint mode"]
    Controls --> Graphics["Graphics presets and individual settings"]
    Controls -->|Hold or Toggle| Movement
```

## Project files

| Area | File or asset | Role |
| --- | --- | --- |
| Demon | `Source/SavingChild/HouseDemon.cpp` and `Content/HouseDemon_PanelMoves/DemonWalkCycle.uasset` | Sight, walk/run pursuit, investigation, patrol, local detours and movement recovery |
| Indoor routes | `Source/SavingChild/HouseNavigationSurface.cpp` and `Scripts/place_house_demon.py` | Supply house triangles to navigation and place reachable ground-floor destinations |
| Demon stall diagnostics | `Source/SavingChild/HouseDemon.cpp` | `HouseDemon.DebugStalls 1` logs movement context and recovery attempts. Set `0` to turn logging off |
| Chase steering | `Source/SavingChild/HouseDemonChase.cpp` | 100 cm feelers, wall sliding, last-sighting pursuit, and committed routes. Use `HouseDemon.DebugChase 1` for one line per decision tick and interruption events |
| Awareness and intensity | `Source/SavingChild/HouseDemon.cpp` and `Source/SavingChild/HouseDemonBehavior.cpp` | Tiered vision buildup and decay, close and rear sensing before a chase, and randomized menace rests. `HouseDemon.Intensity` selects tiers 1–4. `HouseDemon.DebugAwareness 1` logs meter, menace, hearing, search points, toy choices, and aborts. Default is `0` |
| Hearing | `Source/SavingChild/HouseDemonAwareness.cpp/.h`, `SavingChild.cpp`, and `HouseDemonBehavior.cpp` | Shared events for steps and first pickup landing. Default ignore kinds include doors, drawers, and lockers. Every emitter may flag its event silent. Hearing produces investigation evidence |
| Search | `Source/SavingChild/HouseDemonBehavior.cpp` and `HouseDemonAwareness.cpp/.h` | After the lead, pick alternate near and far points on shrinking rings and turn in place for a SPOT. Add a `HouseDemonSearchExclusion` actor and size its box where the demon must never select a target. Tag objective actors `DemonSearchGoal` to reserve a 145 cm gap. Projected WALK targets are checked again after projection |
| Predator tricks | `Source/SavingChild/HouseDemonTricks.cpp` and `Source/SavingChild/SavingChild.cpp` | Physical routes, hidden item placement, existing light toggles, and cue hooks. Stalk and WatchDoor remain behind the off-by-default tier flag `bLegacyWatchAndStalk`. Tricks and retreats share a three-action sequence budget. Enable `MovableByDemon` on optional pickups only and `SafeToCloseForTrick` on doors with an alternate usable route |
| PEEK | `Source/SavingChild/HouseDemonPeek.cpp` | Uses open-door jambs and projected navmesh edges 9–35 m away, preferring 12–25 m. Samples a 4 m grid cell at most once per 5 s and caches candidates for 3 s. Walks a checked hidden route, reveals the existing Look Around pose for 1.5–3 s, then returns to cover. Noise or a player inside 8 m starts withdrawal. Normal awareness takes priority. `HouseDemon.PeekFrequency` scales automatic timing and `HouseDemon.ForcePeek` bypasses timing while keeping fairness and the shared budget |
| Predator locomotion | `Source/SavingChild/HouseDemon.cpp/.h` | Non-chase turn rate defaults to 120 degrees/s. Walk variation defaults to ±15% over six seconds and scales the existing walk cache to match movement |
| Door traversal | `Source/SavingChild/HouseDemon.cpp/.h` and `Source/SavingChild/SavingChild.cpp/.h` | Route and sight-door checks, editable 0.25 s open delay, swing clearance, timeout, and `OnOpeningStarted` sound hook. Open crossings use the doorway geometry from the closed panel pose. The moving panel keeps physical collision and is excluded from nav generation |
| Exit lock and entry | `Source/SavingChild/HouseExitState.cpp/.h` and `HouseExitDoor.cpp` | The non-replicated entry and lock flags on `AHouseExitState` are exposed to future save code. Entry uses the one `FrontDoor` and its local `EntryInwardHint`; it ignores interior doors. A sealed threshold blocks pawns, cuts Recast navigation, and invalidates committed paths that cross it |
| Prototype exit setup | [configure_exit_doors.py](Scripts/configure_exit_doors.py) | Run via **Tools → Execute Python Script** in UE 5.4. Imports the supplied rattle and synthetic slam placeholder and marks Front, Pool, Side, both Outside Garage doors and both Driveway Bay doors. The game room door uses the `Door_Patio` mesh and functions as an interior door. The helper isolates prototype mesh names and coordinates from gameplay code |
| Exit audio and debugging | `Content/Audio/` and `Source/SavingChild/HouseExitDoor.cpp` | `SC_LockedDoorRattle` is the provided Wave. `SC_DoorSlam_Placeholder` is temporary. Both spatialize at the door. Use `HouseDoors.Debug 1`, `HouseDoors.TriggerEntry`, `HouseDoors.LockExits`, and `HouseDoors.UnlockExits`. The entry command fires once per session and unlock does not reset it |
| Pickup bounce | `Source/SavingChild/HouseDemon.cpp`, `Source/SavingChild/SavingChild.cpp` and `Config/DefaultEngine.ini` | Dedicated demon collider and matching drop response. Player capsule remains clear of dropped items |
| Version | [DefaultGame.ini](Config/DefaultGame.ini) | Unreal project version and map packaging |
| Prototype level | `Content/Maps/PrototypeHouse.umap` | Furnished test house, porch spawn, lighting, doors and item placements |
| Level generation | [build_prototype.py](Scripts/build_prototype.py) | Imports the house and places the prototype actors, including four water bottles |
| Gameplay | [SavingChild.h](Source/SavingChild/SavingChild.h) and [SavingChild.cpp](Source/SavingChild/SavingChild.cpp) | Movement, interaction, pickup physics, held-item display, inventory HUD, pause menu and sprint preference |
| Input | [DefaultInput.ini](Config/DefaultInput.ini) | Movement, interaction, inventory and pause bindings |
| Graphics | `Source/SavingChild/SavingChildGraphics.cpp` | Graphics page, quality presets, applied settings persistence and renderer controls |
| Water bottle | `SourceAssets/WaterBottle.glb` and `Content/Pickups/WaterBottle/` | Prepared source mesh and imported Unreal assets |

## Exterior navigation for the replacement house

- Cover the interior, entrances, thresholds, porch, stairs or ramps, and intended yard or driveway with navigation bounds for `HouseWalker`. Verify complete routes both ways across each entrance and back to the indoor patrol destinations.
- Export real walkable terrain where suitable. Where the exterior geometry needs simplification, add a separate navigation-only ground proxy aligned to real collision. Keep the house shell collision intact and preserve clearance for the demon capsule. A proxy cannot replace physical support.
- Collision-checked steering helps at short navigation gaps. Connected exterior navigation is needed for reliable routes around larger obstacles.

## Version history

The original project used version 0.1.0. Versions 0.2.0 through 0.4.0 label earlier milestones retrospectively.

| Version | Changes | Verification |
| --- | --- | --- |
| **0.15.3** | Removed the game room door (`Door_Patio`) from prototype exit locking and its setup helper. | UE 5.4.4 headless map reload verified the game room door was the only door tag change and seven exit tags remain. In-game interaction is UNVERIFIED. |
| **0.15.2** | Added one-shot entry detection, exterior-only locks, a safe front-door slam, silent-to-AI rattles, and sealed navigation thresholds. Imported the provided rattle and a temporary slam and tagged the prototype exits through the editor helper. | UE 5.4.4 editor compile/link and headless reload passed. Verified eight tagged exits across 40 doors, both SoundWave references, and the game-state class. Gameplay acceptance tests 1–9 remain UNVERIFIED. |
| **0.15.1** | Replaced the default Stalk and WatchDoor actions with a distant PEEK and physical withdrawal. Added cached cover discovery, player-view checks, tier timing, the frequency multiplier, and the force command. | UE 5.4.4 editor target compiled and linked. Static scope and tuning checks passed. Gameplay acceptance tests and runtime profiling remain UNVERIFIED. |
| **0.15.0** | Added tiered awareness, close and rear sensing, stance-based noise, shrinking walk and spot searches, exclusion volumes, objective gaps, and shared limits for non-chase pacing. Kept the standing proximity trigger and established pursuit tuning. | UE 5.4.4 editor target compiled and linked. Static scope and tuning checks passed. Gameplay acceptance tests 1–10 are UNVERIFIED and await user playtests. |
| **0.14.2** | Made pursuit steering-first and isolated it from patrol, search, hearing, menace retreats and tricks by default. Added short obstacle feelers, a progress-based route escalation, last-sighting pursuit, and chase diagnostics. Loose physics props pass through the movement capsule and retain the separate bounce collider. | UE 5.4.4 editor target compiled and linked. Static tuning, chase priority, collision and file-scope checks passed. Acceptance playtests 1–8 remain pending. |
| **0.14.1** | Added adjustable non-chase turning and smooth walk pace with synchronized cache playback. Kept the chase gait and timings at baseline. New gesture clips remain pending the upper-body cloth bake and visual review. | UE 5.4 editor build passed. Non-chase pace and gait handoff await playtests. |
| **0.14.0** | Added cooldown-limited witnessed-door tricks, optional hidden pickup relocation, existing room-light toggles, fake chase routes, and Blueprint cue and bell hooks. Capture restores the selected item at its recorded origin. | UE 5.4 editor build passed. Door, pickup, light, feint, bell and capture regression playtests pending. |
| **0.13.2** | Extended lost-sight investigation with tiered local search points and cover checks inferred from route obstructions. Existing door rules apply to the search path, and every tier can still be fooled. | UE 5.4 editor build passed. Lost-sight, hidden-player and routed door playtests pending. |
| **0.13.1** | A tossed pickup reports its first landing on a walkable-facing surface. The demon can follow the impact or search nearby navigation points according to the intensity tier. | UE 5.4 editor build passed. Hidden-player throws and pickup bounce regression playtests pending. |
| **0.13.0** | Added four editable intensity profiles, console selection, decision logging and a menace director that can take a reachable walking retreat. | UE 5.4 editor build passed. Tier behavior and breather playtests pending. |
| **0.12.4** | Local route probes clear a step at the higher floor height before settling onto the lower floor. This avoids treating the supporting edge of a short step as a wall while preserving floor and capsule checks. | UE 5.4 editor build passed. Offline source-mesh samples measured a roughly 5 cm porch lip. Pursuit across it in both directions and around the posts awaits playtesting. |
| **0.12.3** | Commits to a continuous crossing at an open doorway, including after a panel opens. Checks floor support on approach, bypasses normal route replanning until past the threshold, and retains capsule collision and a fallback for a blocked crossing. | UE 5.4 editor build and static timing, tuning and scope checks passed. Game-room doorway traversal, close-and-reopen handling and obstruction fallback await playtests. |
| **0.12.2** | Preserved momentum during chase route handoffs and continued usable movement toward the last sighting during brief occlusion. Kept valid active routes when replacements fail, added a short collision-checked advance when longer probes fail, and replaced the forced chase recovery pause with a one-shot 0.05 s movement retry. | UE 5.4 editor build and static tuning and scope checks passed. Game-room doorway, chase continuity, and blocked-route behavior await playtests. |
| **0.12.1** | During visible pursuit, recovery prefers a collision-checked step that reopens the approach or moves toward the sighted target. Existing navigation and escape steps remain available if no safe approach exists. Documented exterior navigation setup for the replacement house. | UE 5.4 editor build and static tuning and file-scope checks passed. Porch crossing, exterior pursuit and return to patrol await playtests. |
| **0.12.0** | Added door opening for patrol, chase and investigation. The demon responds to doors blocking its route or interrupting sight, stops outside the opening sweep, sends an idempotent request, and resumes or replans after a bounded wait. | UE 5.4 editor build and static tuning and scope checks passed. Opening, re-closing, doorway connectivity, pawn clearance and off-route door behavior await playtests. |
| **0.11.2** | Dropped pickups bounce off a dedicated demon capsule. The release sweep and final overlap check protect close throws. Pickups still ignore Pawn and remain collectible. | UE 5.4 editor build and static collision checks passed. Bounce, tight release and re-collection playtests pending. |
| **0.11.1** | Distinguished route arrivals, partial completions, aborts and failures. Added goal-based progress, floor checks on both detour legs and local recovery for failed patrols. Sight stays active during recovery. | UE 5.4 editor build passed. Doorway, furniture, lost-sight and patrol recovery playtests pending. |
| **0.11.0** | Added the off-by-default `HouseDemon.DebugStalls` console variable. Logs destination, mode, path outcome, latest blocking actor and floor sample, last progress time and recovery count. | UE 5.4 editor build passed. In-game stall log and toggle check pending. |
| **0.10.2** | Added committed two-leg obstacle detours for incomplete chase routes and alternates escape direction after a stall. | UE 5.4 editor build passed. Doorway playtest pending. |
| **0.10.1** | Detects stalled demon movement, checks lateral and backward escape steps, and chooses a reachable patrol room before resuming pursuit. | In-game playtest pending. |
| **0.10.0** | Q tosses the selected inventory item along the camera aim at 3.5 m/s, then gravity and collisions take over. | UE 5.4 editor build passed. In-game playtest pending. |
| **0.9.1** | Set the chase run threshold to 10 m and standing all-angle detection to 3 m. | UE 5.4 editor build passed. In-game playtest pending. |
| **0.9.0** | Added a saved four-level Torch Intensity option in Graphics with an extended beam at higher settings. | UE 5.4 editor build passed. Outdoor playtest pending. |
| **0.8.2** | Lowered the chase run threshold to 20 m, inclusive. | UE 5.4 editor build passed. In-game playtest pending. |
| **0.8.1** | Planted the Look Around stance beneath the robe in DemonPoseBlend. | All 135 search frames checked for boot motion and boot/robe intersections. In-game visual check pending. |
| **0.8.0** | During pursuit the demon runs at 4 m/s from 50 m and walks at 1.25 m/s below that distance. DemonRunCycle carries the baked run and robe motion. | Distance boundary and asset import checked; gameplay playtest pending. |
| **0.7.5** | Corrected Look Around shoulder, elbow and wrist alignment in the blended search pose. | Both wrists checked against the chest plane across all 135 authored frames. In-game visual check pending. |
| **0.7.4** | HouseDemon blends the current gait into and out of Look Around over 0.38 seconds using DemonPoseBlend. Reacquisition reverses the blend. | UE 5.4 editor build passed and simultaneous walk/search weights were verified on the saved level actor. Visual playtest pending. |
| **0.7.3** | Removed the 4.4 m limit on clear-floor pursuit and added local obstacle steering when furniture blocks the approach and navigation cannot provide a complete route. | Game-room navigation samples checked. Gameplay playtest pending. |
| **0.7.2** | Capture hides the roaming mesh from the player, lifts and tilts the camera, and frames the scream using frames 34–55. | Source eye positions sampled; in-game framing awaits playtesting. |
| **0.7.1** | Added a collision-checked walking approach at short range across navigation gaps. Capture playback begins on source frame 34 with additional camera clearance. | Editor navigation query reproduced a partial porch route. In-game verification pending. |
| **0.7.0** | Added 100 m forward sight and 10 m standing proximity awareness with visibility checks. The demon investigates its last sighting and plays LookAround. The capture camera plays ZombieScream. Both clips use retargeted FBX motion in Content/HouseDemon_PanelMoves. | In-game checks remain open for posture, search interruptions and capture framing. |
| **0.6.0** | Extended demon sight to 120 degrees and 12.5 m. Added the capture close-up, blackout and indoor relocation, Space to jump, Z to go prone, and graphics settings with bloom enabled by default. | UE 5.4 editor build passed. Map load verified the sight values, six indoor destinations and demon geometry cache. In-game checks remain open for capture framing and relocation, prone clearance, jumping and graphics changes. |
| **0.5.0** | Added the roaming House Demon with a 90-degree sight cone, 9 m range, visibility checks and a walking chase. | UE 5.4 editor build passed. Six full navigation paths were verified and saved. In-game sight transitions, doors and cloth playback await playtesting. |
| **0.4.1** | Added this graph, version history, and project instructions for keeping both current. | Project version and graph checked for consistency. |
| **0.4.0** | Added fixed slots 1–5, a highlighted selection, the bottom-left held-item model, lower-and-raise switching, and Q to drop the selected object as a physics pickup. | Unreal 5.4 editor build passed. Pickup, switching and drop behavior await in-game testing. |
| **0.3.0** | Added C to crouch, Shift to sprint, and a Controls page with a saved Hold or Toggle sprint preference. Added four water bottle pickups in the entry, living room, kitchen and upstairs. | Editor build passed. Crouch and the settings switch were checked in Unreal. All four bottle actors were confirmed in the saved map. Full sprint and pickup playtests were pending. |
| **0.2.0** | Corrected vertical mouse look and added a pause menu with Resume and Quit Game. | Mouse direction, pause shortcuts, Resume, and Quit Game were checked in Standalone. |
| **0.1.0** | Built the furnished first-person house prototype with porch spawn, doors, flashlight, six pickups and a five-slot inventory. | The saved map launched in Play in Editor. Porch spawn, front-door interaction and flashlight were checked. |














