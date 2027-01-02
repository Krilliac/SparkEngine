# Abyss | Below the light

SparkEngine tech demo 09. Start with low volume. A 48-second dive ends
with loud cracking glass, flooding and a brief flash.

Watch the silver schools pass over the light patterns in the first ten
seconds. Follow the ravine to three hydrothermal vents at 25–32 seconds.
At 35 seconds look across the trench for a lateral row of lights. The
animal turns, opens its jaws and approaches the viewport. The glass
starts cracking at 42.3 seconds and gives way at 45.6.

## Play

On Windows x64 run Abyss.exe beside Abyss.hlsl, Abyss.wav, dxcompiler.dll
and dxil.dll. Requires the Visual C++ v14 runtime, hardware D3D12,
DXR 1.1 and Shader Model 6.5. The local index.html includes an SDR movie
for devices without the renderer. This DXR path has no DX11 backend.

| Keys | Action |
| --- | --- |
| F | Leave or rejoin the dive |
| WASD, Q/E, Shift | Move, change depth, accelerate |
| Arrows, Z/X | Look and bank |
| G, L | Toggle the fish or the giant |
| T, B | Toggle the vents or refracted sunlight |
| R, Esc | Restart with launch settings or quit |

The tour continues during exploration. Free flight respects the analytic
seabed but can pass through objects. The stereo mix follows the dive
even when flying manually. The optional live switches --hdr10 and
--scrgb need a compatible display.

The existing Cinematic Sequencer can export a SparkEnvironment v1 file.
Launch Abyss.exe --preset Abyss.sparkenv with the preset argument first.
Weather controls optical extinction, wind changes the speed of the wave
pattern, and intensity controls exposure. The supplied example increases
turbidity and surface agitation and reduces exposure.

## Simulation and rendering

A fixed-step 20 Hz simulation steers three 72-fish schools. Each fish
responds to its neighbours and follows a migrating target. Interpolated
states allow time seeking. A curved spine drives the giant, with articulated
fins, teeth, a hinged jaw, luminous organs and trailing barbels.

The camera follows a continuous Hermite spline. Each frame rebuilds the
DXR acceleration structure and projects moving caustic folds into a
512 by 1024 compute texture. Inline rays shade the seabed and organisms.
Depth-dependent RGB extinction, sampled shafts, emissive organs,
suspended particles and turbulent volume integration around the vents
create the transition into darkness. The viewer uses a compressed depth
range for the dive. The viewport cracks, refraction, spray and flooding
are timed screen effects, not a structural or hydraulic calculation.

Abyss.py creates the original stereo effects with NumPy and SciPy.
It uses the dive path to attenuate and pan three vent sources, with
interaural delay, reflected arrivals, rising bubbles, filtered mechanical
noise, sonar pulses and synthesized calls. cues.json records event times.
Geometry, animation, procedural surface detail and sound are authored
for this demo. Rendering, mesh utilities and capture adapt the local
Inferno and Cinderfall examples. No downloaded models, textures or music.

## Build and inspect

Use a matching SparkEngine checkout and Release SparkEngineLib plus its
dependencies. Configure this directory with CMake 3.24+, Ninja, x64 MSVC,
Windows SDK and DXC. Set SPARK_BUILD_DIR to that engine build and build
target Abyss. Run python Examples/Abyss/Abyss.py OUTPUT_DIR to generate
the soundtrack beside the executable. Use separate empty image directories.

~~~powershell
./Abyss.exe --check-scene
./Abyss.exe --proof DIR
./Abyss.exe --no-giant --proof OTHERDIR
./Abyss.exe --capture NEWDIR 2100 1 60 1920 1080
./Abyss.exe --benchmark 2100 120 60 1920 1080
./Abyss.exe --live-profile new.csv 600
~~~

Capture, --pipe and benchmark take start frame, frame count, fps, width
and height. Benchmark disables capture and presentation. Standard 1080p
capture uses four scene samples. Larger frames, live playback and --native
use one. Compare the same frame ranges, feature switches and sample counts.

Available controls include --no-fish, --no-giant, --no-vents, --no-caustics,
--no-failure, --no-snow (marine particles), --no-shadows and --no-bloom.
The geometry switches preserve topology. Timing differences include the
cost of building the hidden triangles.
