# Avalanche | SparkEngine demo 06

Follow the snowcat's twin tracks across the valley. At 8 seconds the camera
turns to the crown of the slope. The slab breaks at 11 seconds. Follow the
front through the forest and listen for three distinct cabin impacts. Once
the powder clears, compare the chimneys and rooflines with the opening shot.

## Fly the route

Run Avalanche.exe on x64 Windows with Direct3D 12, DXR 1.1 and Shader Model
6.5. Keep Avalanche.hlsl, dxcompiler.dll, dxil.dll and Avalanche.wav beside
the executable. The SDR films also play on devices without DXR. Start at
low volume for the fracture.

| Keys | Action |
| --- | --- |
| F | Leave the tour at the current viewpoint or rejoin it |
| WASD, Q/E, Shift | Move, change altitude, fly faster |
| Arrows, Z/X | Look and bank |
| G | Switch between the slide and the original slab |
| L | Show or hide airborne powder |
| T | Toggle damage to trees, fences and cabins |
| B | Toggle bloom |
| R | Restart the 48-second tour and restore launch settings |
| Esc | Close |

The clock keeps running in free flight. Audio follows the film camera even
when you fly away or turn off effects. The viewer loops. Use --hdr10 or
--scrgb for a compatible live display. Put --preset Frost.sparkenv first
to try heavier weather. The SparkEnvironment v1 fields wind, weather and
intensity drive turbulence, weather and exposure.

## Keep the runout

Use Avalanche.exe --export-terrain Avalanche.raw with a new filename.
The export samples the final bed, deposit and vehicle tracks. It reloads
the file with SparkEditor's TerrainHeightmap and checks every sample.
The RAW grid contains 1025 by 1025 unsigned 16-bit little-endian heights,
without a header. Set minimum height to -8 m and maximum to 376 m. Cover
320 m on each axis with 0.3125 m spacing. The first row starts at
(-160, -160) in X/Z. X varies fastest and Z increases downhill. The export
resamples the finer tread marks. Vegetation and buildings are separate.

## Simulation and rendering

Snow.h advances a depth-averaged particle-in-cell slide at 30 Hz over
a two-metre grid. The bake stores 10 snapshots per second and interpolates
for seekable playback. Local arrivals and depths drive the one-way damage
animation in Alpine.h. The vehicle cuts geometric ruts and berms in a
finer strip of terrain. Neither obstacles nor tracks feed forces back to
the granular solver. Tumbling slabs are visual fragments. The powder field
is an optical wake. This is a cinematic model, unsuitable for hazard prediction.

SparkEngine manages the DX12 device, presentation and readback. On the
direct queue the viewer rebuilds the ray-tracing geometry, reconstructs
a half-float snow field in compute, traces surfaces and shadows, integrates
powder up to the nearest surface and applies bloom and display mapping.
There is no assumed overlap between independent queues.

All scenery, vehicles, materials and effects are generated in this example.
Powder.py synthesizes the original wind, engine, snow, wood and impact sounds
at 48 kHz stereo. Cabin cues include propagation delay. Individual branch
cracks approximate arrival from sampled front crossings. No external art,
recordings or music are required.

## Reproduce

Use an x64 MSVC developer shell with CMake, Ninja, the Windows SDK and DXC.
Point SPARK_BUILD_DIR at a matching SparkEngine build with lib/Release/SparkEngineLib.lib.
The source archive supplements a full checkout. Use new output files and
empty existing capture directories. Powder.py requires NumPy and SciPy.

~~~powershell
cmake -S Examples/Avalanche -B build-avalanche -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPARK_BUILD_DIR=C:/path/to/engine-build
cmake --build build-avalanche --target Avalanche --parallel 1
python Examples/Avalanche/Powder.py build-avalanche/Avalanche.wav
Set-Location build-avalanche
./Avalanche.exe --check-scene
./Avalanche.exe --export-terrain Avalanche.raw
./Avalanche.exe --proof DIR
./Avalanche.exe --no-powder --proof OTHERDIR
./Avalanche.exe --capture NEWDIR 1740 1 60 1920 1080
./Avalanche.exe --benchmark 1260 120 60 1920 1080
./Avalanche.exe --no-destruction --benchmark 1260 120 60 1920 1080
./Avalanche.exe --live-profile new.csv 600
~~~

Arguments after a capture directory or --benchmark are start frame, count,
fps, width and height. --pipe streams uncompressed BMPs to binary stdout
with the same numeric arguments. Benchmark mode skips display and capture.
Use --native for one sample per pixel. Interactive and above-1080p modes use
one sample. Standard 1080p capture uses four. Live profiling measures muted
1280 by 720 presentation. Compare identical windows and sampling options.
--no-destruction freezes damage while retaining mesh topology and snow
simulation. --no-powder skips the volume march. Other controls include
--no-slide, --no-tracks, --no-trees, --no-chunks, --no-shadows and --no-bloom.
