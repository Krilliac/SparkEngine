r"""Opt-in Windows package smoke. Run as a non-elevated user with Python 3.11+.

    python -I verify_installed_starter_play.py --installed-root "C:\Spark Package"

Copy this script alone to a clean machine with the runtime, sdk and templates
components installed. No checkout, compiler, editor automation or GPU is needed.
The probes cover installed DLLs and the editor's runtime handoff, not the F5 UI,
an MSI install transaction, or rendered output.
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager


STARTERS = ("Blank3D", "Cinematic", "EmptyProject", "FPSStarter", "MMOStarter",
            "MultiplayerArena", "PlatformerKit", "RPGStarter", "ThirdPersonStarter", "TopDownStarter")
FRAMES = 8


def require(condition, message):
    if not condition:
        raise ValueError(message)


def require_standard_user():
    require(os.name == "nt", "Run this probe on Windows with a non-elevated token")
    # GetCurrentProcessToken() pseudo-handle, TokenElevation. Query failure is fatal.
    elevated, size = ctypes.c_ulong(), ctypes.c_ulong()
    query = ctypes.WinDLL("advapi32", use_last_error=True).GetTokenInformation
    if not query(ctypes.c_void_p(-4), 20, ctypes.byref(elevated), ctypes.sizeof(elevated), ctypes.byref(size)):
        raise ctypes.WinError(ctypes.get_last_error())
    require(size.value == ctypes.sizeof(elevated) and not elevated.value,
            "Start this probe from a non-elevated Windows session")


def package_file(root: Path, relative: str) -> Path:
    path = Path(relative)
    require(not path.anchor and ".." not in path.parts and ":" not in relative, f"Unsafe package path {relative!r}")
    source = root / path
    require(source.resolve(strict=True) == source and source.is_file() and source.stat().st_size > 0,
            f"Missing, empty or redirected package file {source}")
    return source


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def metadata(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def installed_host(root):
    for directory in (root, *root.parents):
        require(not (directory / "CMakeCache.txt").exists() and not (directory / ".git").exists(),
                f"Use an installed prefix outside the build and checkout, found {directory}")
    host = package_file(root, "bin/SparkEngine.exe")
    package_file(root, "bin/SparkEditor.exe")
    package_file(root, "bin/SparkRuntime.dll")
    version = package_file(root, "include/Spark/Version.h").read_text(encoding="utf-8")
    context = package_file(root, "include/Spark/IEngineContext.h").read_text(encoding="utf-8")
    require(re.findall(r"^#define\s+SPARK_SDK_VERSION\s+(\d+)\s*$", version, re.M) == ["17"],
            "Expected the installed v17 SDK")
    require(re.findall(r"\bEngineContextVirtualCount\s*=\s*(\d+);", context) == ["99"],
            "Expected the installed 99-slot context declaration")
    assets = metadata(package_file(root, "bin/Assets/assets.integrity.json"))
    require(assets["version"] == 2 and assets["algorithm"] == "sha256" and assets["root"] == "Assets"
            and assets["fileCount"] == len(assets["entries"]) > 0, "Invalid runtime asset manifest")
    return host


def installed_module(root, name):
    image = package_file(root, f"bin/Starters/{name}.dll")
    sidecar = package_file(root, f"bin/Starters/{name}.dll.sparkabi").read_text(encoding="utf-8")
    digest = sha256(image)
    # The installed host performs complete ABI descriptor validation before OS load.
    for key, expected in (("binary_sha256", digest), ("sdk_version", "17")):
        require([line for line in sidecar.splitlines() if line.startswith(key + "=")] == [f"{key}={expected}"],
                f"Invalid {key} in {image}.sparkabi")
    return image, digest


def prepare_project(root, name, project):
    """Copy only published data. A stale log, DLL or build product cannot enter the new project."""
    source = root / "share/SparkEngine/templates" / name

    def copy(relative):
        path = package_file(source, relative)
        dest = project / relative
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, dest)
        return dest

    template = metadata(copy("template.json"))
    descriptor = metadata(copy(f"{name}.sparkproject"))
    default = descriptor["defaultScene"]
    require(template["name"] == template["gameModule"] == descriptor["name"] == name
            and descriptor["modules"] == [name] and descriptor["template"] == template["identity"]
            and descriptor["defaultScene"] == template["defaultScene"] and default in descriptor["scenes"],
            f"Inconsistent installed template or project for {name}")
    assets = metadata(copy("Assets/manifest.json"))
    require(assets["manifestVersion"] == 1 and assets["package"] == name and assets["assets"],
            f"Invalid local asset manifest for {name}")
    listed = set()
    for item in assets["assets"]:
        path = Path("Assets") / item["path"]
        require(path not in listed and path.parts[0] == "Assets" and path.suffix.lower() not in (".dll", ".exe"),
                f"Unexpected asset {path}")
        require(sha256(copy(str(path))) == item["sha256"], f"Asset hash mismatch for {name}/{path}")
        listed.add(path)
    sheet = Path("Assets/runtime_sheet.json")
    require(sheet in listed and Path("Assets") / metadata(project / sheet)["image"] in listed,
            f"Missing runtime sheet in {name}")

    # EmptyProject's authoring scene is intentionally empty. Its game uses the preview camera.
    selected = "Scenes/RuntimePreview.sparkscene" if name == "EmptyProject" else default
    require(selected in descriptor["scenes"], f"Undeclared runtime scene {selected}")
    for relative in descriptor["scenes"]:
        require(relative.startswith("Scenes/") and relative.endswith(".sparkscene"), f"Invalid scene path {relative}")
        copy(relative)
    scene = project / selected
    data = metadata(scene)
    require(data["version"] == 1 and data["entities"], f"Empty or invalid runtime scene {scene}")
    for entity in data["entities"]:
        for component in entity["components"]:
            for field in ("meshPath", "materialPath"):
                value = component["fields"].get(field)
                if value and not value.startswith("__spark_primitive_"):
                    require(Path(value) in listed, f"Unbound asset {value} in {scene}")
    return scene, data


def run_probe(host, module, project, data, *, reject=False):
    snapshot = project / "Play Session.sparkscene"
    snapshot.write_text(json.dumps(data), encoding="utf-8")
    marker = project / ".spark-template-live-smoke.log"
    marker.unlink(missing_ok=True)
    windows = os.environ["SystemRoot"]
    user = project / "User Data"
    user.mkdir(exist_ok=True)
    env = {"SystemRoot": windows, "WINDIR": windows, "PATH": os.pathsep.join(
        (str(host.parent), str(Path(windows) / "System32"), windows)),
        "SPARK_TEMPLATE_LIVE_SMOKE_EVIDENCE": "1", "SPARK_RHI_BACKEND": "null",
        **{key: str(user) for key in ("APPDATA", "LOCALAPPDATA", "TEMP", "TMP", "USERPROFILE")}}
    command = [str(host), "-headless", "-game", str(module), "-require-game", "-playScene", str(snapshot),
               "-test-frames", str(FRAMES), "-threads", "2", "-no-subprocess"]
    child = subprocess.run(command, cwd=project, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, timeout=45, text=True, encoding="utf-8", errors="replace")
    output = child.stdout
    count = len(data["entities"])
    loaded = f"SPARK_PLAY_SCENE_LOADED entities={count}"
    records = [line for line in output.splitlines() if line.startswith(
        ("SPARK_PLAY_SCENE_", "SPARK_MODULE_READY", "SPARK_HEADLESS_RHI", "SPARK_HEADLESS_LIFECYCLE",
         "SPARK_HEADLESS_NULLRHI_RESOURCES", "SPARK_HEADLESS_SHUTDOWN"))]
    # FPSStarter can try a second scene candidate on bind failure. Both attempts
    # must consume the same explicit play scene, never fall back to the default.
    expected = [loaded]
    if reject:
        if records[:2] == [loaded, loaded]:
            expected.append(loaded)
    else:
        expected.append("SPARK_MODULE_READY count=1")
    frames = 0 if reject else FRAMES
    expected += [f"SPARK_HEADLESS_RHI backend=null initialized=1 frames={frames} shutdown=1",
                 f"SPARK_HEADLESS_LIFECYCLE initialized={int(not reject)} updated={frames} "
                 + ("fixed=0" if reject else r"fixed=[1-9]\d*") + " rendered=0 unloaded=1 faults=0",
                 "SPARK_HEADLESS_NULLRHI_RESOURCES live=0", r"SPARK_HEADLESS_SHUTDOWN ms=\d+"]
    require(child.returncode == (2 if reject else 0) and "SPARK_D3D11_DEVICE" not in output
            and len(records) == len(expected) and all(re.fullmatch(pattern, line)
                                                      for pattern, line in zip(expected, records)),
            f"{module.name} reject={reject} exit={child.returncode} records={records}\n{output[-2000:]}")
    ownership = f"{module.stem} loaded scene '{snapshot.as_posix()}' with {count} owned entities"
    require(marker.read_text(encoding="utf-8").splitlines() == [ownership], f"Wrong scene ownership for {module}")


@contextmanager
def scratch_project(name):
    scratch = tempfile.TemporaryDirectory(prefix=f"Spark Play {name} ")
    try:
        yield scratch.name
    finally:
        # Windows may briefly retain the just-exited process's working directory.
        for attempt in range(21):
            try:
                scratch.cleanup()
                break
            except OSError as error:
                if getattr(error, "winerror", None) != 32 or attempt == 20:
                    raise
                time.sleep(0.25)


def verify_starter(root, host, name):
    module, digest = installed_module(root, name)
    with scratch_project(name) as folder:
        project = Path(folder).resolve()
        require(not project.is_relative_to(root), "The scratch project must be outside the install")
        scene, data = prepare_project(root, name, project)
        saved = sha256(scene)
        if name == "FPSStarter":
            # A changed target alone cannot prove that the game read its pose.
            # Pair it with a camera transform that only FPSStarter's BindScene rejects.
            def transform(label):
                entity, = (item for item in data["entities"] if item["name"] == label)
                component, = (item for item in entity["components"] if item["type"] == "Transform")
                return component["fields"]

            target = transform("Damageable Target")
            target["position"] = "3.250000,0.000000,7.000000"
            camera = transform("Main Camera")
            camera["scale"] = "1.250000,1.000000,1.000000"
        run_probe(host, module, project, data)
        require(sha256(scene) == saved, f"Play modified {scene}")
        if name == "FPSStarter":
            camera["scale"] = "0.000000,1.000000,1.000000"
            run_probe(host, module, project, data, reject=True)
            require(sha256(scene) == saved, f"Failed play modified {scene}")
        require(sha256(module) == digest, f"Installed module changed during play: {module}")
        print(f"{name} scene={scene.name} entities={len(data['entities'])} frames={FRAMES} sha256={digest}",
              flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--installed-root", type=Path, required=True)
    args = parser.parse_args()
    require_standard_user()
    root = args.installed_root.resolve(strict=True)
    host = installed_host(root)
    digest = sha256(host)
    print(f"Installed NullRHI host={host} sha256={digest}", flush=True)
    for name in STARTERS:
        verify_starter(root, host, name)
    require(sha256(host) == digest, "Installed host changed during play")
    print(f"PASS installed NullRHI starters={len(STARTERS)} FPSStarter camera-scale rejection confirmed")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, TypeError, subprocess.TimeoutExpired) as error:
        sys.exit(f"FAIL installed starter play: {error}")
