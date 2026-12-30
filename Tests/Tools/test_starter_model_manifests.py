"""Starter model regeneration may update model hashes, never scene-owned metadata."""
import hashlib
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
from types import ModuleType
import unittest
from unittest.mock import patch


SOURCE = Path(__file__).resolve().parents[2] / "Tools/model_pipeline/generate_starter_models.py"


def load_generator():
    # Import only. No mesh construction, rendering or Blender installation is needed.
    spec = importlib.util.spec_from_file_location("starter_model_generator", SOURCE)
    generator = importlib.util.module_from_spec(spec)
    mathutils = ModuleType("mathutils")
    mathutils.Vector = object
    imports = {spec.name: generator, "bpy": ModuleType("bpy"), "mathutils": mathutils}
    with patch.dict(sys.modules, imports):
        spec.loader.exec_module(generator)
    return generator


class StarterManifestTests(unittest.TestCase):
    def test_sync_preserves_scene_metadata_while_refreshing_generated_pairs(self):
        generator = load_generator()
        ground = "__spark_primitive_ground__.obj"
        with tempfile.TemporaryDirectory(prefix="spark-starter-manifests-") as tmp:
            root = Path(tmp)
            templates = root / "Templates"
            locked = {}
            manifests = {}
            records = []
            generated = {}
            for pack, name in generator.PACK_TEMPLATES.items():
                assets = templates / name / "Assets"
                models = assets / "Models"
                models.mkdir(parents=True)
                primitive_floor = name == "MMOStarter"
                note = "Built-in floor with local material." if primitive_floor else "Custom tiled floor and atlas."
                primitives = [ground] if primitive_floor else []
                if name == "FPSStarter":
                    primitives = [ground, "__spark_primitive_Cylinder.obj"]
                authored = "Models/Court.obj"
                (assets / authored).write_bytes(b"# independent model\n")
                digest = hashlib.sha256((assets / authored).read_bytes()).hexdigest()
                unchanged = {"path": authored, "origin": "Independent", "sha256": digest}
                entries = [unchanged]
                locked[f"{name}/Assets/{authored}"] = digest
                obj = models / "Unit.obj"
                for path in (obj, obj.with_suffix(".mtl")):
                    path.write_bytes(f"# fresh {name} {path.name}\n".encode())
                    rel = path.relative_to(assets).as_posix()
                    entries.append({"path": rel, "sha256": "0" * 64})
                    locked[f"{name}/Assets/{rel}"] = "0" * 64
                    generated[name, rel] = hashlib.sha256(path.read_bytes()).hexdigest()
                records.append(generator.ModelRecord(pack, "Unit", obj, []))
                manifest = assets / "manifest.json"
                manifest.write_text(json.dumps({"package": name, "assets": entries, "notes": note,
                                                "enginePrimitives": primitives}), encoding="utf-8")
                manifests[name] = (manifest, note, primitives, unchanged)
            self.assertIn("MMOStarter", manifests)
            self.assertIn("PlatformerKit", manifests)
            lock = templates / "assets.lock.json"
            lock.write_text(json.dumps({"version": 2, "assets": locked}), encoding="utf-8")

            generator.sync_template_asset_manifests(root, records)
            refreshed = json.loads(lock.read_text(encoding="utf-8"))
            self.assertEqual(refreshed["version"], 2)
            self.assertEqual(set(refreshed["assets"]), set(locked))
            for name, (path, note, primitives, unchanged) in manifests.items():
                with self.subTest(template=name):
                    result = json.loads(path.read_text(encoding="utf-8"))
                    self.assertEqual(result["enginePrimitives"], primitives)
                    self.assertEqual(result["notes"], note)
                    self.assertEqual(len(result["assets"]), 3)
                    self.assertIn(unchanged, result["assets"])
                    key = f"{name}/Assets/{unchanged['path']}"
                    self.assertEqual(refreshed["assets"][key], unchanged["sha256"])
                    for entry in result["assets"]:
                        rel = entry["path"]
                        if rel != unchanged["path"]:
                            digest = generated[name, rel]
                            self.assertEqual(entry["sha256"], digest)
                            self.assertEqual(refreshed["assets"][f"{name}/Assets/{rel}"], digest)
            files = [lock, *(row[0] for row in manifests.values())]
            before = {path: path.read_bytes() for path in files}
            generator.sync_template_asset_manifests(root, records)
            for path in files:
                self.assertEqual(path.read_bytes(), before[path], path.name)


if __name__ == "__main__":
    unittest.main()
