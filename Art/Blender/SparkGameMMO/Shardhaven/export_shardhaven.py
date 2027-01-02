"""Re-author the Shardhaven kit into a new directory and compare its full runtime payload."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
from surface import materials


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--blender", default="blender")
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or out.is_relative_to(ROOT):
        parser.error("Select a new directory outside the repository")
    manifest = json.loads((HERE / "provenance.json").read_text(encoding="utf-8"))
    for row in [manifest["license"], manifest["author_script"], manifest["blend"], *manifest["source_files"]]:
        path = (ROOT / row["path"]).resolve()
        if not path.is_relative_to(ROOT) or sha(path) != row["sha256"]:
            raise ValueError(f"Input mismatch for {path}")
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
    assets = out / "Assets"
    models = assets / "Models/MMO/Shardhaven"
    models.mkdir(parents=True)
    for file in sorted(generated.iterdir()):
        if file.suffix in {".obj", ".mtl"}:
            shutil.copyfile(file, models / file.name)
    materials(assets)
    records = [
        (row[ext + "_path"], row[ext + "_sha256"]) for row in manifest["assets"] for ext in ("obj", "mtl")
    ]
    records.extend((row["path"], row["sha256"]) for row in manifest["surfaces"])
    expected = dict(records)
    if not records or len(records) != len(expected):
        raise ValueError("Empty or duplicate manifest entries")
    actual = {
        file.relative_to(out).as_posix(): sha(file) for file in sorted(assets.rglob("*")) if file.is_file()
    }
    if actual != expected:
        raise ValueError(
            "Unexpected runtime output: "
            + str(sorted(p for p in expected.keys() | actual.keys() if expected.get(p) != actual.get(p)))
        )
    (out / "export.json").write_text(json.dumps(actual, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"Shardhaven re-export matched all {len(actual)} runtime files")


if __name__ == "__main__":
    main()
