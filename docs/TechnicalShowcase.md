# SparkEngine technical showcase

Watch two short films rendered by standalone SparkEngine programs. The MP4s include sound
and play without the engine or a ray-tracing GPU. If your repository viewer displays a file
page, download the raw MP4 and open it locally.

**Playback warning**

Cinderfall includes a rising whine, a bright flash and a loud impact.
Start at low volume. Genesis includes a rolling camera and a fast descent.

## Genesis · Homecoming

[Watch Genesis (MP4, 60 seconds, 960 × 540)](showcase/Genesis.mp4) ·
[Open the player guide](../Examples/Genesis/README.md) · [Read the source](../Examples/Genesis/Genesis.cpp)

Follow a single camera from orbit through cloud cover and a mountain pass to a coastal port.
At **0:50**, the last part of the journey continues on foot. Watch the scale change from
islands and towers to trail stones and tree branches.

The player uses camera-relative geometry and predicts which terrain tiles the flight will need.
Press **F** to fly off course or **V** to walk. Walking follows the terrain and can pass through
trees and buildings. The film waits for selected terrain pages. Use the player’s streaming
benchmark to measure how often live flight needs lower-detail substitutes.

<details>
<summary>Show a silent preview of Genesis</summary>

[![Genesis descent from orbit toward the coast](showcase/Genesis.gif)](showcase/Genesis.mp4)

</details>

## Cinderfall · Flashpoint

[Watch Cinderfall (MP4, 24 seconds, 960 × 540)](showcase/Cinderfall.mp4) ·
[Open the player guide](../Examples/Cinderfall/README.md) · [Read the source](../Examples/Cinderfall/Cinderfall.cpp)

Listen for the lull as the star contracts. At **0:16**, watch the pressure wave reach the
nearest masonry before the farther arches. Then follow the fragments into the lava.

Jolt computes rigid-body poses and contacts before playback. The renderer uses the strongest
nearby molten impacts to place splash sheets and steam. The droplets are visual effects.
For a matched graphics comparison, select `--backend dx11` and `--backend dx12` with the
same quality and frame range. `--backend ultra` adds ray-traced shard shadows and reflections.

<details>
<summary>Show a silent preview of Cinderfall (flashing lights)</summary>

[![Cinderfall blast crossing the masonry](showcase/Cinderfall.gif)](showcase/Cinderfall.mp4)

</details>

## Run the demos or edit a scene

- [Choose among all 11 demos and build a player](../Examples/README.md). Genesis and Cinderfall Ultra require D3D12, DXR 1.1 and Shader Model 6.5. Cinderfall also runs on D3D11 or D3D12 with Shader Model 5.0.
- [Try an editable starter](../Templates/README.md). Choose **Skyrail Express** in SparkLauncher or **Cinematic** in SparkEditor for an aircraft sequence with animated gates and a tracking camera.
- [Record a camera take in SparkEditor](../wiki/getting-started/Editor-Walkthrough.md#cinematic-sequencer). The standalone players have their own cameras and capture commands.

The preview films correspond to Genesis revision `e27ab1443` and Cinderfall revision `f69abcb1e`.
A recorded frame rate describes the film. Measure live pacing and capture-off GPU time separately,
and check native HDR on a compatible display. These experimental demos are outside the
[stable release profile](../wiki/Home.md).
