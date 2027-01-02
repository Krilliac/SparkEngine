"""Verify that the configured Windows player and game images import the same native engine."""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from pe_import_closure import read_imports


def fields(path: Path) -> dict[str, str]:
    result = {}
    for line in path.read_text(encoding="utf8").splitlines():
        key, sep, value = line.partition("=")
        if not sep or key in result:
            raise ValueError(f"{path.name}: invalid or duplicate field {key}")
        result[key] = value
    return result


def check_import(image: Path) -> None:
    if not image.is_file():
        raise ValueError(f"missing image {image.name}")
    imports = [dll.lower() for dll in read_imports(image).imports]
    if imports.count("sparkruntime.dll") != 1:
        raise ValueError(f"{image.name} must import SparkRuntime.dll exactly once")


def check_module(path: Path, sdk: int) -> None:
    check_import(path)
    sidecar = fields(Path(str(path) + ".sparkabi"))
    if sidecar.get("sdk_version") != str(sdk):
        raise ValueError(f"{path.name} requires SDK {sdk}")
    if sidecar.get("binary_sha256") != hashlib.sha256(path.read_bytes()).hexdigest():
        raise ValueError(f"{path.name} sidecar does not bind this DLL")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, required=True)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--version-header", type=Path, required=True)
    args = parser.parse_args()
    versions = re.findall(r"^#define\s+SPARK_SDK_VERSION\s+([0-9]+)\s*$",
                          args.version_header.read_text(encoding="utf8"), re.MULTILINE)
    if len(versions) != 1:
        raise ValueError("expected exactly one SDK version")
    sdk = int(versions[0])
    manifest = fields(args.manifest)
    if manifest.get("target_system") != "Windows" or manifest.get("module_suffix") != ".dll":
        raise ValueError("expected a Windows module manifest")
    modules = manifest["modules"].split(";")
    if len(set(modules)) != len(modules) or not all(re.fullmatch(r"[A-Za-z0-9_-]+", x) for x in modules):
        raise ValueError("missing, duplicate or invalid game modules")
    prefix = manifest["module_prefix"]
    if prefix not in ("", "lib"):
        raise ValueError("invalid Windows DLL prefix")
    if not (args.bin / "SparkRuntime.dll").is_file():
        raise ValueError("missing SparkRuntime.dll")
    check_import(args.bin / "SparkEngine.exe")
    if (args.bin / "SparkServer.exe").is_file():
        check_import(args.bin / "SparkServer.exe")
    for name in modules:
        check_module(args.bin / (prefix + name + ".dll"), sdk)
        print(f"{name}: SparkRuntime.dll, SDK {sdk}, matching sidecar")
    print(f"Validated the Windows player and all {len(modules)} configured modules.")


if __name__ == "__main__":
    main()
