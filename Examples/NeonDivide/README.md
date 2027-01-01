# Neon Divide

A 48-second street chase and flight for SparkEngine. The film contains bright
flashes, fast camera motion and loud engine effects. Start at low volume.

## Windows playback

Use a Windows x64 PC with hardware Direct3D 12, DXR 1.1 and Shader Model 6.5.
Keep NeonDivide.exe, NeonDivide.wav, dxcompiler.dll, dxil.dll, NeonDivide.hlsl,
City.hlsli, Motion.hlsli and AfterRain.sparkenv in one directory. Launch
NeonDivide.exe to loop the chase. The packaged MP4 plays on devices without DXR.

| Control | Action |
| --- | --- |
| F | Toggle free camera |
| WASD | Move forward, left, backward or right |
| Q / E | Descend or climb |
| Arrow keys | Look around |
| Shift | Triple travel speed |
| R | Return to the chase and restart the sound |
| Esc | Exit |

In SparkEditor open Cinematic Sequencer, expand Environment preset and save
a project-relative .sparkenv file. Pass its full path as the first option.

    NeonDivide.exe --preset AfterRain.sparkenv

Storm scales rain and surface wetness. Automatic follows the rainy flight.
Wind controls the lateral drift of steam. Reflections enables the vehicle
mirror pass and city reflection rays. Other preset fields are unused.
The viewer reads presets at launch. Free flight has no collision response.
The district streams along the avenue. Exploring beyond its six tower lots
on either side reveals the background skyline.

## Technology

The native D3D12 demo uses SparkEngine's device, direct queue, presentation,
HDR intermediate render targets, fenced readback and GPU timestamp utilities.
It builds one triangle BLAS for the shared rectangular components, then
rebuilds the TLAS as the camera enters a new 24 m row. A bounded CPU cache
holds 33 rows. Each of its 396 sites supplies eight transformed instances
including a tower, stepped rooftop, antenna, beacon, canopy and street lamp.
Facades use procedural interior parallax, shop fronts, window frames and
animated vector lettering. Fine facade detail is shaded on the surface.

Inline ray queries find primary city hits, road reflections and reflections
in the two chase cars. Moving vehicles and pedestrians use rasterized meshes
and a mirrored view for the wet road. Secondary reflections are limited.
Compute generates 6,336 local light records. Surfaces evaluate nearby lights
by lot, not an all-lights loop. GPU frustum tests compact stable object IDs
for the direct and mirrored views. ExecuteIndirect draws the two chase
cars, up to 32 road cars, 40 air taxis and 128 articulated pedestrians.
The route and traffic use deterministic motion rather than rigid-body physics.
Steam integrates a moving 3D density field to the nearest depth. Projected
light sculptures, rain streaks and bloom complete the scene.

Up to 1920 x 1080, the default renders the scene at twice the output width
and height and resolves four samples in linear light. Larger dimensions
and --native use one sample. The film is tone mapped to SDR. This example
has no DX11, software, non-DXR or native HDR presentation path.

## Build, audio and checks

Configure Examples/NeonDivide as a standalone Ninja Release project with
x64 MSVC, a Windows SDK with DXC and SPARK_BUILD_DIR pointing to a matching
SparkEngine build. Keep Examples/Cinderfall and the engine headers available.
CMake stages shaders, DXC and the sample preset. Generate the soundtrack
separately from the executable directory with Python 3, NumPy and SciPy.

    python path/to/StreetSound.py NeonDivide.wav
    NeonDivide.exe --check-stream
    NeonDivide.exe --proof D:\proof 1
    NeonDivide.exe --benchmark 60 120 60 1920 1080 1
    NeonDivide.exe --native --benchmark 60 120 60 1920 1080 1
    NeonDivide.exe --live-profile timing.csv 600
    NeonDivide.exe --capture D:\frames 0 480 60 1920 1080 1

Use new file names and existing empty capture directories. For the full film
capture six batches of 480 frames starting at 0, 480, 960, 1440, 1920 and
2400. Encode at 60 fps with the first WAV sample at frame zero. Retaining
all raw frames requires about 22.3 GiB. Quality takes the value 1.
Place --no-signs, --no-lights, --no-traffic, --no-crowds, --no-reflections,
--no-holograms or --no-steam before the capture mode for matched comparisons.
The traffic switch keeps the two chase vehicles. The light switch keeps
emissive surfaces. The CPU stream test does not initialize D3D12. Benchmark
mode excludes readback and presentation. Live CSV intervals measure returns
from Present, which do not establish physical screen refresh.

## Asset provenance

All geometry, animation, text artwork and surface detail are generated from
the included source. StreetSound.py synthesizes the motors, gear changes,
tyre spray, passing traffic, crowd ambience, rain, wind and steam. Stereo
position and Doppler follow the scripted shots. The exported mix stays fixed
during free flight and weather overrides. No external recordings, models,
textures or music are required.
