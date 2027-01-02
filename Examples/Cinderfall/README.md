# Cinderfall | Shattered Orbit

Start at low volume. The soundtrack contains a rising whine, a short lull and a loud impact. A bright flash occurs at 16 seconds.

The star contracts from 1.65 to 0.13 world units, then rebounds in 130 ms. The pressure wave travels at 24 units per second and reaches the bays in about 0.32, 0.52 and 0.78 seconds. Quality 2 samples the procedural scene four times over a short shutter interval, with rigid bodies at the frame center pose.

## Physics

At startup the example runs the Jolt library linked by SparkEngine directly for 960 fixed steps at 120 Hz. It interpolates stored poses for arbitrary capture start frames and repeats the film without rerunning the solver. All three rings break into 48 tumbling metal pieces at 16 seconds. Another 2,000 large stone fragments and 6,144 chips join as the front strikes the masonry. These 8,192 bodies use continuous collision detection. The collision proxies represent the final crater and surviving column bases. Each pier separates into drums, facing stones, buttress sections and chips. The ten arches break into 80 more stones included in the same body budget. The shader opens the joints as the pieces launch. After 250 ms, the simulation checks that at least 90% of the 464 heavy pieces have risen and moved more than two meters away from the blast axis.

The lava river launches molten globs and smaller droplets when the crest reaches each source. Their paths use constant gravity and the predicted height of the crater at landing. The shader traces their cooling surfaces and secondary splashes against scene depth. Five background steam vents bend outward as the wave passes. These effects use procedural rendering and add no rigid bodies to the Jolt simulation.

The renderer projects conservative fragment bounds onto 16 x 16 pixel tiles. Each pixel traces the oriented fragments in its tile against the nearest scene depth. Capture throughput and playback speed are separate from solver timing.

### Flashpoint impacts

Jolt reports the speed at which the shard closes against the surface, including rotation. Impacts above 5 m/s qualify. To avoid duplicate splashes, the renderer groups nearby contacts within a quarter second, grouping more broadly in the distance. Each candidate carries its own mass, speed, position and time. The shader checks for a lava channel, open seam or molten fissure at that location and time without camera parallax. Only the most energetic molten contact in each group produces spray and steam. A hit on solid basalt cannot trigger a splash or mask one beside it.

The characteristic scale in meters is `min(1.65, 0.09 + 0.34 * (0.0005 * mass * speed²)^0.33)`. Mass is in kilograms and speed in meters per second. The nearly cube-root response keeps the largest strikes readable. The renderer traces the ejected sheet, flying droplets and rising steam in world space. These are visual effects, so the droplets do not enter the Jolt solver. The 2,048 impact slots are separate from the 8,192 moving shards. The stereo mix uses the same contacts as Aftershock.

## Playback

Run `Cinderfall.exe` on a Windows hardware adapter for a 24-second loop at 1920×1080. Escape closes the window. The default preview uses one sample per pixel. Use `--quality 2` for four rotated subpixel samples. Shaders compile at startup.

| Backend | Rendering path |
| --- | --- |
| `--backend dx11` | D3D11, Shader Model 5.0 |
| `--backend dx12` (default) | Experimental D3D12, same Shader Model 5.0 features as DX11 |
| `--backend ultra` | D3D12, Shader Model 6.5 and DXR 1.1. Inline rays trace oriented boxes for moving shard shadows and reflections. |

Keep all staged `.hlsl` and `.hlsli` files beside the executable. Ultra also needs the x64 DXC runtime (`dxcompiler.dll` and `dxil.dll`). CMake copies it when it finds DXC in the active Windows SDK. Add the optional `Cinderfall.wav` alongside for looping stereo playback via Win32 multimedia.

For native HDR preview on an HDR-enabled display, use `--hdr hdr10` or `--hdr scrgb`. Verify presentation on that display separately. Capture and benchmark runs use SDR and reject `--hdr`. With HDR selected, setting `CINDER_HDR_PROBE=1` runs a silent, hidden, one-frame swap-chain test, checks for S_OK and exits. It cannot verify physical monitor brightness or visual quality.

The portable ZIP includes the SM5 paths. For Ultra, copy the matching pair of DLLs from a local Windows SDK `bin/<version>/x64` directory beside the executable. To isolate ray contributions from compiler differences, repeat an Ultra capture with `--mask-rays`. It issues the same ray queries but masks out all acceleration structure instances. Use the same start frame for both runs because temporal history starts empty.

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

### Aftershock stereo mix

Use headphones at a comfortable level. Listen for the first stone cracks just after 16.3 seconds. Debris strikes and the splash of returning lava overlap as the blast fades. The five steam sources are spread across both sides and the far rim of the basin.

The standalone preview estimates rock landings from launch height and velocity. Use `--stems DIRECTORY` to hear the four dry layers separately. The lava layer uses the same jet seeds and flight times as the shader. The hiss follows the positions and pressure pulses in `Vents.hlsli`.

To score the actual impacts, give the renderer a fresh CSV path before capture. The solver computes the entire sequence at startup, even for a short capture. Run the sound generator after a successful capture, then use the full WAV for playback. For the two-second clip below, mux only seconds 16 through 18 of the WAV. For the full 24-second capture starting at frame zero, use the whole WAV.

```powershell
$previousContacts = $env:CINDER_CONTACTS
try {
    $env:CINDER_CONTACTS = Join-Path $PWD 'aftershock-contacts.csv'
    New-Item -ItemType Directory -Path aftershock-frames -ErrorAction Stop
    build-cinder/Cinderfall.exe --backend ultra --capture aftershock-frames 960 120 60 768 432 2
    if ($LASTEXITCODE -ne 0) { throw 'Capture failed' }
    python Examples/Cinderfall/Soundscape.py build-cinder/Cinderfall.wav --contacts $env:CINDER_CONTACTS
    if ($LASTEXITCODE -ne 0) { throw 'Audio render failed' }
} finally {
    $env:CINDER_CONTACTS = $previousContacts
}
```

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

## Wave 33 graphics benchmark

Measure GPU passes with capture off. Use the same adapter and frame range for the DX11 and DX12 controls. Report Ultra separately because it adds ray tracing. These runs span the impact at frame 960. The six arguments are first frame, count, fps, width, height and quality.

```powershell
build-cinder/Cinderfall.exe --backend dx11 --benchmark 950 120 60 1920 1080 2
build-cinder/Cinderfall.exe --backend dx12 --benchmark 950 120 60 1920 1080 2
build-cinder/Cinderfall.exe --backend ultra --benchmark 950 120 60 1920 1080 2
```

DX11 waits for each frame and reports serial GPU timings. DX12 keeps up to three frames in flight. Its compute and direct queues use independent clocks. Report the per-queue timings and wall throughput separately. Establishing overlap requires a calibrated timeline across both queues.

### Capture correctness

Capture the same frame range in fresh directories at 640x360, the resolution required by `Compare.py`. Repeat the first 12 DX12 frames with a delayed CPU consumer to exercise slot reuse. The comparison requires NumPy and Pillow.

```powershell
New-Item -ItemType Directory -Path DX11_DIR, DX12_DIR, ULTRA_DIR, SLOW_DIR, MASK_DIR -ErrorAction Stop
build-cinder/Cinderfall.exe --backend dx11 --capture DX11_DIR 950 120 60 640 360 2
build-cinder/Cinderfall.exe --backend dx12 --capture DX12_DIR 950 120 60 640 360 2
build-cinder/Cinderfall.exe --backend ultra --capture ULTRA_DIR 950 120 60 640 360 2
build-cinder/Cinderfall.exe --backend ultra --mask-rays --capture MASK_DIR 950 120 60 640 360 2
$savedDelay = $env:CINDER_SLOW_MS
try {
    $env:CINDER_SLOW_MS = '250'
    build-cinder/Cinderfall.exe --backend dx12 --capture SLOW_DIR 950 12 60 640 360 2
} finally {
    $env:CINDER_SLOW_MS = $savedDelay
}
python Examples/Cinderfall/Compare.py DX11_DIR DX12_DIR ULTRA_DIR --first 950 --count 120 --slow SLOW_DIR --masked MASK_DIR --sheet comparison.png
```

Check the delayed run's `consumed frame` log for IDs 950 through 961 exactly once in order. Inspect the JSON report and contact sheet for motion, control agreement, post-impact Ultra lighting changes and exact RGB matches between delayed and normal DX12 frames.

## Rendering

Compute shaders cull fragments into tiles and generate particle lighting. The scene pass traces the armillary, molten crust and expanding front with distance fields and volumetric extinction. The resolve pass combines motion-aware temporal history, shutter blur, bloom and adaptive exposure in linear light before display conversion.

Each DX12 capture slot holds its own readback buffer. Reuse waits for both GPU fences and the CPU writer to finish. The writer strips row padding before saving each BMP. See `D3D12_Validation_ReadBackBufferCopiesToCPU` for the engine readback regression check.

## Provenance

All geometry, noise, shading, motion and sound design originate in the source files here. No third-party scene, mesh, texture, music, sound library or footage is embedded. This standalone example does not add any new template assets or SDK virtual methods.
