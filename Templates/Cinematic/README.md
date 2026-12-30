# Cinematic | Skyrail Express

Watch Kestrel take off above a sea of clouds, slip through three arches and escape a closing gate.
The courier lights a beacon and lands at the far airfield.

Press Play for a 24-second flight with original aircraft and airfield sounds.
The film runs in real time, loops automatically and needs no input. A 16:9 viewport gives the full composition.

## Transport

The screen starts clear. On hosts with ImGui, press **F1** for a small shot and frame guide.
The same playback keys work without the guide. Live sound uses the Windows audio backend.
Headless sessions, hosts without an audio device and the Linux audio stub play the film silently.

| Key | Action |
| --- | --- |
| Space | Pause or continue here |
| R | Replay from the first frame |
| M | Mute or restore the flight audio |
| Left / Right | Pause and step one frame back or forward |
| Up / Down | Pause at the previous or next shot |
| 1 / 9 | Pause at the first or last frame |

The guide counts from 1 to 576. The shooting script and capture files use zero-based frame indices.
In the last shot, Down holds the final frame. Home and End also work on hosts that map those keys.

## Edit the film

Open `Scenes/Default.sparkscene` to change the scenery. The editor shows the opening pose.
In the Hierarchy, search for **Kestrel** and select it. Click **Frame (F)** in Scene View to
see the aircraft parked at the departure strip. This changes only the editor view.
The module samples `Source/Skyrail.h` at 24 editorial frames per second and interpolates between
frames during live playback. A cut belongs to its incoming shot.

| Frames | Shot | Action |
| --- | --- | --- |
| 0–47 | First light | The propellers spin up. The wheels begin to roll on frame 24 |
| 48–77 | Clear to roll | Follow the courier as it accelerates along the runway |
| 78–143 | Wheels up | See the wheels lift from the deck after frame 90 |
| 144–175 | Kestrel | Track back ahead of the courier through Amber Arch |
| 176–229 | The viaduct | Ride behind the exhaust as the pilot dives through Meridian Arch |
| 230–267 | Bank left | Watch the aircraft roll past North Arch from the side |
| 268–326 | The closing gate | Frame Kestrel through the narrowing gap. The doors meet on frame 325 |
| 327–367 | Ignition | Follow the bank away from the rails. The beacon ignites on frame 361 |
| 368–431 | Beyond the clouds | Reveal the sealed doors, the lit beacon and the departing aircraft |
| 432–479 | Final approach | Line up with the elevated arrival strip |
| 480–531 | Touchdown | Follow the wheels onto the runway on frame 504 |
| 532–575 | At rest | The aircraft stops on frame 552. The propellers come to rest on frame 570 |

Start with `Shots` to change a camera move. For a different flight path, edit `Flight` using metres,
metres per frame and degrees of bank. The tangent sets the heading, so moving a key also affects
how the aircraft aims between keys. Check the arch crossings on frames 174, 214 and 254. Check the doors
on frame 299 after changing the path. Use `CinematicModule::SeekFrame` for a precise stop.

Keep the names in `CinematicModule::Names` and the opening transforms of the moving parts intact.
The director uses the original rotor, lamp and trail offsets as local mounts. The gate halves
slide from their inner edges. The beacon expands across its base while staying seated on the tower.
The runtime tries `Startup.sparkscene` first, then `Scenes/Default.sparkscene`. A usable scene
needs the named camera and all fourteen animated mesh entities. Unloading releases the film's own scene.

The contact planes sit at 1 and 9 metres. The fixed landing gear holds the aircraft pivot 1 metre above
either deck. Each wheel turns according to the distance travelled and its own tread radius. The
propellers use the integral of their speed curve so a seek reproduces their phase without a warm-up.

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
and holds frame 575 at the end. Set `SPARK_CINEMATIC_CAPTURE_PREROLL` to an integer from 0 to 240
for extra warm-up updates. It defaults to 0. An invalid capture rate or preroll prevents loading.
Leave these settings unset for interactive playback.

With a preroll of 3, update indices 3 through 578 produce frames 0 through 575. In the Windows
host, `-exec` runs after presentation and `gfx_screenshot` requests the next frame. Queue one
screenshot per host frame from 2 through 577 inclusive and allow all 579 updates to complete.
Use a distinct output path for every frame. These options control the director's sampling.
The host or capture tool writes the images. For fixed-frame capture, pair the images with
`Assets/Audio/skyrail_flight.wav` starting at sample 0. The file contains 2,000 stereo sample pairs per
frame at 48 kHz. Runtime capture leaves audio playback off so recording speed cannot affect sync.

## License and original art

See the SparkEngine root license. The scenery, aircraft, painted sky and nine aviation motifs were
made for this film. [Asset notes](Assets/README.md) describe the artwork and regeneration process.
To rebuild in a disposable project copy, use Python 3.12.10 with NumPy 2.5.2, Pillow 12.3.0,
SciPy 1.18.1 and Blender 5.2.1 LTS. Run these commands in order from the project root.

```powershell
python -B ArtSource/daybreak.py --out .
blender --background --factory-startup --disable-autoexec --threads 2 --python-exit-code 1 --python ArtSource/skyrail.py -- --out .
python -B ArtSource/flight_foley.py
python -B ArtSource/daybreak.py --out . --credits
```
