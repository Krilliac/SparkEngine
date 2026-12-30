"""Rebuild the Mistral flight ensemble into a new directory outside the checkout."""

from pathlib import Path
import argparse
import json
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent))
from reexport import ROOT, compare, require_source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--blender", default="blender")
    args = parser.parse_args()
    target = args.output.resolve()
    if target.exists() or target.is_relative_to(ROOT):
        parser.error("Choose an unused directory outside the checkout")
    record = json.loads((HERE / "provenance.json").read_text(encoding="utf-8"))
    if record["template"] != "ThirdPersonStarter":
        raise ValueError("Wrong template")
    for item in (record["license"], record["author_script"], record["blend"],
                 *record["inputs"], *record["source_files"]):
        require_source(item)
    target.mkdir(parents=True)
    generated = target / "geometry"
    subprocess.run(
        [args.blender, "--background", "--factory-startup", "--disable-autoexec",
         "--threads", "2", "--python-exit-code", "1", "--python", str(HERE / "author.py"),
         "--", str(generated)],
        cwd=target, check=True,
    )
    kit = target / "Templates/ThirdPersonStarter/Assets/Models/Mistral/Flight"
    kit.mkdir(parents=True)
    for model in generated.iterdir():
        if model.suffix in {".obj", ".mtl"}:
            shutil.copyfile(model, kit / model.name)
    compare(target, record["template"], record["runtime_assets"])


if __name__ == "__main__":
    main()
