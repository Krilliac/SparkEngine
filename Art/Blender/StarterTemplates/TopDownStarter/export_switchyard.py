"""Regenerate Switchyard's models and the playing surface and city atlas."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))

from author_io import ROOT, dump
from reexport import require_source, compare
from surface import author


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="A new folder outside this checkout")
    parser.add_argument("--blender", default="blender")
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or out.is_relative_to(ROOT):
        parser.error("Choose a new directory outside this checkout")
    manifest = json.loads((HERE / "provenance.json").read_text(encoding="utf-8"))
    if manifest["template"] != "TopDownStarter":
        raise ValueError("Unexpected template")
    for row in (
        manifest["license"],
        manifest["author_script"],
        manifest["blend"],
        *manifest["source_files"],
        *manifest["inputs"],
    ):
        require_source(row)
    out.mkdir(parents=True)
    generated = out / "geometry"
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
            str(HERE / "author.py"),
            "--",
            str(generated),
        ],
        check=True,
        cwd=out,
    )
    project = out / "Templates" / "TopDownStarter"
    assets = project / "Assets"
    models = assets / "Models" / "Switchyard"
    models.mkdir(parents=True)
    for file in sorted(generated.iterdir()):
        if file.suffix in {".obj", ".mtl"}:
            shutil.copyfile(file, models / file.name)
    trace = generated / "palette.json"
    author(trace, assets / "Textures" / "Switchyard")
    (assets / "Materials").mkdir()
    dump(
        assets / "Materials" / "switchyard.json",
        dict(
            name="Switchyard 09",
            shader="PBR",
            albedo="Assets/Textures/Switchyard/nightshift.png",
            normal="Assets/Textures/Switchyard/nightshift_n.png",
            tiling=[1, 1],
            roughness=0.724,
        ),
    )
    compare(out, "TopDownStarter", manifest["runtime_assets"])


if __name__ == "__main__":
    main()
