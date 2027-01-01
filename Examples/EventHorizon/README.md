# Event Horizon | SparkEngine demo 05

A 48-second descent past a black hole. Follow the survey vessel past the
approaching asteroid belt. Look for the second image of the disk above
the shadow, the shift in brightness between the two limbs and the last
patch of sky behind the ship. The view fades just outside the horizon. Contains flashing lights, bass and a
rolling camera.

## Explore

Use EventHorizon.exe on Windows x64 with Direct3D 12, DXR 1.1 and Shader
Model 6.5. Keep both shaders, the DXC runtime and EventHorizon.wav next
to the application. The packaged videos work without a ray-tracing GPU.

| Control | Action |
| --- | --- |
| F | Enter free flight at this shot, or return to the tour |
| WASD, Q/E, Shift | Travel, descend/rise, accelerate |
| Arrows, Z/X | Look, roll |
| G / L | Toggle gravitational lensing / accretion disk |
| T / B | Toggle tidal deformation and breakup / bloom |
| R / Esc | Restore defaults and restart / close |

Free flight keeps the 48-second timeline running in the ship's local
frame. It has no collisions and a 250-metre limit on each axis.
The original stereo effects follow the scripted camera even when flying
manually. The sound represents structural vibrations and instrument
readouts. It is an artistic sonification of a silent vacuum.

## Rendering

SparkEngine owns the D3D12 device, queue, swap chain and readback. The
example records these passes in order on the direct queue.

1. Rebuild the moving triangle acceleration structure using a fenced
   vertex upload slot. Local geometry uses metres. Astronomical positions
   use double precision and are rebased before GPU conversion.
2. Dispatch 128 by 64 groups of 8 by 8 threads. DiskCS generates a 1024
   by 512 half-float field of orbiting, sheared emission and optical depth.
3. Trace the vehicle, rock fragments and shadow rays with DXR. For the
   sky and reflections integrate the inverse-radius Schwarzschild light
   orbit with bounded fourth-order steps. Sample the disk at plane
   crossings, with approximated Doppler and gravitational colour shifts.
   Curved escape directions sample a procedural sky. An analytic narrow
   ring approximates unresolved higher-order images.
4. Accumulate into a half-float RGBA target. Filter highlights for bloom
   and diffraction. Map to SDR for the film or use the requested live
   display transfer. No asynchronous queue overlap is assumed.

The trajectory is time-compressed. The rock and ship breakup uses
deterministic strain, timed detachment and fragment trajectories. The
disk uses a thin emitting layer and procedural turbulence. These are
cinematic approximations. There is no spinning-metric solver, fluid
simulation or structural stress solver. The local ship and debris are
ray-traced in a flat frame. They do not undergo the sky's lens warp.

All meshes, shaders, textures and sound effects are original procedural
work in Vessel.h, Cosmos.hlsli, EventHorizon.hlsl and Signal.py. No external
media or music. The shared Cinematic Sequencer SparkEnvironment v1 preset
maps wind to turbulence and intensity to exposure. Other fields are ignored.
Pass --preset first, for example EventHorizon.exe --preset Quiet.sparkenv.

## Build and checks

From a matching SparkEngine checkout in an x64 MSVC developer shell with
CMake, Ninja, the Windows SDK and DXC, point SPARK_BUILD_DIR at the existing
Release build containing lib/Release/SparkEngineLib.lib. The accompanying
source ZIP contains the demo and supporting headers. The engine checkout
and build dependencies are separate.

~~~powershell
cmake -S Examples/EventHorizon -B build-horizon -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPARK_BUILD_DIR=C:/path/to/engine-build
cmake --build build-horizon --target EventHorizon --parallel 1
# Generate the stereo WAV once with NumPy and SciPy, using a new output path.
python Examples/EventHorizon/Signal.py build-horizon/EventHorizon.wav
Set-Location build-horizon
./EventHorizon.exe --check-scene
./EventHorizon.exe --proof DIR
./EventHorizon.exe --no-lens --proof OTHERDIR
./EventHorizon.exe --capture DIR 2160 1 60 1920 1080
./EventHorizon.exe --benchmark 60 120 60 1920 1080
./EventHorizon.exe --native --benchmark 60 120 60 1920 1080
./EventHorizon.exe --live-profile new.csv 600
~~~

Proof and capture need fresh existing directories. Numeric arguments
are start frame, count, fps, width and height. Offscreen rendering up
to 1080p uses four samples per pixel. --native, higher resolutions and
interactive mode use one. --benchmark skips capture and display.
--live-profile presents a muted 1280 by 720 viewer and records wall
intervals, submission including waits, Present and local GPU memory.
Try --no-lens, --no-disk, --no-stars (the entire distant sky), --freeze (plasma only), --no-rocks,
--no-tides (breakup, surge and engine cutoff together), --no-engines and --no-bloom on identical shots.

--pipe accepts the same numeric arguments as --capture, without a
directory. Read its binary stdout from a subprocess, with stderr separate.
It emits consecutive top-down BGRA BMPs with 54-byte headers. The consumer
must read complete frames in order and check the final exit status.
At 60 fps each image corresponds to 800 stereo sample frames at 48 kHz.

For live HDR use --hdr10 (10-bit PQ, Rec. 2020) or --scrgb (half-float
linear RGB). Both require Windows HDR active on the selected display and
a compatible swap chain. The viewer checks support on startup and after window moves or display change notifications. Unsupported outputs fail explicitly. Neither
the SDR video nor the offscreen captures establish native HDR support.
