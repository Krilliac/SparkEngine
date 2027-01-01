# Tempest / Pressure

A 50 second SparkEngine D3D12 night passage. The film includes lightning
flashes and thunder. Start at low volume.

## Build and reproduce

Use x64 MSVC and a Windows SDK with DXC. Configure Examples/Tempest as a
standalone Ninja Release project. Set SPARK_BUILD_DIR to a matching SparkEngine
Release tree. Build target Tempest. Keep the adjacent Cinderfall directory
for its queue, timing and readback helpers. Keep both DXC runtime DLLs and
all four shaders next to the executable.

From the example source directory with the built executable on PATH, use
fresh existing directories. Use a new file for each export. The interactive
player synthesizes the mix directly and does not need a WAV. Storm.py verifies
the exported mix.

    python CheckDynamics.py path/to/Tempest.exe
    Tempest.exe --trace trace.csv
    Tempest.exe --events events.csv
    Tempest.exe --check-preview
    Tempest.exe --check-pressure
    Tempest.exe --pressure-trace pressure.csv
    Tempest.exe --no-pressure --trace control.csv
    Tempest.exe --check-fluid
    Tempest.exe --check-water
    Tempest.exe --check-audio
    Tempest.exe --audio Tempest.wav
    Tempest.exe --turn Tempest-Turn.wav
    python Storm.py path/to/Tempest.exe
    Tempest.exe --proof D:\proof 3
    Tempest.exe --capture D:\master 0 3000 60 1920 1080 4
    Tempest.exe --benchmark 0 3000 60 1920 1080 4

The capture writes 23.2 GiB of silent BGRA images with zero-based frame IDs.
Mux the stereo WAV from sample zero. Quality selects 1-4 subpixel samples
at the same instant so samples never cross a cut. Benchmark skips readback. GPU draw duration
alone does not measure presented frame pacing.

## Interactive controls

Launch Tempest.exe with no arguments. Escape closes the window.

| Key | Effect |
| --- | --- |
| Space / R | Pause or continue / replay |
| [ and ] / comma and period | Seek one second / step one frame and pause |
| V | Toggle a vertical section through the water 21 m to starboard |
| F | Switch between the film and a free camera |
| WASD, Q/E, Shift | Fly, change altitude, move faster |
| Right drag or arrows | Look around |
| 1/2, 3/4, 5/6 | Decrease/increase sea, wind and buoyancy respectively |
| Ctrl+S / Ctrl+O | Save/load Tempest.preset beside the executable |
| Home | Reset environmental controls and camera |

In SparkEditor open Cinematic Sequencer and expand Tempest preset.
Export three whitespace-separated values for sea state (0-1.25), wind
(0-1.25) and buoyancy (0.8-1.2). Load with Ctrl+O from the location
above or pass --preset FILE. Use --controls 0 0 1 for calm water.
The first launch calculates the whole storm before opening the player.
After launch, changes to sea, wind and buoyancy run on one background CPU
worker. The title bar shows the requested values and calculation progress.
Keep playing or pause at a shot to compare settings. The old storm and
sound continue until the new motion and water are ready at the playhead.
Further edits replace pending work. Returning to the active settings
cancels it. Ctrl+S saves the requested values, including pending changes.

Use --mute for a silent preview.

## What is coupled

Twenty hull stations integrate heave, pitch and roll at 120 Hz. An overloaded
tie-down releases the cargo. It slides before leaving the stack with the
deck's velocity and pitch. Twelve submerged probes then drive motion and
spin. The longitudinal pitch stays fixed after departure. The collision
records drive shell deformation, spray and impact sounds.

The vessel and freight displace water and exchange horizontal impulses with
a local free-surface grid. A pair of upper deck reservoirs removes water and
returns it as they drain. The carried mass affects trim. Fluid elevation and
flow feed subsequent forces. Each fenced D3D12 slot uploads the height
perturbation separately, so replay and scrubbing use the same field for the
surface, normals and foam. Add --one-way to disable both the pressure correction and the
shallow-water reaction for comparison. The diagnostic also measures the cargo contribution
independently from the ship.

Visible deck water follows local overtopping at 41 stations spaced 4 metres
apart. The centre and each rail retain and drain their own film. For streaks
down the hull, the renderer looks back up to 1.7 seconds in the rail history
using the fall time from the deck edge. Scrubbing and offline capture sample
the same history. These local depths control appearance. The two reservoirs
above still determine the mass carried by the vessel.

The nonlinear shallow-water solve uses Rusanov fluxes for depth and both
horizontal momenta at 30 Hz. The local grid spans 160 by 256 metres at
2 metre spacing with a 9 metre reference depth. It damps outgoing waves
at the edges and limits disturbances to +/-3 metres and 10 m/s. The surrounding
storm and incoming wave remain prescribed.

## Three-dimensional water and spray

A moving volume around the ship spans 96 m across, 64 m vertically and
176 m along its length. Each of the 135,168 cells holds a liquid fraction
and three velocity components. The storm, shallow-water perturbation and
moving solids drive the volume. Outside this region the renderer uses the
original ocean surface.

At 30 Hz the solver sums pressure forces and moments on submerged faces of
the hull and container separately. It subtracts the discrete hydrostatic
reference from the projection pressure because the probes already supply
buoyancy. The hull uses the displacement model's effective beam. Cargo
feedback begins after water contact and fades near the open boundaries.
The forces are limited and smoothed over 160 ms for the ship and 50 ms for
cargo to reduce jumps as a face crosses a 2 m grid cell. A dry container
loses its pressure load immediately. Each result drives the next four
120 Hz steps, including the deck acceleration felt by the lashings.
Ship motion is limited to heave, pitch and roll. The loose container
translates in three dimensions and spins about its long axis.

Use --no-pressure to keep the same incident waves and shallow-water
feedback while removing the 3D correction. The --pressure-trace CSV lists
the accelerations applied at the start of each interval in metres or
radians per second squared. The --check-pressure diagnostic tests wet
faces, opposite forces, isolated bodies, integration and replay.

The solver transports liquid and momentum across cell faces and projects
velocity with an iterative pressure solve. Open lower and lateral boundaries
supply the incoming wave. On the steep leading face, a breaking condition
converts a portion of the wave head into motion at the lip. When the sheet
leaves the water it can travel above an air gap. This is a finite, driven
tank. Total water in the tank changes as waves pass through it.

Airborne spray uses a pool of up to 12,288 parcels representing groups of
droplets. Gravity and size-dependent air drag change their trajectories.
Ejection removes liquid and momentum from the source. Returning parcels
deposit them in the grid. Droplets can also leave through open boundaries.
The renderer integrates their optical density up to the first water surface
or solid object. Foam, capillary detail and streaks on the hull are shaded
effects. A 2 m grid cannot resolve individual droplets or narrow sheets.

Press V or launch with --section to inspect a vertical slice. Teal indicates
rising water, blue indicates falling water and ivory indicates spray.
The bow points right. Use --surface-only for the height-field control or
--no-spray to hide only the airborne density while retaining its physics.
Compare the same frame IDs around 1800 (cargo) and 2440 (breaker).

The solver advances at 30 Hz. Preview and export interpolate the same
fields. A first seek runs forward from the nearest available five-second
checkpoint. The background solve saves new checkpoints every five
seconds. The player catches up in short steps before switching scenes.
Large manual seeks can still pause the player during reconstruction.
Use --check-preview to exercise cancellation, replay and scene switching. No DXR or
native HDR is required.

## Camera and sound

CameraPath.h defines the camera and listener basis together. At 31 seconds
the camera follows the box as it resurfaces. The film and interactive mixer
use the same 48 kHz stereo synthesis, spatial gains, attenuation and bridge
acoustics. Turn the free camera beside the stern and listen for the engine.
The --turn clip demonstrates one complete rotation. The output uses stereo panning without
an individualized HRTF or a room acoustics model.
