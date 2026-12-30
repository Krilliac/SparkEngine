# Blender-authored MMO props

Sixteen distinct stylized props replace the original primitive placeholders.
Exports retain every existing OBJ path and original axis-aligned bounds. The
kit uses authored UVs, normals and diffuse material colors without external
texture dependencies, with at most 5,000 triangles per model. New original
assets use the repository root Spark Open License 1.0.

## Reproduce and verify

Use Blender 5.2.1 LTS and a Git checkout retaining baseline commit
`ff951c19a5e12be6ec3724696af6fe030070e8c4`. A shallow clone must fetch that
object first. Keep the supplied `provenance.json`: it records the original
baseline; without it the authoring script uses HEAD as the baseline. Run the
full command below. The development `--only` option replaces the scene and
provenance with a partial set and is not a complete-kit regeneration.

```sh
blender --background --factory-startup --python-exit-code 1 \
  --python tools/blender/author_mmo_props.py -- --repo .
python3 tools/blender/validate_mmo_props.py --root .
python3 Tests/Tools/test_blender_mmo_assets.py
```

On this Linux host, prefix Blender with `PYTHONHOME=/usr`; standard Blender
distributions normally bundle their compatible Python. OBJ/MTL bytes are the
reproducibility target; editable `.blend` metadata may vary. `props.blend`
contains all sixteen named editable collections with recorded runtime bounds.
`provenance.json` binds the author script, source, exports and root license by
SHA-256. The legacy MMO generator validates and preserves these models before
writing anything; invalid or absent curated exports stop generation.

## Evidence and limits

Sixteen focused tests load these files through the production CPU MeshAsset
implementation: 560,148 assertions pass. Source checks cover triangle area,
normal orientation, UVs, referenced-vertex bounds, material dependencies and
provenance; nine Python regressions include legacy-generator preservation.
These are focused import results, not a full engine suite or Windows test.

The before/after review uses actual exported OBJ files rendered by Blender
Cycles on CPU with the same camera and lighting and diffuse colors only.
It does not establish D3D11 appearance, gameplay collision, performance,
installed-package behavior, animation or release readiness. The broader
asset audit and outstanding work are recorded in ../README.md.

Independent regeneration in a separate baseline checkout produced byte-identical
OBJ and MTL files for all sixteen props (32 files). Reviewed comparison sheets:
[page 1](preview-1.jpg), [page 2](preview-2.jpg). Some original placeholders
render poorly or disappear because of invalid authored normals; the comparison
retains those source bytes instead of silently repairing the baseline.

## Wave 10 regeneration, 2026-12-29

Blender 5.2.1 LTS regenerated all sixteen editable collections and OBJ/MTL exports. Craft details
include chest carrying rings and rivets, a blacksmith hammer, hearth mortar and tools, gable braces,
apothecary reagents, market canopy joints, a gate crest, memorial wreath, lichen facets, visible pine
branches, canvas seams, banner embroidery, acanthus capitals, torch grip windings, cauldron fittings
and carved lotus petals on the fountain. The original `fit_parts` step still preserves every exact
runtime bounding box, including the six independently pinned `SPECIAL_BOUNDS` entries.

| Asset | Triangles | Asset | Triangles |
|---|---|---|---|
| chest | 2952 | anvil | 784 |
| forge | 1136 | guild_hall | 2500 |
| alchemy_shop | 2688 | market_stall | 2216 |
| gate | 1864 | gravestone | 788 |
| rock_large | 260 | tree_pine | 676 |
| tent | 496 | banner | 1080 |
| pillar | 1060 | torch | 1680 |
| cauldron | 1964 | fountain | 2164 |

All models remain below 5,000 triangles. `validate_mmo_props.py` passes with exit code 0 for the
regenerated bundle, including finite geometry, UVs, normal winding, material references, unchanged
source bounds and provenance hashes. The old rendered comparison sheets and CPU import assertion
counts above are historical evidence for the previous exports. They have not been rerun for Wave 10.

The author script recalculates normals through BMesh for compatibility with current Blender. The
manifest writes POSIX paths and UTF-8 with LF newlines. File previews are disabled while saving
`props.blend`, preventing Blender from writing a thumbnail under the user profile.
