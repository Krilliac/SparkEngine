# SparkEngine Examples

> **Audience:** Programmers, designers, and artists
>
> **Thread Context:** Mixed; example-specific behavior is documented with its module
>
> **Platform/Backend Scope:** Examples cover implementation and experimental paths. The only declared product set is the blocked, uncertified `stable-v1` C++ module slice: Windows 11 x64/MSVC v143, D3D11/Windows NullRHI.

## Watch or run a technical demo

[Watch Genesis and Cinderfall](../docs/TechnicalShowcase.md) with sound, or use the
[standalone player guide](../Examples/README.md) for the full catalog, build commands and controls.
These Windows x64 programs link a matching Release engine build and compile their shaders at startup.

| Hardware | Players |
| --- | --- |
| D3D11 or D3D12 with Shader Model 5.0 | Cinderfall |
| D3D12 with Shader Model 6.0 | Tempest, Verdant |
| D3D12 with DXR 1.1 and Shader Model 6.5 | Neon Divide, Sanctuary, Event Horizon, Avalanche, Ironclad, Inferno, Abyss, Genesis, Cinderfall Ultra |

Use the [Cinematic Sequencer](gameplay-tools/Cinematic-Sequencer.md#editor-support) to change
environment presets for compatible players. The standalone programs run outside the editor.

## Edit and play a starter

For an editable aircraft sequence, select **Skyrail Express** in SparkLauncher or **Cinematic**
in SparkEditor. For a first gameplay edit, choose **Platformer Kit** in the launcher and open
**Help > First playable scene** in the editor. Move **Coin 1** in the Inspector and press **Enter**.
Press **F5** to try the unsaved change, return to the editor and press **Shift+F5** to stop.
Save with **Ctrl+S** or undo with **Ctrl+Z**.

See [Samples](Samples.md) for the starter list, [Project Templates](gameplay-tools/Project-Templates.md)
for the installed-SDK workflow and [Editor Walkthrough](getting-started/Editor-Walkthrough.md#cinematic-sequencer)
for recording your own camera take.

## Inspect a game module

The [Game Modules catalog](getting-started/Game-Modules.md) covers the in-tree prototypes.
`SparkGameFPS` is the required first-party vertical-slice candidate. It remains blocked and uncertified.
The [Multiplayer Quick Start](subsystems/Multiplayer-Quick-Start.md) covers networking.
The Multiplayer Arena starter itself uses a local split keyboard.

## Source & Freshness

Use matching revisions of [Examples](../Examples/README.md), [Templates](../Templates/README.md)
and the engine. The demos are experimental and do not extend the stable release profile.
