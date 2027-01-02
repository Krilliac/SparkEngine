# SparkEngine technical demos

[Watch Genesis and Cinderfall](../docs/TechnicalShowcase.md) or build a standalone Windows player below.
For a scene you can edit and play with F5, start with the [project templates](../Templates/README.md).

**Playback warning**

Several demos include flashes, sudden impacts, bass or rapid camera motion. Start at low volume.

## Choose a player

Each link opens the controls and reproduction instructions for that executable. Use the name in the first column as the CMake target.

| Target | Try this | Graphics requirement |
| --- | --- | --- |
| [Cinderfall](Cinderfall/README.md) | Watch the star contract, then follow the blast through successive arches. | D3D11 or D3D12, SM 5.0. Ultra requires DXR. |
| [Tempest](Tempest/README.md) | Press **V** to see a cross-section of the water as cargo falls from the freighter. | D3D12, SM 6.0 |
| [Verdant](Verdant/README.md) | Launch with `--preset Wildlight.sparkenv` from the executable directory for the full rainforest flight. | D3D12, SM 6.0 |
| [NeonDivide](NeonDivide/README.md) | Press **F** during the chase to explore the rain-soaked street. | DXR |
| [Sanctuary](Sanctuary/README.md) | Slide the villa doors with **G** and change the time of day with **T**. | DXR |
| [EventHorizon](EventHorizon/README.md) | Switch lensing off and on with **G** while watching the disk behind the black hole. | DXR |
| [Avalanche](Avalanche/README.md) | Hide the airborne powder with **L** to inspect the snow and damaged cabins. | DXR |
| [Ironclad](Ironclad/README.md) | Use **T** to compare the mech with and without armor and reactor damage. | DXR |
| [Inferno](Inferno/README.md) | Press **L** to see how smoke shadows change the burning forest. | DXR |
| [Abyss](Abyss/README.md) | Follow a fish school to the vents. Toggle the giant with **L**. | DXR |
| [Genesis](Genesis/README.md) | Follow the descent from orbit. Press **V** to walk the coastal trail. | DXR |

**DXR** here means hardware Direct3D 12 with DXR 1.1 and Shader Model (SM) 6.5.
Only Cinderfall offers a D3D11 player. Use `--backend dx11`, `--backend dx12` (default) or `--backend ultra`.
The other players have no D3D11 or software fallback.

## Build and run

Use an **x64 MSVC Developer PowerShell** at the checkout root, with C++23, CMake 3.25+, Ninja,
the Windows SDK with DXC, and the repository submodules initialized.
Keep the whole checkout together. The other players include [Cinderfall's frame helpers](Cinderfall/CinderFrames.h).

If you already have a matching Release engine build, set `$engine` to its absolute path and skip this first block.
Otherwise build the static library and its dependencies once. The standalone link lists assume the default
AngelScript, Recast, OpenGL, DXR and hybrid ray tracing options.

```powershell
$engine = Join-Path $PWD 'build/showcase-engine'
cmake -S . -B "$engine" -G "Ninja Multi-Config" -DENABLE_VULKAN=OFF -DSPARK_STRICT_DEPS=ON
cmake --build "$engine" --config Release --target SparkEngineLib --parallel 1
```

Choose one target. This example runs Tempest, which synthesizes its sound during playback.
The first launch computes the storm before the window opens. Press **Esc** to quit.

```powershell
$demo = 'Tempest'
$out = Join-Path $PWD "build/showcase/$demo"
cmake -S "Examples/$demo" -B "$out" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DSPARK_BUILD_DIR=$engine"
cmake --build "$out" --target "$demo" --parallel 1
& "$out/$demo.exe"
```

- **Missing library** — `SPARK_BUILD_DIR` must contain `lib/Release/SparkEngineLib.lib`, its link dependencies and `generated/include`. Rebuild the library after engine changes. An installed game-module SDK alone is insufficient.
- **Missing shader or DLL** — Keep the staged HLSL files and includes beside the executable. Shader Model 6 uses the matching x64 `dxcompiler.dll` and `dxil.dll` pair. On another PC, install the x64 Visual C++ v14 runtime.
- **Silent player** — CMake stages shaders and sample presets. Generate audio separately before launching the other demos. Use Python 3 with NumPy and, except for Cinderfall, SciPy. Follow the linked player guide for its output format. For example, after building Genesis, run `python Examples/Genesis/Genesis.py "$out"` with `$out` set to the Genesis executable directory. Verdant reads `Verdant.stems.wav`.

## Edit the environment

In an open SparkEditor project, press **Ctrl+P** and choose **Toggle Cinematic Sequencer**
if the panel is hidden. Expand **Environment preset**.
Enter a project-relative path such as `Rain.sparkenv`, adjust the controls and choose **Save or replace**.
For players that ship a `.sparkenv`, pass `--preset` first with the full path, for example
`./NeonDivide.exe --preset "C:/My Project/Rain.sparkenv"` from the NeonDivide executable directory.
Each player maps a different subset of fields. Relaunch to read changes.

Tempest has a separate **Tempest preset** section. Choose **Export preset** and pass the resulting
`.preset` file with `--preset`. Cinderfall uses command-line controls.
These presets change player settings. To author a camera take, see the
[editor walkthrough](../wiki/getting-started/Editor-Walkthrough.md#cinematic-sequencer).
