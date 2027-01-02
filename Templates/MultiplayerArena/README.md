# MultiplayerArena legacy template

MultiplayerArena is a bounded local arena simulation retained for compatibility outside the eight-template editor registry. It demonstrates lobby readiness, symmetric cyan-versus-magenta starts, countdown, scoring, respawn timers, and a deterministic match end without claiming a live network transport or dedicated server.

> **stable-v1 support boundary:** [`stable-v1`](../../docs/site/readiness.json) is blocked and uncertified; its exact host is Windows 11 x64. MultiplayerArena is a legacy, outside-profile local-simulation example and is not stable-v1 release or networking evidence. Its CMake project builds a shared module, not a bundled host/server executable, and no current fixture proves a live packaged match.

The fixed team IDs exposed to host adapters are `1` for cyan and `2` for magenta.

On Ion Court, cyan's single-fin Surge and magenta's twin-fin Pulse start on opposite lit rings. The dashed circle around the shield shows the three-unit attack distance for a player standing at center. The shield is a match indicator. It appears in regulation and overtime and grants no power-up. The smaller floor lights near the corners are route markers.

The reflected `Scenes/Arena.sparkscene` uses the original models and local palettes in `Assets/Models/IonCourt`. The [art notes](Assets/README.md) describe how to rebuild the kit in Blender. Configure the generated project against an installed SparkEngine SDK with CMake 3.25 or newer.

The CMake target produces `MultiplayerArena.dll` on Windows and copies `Assets` beside that module; it does not create a launcher, game host, network transport, or dedicated server. `spark.modules.json` is a module declaration for a separately supplied compatible host. The generic CLI package fixture checks content/launcher assembly with fabricated module and host files and a mocked subprocess, not live process or network behavior.

## Match presentation

During the countdown the camera sweeps around center court as paired sparks travel from the spawn rings to the shield. The camera settles before movement unlocks. Narrow windows pull back to keep the sidelines in view. The corner nodes pulse in sequence and speed up in overtime. The duelists face their actual movement, including slides along cover. A successful strike sends sparks out from the eliminated player's last position.

The optional project-local files `Assets/Audio/Showcase/shield.wav` and `Assets/Audio/Showcase/blast.wav` play once at kickoff and once per accepted elimination respectively. Missing audio leaves local play available. The camera sweep and graphical effects use the four named court nodes and require both relay model files. Legacy scenes without these parts retain their original camera. The headless match needs no extra entities.

## Local simulation inputs

When a compatible host supplies an ECS world and input adapter, the module maps cyan to `WASD`/`F` and magenta to `IJKL`/`O`. Its local deterministic rules use a five-second countdown, a first-to-three target, a 90-second limit, a three-unit attack range with line of sight, and a three-second respawn delay. `R` resets scores, symmetric spawn positions, readiness, and the countdown. No socket, replication, remote-client, or authoritative-server path is exercised here.

## Deterministic rule checkpoints

`Tests/TestTemplatesCompile.cpp` exercises lobby transitions, opposing-team validation, scoring, respawn, overtime, and headless scene ownership. The following describe those local rules and intended host checks; they are not recorded live-play, package-launch, or networking results:

1. Cyan and magenta begin at opposite six-unit spawn points under their matching lights, facing the center marker.
2. Neither player moves during the five-second countdown. After it ends, both stay inside the nine-unit arena clamp.
3. Press the attack key within three units with a clear line to the opponent. A hit scores once and hides the eliminated duelist for three seconds. If cover blocks an attack, release the key and press it again after stepping clear.
4. First to three ends the match. If the 90-second clock expires tied, the phase enters overtime; otherwise the leader wins. `R` returns to the ready lobby loop.

The four corner pylons and the four blue and pink cover panels block both local movement and attacks. Each player slides along cover with a 0.65-unit foot radius. To move or resize a panel in the editor, keep its name and mesh renderer, then adjust its position on the XZ plane, yaw and positive X/Z scale. The scene uses flat ground and upright obstacles. The perimeter uses the nine-unit movement limit. These are local controls only. The host-facing scoring API and networking behavior are unchanged.

All source and repository-original artwork are covered by the SparkEngine repository license. No third-party content is bundled.

## Showcase tour

Press **F2** to visit Cyan Equipment Bay, Magenta Equipment Bay, and Spectator Gantry in order.
The fourth press resumes the regular camera and simulation. Each view creates a pair of display props, then removes them on a view change, exit or unload.
Use `GetShowcase()` for the authored poses and atmosphere, and `GetShowcaseView()` and `GetShowcaseSeconds()`
to inspect the active shot and its elapsed time.

For the optional textured floor, badge, and entry cue, run
`python tools/pbr/stage_showcase.py MultiplayerArena <new-project-directory>` from the engine checkout.
Build the new copy against SDK 17. The source template can run the tour without the shared media.

## Runtime asset sheet

`Assets/multiplayer_arena_runtime_sheet.png` is the normalized 3x3 sprite sheet referenced by the module's HUD setup. `Assets/runtime_sheet.json` gives nine fixed, named 418x418 source rectangles with transparent gutters. The larger atlas remains concept and reference art; other sheet consumers should use the descriptor rather than guessing coordinates.
