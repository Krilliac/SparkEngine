# Cinematic | Skyrail Express

Kestrel slips through three arches, outruns a closing gate and lights the beacon above a sea of clouds.
Press Play for a silent 12-second film. It runs in real time, loops automatically and needs no input.
The opening shot looks back from the starboard bow. A 16:9 viewport gives the full composition.

## Transport

The screen starts clear. On hosts with ImGui, press **F1** for a small shot and frame guide.
The same playback keys work without the guide.

| Key | Action |
| --- | --- |
| Space | Pause or continue here |
| R | Replay from the first frame |
| Left / Right | Pause and step one frame back or forward |
| Up / Down | Pause at the previous or next shot |
| 1 / 9 | Pause at the first or last frame |

The guide counts from 1 to 288. The shooting script and capture files use zero-based frame indices.
In the last shot, Down holds the final frame. Home and End also work on hosts that map those keys.

## Edit the film

Open `Scenes/Default.sparkscene` to change the scenery. The editor shows the opening pose.
The module samples `Source/Skyrail.h` at 24 editorial frames per second and interpolates between
frames during live playback. A cut belongs to its incoming shot.

| Frames | Shot | Action |
| --- | --- | --- |
| 0–31 | Kestrel | Track back ahead of the courier through Amber Arch |
| 32–85 | The viaduct | Ride behind the exhaust as the pilot dives through Meridian Arch |
| 86–123 | Bank left | Watch the aircraft roll past North Arch from the side |
| 124–182 | The closing gate | Frame Kestrel through the narrowing gap. The doors meet on frame 181 |
| 183–223 | Ignition | Follow the bank away from the rails. The beacon ignites on frame 217 |
| 224–287 | Beyond the clouds | Pull back to reveal the sealed gate, the lit beacon and the departing aircraft |

Start with `Shots` to change a camera move. For a different flight path, edit `Flight` using metres,
metres per frame and degrees of bank. The tangent sets the heading, so moving a key also affects
how the aircraft aims between keys. Check the arch crossings on frames 30, 70 and 110. Check the doors
on frame 155 after changing the path. Use `CinematicModule::SeekFrame` for a precise stop.

Keep the names in `CinematicModule::Names` and the opening transforms of the moving parts intact.
The director uses the original rotor, lamp and trail offsets as local mounts. The gate halves
slide from their inner edges. The beacon expands across its base while staying seated on the tower.
The runtime tries `Startup.sparkscene` first, then `Scenes/Default.sparkscene`. A usable scene
needs the named camera and all ten animated mesh entities. Unloading releases the film's own scene.

## Build from an installed SDK

Configure from the project directory with the SparkEngine GameModules SDK and a C++23 compiler.

```powershell
cmake -S . -B build -DSparkEngine_DIR="<sdk>/lib/cmake/SparkEngine"
cmake --build build --config RelWithDebInfo
```

Load the module through `spark.modules.json` from the project directory. On Windows the library
is `Cinematic.dll`. Keep the `Assets` and `Scenes` trees together with the project.

## Record a repeatable take

For a recording process, set `SPARK_CINEMATIC_CAPTURE_FPS=24`. The first update samples frame 0.
Each following update advances one frame. Capture ignores wall time and playback keys, hides the guide
and holds frame 287 at the end. Set `SPARK_CINEMATIC_CAPTURE_PREROLL` to an integer from 0 to 240
for extra warm-up updates. It defaults to 0. An invalid capture rate or preroll prevents loading.
Leave these settings unset for interactive playback.

With a preroll of 3, update indices 3 through 290 produce frames 0 through 287. In the Windows
host, `-exec` runs after presentation and `gfx_screenshot` requests the next frame. Queue one
screenshot per host frame from 2 through 289 inclusive and allow all 291 updates to complete.
Use a distinct output path for every frame. These options control the director's sampling.
The host or capture tool writes the images.

## License and original art

See the SparkEngine root license. The scenery, aircraft, painted sky and nine aviation motifs were
made for this film. [Asset notes](Assets/README.md) describe the artwork and regeneration process.
To rebuild in a disposable project copy, use Python 3.12.10 with NumPy 2.5.2 and Pillow 12.3.0,
plus Blender 5.2.1 LTS. Run the texture, model and credits passes in order from the project root.

```powershell
python -B ArtSource/daybreak.py --out .
blender --background --factory-startup --disable-autoexec --threads 2 --python-exit-code 1 --python ArtSource/skyrail.py -- --out .
python -B ArtSource/daybreak.py --out . --credits
```
