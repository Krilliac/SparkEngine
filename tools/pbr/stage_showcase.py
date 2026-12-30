"""Stage one standalone starter with its shared Wave 11 media, without changing the template lock.

    python tools/pbr/stage_showcase.py RPGStarter <new-project-directory>

Run the copied project as usual and press F2 to tour its three sets. A source-only
template still gets the sets and camera controls, without the optional media.
"""
import argparse
import json
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[2]
PROJECTS = {
    "Blank3D": ("blank_3d", "weathered_ashlar_stone", "Default"),
    "EmptyProject": ("empty_project", "forged_trim_bronze", "RuntimePreview"),
    "FPSStarter": ("fps_starter", "tactical_carbon_plate", "Arena"),
    "MMOStarter": ("mmo_starter", "arcane_runed_basalt", "Frontier"),
    "MultiplayerArena": ("multiplayer_arena", "racing_asphalt_curb", "Arena"),
    "PlatformerKit": ("platformer_kit", "forged_trim_bronze", "Level01"),
    "RPGStarter": ("rpg_starter", "frontier_timber_plank", "Village"),
    "ThirdPersonStarter": ("third_person_starter", "weathered_ashlar_stone", "Adventure"),
    "TopDownStarter": ("top_down_starter", "tactical_carbon_plate", "Skirmish"),
}


def stage(name: str, destination: Path) -> None:
    slug, family, scene = PROJECTS[name]
    source = ROOT / "Templates" / name
    destination = destination.resolve()
    if destination.is_relative_to(ROOT) or destination.exists():
        raise ValueError("Choose a new directory outside the engine checkout")
    material = f"Assets/Materials/{family}.json"
    media = [material, f"Assets/Textures/Badges/{slug}_badge.png", f"Assets/Audio/Showcase/{slug}.wav"]
    maps = ["albedo", "normal", "orm"]
    if family == "arcane_runed_basalt":
        maps.append("emissive")
    media.extend(f"Assets/Textures/PBR/{family}_{key}.png" for key in maps)
    for path in media:
        if not (ROOT / path).is_file():
            raise FileNotFoundError(path)

    # Material paths are confined to each project by WorldBasicRenderer.
    # Bind the floor in the disposable copy only, retaining the original OBJ/MTL files.
    relative = Path("Scenes", scene + ".sparkscene")
    world = json.loads((source / relative).read_text(encoding="utf-8"))
    floor, = (c["fields"] for e in world["entities"] if e["name"] in {"Ground", "Preview Ground"}
              for c in e["components"] if c["type"] == "MeshRenderer")
    # Keep authored arena markings and capture zones when staging showcase media.
    if not floor.get("materialPath"):
        floor["materialPath"] = material
        floor["baseColorTint"] = "1.000000,1.000000,1.000000"

    shutil.copytree(source, destination)
    for path in media:
        target = destination / path
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / path, target)
    (destination / relative).write_text(json.dumps(world, indent=2) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("template", choices=PROJECTS)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    stage(args.template, args.destination)
