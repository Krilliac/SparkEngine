# Verdant - Wildlight

A 48-second rainforest flight in SparkEngine on Windows x64. The film contains
lightning and thunder. Start at low volume.

## Explore

Keep Verdant.exe, Verdant.stems.wav, Wildlight.sparkenv, both DXC DLLs and all
.hlsl and .hlsli files together. Use a hardware Direct3D 12 adapter with Shader
Model 6.0. For the gallery route, run from that directory

    Verdant.exe --preset Wildlight.sparkenv

Use --tour for the same flight with default lighting, or launch Verdant.exe
without arguments for the shorter stream approach. F toggles free flight.
WASD moves, Q/E descends or climbs, Shift triples speed and arrows look around.
R restarts the flight and sound. Escape exits. Free flight has no collision
response. The waterfall, wildlife and authored grove stay at the original site.

In the SparkEditor Scene View, hold the right mouse button to move with WASD
and Q/E. Shift doubles speed. Right-drag rotates and the wheel zooms.
The Cinematic Sequencer can save and reload a shared environment preset.
Pass its path after --preset as the first option. Verdant reads it at startup.
Other renderers must implement their own bindings. An editor change does
not modify a running viewer.

## Reproduce

Build Examples/Verdant as a standalone Ninja Release project with x64 MSVC,
a Windows SDK with DXC and SPARK_BUILD_DIR pointing to a matching SparkEngine
Release build. Keep Examples/Cinderfall and the engine source headers.
Use Python 3 with NumPy and SciPy for the original sound layers. From the
executable directory, use fresh output paths and existing empty capture folders.

    python path/to/ForestSound.py --stems Verdant.stems.wav
    Verdant.exe --tour --audio Verdant.wav
    Verdant.exe --tour --check-audio
    Verdant.exe --check-stream
    Verdant.exe --tour --proof D:\proof 1
    Verdant.exe --tour --live-profile timing.csv 600
    Verdant.exe --tour --benchmark 1800 120 60 1920 1080 1
    Verdant.exe --tour --capture D:\frames 0 2880 60 1920 1080 1

Compare the same shots with --no-gi, --one-bounce, --clusters,
--no-reflections or --no-puddles before the capture mode. Quality accepts 1.
Frames are BGRA BMPs with absolute zero-based IDs. Batch captures on
space-constrained disks. A complete raw sequence uses about 22.3 GiB.
Encode at 60 fps with Verdant.wav at sample zero. The headless benchmark
disables readback and presentation. The muted live profile measures CPU
submission including slot waits, Present duration, intervals between returns
and DXGI process local memory. GPU timestamps cover the recorded draw work.
These metrics do not measure physical display refresh.

## Rendering and provenance

A worker generates seeded 20 m tiles around the camera. An 8 by 8 tree
window has an outer ring of prefetched tiles and smaller understory windows.
The primary view submits 3,096,576 individual blade instances before culling.
The reflection pass uses cluster silhouettes. Plant roots follow the same
riverbanks and cliff as the terrain pass. Wind bends trees and fronds.
Light passes through leaves, with rain and shafts composited using view depth.

The lighting pass rebuilds a 160 by 80 by 160 m voxel volume each frame,
injects sunlight and sky, propagates two additional diffuse bounces, then
samples six-direction probes and short glossy rays. This is approximate,
camera-local GI with limited spatial resolution. Geometry outside the volume
does not contribute. Planar vegetation reflections use one water elevation
per view. The Reflections control toggles those trees while the underlying
water still reflects the sky and cliff. The bank pools grow from the shot's rain history and local surface
depressions. They have no fluid transport. Output is SDR. The demo has no
DX11 rendering path.

Visuals and sound layers are generated from source. The live and offline
mixers share the listener path. Live output queues up to 100 ms ahead,
so it can briefly lag a camera cut. No external recordings, artwork or music
are required.
