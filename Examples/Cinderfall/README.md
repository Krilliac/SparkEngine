# Cinderfall | Shattered Orbit

Start at low volume. The soundtrack contains a rising whine, a short lull and a loud impact. A bright flash occurs at 16 seconds.

The star contracts from 1.65 to 0.13 world units, then rebounds in 130 ms. The pressure wave travels at 24 units per second and reaches the bays in about 0.32, 0.52 and 0.78 seconds. Quality 2 samples the procedural scene four times over a short shutter interval, with rigid bodies at the frame center pose.

## Physics

At startup the example runs the Jolt library linked by SparkEngine directly for 960 fixed steps at 120 Hz. It interpolates stored poses for arbitrary capture start frames and repeats the film without rerunning the solver. All three rings break into 48 tumbling metal pieces at 16 seconds. Another 2,000 large stone fragments and 6,144 chips join as the front strikes the masonry. These 8,192 bodies use continuous collision detection. The collision proxies represent the final crater and surviving column bases. The falling arches, deforming lava, pressure front and fine embers are shader effects.

The renderer projects conservative fragment bounds onto 16 x 16 pixel tiles. Each pixel traces the oriented fragments in its tile against the nearest scene depth. Capture throughput and playback speed are separate from solver timing.

## Playback

A 24-second volcanic observatory sequence for SparkEngine's experimental Windows D3D12 backend. Run Cinderfall.exe on a hardware D3D12 adapter. Escape closes the window. Use `Cinderfall.exe --quality 2` for four rotated subpixel samples per pixel. The standard preview uses one sample. Both modes use the full scene at 1920×1080. The first launch compiles the HLSL, which takes a few seconds.

Keep all four shader files beside the executable. Place the optional Cinderfall.wav beside it for looping stereo effects. Audio plays via the Win32 multimedia API and is separate from frame capture. The renderer refuses a software adapter.

## Build

Start in the checkout root with x64 MSVC and a matching Release SparkEngineLib build. Set SPARK_BUILD_DIR to the actual engine build tree. The standalone project is opt-in and links the static engine library. After any engine source change, rebuild SparkEngineLib first.

```powershell
cmake --build build --config Release --target SparkEngineLib
cmake -S Examples/Cinderfall -B build-cinder -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPARK_BUILD_DIR=build
cmake --build build-cinder --target Cinderfall
python Examples/Cinderfall/Soundscape.py build-cinder/Cinderfall.wav
build-cinder/Cinderfall.exe --quality 2
```

The sound generator requires NumPy. No asset downloads, plugins or recorded material are required.

## Capture

```powershell
New-Item -ItemType Directory -Path frames
build-cinder/Cinderfall.exe --capture frames 0 1440 60 1920 1080 2
```

Arguments are output directory, first frame, frame count, frames per second, width, height and quality. Use an empty folder. The frame clock is deterministic. Output is a top-down 32-bit BMP sequence with no audio. 1440 frames at 1080p need about 11.1 GiB. Capture throughput includes GPU synchronization and disk writes.

For a shorter regression check, run these commands in PowerShell 7. The log reports contact additions, including repeated contacts and contacts with multiple triangles on the heightfield. The checker inspects the raw capture. Check the encoded movie and sound separately.

```powershell
New-Item -ItemType Directory -Path proof
build-cinder/Cinderfall.exe --capture proof 720 660 60 768 432 2 | Tee-Object proof.log
python Examples/Cinderfall/CheckFracture.py proof.log proof
```

## Rendering

Spark owns the adapter, device, direct queue, swap chain, capture texture and CPU-readable buffer. A native D3D12 pipeline on that device draws a full-screen triangle. The pixel shader traces a procedural 3D scene with distance fields, a rotating nested armillary, molten crust, volumetric extinction and an expanding ignition front. Shadows use secondary distance queries. Lava reflections approximate the moving light and rings. The shader integrates light in linear space and tone maps to SDR. These are shader effects, with no dependency on DXR, hardware mesh shaders, a baked movie or the game templates.

The capture path records a texture copy into a Spark CopyDst ReadBack buffer, waits on the direct queue fence, maps the completed data and strips the D3D12 row padding. See D3D12_Validation_ReadBackBufferCopiesToCPU for the engine regression check.

## Provenance

All geometry, noise, shading, motion and sound design originate in the source files here. No third-party scene, mesh, texture, music, sound library or footage is embedded. This standalone example does not add any new template assets or SDK virtual methods.
