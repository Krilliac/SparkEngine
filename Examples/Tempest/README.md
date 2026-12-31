# Tempest / first cinematic

A 50 second night passage rendered by SparkEngine's Windows D3D12 device.
Brief lightning flashes and thunder. Start at low volume.

## Build and play

Use x64 MSVC, the Windows SDK with DXC, and a matching SparkEngine Release
library tree. Configure this directory as a standalone Ninja Release project
with SPARK_BUILD_DIR pointing to that tree. Build target Tempest. The project
uses the queue, timing and readback utilities in ../Cinderfall. Keep both
example directories in the checkout.

Run python Storm.py with the output path Tempest.wav beside Tempest.exe
(Python 3 and NumPy). The generated 48 kHz stereo file is optional for silent
preview. Keep the HLSL includes and the matching DXC runtime beside the exe.
Run Tempest.exe to loop the shot and press Escape to close.

## Reproduce

Use fresh, existing output directories. Capture is silent. Mux the generated
WAV from sample zero for a full movie. Frame IDs start at zero.

    Tempest.exe --proof D:\proof 3
    Tempest.exe --capture D:\master 0 3000 60 1920 1080 4

The second command writes about 23.2 GiB of BGRA BMPs. Quality is the number
of subpixel samples (1-4). The master uses a forward 1/120 s shutter at 60 fps.
Do not infer real-time performance from frame exports.

## Scope

Original procedural geometry, materials, wave field and synthesized effects.
The fullscreen shader intersects analytical ship geometry and an animated
height field. The handheld cameras cut at 12, 26 and 34.5 seconds. Four
delayed surface probes estimate hull motion. The container follows a scripted
slide and gravity arc, then tracks local water height as it sinks. Spray and
sound share a 29.68 s cue. Lightning and thunder have distinct arrival times.

This first cut uses screen rain, procedural cloud lighting and approximate
reflections. It has no two-way fluid solver, Jolt cargo constraints, native
HDR, DXR or interactive editor controls. See ../../docs/TechnicalShowcase.md
for the remaining work.
