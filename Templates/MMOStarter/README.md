# MMOStarter

A bounded MMO frontier slice with character setup, faction choice, a capture objective, pursuing bot combat, chat,
respawn, and spawn protection. The session opens in Lumenreach, a lantern-lit market court at the Aether Gate.

This installed-SDK sample models a bounded local session rather than claiming production MMO scale. Its deterministic
state covers server/client startup, character validation, faction choice, capture progress, a pursuing training bot,
bounded chat history, death, timed bot/player respawns, and fair spawn protection. Networking adapters can be added
around these rules through public SDK services.

## Configure and build

```powershell
cmake -S . -B build -DSparkEngine_DIR="<sdk>/lib/cmake/SparkEngine"
cmake --build build --config RelWithDebInfo
```

Load `MMOStarter.dll` through `spark.modules.json`; the scene is `Scenes/Frontier.sparkscene`.

## Controls

With a real engine context the template starts a bounded local session as `Astra` on the Azure faction.

- `W`, `A`, `S`, `D` -- move Astra while the chase camera follows
- `Space` -- strike the training bot while in range; it respawns after four seconds until the objective is secured
- `E` (hold) -- capture the frontier beacon while standing nearby
- `1` / `2` -- switch between the Azure and Ember factions
- `H` -- apply 25 self-damage to demonstrate death, a three-second respawn, and 1.5 seconds of spawn protection
- `T` -- submit the canned local faction-chat message
- `R` -- restart the entire session from scene-authored spawn transforms

## Playable loop

1. Move toward the bot and practice the edge-triggered melee attack. Its HUD indicator reacts to damage and respawn.
2. Approach the floating cyan crystal in the middle of the court. From spawn, walk forward along the west side of
   the gold circle. Hold `E` within five metres of the beacon for five seconds. The larger gate behind it is scenery.
3. Secure the objective to stop the bot encounter and show the result state, or press `R` to replay with another faction.

## Lantern Post

Three winged couriers patrol the entrance to Lumenreach. Press **T** to send a local
faction message. The couriers rise, an envelope appears over Astra and the training card
acknowledges delivery. The couriers are local scenery. They give way to moving characters
and do not affect collision, chat history, player counts or the encounter.

- The left shield follows **1** and **2**. Its bars show health and mana. The seal around
  Astra glows more brightly during spawn protection.
- The centre card guides you to the beacon. Each second of capture lights one of five
  lamps. Releasing **E** preserves partial progress.
- The right card shows the bot's health in thirds. A red seal marks a clear melee strike.
  A blue bar tracks the wait for a defeated bot to return.
- **F2** suspends the couriers and their effects during the showcase. **R** restarts the
  local session and clears transient effects.

The optional set uses the stock market scale, orientation and ground level. Translating
the market on the ground plane moves its routes. Older scenes, headless sessions and
projects missing the optional files keep the original encounter. With graphics available,
the original three HUD sprites are the fallback. The new instrument projection assumes
the bundled camera's 58-degree vertical field of view. Check framing if you edit the lens.

## Aether Crown

In the bundled court, follow the two lantern trails above the crystal. Holding **E**
draws them closer. When the beacon is secure, the crown flares and both trails
take your faction colour. A successful strike sends a ring from Astra to the
drone, with a lower impact sound on the finishing hit. Astra's stride follows
distance travelled. Her casting pose and the drone's hover and recoil are drawn
without moving the camera or changing melee range.

The effects reuse the Lantern Post models and pause during the tour. The optional
project files `Assets/Audio/Showcase/strike.wav` and `Assets/Audio/Showcase/portal.wav`
play on a successful hit and on capture completion, respectively. Either can be
omitted independently.

## Court layout

The models face local negative Z. Astra turns with actual movement and the drone follows a clear route to melee
range. The beacon, gate, vendors and lanterns have solid footprints. Crossing a transport disc raises the actors
to the pad height. The chase camera pulls inward near the scenery, then eases back out in open space.

`Source/LumenreachCourt.h` binds the static layout when it finds the **Lumenreach Guild Market** mesh at
scene load. Older scenes with a single West Relay keep their open terrain. If an actor starts inside scenery,
the controller places it on the nearest free navigation cell. The market uses conservative,
axis-aligned bounds measured from its Blender assembly, including tree canopies. The drone uses a half-metre
grid for detours. Update the bounds and the baked pavement shadows when changing the static meshes. The
market supports translation on the ground plane at its authored scale and rotation. The sky and portal use
separate meshes, with the aperture attached to the Frontier Relay itself.

## License and assets

See the SparkEngine root license and package provenance files.

## Showcase tour

Press **F2** to visit Survey Outpost, Drone Repair Yard, and Transit Checkpoint in order.
The fourth press resumes the regular camera and simulation. Each stop creates a pair of display props and removes the previous pair.
Astra and the roaming drone are hidden during the tour. Gameplay resumes with their prior life states.
Use `GetShowcase()` for the authored poses and atmosphere, and `GetShowcaseView()` and `GetShowcaseSeconds()`
to inspect the active shot and its elapsed time.

Staging the optional badge and entry cue keeps the Royal Court floor and its capture markings. Run
`python tools/pbr/stage_showcase.py MMOStarter <new-project-directory>` from the engine checkout.
Build the new copy against SDK 17. The source template can run the tour without the shared media.

## Runtime asset sheet

`Assets/mmo_starter_runtime_sheet.png` is the normalized 3x3 sprite sheet used by the runtime HUD. `Assets/runtime_sheet.json` gives nine stable, named 418x418 source rectangles with transparent gutters. The larger atlas remains concept and reference art; other sheet consumers should use the descriptor rather than guessing coordinates.
