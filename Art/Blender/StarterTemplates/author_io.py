"""Shared filesystem conventions for the Blender and material scripts."""

import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]


def start_geometry() -> Path:
    if "--" not in sys.argv or len(sys.argv) != sys.argv.index("--") + 2:
        raise ValueError("Pass the model output directory after --")
    target = Path(sys.argv[-1]).resolve()
    if target.is_relative_to(ROOT) or target.exists():
        raise ValueError("Geometry requires a new external output directory")
    target.mkdir(parents=True)
    return target


def dump(path: Path, value) -> None:
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8", newline="\n")


def freeze_bevels(objects) -> None:
    """Evaluate geometry once, before assigning generated texture coordinates.

    The bevel modifier interpolates corner UVs before Blender deduplicates the OBJ texture
    coordinates. Equivalent evaluations can yield different seams or last-place rounding.
    Apply box projection to the final polygons instead. Leave authored UV layers alone.
    """
    import bpy

    projected = [
        obj
        for obj in objects
        if not obj.data.uv_layers and any(modifier.type == "BEVEL" for modifier in obj.modifiers)
    ]
    if not projected:
        return
    # Snapshot the whole collection before mutating it. Rebuilding the dependency graph
    # once per object is expensive and gives each part a different evaluation context.
    graph = bpy.context.evaluated_depsgraph_get()
    snapshots = [
        bpy.data.meshes.new_from_object(
            obj.evaluated_get(graph), preserve_all_data_layers=True, depsgraph=graph
        )
        for obj in projected
    ]
    for obj, mesh in zip(projected, snapshots, strict=True):
        obj.modifiers.clear()
        obj.data = mesh
