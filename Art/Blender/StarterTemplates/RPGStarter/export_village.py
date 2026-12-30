"""Regenerate Ciderwake's models, materials and local movement bounds together."""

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
from reexport import digest, require_source, compare
from landmarks import generate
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
    if manifest["template"] != "RPGStarter":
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
    project = out / "Templates" / "RPGStarter"
    assets = project / "Assets"
    models = assets / "Models" / "Ciderwake"
    models.mkdir(parents=True)
    for file in sorted(generated.iterdir()):
        if file.suffix in {".obj", ".mtl"}:
            shutil.copyfile(file, models / file.name)
    trace = generated / "footprints.json"
    author(trace, assets / "Textures" / "Ciderwake")
    (assets / "Materials").mkdir()
    dump(
        assets / "Materials" / "ciderwake.json",
        dict(
            name="Ciderwake",
            shader="PBR",
            albedo="Assets/Textures/Ciderwake/vale.png",
            normal="Assets/Textures/Ciderwake/vale_n.png",
            tiling=[1, 1],
            roughness=0.88,
        ),
    )
    bounds = project / "Source" / "VillageLandmarks.h"
    bounds.parent.mkdir()
    bounds.write_text(generate(trace), encoding="utf-8", newline="\n")
    compare(out, "RPGStarter", manifest["runtime_assets"])
    if digest(bounds) != manifest["landmarks"]["sha256"] or digest(
        ROOT / manifest["landmarks"]["path"], normalize=True
    ) != digest(bounds):
        raise ValueError("The movement bounds differ from the exported geometry")
    print("Verified generated movement and camera bounds")


if __name__ == "__main__":
    main()
