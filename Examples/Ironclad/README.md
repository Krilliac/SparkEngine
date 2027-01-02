# Ironclad | Quench | SparkEngine demo 07

Start at low volume. This 48-second film contains bright flashes, loud
transients and low bass. Watch the cradle withdraw, then follow the knee
linkages while eight footfalls stamp the floor. At 26 seconds a shoulder
fails. A second laser cut at 31 seconds strips the chest and interrupts cooling. At 36 seconds the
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

## What drives the failure

The reactor shuts down when the chest opens at 31 seconds. Fission products
continue to generate heat. This fictional machine has no specified fuel or
reactor design. The luminous front rotor is an external mechanical component.
A visible steam rupture follows partial melting. There is no nuclear detonation.

Thermal.py evaluates a finite-operation Way-Wigner approximation for residual
heat. For elapsed physical seconds t, operating history D and nominal specific
power P, q = 0.066 P [(t+1)^(-0.2) - (t+1+D)^(-0.2)]. The one-second offset
regularizes startup. With an ideal working loop the heat sink removes that input.
The failure scenario integrates energy per kg using 0.5 s steps.

- dh/dt = q - U(T - Tv), with transfer limited by available energy.
- h = cp (T - T0) + f L. Temperature stays at the melt point while the
  liquid fraction f increases. U rises with f as hot surface is exposed.
- Removed heat boils liquid in a separate, already hot flash reservoir.
  dm/dt = Q / Lv. The added partial pressure is m R Tv / V. The gas cushion,
  constant vapour temperature and fixed volume are simplifications.
  The hiss and visible jets before rupture come from a separate damaged
  coolant line. Their strength follows the heat-transfer signal for effect.
  The flash reservoir holds its steam until rupture.
- The model interpolates the first crossing of the fictional pressure limit.
  Its 4,714 seconds of heating are compressed into eight screen seconds to
  align with the 39-second rupture. The camera does not show real-time
  nuclear accident progression.
- After release the model uses exponential pressure relaxation and cooling.
  The sound front travels at 343 m/s. The visible cloud expands much more
  slowly. A constant-density puff entraining stationary air has R^3 dR/dt
  constant, so R(t)^4 = R0^4 + 4 R0^3 v0 t. The shader uses R(t) - R0.
  The viewer evaluates this radius analytically between table samples.
  The initial puff speed, glow, opacity, spray and damage are artistic inputs.

The thermal properties are illustrative effective values, unsuitable for
reactor safety or predicting structural failure. The viewer and sound share
a 20 Hz interpolated table. Thermal.py --check tests the header, the
intact-cooling control, energy closure, halved-step convergence and front
timing. Use --write to regenerate Thermal.h after model edits.

## Build and inspect

The source archive supplements a matching full SparkEngine checkout. Use
an x64 MSVC developer shell with Ninja, CMake, the Windows SDK and DXC.
SPARK_BUILD_DIR must contain lib/Release/SparkEngineLib.lib and its matching
dependencies. Generate a new WAV with NumPy and SciPy. Use empty existing
directories for images and a fresh filename for live timing.

~~~powershell
python -B Examples/Ironclad/Thermal.py --check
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
