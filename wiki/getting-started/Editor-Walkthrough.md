# Editor Walkthrough

A practical, hands-on guide to the SparkEditor. This page covers day-to-day workflows rather than exhaustive API details. For the full panel reference, see [SparkEditor](../gameplay-tools/SparkEditor.md).

> **Release boundary:** SparkEditor is a required Windows authoring product in the
> blocked and uncertified `stable-v1` profile. Panel descriptions are source-level
> guidance; registration, default visibility, and complete undo/gizmo behavior are
> separate gates. Collaboration, visual scripting, plugins, and non-Windows paths
> remain experimental or outside the profile.

---

## Opening the Editor

Build with `ENABLE_EDITOR=ON` and launch the separate `SparkEditor` executable.
The runtime hosts do not currently define an F1 editor-overlay toggle.

### The Start Page

The first time the editor opens, a **Start** tab sits in the centre of the
workspace. From it you can **Open Scene...**, start a **New Scene**, **Open
Project Folder**, **Reset workspace layout**, reopen one of your recent scenes,
or read the keyboard-shortcut sheet. Clear **Show at startup** to stop it
appearing; **Help > Welcome...** (or **View > Start Page**) brings it back, and
Esc closes it.

### Set up a workspace

Choose **Beginner** in the workspace menu for the scene, hierarchy, inspector
and files. **Advanced** adds profiling, history, console and game panels.
Rearrange tabs and use **Save Layout As...** to name your own arrangement.
The editor restores the last selected preset or named layout at startup.

In **Appearance**, use **Ctrl+F** to search settings. Try **Show status labels**
or **Show status patterns** to distinguish status without relying on color.
You can also assign an additional **Ctrl+Shift+F1** through **Ctrl+Shift+F12**
binding to any of eight actions. A key already in use identifies its owner.
Clear the old assignment before reusing the key.

Press **F1** in a panel to see a short example and open a related tool.
In the Material Editor, try dragging the preview to turn the model, or
switch between Studio and Unlit to separate surface color from lighting.
The CPU preview uses the material parameters and an albedo thumbnail.
Custom shaders and additional maps still need a check in the running game.

### Compare a scene edit

1. Open **Undo History**, enter a name such as `Before moving pickups` and choose **Capture**.
2. Move a coin in the Inspector, then select your checkpoint and choose **Compare**.
3. Review the changed fields. **Restore** applies the saved state as an undoable edit.

Checkpoints live in memory for the current scene, up to 16 entries and 64 MiB.
Use **Save Scene** to keep work between sessions.

### Bring in files and fix broken links

Drop a model and its companion files onto the editor. Check the destination
and filenames before confirming. Use an empty folder for linked sets such
as a glTF and its external buffer. Spark does not rewrite internal file references.
For a first material, try `Rock.obj`, `Rock_albedo.png`, `Rock_normal.png`
and `Rock_roughness.png`. Select the model and use **Create material**.
To repair a missing project mesh or material, use **Find missing assets**
in the Inspector, drag a replacement of the same type onto the row and
undo the change if necessary.

Changes to the selected asset or the current folder refresh the Asset Browser.
The Material Editor reloads valid external changes to the selected clean
`.spkmat` file. If you have unsaved changes, duplicate the material before
reopening it.

### Run and reload a scene script

For a Script component on an active object, use a path like
`Assets/Scripts/Spinner.as`, class `Spinner`, and a blank module name or
`Spinner`. Keep the file directly in that folder. Review the project code
before enabling it. Press F5 and open **Script Editor > Hot Reload**.
Choose **Run trusted scripts this session** only if you trust the scripts
attached to this scene. This permission ends when you stop play.

Enable **Hot Reload** to watch those modules for edits. Save the source and
check the panel for the result. A compile error leaves the last working
version running. Correct the error and save again.

### The Status Bar and Notifications

The bar along the bottom of the window shows the editor mode (EDIT, or PREVIEW
with the whole bar in the ember accent while a play preview or launched game
runs), the engine connection, the project and the scene (marked `*` with
unsaved changes), selection counts, FPS and frame time, a notification bell and
the UI scale. Messages from the editor appear as toasts in the bottom-right
corner: Info and Success disappear after 4 seconds, Warning after 8, and Error
stays until you close it. Point at a toast to pause it, and click the bell to see
the last 50 messages.

---

## Default Layout

The core panels visible by default are:

| Panel | Position | What it does |
|-------|----------|--------------|
| **Scene View** | Center | 3D viewport with editor gizmos and camera controls |
| **Hierarchy** | Left | Tree view of all entities in the scene |
| **Inspector** | Right | Property editor for the selected entity |
| **Asset Browser** | Bottom | Project file browser with thumbnails |
| **Console** | Bottom | Log output, command input, and filtering |
| **Game View** | Tab (center) | In-game camera preview with HUD |

Registered panels can be dragged, docked, resized, or closed. The **Window** menu can reopen the panels that the current editor build registers; the 64-header inventory is not a registration or release-certification count.

---

## Scene View Navigation

The Scene View is your primary 3D viewport.

| Input | Action |
|-------|--------|
| Right-click + drag | Orbit camera |
| Middle-click + drag | Pan camera |
| Scroll wheel | Zoom in/out |
| Click entity | Select it |
| W | Translate gizmo (implemented path) |
| E | Select rotate mode (current transform application is incomplete; `EDT-210`) |
| R | Select scale mode (current transform application is incomplete; `EDT-210`) |

### Render Modes

The Scene View toolbar lets you switch between render modes:

- **Shaded** — Full PBR rendering (default)
- **Wireframe** — Wireframe overlay
- **Unlit** — No lighting, diffuse color only
- **Normals** — Visualize surface normals

### Grid and Snapping

- The grid is visible by default (toggle in Editor settings)
- **Snap to grid** is enabled by default with 1.0 unit spacing
- Change grid size in `settings.ini` under `[Editor]`: `GridSize = 0.5`

---

## Working with Entities

### Creating Entities

- **Hierarchy panel** → Right-click → "Create Entity"
- Or use the **Object Placement** panel (Window → Object Placement): **Quick Place** and **Place Selected** create real, undoable entities from the editor's entity templates. The brush/line/grid/scatter modes, align mode, and snap settings are authored in the panel but not yet read by the viewport

### Selecting Entities

- Click in the **Scene View** to select
- Or click in the **Hierarchy** panel
- The selected entity highlights in the viewport and the Inspector shows its components

### Editing Components

The **Inspector** panel displays all components attached to the selected entity:

- **Transform** — Position, rotation, scale (always present)
- **MeshRenderer** — 3D mesh and material
- **RigidBody** — Physics body settings
- **Light** — Point, directional, or spot light
- **AudioSource** — Sound emitter
- **Camera** — Camera parameters
- And many more component types

Click **Add Component** at the bottom of the Inspector to attach new components.

### Undo / Redo

Some scene-edit operations participate in the command stack; complete operation coverage remains blocked by `EDT-210`:

- **Ctrl+Z** — Undo
- **Ctrl+Y** — Redo
- Open the **Undo History** panel to see the full command stack and jump to any point

---

## Content Creation Panels

### Material Editor

Open from **Window → Material Editor**. Edit PBR material properties:

- **Albedo** — Base color and texture
- **Metallic / Roughness** — PBR parameters with texture slots
- **Normal Map** — Surface detail
- **Emission** — Self-illumination
- **AO** — Ambient occlusion

Drag textures from the Asset Browser into texture slots. The live preview sphere updates in real-time.

### Particle Editor

Open from **Window → Particle Editor**. Configure GPU particle emitters:

- **Emission** — Rate, burst count, shape (point, sphere, cone, box, circle)
- **Appearance** — Color gradient over lifetime, size curve
- **Physics** — Gravity, drag, collision
- **Sub-emitters** — Particles that spawn particles
- **Trails** — Ribbon trail rendering

### Sprite & Tilemap Editors

For 2D games:

- **Sprite Editor** — Configure source rects, pivots, pixels-per-unit, sorting layers
- **Sprite Animation Editor** — Frame-based animation with timeline, onion skinning, and sprite sheet auto-slice
- **Tilemap Editor** — Paint tiles with brush, fill, and rectangle tools. Supports collision tiles, layers, and auto-tiling

### Terrain Editor

Open from **Window → Terrain Editor**. Sculpt heightmap terrain:

- Paint height with raise/lower/smooth/flatten brushes
- Paint textures with blending layers
- Integrated with the physics system for collision

---

## Gameplay & Design Panels

### Visual Script

1. Select one object in **Hierarchy**. Open **Visual Script** and choose **New**.
2. Choose the movement starter. **D** moves the object one step along X.
   Change the key on the input node or the distance on **Add**. For a first
   experiment, use a stationary prop with no gameplay controller.
3. **Compile & Attach** saves the editable graph and generates AngelScript in
   `Assets/Scripts`. Use a name such as `VS_Move`. A conflicting Script on
   the selected object blocks attachment. Undo removes the attachment and
   keeps the files. A saved graph alone does not run.
4. Press **F5**, then enable **Run trusted scripts this session** under
   **Script Editor > Hot Reload** after reviewing the code. Focus the game
   and tap D. Release before pressing again. To test a new distance during
   play, enable **Hot Reload**, edit the graph, and compile again.

The welcome starter prints at startup. The score starter adds ten points on
each new E press and prints the total. Use a new graph name to preserve
manual edits to a generated `.as` file.

### Prefab Editor

Select a standalone object, for example a Cube with a material and a tint.
Use **From Selection** and give the prefab a new name. The editor saves
it under the project's `Prefabs` directory. **Instantiate** creates a
selected copy at the saved transform. Move it to see both objects. Undo
returns to your prior selection. Each instance is independent.

Use one root object without children. Supported components include a
transform, mesh, light, camera, rigid body, collider, spawn point, sprite,
audio source and particle emitter. The editor rejects unsupported components
instead of silently dropping them. Attach scripts after making the instance.

### Weapon Editor

Open from **Window → Weapon Editor**. It is a balance calculator (DPS chart and comparison table); edits are session-only -- the panel cannot save and no game module reads them:

- Damage, fire rate, magazine size, reload time
- Accuracy, range, recoil pattern
- DPS chart for quick comparison
- Side-by-side weapon comparison table

### AI Editor & Debug

- **AI Editor** — Create behavior tree templates with Selector, Sequence, Action, Condition, Decorator, and Parallel nodes
- **AI Debug** — Inspect available agent diagnostics and panel views. State preview does not run AI or produce live game-agent data; use a separately launched game for gameplay diagnosis.

### Dialogue Editor

Open from **Window → Dialogue Editor**. Author branching dialogue trees:

- Create text, choice, branch, event, and end nodes
- Assign speakers, animations, and voice clips
- Set conditions on choices (requires variables set in the Condition Editor)

### Cinematic Sequencer

Open **Game View** and **Cinematic Sequencer** together. Keep Game View visible
while previewing or exporting. A scene Camera is required. In Platformer Kit
open the take named `Windpost` to try a six-second camera move.

1. Frame the scene in Game View. Place the playhead and choose **Key Game View**.
2. Choose **Release preview** to move the camera again. Advance the playhead
   and add a second key. Scrub to check the move. Mark a cut to hold the
   previous shot until this key.
3. Enter a cue name and a project-relative WAV path such as
   `Assets/Audio/Showcase/jump.wav`. Choose **Add at playhead** and audition.
4. **Save new** writes a named `.sparkseq` at the project root. Choose a new
   name for each take. Keep the source audio in the project.

On Windows, choose **Capture** in Game View. A screenshot saves a PNG. A live
recording captures the Game View camera without editor overlays or audio.
**Export sequence** samples the saved or in-memory camera keys at fixed
intervals. MP4 uses H.264 at 1280 by 720 with stereo AAC for WAV cues. Use
PCM16 mono or stereo cues. GIF is silent at 640 by 360. The time limits are
15 seconds for GIF and two minutes for MP4. Click a saved result to copy
its path. Closing the view interrupts a sequence export.

To render a named take on Windows, run
`SparkEditor.exe --project "C:\My Project\PlatformerKit.sparkproject" --render-mp4 Windpost`.
Use `--render-gif` for GIF. Output goes to the project's `Captures` folder.

### Event Response Panel

Open from **Window → Event Response**. Build "When/If/Then" gameplay rules without code:

- **When** — Choose a trigger event type
- **If** — Add conditions (AND/OR groups)
- **Then** — Define actions to execute

---

## Physics Panels

### Physics 3D

Open from **Window → Physics 3D**. Configure the Jolt Physics world:

- Set gravity, timestep, substep count
- Toggle debug visualization (wireframes, AABBs, contacts, constraints)
- Quick-add primitive shapes (box, sphere, capsule, cylinder)
- Physics material presets
- Raycast testing tool

### Physics 2D

Open from **Window → Physics 2D**. For 2D physics:

- World gravity settings
- Collision layer matrix editor
- Body inspector
- Spatial hash grid visualization

---

## Audio

### Audio Mixer

Open from **Window → Audio Mixer**:

- Master / SFX / Music volume sliders
- Mix bus hierarchy with VU meters
- DSP effects (reverb, EQ, compressor)
- Active sound monitoring
- Sound bank browser
- Reverb zone configuration

---

## Project Management

### Project Settings

Open from **Window → Project Settings**. Tabbed categories for all engine settings:

- Graphics, Rendering, Post-Processing, Audio, Controls
- Physics, AI, Player, Gameplay, Camera
- Network, Scripting, Animation, Editor, Logging

Open **Graphics** and select an adapter to see a suggested starting tier
based on dedicated video memory. Compare the illustrated presets and the
Current and Preview columns. The illustrations do not render your scene.
Apply the tier, then choose **Save** to update your per-user `settings.ini`.
This affects subsequent game launches across projects. **Reload** discards
pending edits across categories after confirmation.

### Check framing and frame times

In **Game View**, choose a phone, tablet, handheld or ultrawide aspect
ratio. Turn on **Safe area** to check the approximate margins. Test actual
performance and cutouts on the target device.

Press **F5**, open **Performance Profiler**, start profiling, and select
**F5 game**. Compare typical frame times with the slowest samples and the
frame budget. A high 95th percentile means at least one frame in twenty
takes roughly that long or longer. These intervals include display waits
and frame limiting. Use a GPU profiler to isolate rendering costs.

### Build & Cook

Save your scene and any pending asset edits. Open **Build & Cook**. The
standalone actions use the installed player and the same module selection
as F5. No compiler is required for bundled starters.

- **Export game** creates a fresh game folder under `Build/Exports`.
- **Export ZIP** adds a sibling archive. Extract the entire folder before playing.
- **Installer** builds a Windows per-user setup program with an installed
  NSIS toolchain. Choose a fresh destination.
- **Launch game** starts the exported player. **Copy path** copies its location.

If the scene uses scripts, review the attached code first. **Include and run
attached scripts** authorizes copying its source and executing it during
verification and in the exported game. Keep this unchecked for other projects.
The export checks a bounded headless launch before publishing. Run the result
on your target hardware to check graphics, sound and input. The separate local
build controls do not perform the reserved texture, audio or mesh conversions.

Run `SparkGame.exe` on Windows. On Linux, extract with a tool that preserves
executable permissions, keep `bin` and `lib` together and run `./bin/SparkGame`.
If the player reports missing runtime files, reinstall the full runtime
and export again. Keep the license and third-party notices with the game.

### Keep saves across updates

After the first successful game export, keep `.spark-game-id` in your
project root. Include it in source control and when moving the project.
The player uses this identity to keep each game's save slots separate.
On Windows, look in `%LOCALAPPDATA%\SparkEngine\Games\<id>\Saves`.
The export check uses a temporary saves folder.

If you copy a project to make a **different game**, remove the identity
file from the new copy before its first export. Keep the original file
when shipping an update so players can continue from their existing saves.

### Game Module Selector

Open from **Window → Game Module Selector**:

- Scan for available game module DLLs
- Toggle modules active/inactive
- Generate `spark.modules.json` manifest

---

## Debugging Panels

### Debug Visualizer

Open from **Window → Debug Visualizer**. Toggle overlays:

- Physics (colliders, AABBs, contacts, raycasts, velocities)
- Navigation (navmesh, paths, agents)
- Audio (listener position, source ranges)
- Camera and light debug
- Performance overlays (FPS, draw calls, triangle count)

### Scene Statistics

Open from **Window → Scene Statistics**:

- Entity counts and component breakdowns
- Rendering statistics (draw calls, triangles, batches)
- Physics body counts
- Memory usage
- Performance graphs with history

### Event Monitor

Open from **Window → Event Monitor**. Watch the EventBus in real-time:

- Filter by event type or category
- Color-coded by category
- Useful for debugging event-driven systems

### Coroutine Debug

Open from **Window → Coroutine Debug**. Monitor active coroutines:

- Status (running, suspended, completed, failed)
- Elapsed time and wait states
- Cancel coroutines individually

---

## State Preview and Launch Game

Choose **First playable scene** on the Start page or Help menu for a guided first
run. In Platformer Kit, choose **Select Coin 1**, then **Move X by +0.5 m** or
adjust X in Inspector. The movement is a normal undoable edit. You can end the
guide at any time without saving.

Open a starter project, move an object in the scene and press **F5** or click
**Play**. The editor launches SparkEngine with the current scene, including
unsaved edits. A compatible local module takes priority over the bundled
starter. If several builds match, select one in **Game Module Selector**.
**Shift+F5** stops only your F5 session. **F6** opens **Play Control** for
manual games, servers and clients.

Try moving a collectible in the Inspector while the game runs. Supported
templates apply authored changes without resetting unrelated player movement.
The editor publishes an atomic copy under `.spark/Play` in the project.
Saving remains a separate decision. Stopping discards the play copy and
does not copy simulation changes back into the scene. Restart play after
changing required gameplay bindings or removing the active camera. Custom
modules must load a template scene session to receive live edits.

The **State Preview Toolbar** runs local counters only. It does not tick
game physics, AI, scripts, audio or a game module.

| Button | Action |
|--------|--------|
| **Start** | Enter state preview; no gameplay runs |
| **Pause** | Pause the preview state counter |
| **Stop** | Exit state preview and restore the editor snapshot |
| **Step** | Advance one preview state frame, not a game frame |

### Time Scale

The toolbar includes a time-scale slider with presets:

- **0.25x** — Quarter preview-counter speed
- **0.5x** — Half speed
- **1x** — Normal
- **2x / 4x** — Fast-forward

These settings scale preview state time, not gameplay simulation speed.

### Subsystem Toggles

The preview exposes flags named for these subsystems:

- Physics, AI, Audio, Animation, Scripting, Particles

These flags affect preview counters only. They do not enable, disable, or
exercise the actual subsystems, so they cannot isolate gameplay bugs.

---

## Collaborative Editing

Collaborative editing is an experimental implementation outside `stable-v1`; the following is development guidance rather than a release-support claim:

1. Open **Window → Collaboration**
2. One user clicks **Host** to start a session
3. Others click **Join** and enter the host address
4. Entity locks prevent two users from editing the same object simultaneously
5. The activity log shows who is editing what

See [Collaborative Editing](../subsystems/Collaborative-Editing.md) for details.

---

## Customization

### Appearance and Themes

Open **View > Appearance...** (Help > Themes... opens the same window). There you
choose:

- the **palette**: Ember Studio (default), Cobalt Forge or Graphite Signal, or a
  custom theme you imported;
- the **appearance**: Dark, Light, High Contrast, or Match Windows;
- the **density**: Standard, or Compact for smaller controls (text never shrinks);
- the **UI scale**: Auto (your monitor's display scale) or a fixed 75-200 %;
- **Always show keyboard focus**, **Reduce motion**, **Show status bar** and
  **Show Start page at startup**.

Your choices apply immediately and are remembered the next time you start the
editor. To try a palette for one session only, start the editor with
`--theme "Cobalt Forge"`.

### UI Scale

| Shortcut | Action |
|----------|--------|
| Ctrl+= (or keypad +) | Make the UI larger by 12.5 % |
| Ctrl+- (or keypad -) | Make the UI smaller by 12.5 % |
| Ctrl+0 | Back to Auto (the display scale) |

The same commands are in **View > UI Scale**, and clicking the percentage on the
status bar resets it. On Windows the editor follows each monitor's scale when you
drag it between monitors.

### Panel Visibility and Layouts

- Registered panels are accessible from the **Window** menu; the repository's
  64 `*Panel.h` classes are a source inventory, not a visibility guarantee
- Drag panels to rearrange the layout
- Layouts persist between sessions
- Save, load, delete and reset named layouts from the **Window** menu or from
  the layout menu at the right end of the toolbar; **Save Layout As...** asks for
  a name, and deleting a layout asks for confirmation

Layouts saved by an earlier editor open with the bottom panels about 26 px
shorter the first time, because the status bar no longer covers the dock area.
Save the layout again to keep the new size.

---

## Keyboard Reference

| Shortcut | Action |
|----------|--------|
| F3 | Toggle FPS stats |
| ` (Backtick) | Toggle console |
| W | Translate gizmo |
| E | Select rotate mode (transform application incomplete) |
| R | Select scale mode (transform application incomplete) |
| Ctrl+Z | Undo |
| Ctrl+Y | Redo |
| Ctrl+S | Save scene |
| Ctrl+P | Command palette |
| Ctrl+F | Search panel |
| Ctrl+= / Ctrl+- | UI scale up / down |
| Ctrl+0 | UI scale back to Auto |
| Esc | Close the Start page |
| Delete | Delete selected entity |

---

## See Also

- [SparkEditor](../gameplay-tools/SparkEditor.md) — Full panel reference and architecture details
- [Artist Workflow Guide](Artist-Workflow-Guide.md) — Asset creation workflows
- [Quick-Start Tutorial](Quick-Start-Tutorial.md) — Your first 10 minutes
- [Configuration Reference](../advanced/Configuration-Reference.md) — All settings and console commands
