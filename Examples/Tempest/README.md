# Tempest / Squall

A 50 second SparkEngine D3D12 night passage. The film includes lightning
flashes and thunder. Start at low volume.

## Build and reproduce

Use x64 MSVC and a Windows SDK with DXC. Configure Examples/Tempest as a
standalone Ninja Release project. Set SPARK_BUILD_DIR to a matching SparkEngine
Release tree. Build target Tempest. Keep the adjacent Cinderfall directory
for its queue, timing and readback helpers. Keep both DXC runtime DLLs and
all four shaders next to the executable.

From the example source directory with the built executable on PATH, use
fresh existing directories and copy the generated Tempest.wav beside the
executable. Storm.py needs NumPy. The simulation check uses standard Python.

    python CheckDynamics.py path/to/Tempest.exe
    Tempest.exe --trace trace.csv
    Tempest.exe --events events.csv
    python Storm.py Tempest.wav trace.csv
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
Changing the controls recalculates the whole trajectory at the current
playhead. The default stereo mix mutes for alternate settings to avoid
playing the wrong events.

## Simulation and limits

The CPU integrates a reduced rigid-body model at 120 Hz. Twenty hull
stations sample the same wave equations used by the GPU. Hull motion is
limited to heave, pitch and roll. Overload breaks the tie-down. The box
slides, then moves under gravity, wind drag and twelve buoyancy probes.
It follows the deck pitch until departure, then retains that pitch with
free rotation about its longitudinal axis.
First contact drives the splash, shell fold and audio. The fold is a
visual deformation. There is no general fracture solver or two-way ocean
simulation. Bow and stern wetting feed draining reservoirs, with a sheet
over the deck and runoff down the sides.

Weather.hlsli marches a three-dimensional density field. The bridge shot
adds refractive droplets and rivulets. Reflections are approximated, with
no DXR or native HDR. The stereo mix uses synchronized, panned effects
and is independent of the free camera. Geometry, shaders and audio are
original and procedurally generated.
