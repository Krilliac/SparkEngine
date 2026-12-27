# Golden Image Testing

The Golden Image Testing framework captures framebuffer screenshots, compares them pixel-by-pixel against committed PNG reference images, and reports visual regressions. Thresholds are not configured in code: each scene on each backend row has a reviewed entry in `Tests/GoldenImages/manifest.json` carrying its per-pixel and per-image thresholds, the reviewer, and the SHA-256 of the committed baseline. Comparisons fail closed: a missing or invalid manifest, a missing entry, a missing baseline, or a baseline hash mismatch is a failure, never a skip.

**Source:** `SparkEngine/Source/Utils/GoldenImageTest.h`, `SparkEngine/Source/Utils/GoldenImageManifest.h`, `SparkEngine/Source/Utils/GoldenImagePng.h`
**Layout and review workflow:** `Tests/GoldenImages/README.md`

The required `performance-budget-governance` job checks the base-to-head diff.
New or changed baseline hashes and thresholds must carry a changed, non-pending
reviewer record in the manifest. A PNG replacement without that record fails;
deleting a PNG or manifest entry also fails because the schema has no reviewed
deletion record. Unchanged pending software baselines remain explicitly pending.
This checks the recorded review, not the reviewer's identity; protected human
approval still depends on repository review policy. The gate's Python regressions
run in CI and through CTest `GoldenImage_ReviewGate`.

> **Status (2026-09-26):** two software rows have entries. `vulkan-lavapipe` has `PostProcess_ACES`, `BloomExtract` and `GaussianBlur_Vertical`, the shipped SPIR-V post-process programs rendered on Mesa Lavapipe by `Tests/TestRHI230VulkanGoldenReal.cpp` (RHI-230). `opengl-llvmpipe` has eight scenes of the shipped GLSL (BasicVS+BasicPS lit sphere, the ACES/Reinhard/Uncharted2/FXAA `PostProcess` variants, horizontal and vertical `GaussianBlur`, and `BloomExtract`) rendered through `GLDevice` on Mesa llvmpipe by `Tests/TestRHI240OpenGLGoldenReal.cpp` (RHI-240). Both are software-row shader evidence, not engine-pass goldens or hardware certification. `d3d11-warp` has `PostPass_TonemapACES`, `PostPass_Bloom`, `PostPass_FXAA` and `PostPass_GTAO`, the production `PostProcessingPipeline` passes rendered one at a time on WARP by `Tests/TestRHI210D3D11PassGoldenReal.cpp` (RHI-210, CTest `D3D11PassGolden`), owner-approved in September 2026 with the D3D11 WARP checklist below. The canonical-content goldens and the `d3d11-hw` row have no entries yet.

## Primary deferred WARP baselines (2026-10-02)

`Primary_DeferredGeometry`, `Primary_DeferredLighting` and `Primary_ShadowDepth`
have user-approved reference images and exact SHA256 records in the manifest.
All five captures matched byte-for-byte; the approved threshold and differing
pixel tolerance are both zero. The normal four-test Primary suite passed after
registration. Disabling geometry, lighting or shadow depth produced actual pixel
comparison failures against the corresponding reference, while unaffected scenes
matched. Approval is recorded against review message
`Sentinel_2378f2266ca48191873a1f638547f3b4` and the delivered Library image IDs.

This is local WARP qualification of three intermediate outputs. ShadowDepth
does not establish visible shadows in the final lit frame. The remaining seven
canonical scenes and exact-commit hosted evidence are pending; CTest disabled
states and release-readiness claims are unchanged. See
[`RHI210-CAPTURE.md`](../../Tests/GoldenImages/RHI210-CAPTURE.md) for scope and
follow-up checks.

## Overview

| Class | Responsibility |
|-------|---------------|
| `GoldenImageTestRunner` | Singleton that captures screenshots, compares against golden references, and manages the test workflow |
| `IGoldenImageCapture` | Abstract interface for framebuffer readback (one implementation per RHI backend) |
| `ImageComparisonResult` | Detailed result of comparing a captured screenshot against a golden image |
| `GoldenImageConfig` | Directories, backend row under test, and reporting limit |
| `GoldenManifestEntry` / `GoldenManifest::Load` | Reviewed per-scene, per-row thresholds and baseline hash; strict parser |
| `PixelDiff` | Information about a single pixel that differs between golden and actual images |

## Key Types

### GoldenImageConfig

```cpp
struct GoldenImageConfig
{
    std::string goldenImageDir;      // manifest.json and <backendRow>/<scene>.png baselines
    std::string outputDir;           // Directory for captured / diff images
    std::string backendRow;          // d3d11-warp, d3d11-hw, opengl-llvmpipe or vulkan-lavapipe
    uint32_t maxDiffsToReport = 100; // Cap on PixelDiff entries stored in results
};
```

### GoldenManifestEntry

```cpp
struct GoldenManifestEntry
{
    std::string scene;           // Scene id, 1-128 chars of [A-Za-z0-9_-]
    std::string backendRow;      // One of the four rows above
    bool software = false;       // Must agree with the row (true for WARP/llvmpipe/lavapipe)
    float perPixelThreshold = 0; // 0-441.68
    float tolerancePercent = 0;  // 0-100
    std::string reviewer;        // Non-empty
    std::string baselineSha256;  // 64 lowercase hex characters
};
```

`GoldenManifest::Load(path, entries, error)` requires `schemaVersion: 1`, every field, and no unknown keys; one invalid entry rejects the whole manifest.

### ImageComparisonResult

Full result of a golden image comparison:

```cpp
struct ImageComparisonResult
{
    std::string sceneName;            // Scene/test name
    bool matched = true;              // True if within tolerance
    uint32_t totalPixels = 0;         // Total pixel count (width * height)
    uint32_t differentPixels = 0;     // Number of pixels exceeding threshold
    float percentDifferent = 0.f;     // Percentage of differing pixels
    float maxPixelDistance = 0.f;     // Maximum per-pixel distance observed
    float averagePixelDistance = 0.f; // Average distance across all pixels
    float perPixelThreshold = 0.f;    // Reviewed threshold applied (from the manifest)
    float tolerancePercent = 0.f;     // Reviewed tolerance applied (from the manifest)
    std::string failureReason;        // Why the comparison failed closed; empty on a pixel verdict
    std::string diffImagePath;        // Path to the generated diff image
    std::vector<PixelDiff> diffs;     // First N differing pixels (capped)
};
```

### PixelDiff

Details about a single mismatched pixel:

```cpp
struct PixelDiff
{
    uint32_t x = 0;        // Pixel X coordinate
    uint32_t y = 0;        // Pixel Y coordinate
    uint8_t expectedR = 0; // Golden red channel
    uint8_t expectedG = 0; // Golden green channel
    uint8_t expectedB = 0; // Golden blue channel
    uint8_t actualR = 0;   // Actual red channel
    uint8_t actualG = 0;   // Actual green channel
    uint8_t actualB = 0;   // Actual blue channel
    float distance = 0.f;  // Euclidean distance in RGB space
};
```

### IGoldenImageCapture

Abstract interface for capturing the current framebuffer. Implement this per RHI backend:

```cpp
class IGoldenImageCapture
{
public:
    virtual ~IGoldenImageCapture() = default;

    // Capture the current framebuffer as RGBA pixels
    // Returns RGBA byte vector of size width * height * 4
    virtual std::vector<uint8_t> CaptureFramebuffer(uint32_t width, uint32_t height) = 0;
};
```

## Quick Start

### Setting Up the Test Runner

```cpp
#include "Utils/GoldenImageTest.h"

auto& runner = Spark::GoldenImageTestRunner::GetInstance();

// Thresholds come from Tests/GoldenImages/manifest.json, not from the config
Spark::GoldenImageConfig config;
config.goldenImageDir = "Tests/GoldenImages";
config.outputDir = "Tests/Output";
config.backendRow = "vulkan-lavapipe";
config.maxDiffsToReport = 100;     // Report at most 100 differing pixels

runner.Initialize(config);
```

### Implementing a Capture Backend

Each RHI backend provides its own framebuffer readback. Here is an example for D3D11:

```cpp
class D3D11Capture : public Spark::IGoldenImageCapture
{
public:
    D3D11Capture(ID3D11Device* device, ID3D11DeviceContext* context)
        : m_device(device), m_context(context) {}

    std::vector<uint8_t> CaptureFramebuffer(uint32_t width, uint32_t height) override
    {
        // Create staging texture, copy from backbuffer, map and read RGBA data
        std::vector<uint8_t> pixels(width * height * 4);
        // ... D3D11 readback implementation ...
        return pixels;
    }

private:
    ID3D11Device* m_device;
    ID3D11DeviceContext* m_context;
};

// Inject the capture backend
runner.SetCapture(std::make_unique<D3D11Capture>(device, context));
```

### Capturing Golden Reference Images

On the first run (or whenever the expected visuals change), capture golden references:

```cpp
// Render the scene, then capture
renderEngine.RenderFrame();
runner.CaptureGolden("MainMenu");

renderEngine.LoadScene("Level1");
renderEngine.RenderFrame();
runner.CaptureGolden("Level1_Spawn");
```

Captures are written as real PNGs to `{goldenImageDir}/{backendRow}/{sceneName}.png` at 1920x1080. A capture is not a baseline until a reviewer records its thresholds, name, and `sha256sum` in `manifest.json`; until then the hash check fails the comparison.

### Comparing Against Golden Images

On subsequent runs, compare the current framebuffer against stored references:

```cpp
renderEngine.RenderFrame();
auto result = runner.CompareWithGolden("MainMenu");

if (!result.matched)
{
    std::println("Visual regression in {}: {} ({:.2f}% pixels differ, max distance {:.1f})",
                 result.sceneName, result.failureReason, result.percentDifferent, result.maxPixelDistance);
    std::println("Diff image saved to: {}", result.diffImagePath);

    // Inspect individual pixel differences
    for (const auto& diff : result.diffs)
    {
        std::println("  Pixel ({}, {}): expected RGB({},{},{}), got RGB({},{},{}) distance={:.1f}",
                     diff.x, diff.y,
                     diff.expectedR, diff.expectedG, diff.expectedB,
                     diff.actualR, diff.actualG, diff.actualB,
                     diff.distance);
    }
}
```

### Running All Comparisons

Compare every manifest entry for the configured backend row (a row with no entries returns one failed result):

```cpp
auto results = runner.RunAllComparisons();

if (Spark::GoldenImageTestRunner::HasRegressions(results))
{
    for (const auto& r : results)
    {
        if (!r.matched)
        {
            std::println("FAIL: {} -- {:.2f}% different", r.sceneName, r.percentDifferent);
        }
    }
}
else
{
    std::println("All {} golden image tests passed.", results.size());
}
```

### Updating Golden Images

When visuals change intentionally, update the golden references:

```cpp
runner.UpdateGolden("MainMenu");  // Equivalent to CaptureGolden
```

### Listing Reviewed Scenes for the Row

```cpp
auto names = runner.GetGoldenImageNames();
for (const auto& name : names)
{
    std::println("Golden image: {}", name);
}
```

## Configuration

### Reviewed Thresholds (manifest)

| Field | Range | Description |
|-------|-------|-------------|
| `tolerancePercent` | 0-100 | Maximum percentage of pixels allowed to differ before the test fails |
| `perPixelThreshold` | 0-441.68 | Per-pixel Euclidean RGB distance threshold; pixels at or below this match |

`GoldenImageConfig::maxDiffsToReport` (default 100) caps the stored `PixelDiff` entries.

### Per-Pixel Distance Calculation

Pixel distance is computed as the Euclidean distance in RGB space (alpha is ignored):

```
distance = sqrt((Rg - Ra)^2 + (Gg - Ga)^2 + (Bg - Ba)^2)
```

Where `g` = golden and `a` = actual. The maximum possible distance is approximately 441.7 (`sqrt(3 * 255^2)`).

A pixel is counted as "different" only if its distance exceeds `perPixelThreshold`. The test passes only if the percentage of different pixels is at or below `tolerancePercent`.

### Diff Image Generation

When a comparison fails, a diff image is generated showing:

- **Red pixels**: Differing regions, with intensity proportional to the distance (brighter red = larger difference)
- **Dark green pixels**: Matching regions

The diff image is saved to `{outputDir}/{backendRow}_{sceneName}_diff.png` and the actual frame to `{outputDir}/{backendRow}_{sceneName}.png`.

## Console Commands

```cpp
std::string status = runner.Console_GetStatus();
// Output: "[GoldenImageTest] goldenDir=Tests/GoldenImages, outputDir=Tests/Output,
//          row=vulkan-lavapipe, capture=set"
```

## CI Integration

### Automated Visual Regression Testing

```cpp
int main()
{
    auto& runner = Spark::GoldenImageTestRunner::GetInstance();

    Spark::GoldenImageConfig config;
    config.goldenImageDir = "Tests/GoldenImages";
    config.outputDir = "Tests/CIOutput";
    config.backendRow = "opengl-llvmpipe"; // Thresholds are reviewed per row in the manifest
    runner.Initialize(config);
    runner.SetCapture(std::make_unique<SoftwareCapture>());

    // Render test scenes and compare
    for (const auto& scene : testScenes)
    {
        RenderScene(scene);
        auto result = runner.CompareWithGolden(scene);
        if (!result.matched)
        {
            std::print(stderr, "VISUAL REGRESSION: {}: {} ({:.2f}% diff)\n",
                       result.sceneName, result.failureReason, result.percentDifferent);
        }
    }

    auto results = runner.RunAllComparisons();
    return Spark::GoldenImageTestRunner::HasRegressions(results) ? 1 : 0;
}
```

### Software Rendering in CI

For GPU-less CI environments, use NullRHIDevice or Mesa llvmpipe for software rendering. The capture interface works with any RHI backend.

### The golden-linux lane

The `golden-linux` job in `.github/workflows/build.yml` (CI-110) is the Mesa-pinned lane that compares the committed Linux baselines. It is advisory until its first hosted pass: it is not yet a `required-ci-gate` dependency, and becomes required after that pass is recorded (promotion flips `GOLDEN_LINUX_REQUIRED` in `.github/scripts/test-workflow-failure-propagation.py` and adds the job to the gate). It runs on `ubuntu-24.04` and:

1. installs the Mesa binaries it uses (`libgl1-mesa-dri`, `mesa-vulkan-drivers`, `libegl-mesa0`, `libglx-mesa0`, `libgbm1`, `libgbm-dev`, `mesa-libgallium`) at `25.2.8-0ubuntu0.24.04.2` explicitly, because `noble-updates` can move Mesa on its own (on 2026-09-30 it moved to `.3` while `noble-security` kept publishing `.2`), and then fails unless `libgl1-mesa-dri`, `mesa-vulkan-drivers` and every other installed Mesa binary are exactly `25.2.8-0ubuntu0.24.04.2`, the Mesa build the `opengl-llvmpipe` baselines were reviewed on. A different rasterizer means re-rendering and re-reviewing the baselines, never comparing against them;
2. configures the `linux-gcc-release` preset and requires the headless EGL path (Mesa surfaceless llvmpipe, no display server);
3. asserts that both `SparkOpenGLGoldenTests` and `VulkanGoldenTests` are registered, because `--no-tests=error` alone would pass with one row missing;
4. runs `ctest --test-dir build/linux-gcc-release -L '^(opengl-golden|vulkan-golden)$' --output-on-failure --no-tests=error`, and uploads the JUnit, logs and `Tests/Output/` diffs even when the comparison fails.

Until that promotion, `build-linux-gcc` and `build-linux-clang` keep running those two CTest entries, so a required job still compares the baselines; promotion excludes them there so each baseline is compared once per run, on the pinned Mesa. `.github/scripts/test-workflow-failure-propagation.py` keeps this structure in place, including the lane's advisory gate status. A hosted match of the baselines is not recorded yet; the first hosted `golden-linux` run supplies it.

```bash
ctest --test-dir build/linux-gcc-release -L '^(opengl-golden|vulkan-golden)$' --output-on-failure --no-tests=error
```

### Lane parity

`Tests/Tools/test_golden_manifest.py` (CTest `GoldenImage_ManifestIntegrity`) ties each committed baseline to exactly one comparing lane. A lane is a source under `Tests/` matching `TestRHI*Golden*.cpp` that declares `kRow` and `kScenes` and is registered with `SPARK_TEST_FILE=<lane>;`. One row may be split across several lanes (one fixture per source file): the union of their `kScenes` must equal the manifest scenes for that row, and a scene declared by two lanes of the same row is an error.

### D3D11 WARP capture and review

The `d3d11-warp` row's rasterizer identity is the file version of `%SystemRoot%\System32\d3d10warp.dll` plus the Windows build number, recorded in every reviewer string (the WARP analogue of the Mesa pin). A WARP baseline is committed only after five checks, listed in `Tests/GoldenImages/README.md`: the lane's CPU probes pass, the PNG is inspected, the maximum and mean distance to a local hardware render of the same scene justify the thresholds, a one-constant shader mutation fails the golden, and the reviewer keeps `owner review pending` (allowed only on software rows). A mismatch on another Windows build is data for owner review, never a reason to loosen thresholds.

## Integration

### With the RHI

Each RHI backend (D3D11, D3D12, Vulkan, OpenGL, Metal) can provide its own `IGoldenImageCapture` implementation for framebuffer readback. The `NullRHIDevice` can return blank frames for headless testing.

### With the Benchmark Framework

Combine visual and performance regression testing:

```cpp
// Run performance benchmarks
auto& bench = Spark::BenchmarkFramework::GetInstance();
auto perfResults = bench.RunAll();
auto perfComparisons = bench.CompareWithBaseline(perfResults, baselines);

// Run visual regression tests
auto& runner = Spark::GoldenImageTestRunner::GetInstance();
auto vizResults = runner.RunAllComparisons();

bool allPassed = !bench.HasRegressions(perfComparisons)
              && !Spark::GoldenImageTestRunner::HasRegressions(vizResults);
```

### Blank-Frame Check

`AnalyzeFrame(rgba)` returns the distinct colour count and the share of the most common colour; `FrameHasRenderedContent(rgba, maxDominantFraction)` rejects a uniform frame. The D3D11 golden tests use these shared functions.

### Static Comparison Utility

The `CompareImages` static method can compare any two RGBA buffers without the full runner:

```cpp
auto result = Spark::GoldenImageTestRunner::CompareImages(
    goldenData, actualData, width, height, perPixelThreshold);

std::println("Diff: {} pixels ({:.2f}%), max distance: {:.1f}",
             result.differentPixels, result.percentDifferent,
             result.maxPixelDistance);
```

### Static PNG I/O

Encode and decode real 8-bit RGBA PNG files (`Utils/GoldenImagePng.h`: vendored miniz encoder plus a strict reader). `LoadPNG` accepts only 8-bit RGB/RGBA non-interlaced PNGs with valid chunk CRCs. It rejects everything else, including the legacy `[width:4][height:4][RGBA]` layout and images wider or taller than 16384. The bundled stb headers are API stubs and are not used:

```cpp
// Save
Spark::GoldenImageTestRunner::SavePNG("output.png", pixelData, width, height);

// Load
uint32_t w, h;
auto pixels = Spark::GoldenImageTestRunner::LoadPNG("input.png", w, h);
```

## API Reference

### GoldenImageTestRunner (Singleton)

| Method | Description |
|--------|-------------|
| `GetInstance() -> GoldenImageTestRunner&` | Access the singleton |
| `Initialize(const GoldenImageConfig&)` | Set directories and backend row |
| `Shutdown()` | Release capture interface and reset config |
| `SetCapture(unique_ptr<IGoldenImageCapture>)` | Set the framebuffer capture backend |
| `CaptureGolden(string_view sceneName) -> bool` | Write `<row>/<scene>.png` (1920x1080) for review |
| `CompareWithGolden(string_view) -> ImageComparisonResult` | Manifest + hash gate, then pixel diff with reviewed thresholds |
| `RunAllComparisons() -> vector<ImageComparisonResult>` | Compare every manifest entry for the row |
| `HasRegressions(vector<ImageComparisonResult>) -> bool` | Check if any results did not match (static) |
| `UpdateGolden(string_view sceneName) -> bool` | Overwrite `<row>/<scene>.png` with the current frame |
| `GetGoldenImageNames() -> vector<string>` | Scene ids the manifest lists for the row |
| `CompareImages(golden, actual, w, h, tolerance) -> ImageComparisonResult` | Static pixel-by-pixel comparison |
| `SavePNG(string_view, data, w, h) -> bool` | Encode RGBA data as PNG (static) |
| `LoadPNG(string_view, w&, h&) -> vector<uint8_t>` | Decode a PNG to RGBA (static) |
| `AnalyzeFrame(rgba) -> FrameContent` | Colour statistics for blank-frame rejection (static) |
| `FrameHasRenderedContent(rgba, maxDominant) -> bool` | Reject uniform frames (static) |
| `Console_GetStatus() -> string` | Human-readable status for console |

### IGoldenImageCapture (Interface)

| Method | Description |
|--------|-------------|
| `CaptureFramebuffer(uint32_t w, uint32_t h) -> vector<uint8_t>` | Capture framebuffer as RGBA pixels |

## Thread Safety

- `GoldenImageTestRunner` is a singleton with **no internal synchronization**. All methods must be called from the **main thread** (or a single test thread).
- `CompareImages`, `SavePNG`, `LoadPNG`, `AnalyzeFrame`, and `GoldenManifest::Load` are static/free functions with no shared state and are safe to call from any thread.
- `GetInstance()` uses a function-local static and is safe for concurrent first-access under C++11 magic-statics guarantees.
- The `IGoldenImageCapture` implementation may interact with the GPU; ensure framebuffer readback happens after the frame is fully rendered.

## See Also

- [[Benchmark-Framework]] -- Performance regression testing
- [[Graphics-Engine]] -- Rendering pipeline and framebuffer management
- [[RHI-Overview]] -- RHI abstraction layer and backend implementations
- [[Testing]] -- Unit test infrastructure and CTest setup

## D3D11 frame, FPS and world comparisons

The owner approved review set `340ac42250058f77` on 2026-12-26 (updated
2026-12-27 with `2 / 0.5%` cross-OS WARP `10.0.20348` filter tolerance on
`Frame_ForwardMaterial` and `Frame_DrawList`, keeping the other five scenes
at exact `0 / 0`). The `D3D11FrameGolden`, `D3D11SceneGolden` and
`D3D11WorldGolden` tests compare all seven images on WARP. The [capture handoff](../../Tests/GoldenImages/RHI210-CAPTURE.md)
records the software rasterizer, the repeatability measurements and the pixel
mismatches produced by disabling each pass. Hardware qualification is separate.
