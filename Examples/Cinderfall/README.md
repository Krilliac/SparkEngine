# Cinderfall · Stellar Collapse

Start at low volume. The soundtrack contains a rising whine, a short lull and a loud impact. A bright flash occurs at 16 seconds.

The camera follows a continuous eased path. The star contracts from 1.65 to 0.13 world units, then releases a pressure wave travelling at nine units per second. The lava lifts, the masonry shears and the rings split, leaving a small remnant. The shader animates these responses analytically. At 60 fps, quality 2 takes four subpixel samples across a short shutter interval for motion blur.

A 24-second volcanic observatory sequence for SparkEngine's experimental Windows D3D12 backend. Run Cinderfall.exe on a hardware D3D12 adapter. Escape closes the window. Use `Cinderfall.exe --quality 2` for four rotated subpixel samples per pixel. The standard preview uses one sample. Both modes use the full scene at 1920×1080. The first launch compiles the HLSL, which takes a few seconds.

Keep all three shader files beside the executable. Place the optional Cinderfall.wav beside it for looping stereo effects. Audio plays via the Win32 multimedia API and is separate from frame capture. The renderer refuses a software adapter.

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

## Rendering

Spark owns the adapter, device, direct queue, swap chain, capture texture and CPU-readable buffer. A native D3D12 pipeline on that device draws a full-screen triangle. The pixel shader traces a procedural 3D scene with distance fields, a rotating nested armillary, molten crust, volumetric extinction and an expanding ignition front. Shadows use secondary distance queries. Lava reflections approximate the moving light and rings. The shader integrates light in linear space and tone maps to SDR. These are shader effects, with no dependency on DXR, hardware mesh shaders, a baked movie or the game templates.

The capture path records a texture copy into a Spark CopyDst ReadBack buffer, waits on the direct queue fence, maps the completed data and strips the D3D12 row padding. See D3D12_Validation_ReadBackBufferCopiesToCPU for the engine regression check.

## Provenance

All geometry, noise, shading, motion and sound design originate in the source files here. No third-party scene, mesh, texture, music, sound library or footage is embedded. This standalone example does not add any new template assets or SDK virtual methods.
