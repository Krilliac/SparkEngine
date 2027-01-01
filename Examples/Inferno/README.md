# Inferno / Cinderwood | SparkEngine demo 08

Start at low volume. The 48-second tour includes lightning and loud thunder.
Watch the first pine at 5 seconds, the advancing front from above at 17,
then the tree line from ground level at 25. Rain starts at 34 seconds.
Look across the charred trunks as the storm recedes.

## Cinderwood edition

Follow the struck crown from green through scorch, glowing edges,
carbonization and pale ash. The branch spans stay intact as local
fuel burns. A stable mask opens holes in the ash across camera, shadow,
reflection and rain rays. The ground fire and the crown contribute
separately to the view. Burning vegetation deposits heat into four
height bands that drive tongues of flame and dark rising smoke.

Ash flakes use a sample of leaf triangles, with lift, tumble and drift
parameterized by burn progress. This is a visual model. The soot field
does not solve the chemistry of combustion. Use --no-ash to hide loose
flakes, --no-embers for sparks and --no-smoke for smoke and its shadow.

Look for the weathered stone clusters beside the fallen pines in the
last shot. Their curved surfaces, fractures and scattered chips replace
the old pointed rock shapes.

## Forest lighting

Look across the understory before the strike. Pine sprays use the same
needle cutouts for primary rays, shadow rays and reflections. Needles
and stones break up the floor beneath the trees. Short DXR visibility rays
darken sheltered foliage and the ground beneath branches. Backlighting
picks out new growth. Bark grooves follow the direction of falling timber.
Rain rings disturb the wet ground and reflected rays test whether the
sky is visible past trunks and branches. The viewer approximates the
reflected silhouettes without shading a second full scene.

The original procedural location effects include fluttering branches,
distant bird calls, rolling thunder and the crack of timber under load.
The hinge cracks at the stump. The thud and bouncing branches use
the first hillside contact for their stereo pan and propagation delay.
The rain layer includes leaf impacts and steam from isolated hot spots.
The same 48 kHz stereo track accompanies the film and the live tour.

## Rain contacts

RainCS casts a wind-slanted ray per active lane through the current DXR
scene. The 384 by 384 lanes span 96 metres. The first accepted surface,
including the pine cutouts, stops each sequence of drops. The same hit
position and clock drive falling streaks, ballistic beads and spreading
waves in wet ground depressions. The viewer compares each fragment with
the nearest opaque depth before blending. After the initial collision,
secondary spray uses local surface clearance and gravity.

This is a sampled rain field. It recomputes moving contacts each frame
so arbitrary seeks are reproducible. Fast-moving branches can change
a lane's receiver during a splash. Puddles are shaded surface films.
The audio is a synchronized mix of effects, not one voice per droplet.

## Explore the valley

Use Windows x64 with the Microsoft Visual C++ v14 x64 Redistributable,
DX12, Shader Model 6.5 and DXR 1.1. Launch Inferno.exe
beside Inferno.hlsl, Fire.hlsl, Needle.hlsli, Weather.hlsli, Rain.hlsli, Stone.hlsli, dxcompiler.dll, dxil.dll and Inferno.wav. Open
index.html in the local package to watch the SDR films on other hardware.

| Keys | Action |
| --- | --- |
| F | Enter free flight at the current shot or return to the tour |
| WASD, Q/E, Shift | Move, change height, accelerate |
| Arrows, Z/X | Look and bank |
| G | Switch between the dormant forest and active fire |
| L | Toggle smoke and its shadows |
| T | Toggle tree collapse |
| B | Toggle bloom |
| R | Restart the tour with launch settings |
| Esc | Close the viewer |

Free flight keeps the timeline running and allows passage through geometry.
The 48 kHz stereo track follows the six scripted shots, including when you
fly manually or toggle effects. Use --hdr10 or --scrgb for compatible live
displays. Pass --preset Squall.sparkenv first to change cloud cover, visible turbulence and
exposure through the Cinematic Sequencer SparkEnvironment v1 format.

## How it works

The DX12 direct queue computes 48 seconds of history at startup. FireCS
advances a 96 by 96 metre grid at 8 Hz with a UAV barrier between ticks.
Every cell stores heat, consumed fuel fraction, smoke and moisture. The
neighbour stencil favours spread to the east. Fuel load and moisture vary
across the site. Lightning supplies ignition and the downpour increases
moisture throughout the grid. Smoke advects downwind and diffuses laterally.

After a single readback of that history, the viewer interpolates it to any
tour time. Local consumption drives charring and hinged trunk falls. Hot
cells launch drifting embers. The renderer rebuilds its DXR geometry and
upsamples the field for each frame. Eye rays integrate luminous turbulent
flames and absorbing smoke. A separate sun path attenuates direct light.
The field is a stylized surface model with artistic volumetric shading.
Embers are visual particles. They do not start secondary fires. The sound
mix uses measured impact times from the three featured trees and a sound
speed of 343 m/s. The mix stays fixed during free flight.

Run --check-scene on hardware to compare the production history with
reversed wind, wetter ground, reduced fuel, absent lightning and absent
rain. The printed offsets use the lightning strike as the origin.
--no-rain hides falling drops, rebound spray and impact waves.
--no-splash keeps falling drops while disabling spray and waves.
Both switches retain wet surfaces and the storm on the fire grid. The dry control in --check-scene
disables the water source in the simulation itself.

## Build and inspect

The source archive supplements a matching full SparkEngine checkout. Use
an x64 MSVC developer shell with Ninja, CMake, the Windows SDK and DXC.
SPARK_BUILD_DIR must contain lib/Release/SparkEngineLib.lib and its matching
dependencies. Generate a new WAV with NumPy and SciPy. Use empty existing
directories for images and a fresh filename for live timing.

~~~powershell
cmake -S Examples/Inferno -B build-inferno -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPARK_BUILD_DIR=C:/path/to/engine-build
cmake --build build-inferno --target Inferno --parallel 1
python Examples/Inferno/Rain.py build-inferno/Inferno.wav
Set-Location build-inferno
./Inferno.exe --check-scene
./Inferno.exe --proof DIR
./Inferno.exe --no-collapse --proof OTHERDIR
./Inferno.exe --capture NEWDIR 300 1 60 1920 1080
./Inferno.exe --benchmark 1260 120 60 1920 1080
./Inferno.exe --no-smoke --benchmark 1260 120 60 1920 1080
./Inferno.exe --live-profile new.csv 600
~~~

Capture and benchmark use start frame, frame count, fps, width and height.
--pipe uses the same numbers to stream BMP images to binary stdout.
Standard 1080p capture uses four scene samples per pixel. Above 1080p,
in live mode or with --native, the renderer takes one. Benchmark mode
skips presentation and readback. Compare the same time window and sample
count. Disabling collapse preserves the triangle count and acceleration
structure rebuilds. Live profiling presents a muted 1280 by 720 viewer.

Switches include --no-fire, --no-smoke, --no-rain, --no-collapse,
--no-trees, --no-embers, --no-shadows and --no-bloom.
