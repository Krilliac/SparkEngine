# Genesis | Homecoming

SparkEngine demo 10. A continuous 60-second descent from 600 km altitude
to a coastal trail. The camera banks toward the planet, crosses the
cloud layer, threads a mountain pass, skims a port and lands beside
a grove. At 50 seconds the last 13 metres continue on foot.

The tour and manual movement use 80% of the original travel speed. Walking
is 1.32 m/s before the Shift multiplier. Wind and water run in real time.

## Viewing and controls

Run Genesis.exe on Windows x64 with the Visual C++ v14 runtime, D3D12,
DXR 1.1 and Shader Model 6.5. Keep Genesis.hlsl, Planet.hlsli,
Genesis.wav, dxcompiler.dll and dxil.dll beside the executable. The
package includes an SDR film for machines without hardware ray tracing.

| Keys | Action |
| --- | --- |
| F | Take control at the current shot or return to the tour |
| V | Enter the walking trail from the tour or switch between walking and flying |
| WASD, Q/E, Shift | Move, change altitude while flying, accelerate |
| Arrows, Z/X | Look and roll |
| G, L | Toggle volumetric clouds and atmospheric scattering |
| T, B | Toggle the city and forest |
| R, Esc | Restart or exit |

The soundtrack stays on the 60-second timeline while exploring.
Live playback targets 60 Hz using a per-viewer waitable timer with VSync.
Use --uncapped to disable the timer and VSync. Display settings and scene
cost can still limit the rate. Capture uses the requested frame times.
Walking follows the analytic ground surface. It does not collide with
trees or buildings. The tour compresses orbital and flight speeds for
cinematic timing. The landing is a camera transition with sound effects.

## Rendering

The flight spline is evaluated in double precision. Geometry is paged
in local coordinates. The camera becomes the origin for the ray tracing
scene each frame, so a close blade of grass keeps its small offsets.
The sky uses a spherical planet with a radius of 6,371 km and exponential
density profiles. The local archipelago uses a tangent-plane approximation.
Far islands use a ray-marched relief field. The ocean reflects the sky
with a cheaper cloud estimate. Its surface normals combine wind-driven
swells and ripples, with a distance filter for subpixel waves. Nearby
glazing traces the opposite skyline over recessed interiors. Street
markings follow the same 59 m grid as the building lots. Two short
visibility rays estimate contact shade near the camera. The same
needle cutouts filter primary hits, shadows and reflections.

A compute pass generates a periodic noise texture once. The pixel shader
samples the moving cloud volume, integrates scattering, traces shadow
rays and shades material detail. Live HDR10 and scRGB use --hdr10
and --scrgb on compatible displays. DX11 lacks the inline ray queries
used by this example. No DX11 fallback renderer is provided.

Use the Cinematic Sequencer's SparkEnvironment v1 export. Put
--preset Genesis.sparkenv first. Weather drives cloudiness, wind
changes the wave animation, and intensity adjusts exposure.

## Streaming and precision

Four root tiles cover a 32,768 m square. A distance and altitude test
splits the quadtree down to 8 m tiles. A CPU worker fills a bounded
cache of immutable, procedurally generated mesh pages. Selection keeps
terrain ahead of detail when allocating the DXR vertex budget. The
direct queue rebuilds acceleration structures with the current draw
count. These are virtual mesh pages for this scene, with no disk-backed
mesh archive or hardware sparse residency requirement.

The renderer writes each page into the mapped vertex buffer of a retired
frame slot, applying wind while copying nearby vegetation. It skips the
wind calculation for distant pages using bounds that include overhanging
branches. The distant forest shading follows the crown distribution.
Rock gradients break up cliff lighting and snow follows the gullies.

Interactive playback predicts the next 350 ms of the camera spline or
extrapolates motion during exploration. Current requests take priority
over future pages. Up to 112 extra entries share 32 MiB of mesh storage
between predicted arrivals and recently visited tiles. An unexpected
teleport can still draw coarse terrain until a page arrives.
Offline captures wait for selected pages for reproducible seeking.
The scene test teleports between scales and checks cache eviction,
repeatability, camera-relative landmark placement and triangle heights
along the walking path. Walking stops at the shore. Entering walk mode
over water returns to the trailhead. Free flight stays above the
distant terrain envelope.

## Assets and audio

The world mesh, plants, towers, atmosphere and wave detail are generated
from source. The mesh and DX12 capture framework adapt SparkEngine's
Abyss and Cinderfall examples. Genesis.py creates an original 48 kHz
stereo soundtrack using NumPy and SciPy. A hull-mounted perspective
gives way to atmospheric pressure, passing terrain, a harbour horn,
birds, surf and alternating footfalls. Pass-bys use moving-source
distance, time delay and stereo position. No third-party models, music,
recordings or image assets are required.

## Build and inspect

Use a matching SparkEngine checkout and Release SparkEngineLib plus its
dependencies. Configure this directory with CMake 3.24+, Ninja, x64 MSVC,
Windows SDK and DXC. Set SPARK_BUILD_DIR to that engine build and build
target Genesis. Run python Examples/Genesis/Genesis.py OUTPUT_DIR to generate
the soundtrack beside the executable. Use separate empty image directories.

~~~powershell
./Genesis.exe --check-scene
./Genesis.exe --proof DIR
./Genesis.exe --no-forest --proof OTHERDIR
./Genesis.exe --capture NEWDIR 2640 1 60 1920 1080
./Genesis.exe --benchmark 2640 120 60 1920 1080
./Genesis.exe --live-profile new.csv 600
./Genesis.exe --live-profile paced.csv
./Genesis.exe --legacy-pacing --live-profile previous-timing.csv
./Genesis.exe --stream-baseline 0 3600 60 1280 720
./Genesis.exe --stream-benchmark 0 3600 60 1280 720
# Original speed control, same route and frame budget per second
./Genesis.exe --reference-speed --stream-benchmark 0 2880 60 1280 720
~~~

The two 3600-frame commands run the same paced, single-sample tour without
presentation or readback. The baseline requests only current tiles.
The benchmark enables prediction. Compare the number of frames with
nonzero fallback, total fallback page draws, culling and frame intervals.
Both modes start cold and record one stream row per frame. Neither waits
for missing pages. A captured film waits, so it cannot establish live
streaming performance. The 2880-frame command keeps prediction on and
uses the original 48-second route timing. Compare fallback rates per
frame against the 3600-frame predictive run to isolate travel speed.

Omit the count from --live-profile to measure a whole 60-second flight.
The optional --legacy-pacing switch keeps VSync and disables the timer
for comparison on the same build. The first CSV row records time from
startup to the first Present return. Later rows measure intervals
between application Present returns, including the wait just before Present.
Submission and Present durations each exclude that wait. These numbers
do not measure monitor scanout. Use fresh output paths for each run.

Capture, --pipe and benchmark take start frame, frame count, fps, width
and height. Benchmark disables capture and presentation. Standard 1080p
capture uses four scene samples. Larger frames, live playback and --native
use one. Compare the same frame ranges, feature switches and sample counts.

Switches include --no-city, --no-forest, --no-flora, --no-clouds,
--no-atmosphere, --no-ocean (local water), --no-shadows and --no-bloom.
