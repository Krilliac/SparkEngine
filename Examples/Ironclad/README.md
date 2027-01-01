# Ironclad | SparkEngine demo 07

Start at low volume. This 48-second film contains bright flashes, loud
transients and low bass. Watch the cradle withdraw, then follow the knee
linkages while eight footfalls stamp the floor. At 26 seconds a shoulder
fails. A second hit at 31 seconds strips the chest. At 36 seconds the
exposed reactor takes a direct hit. Listen for the change in pitch just
before rupture at 39 seconds.

## Explore the hangar

Use Windows x64 with the Microsoft Visual C++ v14 x64 Redistributable,
DX12, Shader Model 6.5 and DXR 1.1. Launch Ironclad.exe
beside Ironclad.hlsl, dxcompiler.dll, dxil.dll and Ironclad.wav. Open
index.html in the local package to watch the SDR films on other hardware.

| Keys | Action |
| --- | --- |
| F | Enter free flight at the current shot or return to the tour |
| WASD, Q/E, Shift | Move, change height, accelerate |
| Arrows, Z/X | Look and bank |
| G | Switch between the dormant rig and running sequence |
| L | Toggle dust and smoke |
| T | Toggle damage, including the reactor event |
| B | Toggle bloom |
| R | Restart the tour with launch settings |
| Esc | Close the viewer |

Free flight keeps the timeline running and allows passage through geometry.
The 48 kHz stereo track follows the nine scripted shots, including when you
fly manually or toggle effects. Use --hdr10 or --scrgb for compatible live
displays. Pass --preset Alarm.sparkenv first to change haze, drift and
exposure through the Cinematic Sequencer SparkEnvironment v1 format.

## How it works

Kit.h, Foundry.h and Mech.h generate the geometry procedurally in metres.
The rig faces +Z with Y up. Foot targets drive two-link inverse kinematics.
The impact timeline drives component failures. This is a scripted cinematic
with an articulated rig. The hits are authored events and do not model
ballistics or material penetration resistance.

Terrain.h stamps the grit beneath each planted foot and raises a broken
edge around it. Each mark persists until the tour loops. The compute pass
reconstructs a contact field from the CPU mesh samples. The same DX12
direct queue rebuilds the ray-tracing acceleration structures and traces
surface and shadow rays. Ironclad.hlsl integrates turbulent dust, smoke
and fire up to the visible surface. Bloom and display mapping follow the
half-float scene pass. Sparks and thrown fragments use timed trajectories.

All assets and sound effects are original procedural work. Forge.py builds
the engine, pressure vents, impacts and reactor sounds from noise, damped
resonances and oscillators. Sound delay uses the shot position at emission
and 343 metres per second. Short camera shake is omitted from audio panning.
No external recordings or music are needed.

## Build and inspect

The source archive supplements a matching full SparkEngine checkout. Use
an x64 MSVC developer shell with Ninja, CMake, the Windows SDK and DXC.
SPARK_BUILD_DIR must contain lib/Release/SparkEngineLib.lib and its matching
dependencies. Generate a new WAV with NumPy and SciPy. Use empty existing
directories for images and a fresh filename for live timing.

~~~powershell
cmake -S Examples/Ironclad -B build-ironclad -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPARK_BUILD_DIR=C:/path/to/engine-build
cmake --build build-ironclad --target Ironclad --parallel 1
python Examples/Ironclad/Forge.py build-ironclad/Ironclad.wav
Set-Location build-ironclad
./Ironclad.exe --check-scene
./Ironclad.exe --proof DIR
./Ironclad.exe --no-damage --proof OTHERDIR
./Ironclad.exe --capture NEWDIR 2340 1 60 1920 1080
./Ironclad.exe --benchmark 2400 120 60 1920 1080
./Ironclad.exe --no-smoke --benchmark 2400 120 60 1920 1080
./Ironclad.exe --live-profile new.csv 600
~~~

Capture and benchmark use start frame, frame count, fps, width and height.
--pipe uses the same numbers to stream BMP images to binary stdout.
Standard 1080p capture uses four scene samples per pixel. Above 1080p,
in live mode or with --native, the renderer takes one. Benchmark mode
skips presentation and readback. Compare the same time window and sample
count. Disabling damage preserves the triangle count and acceleration
structure rebuilds. Live profiling presents a muted 1280 by 720 viewer.

Switches include --no-motion, --no-smoke, --no-tracks, --no-damage,
--no-hangar, --no-sparks, --no-shadows and --no-bloom.
