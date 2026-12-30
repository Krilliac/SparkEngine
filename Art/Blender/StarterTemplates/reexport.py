"""Regenerate one starter's authored geometry and materials into an empty, external folder."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
TEMPLATES = ("FPSStarter", "MMOStarter")


def read_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


def digest(path: Path, *, normalize: bool = False) -> str:
    data = path.read_bytes()
    if normalize:
        data = data.replace(b"\r\n", b"\n")
    return hashlib.sha256(data).hexdigest()


def require_source(row: dict) -> None:
    path = (ROOT / row["path"]).resolve()
    if not path.is_relative_to(ROOT):
        raise ValueError(f"Input outside checkout: {path}")
    if digest(path, normalize=row.get("line_endings") == "LF") != row["sha256"]:
        raise ValueError(f"Source differs from the recorded export: {path}")


def compare(output: Path, template: str, assets: list[dict]) -> None:
    folder = output / "Templates" / template
    actual = {
        f.relative_to(output).as_posix(): digest(f)
        for f in sorted((folder / "Assets").rglob("*"))
        if f.is_file()
    }
    expected = {r["path"]: r["sha256"] for r in assets}
    if not expected or len(expected) != len(assets):
        raise ValueError("Empty or duplicate provenance paths")
    changes = sorted(
        path for path in actual.keys() | expected.keys() if actual.get(path) != expected.get(path)
    )
    (output / "export.json").write_text(
        json.dumps({"template": template, "sha256": actual, "mismatches": changes}, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    if changes:
        raise ValueError("Export differs from recorded bytes:\n" + "\n".join(changes))
    print(f"{template}: matched {len(actual)} runtime files in {folder}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("template", choices=TEMPLATES)
    parser.add_argument("output", type=Path, help="New folder outside this checkout")
    parser.add_argument("--blender", default="blender", help="Blender 5.2.1 LTS executable")
    args = parser.parse_args()

    template = args.template
    output = args.output.resolve()
    if output.is_relative_to(ROOT) or output.exists():
        parser.error("Choose a new folder outside this checkout")
    source = HERE / template
    manifest = read_json(source / "provenance.json")
    for row in (
        manifest["license"],
        manifest["blend"],
        manifest["author_script"],
        *manifest["source_files"],
        *manifest["inputs"],
    ):
        require_source(row)
    import PIL
    import numpy

    print("Material tools", sys.version.split()[0], numpy.__version__, PIL.__version__)
    output.mkdir(parents=True)
    project = output / "Templates" / template
    models = project / "Assets" / "Models"
    generated = models / ("Breakwater" if template == "FPSStarter" else "Lumenreach")
    subprocess.run(
        [
            args.blender,
            "--background",
            "--factory-startup",
            "--disable-autoexec",
            "--threads",
            "2",
            "--python-exit-code",
            "1",
            "--python",
            str(source / "author_revision.py"),
            "--",
            str(generated),
        ],
        check=True,
    )
    if not generated.is_dir():
        raise RuntimeError("Blender did not create its output directory")
    if template == "MMOStarter":
        (generated / "footprints.json").replace(output / "footprints.json")
    # Git checks out all Wavefront geometry as LF, independently of the author's OS.
    for file in generated.iterdir():
        if file.suffix in (".obj", ".mtl"):
            file.write_bytes(file.read_bytes().replace(b"\r\n", b"\n"))
    for row in manifest["assets"]:
        if "copy_from" in row:
            destination = (output / row["path"]).resolve()
            donor = (ROOT / row["copy_from"]).resolve()
            if not destination.is_relative_to(models) or not donor.is_relative_to(ROOT):
                raise ValueError("Invalid donor path")
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(donor, destination)
    sys.path.insert(0, str(source))
    (project / "Assets" / "Materials").mkdir(parents=True)
    if template == "FPSStarter":
        import surface_revision as surface

        scene = read_json(ROOT / "Templates" / template / "Scenes" / "Arena.sparkscene")
        surface.deck(project, scene)
        surface.sky(project)
        surface.scoring(project)
    else:
        import surface_production as surface

        surface.floor(project)
        surface.sky(project)
    compare(output, template, manifest["assets"])


if __name__ == "__main__":
    main()
