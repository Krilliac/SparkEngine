# SparkEngine Samples

> **Audience:** Programmers, designers, and artists
>
> **Thread Context:** Mixed; sample-specific behavior is documented with each module
>
> **Platform/Backend Scope:** The blocked and uncertified `stable-v1` target is
> Windows 11 x64/MSVC v143 with D3D11 or Windows NullRHI and the SparkGameFPS
> single-player slice. Other sample/module paths are source examples outside
> that support claim unless the readiness contract says otherwise.

For standalone graphics programs and films, see [Technical demos](Examples.md).
For a project you can edit, create a starter in SparkLauncher or SparkEditor.
The two applications use different display names for some of the same packages.

## Starter templates

| SparkLauncher | SparkEditor | Start here |
| --- | --- | --- |
| [Blank 3D](../Templates/Blank3D/README.md) | Blank 3D | Compose a scene with primitives and lights. |
| [Skyrail Express](../Templates/Cinematic/README.md) | Cinematic | Follow an aircraft through animated gates. |
| [Empty Project](../Templates/EmptyProject/README.md) | Empty | Begin with an empty authoring scene. |
| [FPS Starter](../Templates/FPSStarter/README.md) | First Person | Try the training range and reload the carbine. |
| [MMO Starter](../Templates/MMOStarter/README.md) | MMO | Choose a faction and capture a point in a local session. |
| [Multiplayer Arena](../Templates/MultiplayerArena/README.md) | Multiplayer Arena | Play a split-keyboard match on one computer. |
| [Platformer Kit](../Templates/PlatformerKit/README.md) | Platformer | Move a coin and try the [first playable scene](Examples.md#edit-and-play-a-starter). |
| [RPG Starter](../Templates/RPGStarter/README.md) | RPG | Talk to villagers and recover a relic. |
| [Third Person Starter](../Templates/ThirdPersonStarter/README.md) | Third Person | Find the crystal and reach the portal. |
| [Top Down Starter](../Templates/TopDownStarter/README.md) | Top Down | Dodge pursuit and collect an energy upgrade. |

See [Project Templates](gameplay-tools/Project-Templates.md) for the installed-SDK workflow.

## Reference modules

The [Game Modules catalog](getting-started/Game-Modules.md) covers the base, FPS, MMO, MMOFPS, RPG, ARPG, RTS, racing, platformer, open-world, and visual-scripting modules. Browse their source under [`GameModules/`](https://github.com/Krilliac/SparkEngine/tree/Working/GameModules).

## Related walkthroughs

- [Making Your First Game](getting-started/Making-Your-First-Game.md)
- [Making Your First Multiplayer Game](getting-started/Making-Your-First-Multiplayer-Game.md)
- [Creating a Game Module](getting-started/Creating-a-Game-Module.md)

## Source & Freshness

The [template catalog](../Templates/README.md) maps each package to its default scene. Launcher labels come from `LauncherGallery.h` and editor labels from `ProjectManager.cpp`.
