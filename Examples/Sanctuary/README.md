# Sanctuary | SparkEngine demo 04

A 48-second daylight-to-night tour of a coastal villa. Start with the film for
the intended timing and stereo mix. Launch Sanctuary.exe to explore the house.
Keep the shaders, DXC libraries and WAV beside the executable.

| Key | Action |
| --- | --- |
| F | Switch between the tour and a free camera at the current shot |
| WASD, Q/E, Shift | Travel, descend/rise, move faster |
| Arrow keys | Look around in free camera |
| G / C | Slide the glass doors / extend the kitchen drawer |
| L / T | Switch the house lights / switch day and night |
| R | Clear overrides and restart the tour and sound |
| Esc | Close the viewer |

The free camera can pass through walls. The house clock keeps running. The
stereo soundscape follows the scripted camera, so manual changes and custom
weather do not remix it. Wind, surf, vegetation, pool water, insects, glass
rollers and drawer sounds are synthesized from scratch by Coast.py. Villa.h,
Finishes.hlsli and Sanctuary.hlsl generate all geometry, artwork, materials,
sky and water procedurally. No downloaded media or music.

## Run and reproduce

Windows x64, hardware Direct3D 12, DXR 1.1 and Shader Model 6.5 are required.
Output is SDR. Use the film on DX11 or software adapters. For a local build
use an x64 MSVC developer shell with Ninja and the Windows SDK DXC runtime.
From the repository root, point SPARK_BUILD_DIR to a compatible SparkEngine
Release tree containing lib/Release/SparkEngineLib.lib and its dependencies.
The source bundle contains the example and supporting headers. Use the matching
SparkEngine checkout for the engine library and remaining includes.

~~~powershell
cmake -S Examples/Sanctuary -B build-sanctuary -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPARK_BUILD_DIR=C:/path/to/engine-build
cmake --build build-sanctuary --target Sanctuary --parallel 1
# NumPy and SciPy are required only to generate the soundtrack. Use a new file.
python Examples/Sanctuary/Coast.py build-sanctuary/Sanctuary.wav
Set-Location build-sanctuary
./Sanctuary.exe --check-scene
./Sanctuary.exe --preset Still.sparkenv
~~~

Use the Cinematic Sequencer's SparkEnvironment v1 preset format. Pass
--preset first. The viewer reads weather, wind, GI enable/intensity and
reflections. Still.sparkenv shows the same architecture under calmer,
cloudier conditions. The tour, puddles and cluster fields are unused.

## Lighting and checks

The Spark D3D12 device runs a static villa BLAS and a moving BLAS with a
three-slot fenced upload ring. Every frame, 32 x 8 x 40 directional probes
gather 64 rays each for approximate single-bounce diffuse lighting. The probe
grid can leak light across thin partitions. Inline ray queries handle direct
visibility, reflections and pool refraction. Wind drives the curtains and
analytic waves. Exposure is a camera and daylight curve. The sea and distant
coast are procedural backgrounds. These passes live in this example.

Use a fresh, existing output directory for each capture. The capture writes
numbered BMPs without audio. A full sequence needs about 22.3 GiB unless
consumed incrementally. For a synchronized film use 60 frames per second
and 800 stereo sample frames per image.

~~~powershell
./Sanctuary.exe --proof DIR
./Sanctuary.exe --neutral-gi --proof OTHERDIR
./Sanctuary.exe --capture DIR 2160 1 60 1920 1080
./Sanctuary.exe --benchmark 60 120 60 1920 1080
./Sanctuary.exe --native --benchmark 60 120 60 1920 1080
./Sanctuary.exe --live-profile new.csv 600
~~~

The numeric order is first frame, count, fps, width, height. Up to 1080p
the default samples four subpixel positions. --native or larger targets use
one sample. The offscreen benchmark omits readback and presentation. Live
profiling presents a muted 1280 x 720 window and records CPU wall intervals,
submission, Present and process-local GPU memory. A short sample covers only
the opening of the tour. Neither test measures video encoding throughput.

For matched frames, --neutral-gi preserves indirect luminance but removes its
colour. Compare --no-gi, --no-shadows, --no-reflections, --no-wind,
--no-lights, --no-exposure, --no-water, --no-glass and --closed independently.
The last keeps the drawer and doors shut. --no-water removes the pool surface
and leaves the underwater tile shading and ocean in place.
