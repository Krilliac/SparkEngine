#!/usr/bin/env python3
"""SDK-240: the SDK ABI surface is pinned by a checker, not by a self-comparing literal.

Before SDK-240, Spark/IEngineContext.h "pinned" its vtable with
``static_assert(EngineContextVirtualCount == N && SPARK_SDK_VERSION == V)``:
the count was a literal compared with itself, so appending a virtual still
compiled and an old host would accept a module that calls off the end of its
vtable. SparkSDK/Tools/sdk_abi_surface.py extracts the real virtual-slot order
and ABI struct layouts from the headers and compares them with the committed
golden SparkSDK/ABI/sdk-abi-surface.json.

Every mutation below runs against a scratch copy of the SDK headers and golden,
never the working tree.
"""

from __future__ import annotations

import json
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SDK_ROOT = REPO_ROOT / "SparkSDK"
CHECKER = SDK_ROOT / "Tools" / "sdk_abi_surface.py"
GOLDEN = SDK_ROOT / "ABI" / "sdk-abi-surface.json"
INCLUDE = SDK_ROOT / "Include" / "Spark"
# One more than the real header pins: the count after append_engine_context_virtual().
GROWN_COUNT = int(re.search(r"EngineContextVirtualCount = (\d+);",
                            (INCLUDE / "IEngineContext.h").read_text(encoding="utf-8")).group(1)) + 1


def current_sdk_version(include_dir: Path) -> int:
    text = (include_dir / "Version.h").read_text(encoding="utf-8")
    match = re.search(r"^#define\s+SPARK_SDK_VERSION\s+(\d+)", text, re.MULTILINE)
    assert match, "Version.h has no SPARK_SDK_VERSION"
    return int(match.group(1))


class ScratchSdk:
    """A disposable copy of SparkSDK/Include/Spark plus the golden."""

    def __init__(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="sdk240-")
        root = Path(self._tmp.name)
        self.include = root / "Include" / "Spark"
        shutil.copytree(INCLUDE, self.include)
        self.golden = root / "sdk-abi-surface.json"
        shutil.copyfile(GOLDEN, self.golden)

    def close(self) -> None:
        self._tmp.cleanup()

    def run(self, mode: str = "check") -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(CHECKER), mode, "--sdk-include", str(self.include.parent), "--golden",
             str(self.golden)],
            capture_output=True, text=True, timeout=60, check=False)

    def edit(self, header: str, old: str, new: str, count: int = 1) -> None:
        path = self.include / header
        text = path.read_text(encoding="utf-8")
        if old not in text:
            raise AssertionError(f"{old!r} not found in {header}")
        path.write_text(text.replace(old, new, count), encoding="utf-8")

    def bump_sdk_version(self, note: bool = True) -> int:
        version = current_sdk_version(self.include)
        new_version = version + 1
        path = self.include / "Version.h"
        text = path.read_text(encoding="utf-8")
        text = re.sub(r"^#define\s+SPARK_SDK_VERSION\s+\d+", f"#define SPARK_SDK_VERSION {new_version}", text,
                      count=1, flags=re.MULTILINE)
        if note:
            text = text.replace(f"#define SPARK_SDK_VERSION {new_version}",
                                f"// v{new_version}: SDK-240 test fixture change.\n"
                                f"#define SPARK_SDK_VERSION {new_version}", 1)
        path.write_text(text, encoding="utf-8")
        return new_version

    def append_engine_context_virtual(self) -> None:
        self.edit("IEngineContext.h",
                  "        virtual const ComponentSerializerRegistry* GetComponentSerializers() const { return nullptr; }\n",
                  "        virtual const ComponentSerializerRegistry* GetComponentSerializers() const { return nullptr; }\n"
                  "        virtual void* GetSdk240Probe() { return nullptr; }\n")

    def set_engine_context_count(self, count: int) -> None:
        path = self.include / "IEngineContext.h"
        text = path.read_text(encoding="utf-8")
        text, replaced = re.subn(r"EngineContextVirtualCount = \d+;", f"EngineContextVirtualCount = {count};", text)
        if replaced != 1:
            raise AssertionError("EngineContextVirtualCount definition not found")
        path.write_text(text, encoding="utf-8")


class SdkAbiSurfaceTests(unittest.TestCase):
    def setUp(self) -> None:
        self.assertTrue(CHECKER.is_file(), f"missing ABI checker {CHECKER}")
        self.assertTrue(GOLDEN.is_file(), f"missing committed golden {GOLDEN}")
        self.sdk = ScratchSdk()
        self.addCleanup(self.sdk.close)

    def assertFails(self, result: subprocess.CompletedProcess[str], needle: str) -> None:
        output = result.stdout + result.stderr
        self.assertNotEqual(result.returncode, 0, f"checker accepted the change:\n{output}")
        self.assertIn(needle, output)

    def test_committed_tree_matches_golden(self) -> None:
        result = subprocess.run([sys.executable, str(CHECKER), "check"], capture_output=True, text=True, timeout=60,
                                check=False)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_golden_records_real_engine_context_vtable(self) -> None:
        golden = json.loads(GOLDEN.read_text(encoding="utf-8"))
        self.assertEqual(golden["sdk_version"], current_sdk_version(INCLUDE))
        slots = golden["surface"]["interfaces"]["Spark::IEngineContext"]["virtuals"]
        # Declaration order is vtable order; the destructor is declared first.
        self.assertTrue(slots[0].startswith("~IEngineContext"), slots[0])
        self.assertEqual(slots[1], "GraphicsEngine* GetGraphics()")
        # Retain the v9 and v10 slots in place and independently lock the v12 tail.
        self.assertEqual(slots[90:92], ["IStateValidation* GetStateValidation()", "IWeatherService* GetWeatherService()"])
        self.assertEqual(slots[92:98], [
            "ISaveService* GetSaveService()", "Audio::IMusicService* GetMusicService()",
            "IDialogueService* GetDialogueService()", "IDestructionService* GetDestructionService()",
            "IReplayService* GetReplayService()", "Cinematic::ISequenceService* GetSequenceService()",
        ])
        self.assertEqual(slots[98:], ["ITemplateSceneService* GetTemplateSceneService()"])
        scene = golden["surface"]["interfaces"]["Spark::ITemplateSceneService"]["virtuals"]
        self.assertEqual(len(scene), 53)
        self.assertEqual(scene[0], "~ITemplateSceneService()")
        self.assertEqual(scene[17], "bool IsKeyDown(int virtualKey) const")
        self.assertEqual(scene[31], "bool IsMouseCaptured() const")
        self.assertEqual(
            scene[42],
            "bool LoadLocalizationLanguage(std::string_view languageCode, std::string_view relativeFilePath)",
        )
        self.assertEqual(scene[-1], "void SetOriginRebasing(bool enabled, float thresholdMeters)")
        for name, size in (("TemplateTransform", 36), ("TemplateSpriteUvRect", 16), ("TemplateColorRgba", 16)):
            self.assertEqual(golden["surface"]["structs"]["Spark::" + name]["lp64_size"], size)
        weather = golden["surface"]["enums"]["Spark::WeatherPreset"]
        self.assertEqual(weather, {"underlying": "uint32_t", "values": [
            "Clear = 0", "Rain = 1", "Snow = 2", "Fog = 3", "Storm = 4", "Cloudy = 5"]})
        self.assertEqual(golden["surface"]["interfaces"]["Spark::IWeatherService"]["virtuals"],
                         ["~IWeatherService()",
                          "bool SetWeather(WeatherPreset preset, float intensity, float transitionSeconds)"])
        header = (INCLUDE / "IEngineContext.h").read_text(encoding="utf-8")
        pinned = int(re.search(r"EngineContextVirtualCount = (\d+);", header).group(1))
        self.assertEqual(len(slots), pinned)
        for name in ("Spark::IModule", "Spark::ILogger", "Spark::INetworkService"):
            self.assertIn(name, golden["surface"]["interfaces"])
        # SDK v8 appended IConsole::Print; its slot is the console's last.
        console = golden["surface"]["interfaces"]["Spark::IConsole"]["virtuals"]
        self.assertEqual(console[-1], "void Print(std::string_view message, std::string_view type)")
        info = golden["surface"]["structs"]["Spark::ModuleInfo"]
        self.assertEqual([field["name"] for field in info["fields"]],
                         ["name", "version", "sdkVersion", "loadOrder", "dependencies", "dependencyCount", "kind"])
        self.assertEqual(golden["surface"]["structs"]["SparkModuleCompatibilityDescriptor"]["lp64_size"], 64)

    def test_promoted_network_interfaces_preserve_slot_order(self) -> None:
        interfaces = json.loads(GOLDEN.read_text(encoding="utf-8"))["surface"]["interfaces"]
        self.assertEqual(interfaces["Spark::Net::IAreaSimulation"]["virtuals"], [
            "~IAreaSimulation()", "void OnAreaTick(float fixedDt)",
        ])
        self.assertEqual(interfaces["Spark::Net::IAreaHandoffParticipant"]["virtuals"], [
            "~IAreaHandoffParticipant()",
            *(f"HandoffResult {method}(const HandoffRequest& request)"
              for method in ("Prepare", "Transfer", "Commit", "Acknowledge", "Abort")),
        ])
        self.assertEqual(interfaces["Spark::Gateway::IGatewayAuthenticator"]["virtuals"], [
            "~IGatewayAuthenticator()", "AuthenticationResult Authenticate(const AdmissionRequest& request)",
            "bool IsReady() const",
        ])

    def test_native_graphics_overload_removal_requires_version_bump(self) -> None:
        self.sdk.edit("NativeGraphics.h", "void UpdateBasicConstants(", "void RenamedBasicConstants(")
        self.assertFails(self.sdk.run(), "native_records.Spark::NativeGraphics")

    def test_appended_virtual_without_version_bump_fails(self) -> None:
        # The exact change the old literal-vs-literal static_assert let through.
        self.sdk.append_engine_context_virtual()
        self.sdk.set_engine_context_count(GROWN_COUNT)
        self.assertFails(self.sdk.run(), "without a SPARK_SDK_VERSION bump")

    def test_update_refuses_to_repin_an_unbumped_abi_change(self) -> None:
        self.sdk.append_engine_context_virtual()
        self.sdk.set_engine_context_count(GROWN_COUNT)
        self.assertFails(self.sdk.run("update"), "without a SPARK_SDK_VERSION bump")

    def test_template_transform_reorder_requires_version_bump(self) -> None:
        self.sdk.edit("ITemplateSceneService.h", "float posX;\n        float posY;", "float posY;\n        float posX;")
        self.assertFails(self.sdk.run(), "Spark::TemplateTransform")

    def test_template_handle_width_requires_version_bump(self) -> None:
        self.sdk.edit("ITemplateSceneService.h", "TemplateEntityId = uint32_t", "TemplateEntityId = uint64_t")
        self.assertFails(self.sdk.run(), "TemplateEntityId")

    def test_template_service_signature_requires_version_bump(self) -> None:
        self.sdk.edit("ITemplateSceneService.h", "float offsetRight", "double offsetRight")
        self.assertFails(self.sdk.run(), "Spark::ITemplateSceneService")

    def test_weather_enum_change_requires_version_bump(self) -> None:
        self.sdk.edit("IWeatherService.h", "Rain = 1", "Rain = 5")
        self.assertFails(self.sdk.run(), "Spark::WeatherPreset")

    def test_weather_signature_change_requires_version_bump(self) -> None:
        self.sdk.edit("IWeatherService.h", "float intensity", "double intensity")
        self.assertFails(self.sdk.run(), "Spark::IWeatherService")

    def test_reordered_virtuals_fail(self) -> None:
        self.sdk.edit("IModule.h", "virtual void OnPause() {}", "virtual void OnPauseTmp() {}")
        self.sdk.edit("IModule.h", "virtual void OnResume() {}", "virtual void OnPause() {}")
        self.sdk.edit("IModule.h", "virtual void OnPauseTmp() {}", "virtual void OnResume() {}")
        self.assertFails(self.sdk.run(), "Spark::IModule")

    def test_struct_layout_change_fails(self) -> None:
        self.sdk.edit("IModule.h", "        int loadOrder = 1000;", "        int64_t loadOrder = 1000;")
        self.assertFails(self.sdk.run(), "Spark::ModuleInfo")

    def test_native_same_size_field_reorder_requires_version_bump(self) -> None:
        baseline = self.sdk.run()
        self.assertEqual(baseline.returncode, 0, baseline.stdout + baseline.stderr)
        self.sdk.edit("GameObject.h", "XMFLOAT3 m_position", "XMFLOAT3 m_swap")
        self.sdk.edit("GameObject.h", "XMFLOAT3 m_rotation", "XMFLOAT3 m_position")
        self.sdk.edit("GameObject.h", "XMFLOAT3 m_swap", "XMFLOAT3 m_rotation")
        self.assertFails(self.sdk.run(), "native_classes.GameObject")

    def test_native_mesh_member_type_change_requires_version_bump(self) -> None:
        baseline = self.sdk.run()
        self.assertEqual(baseline.returncode, 0, baseline.stdout + baseline.stderr)
        self.sdk.edit("Mesh.h", "std::vector<unsigned int> m_indices", "std::vector<unsigned short> m_indices")
        self.assertFails(self.sdk.run(), "native_classes.Mesh")

    def test_native_nonvirtual_signature_change_requires_version_bump(self) -> None:
        baseline = self.sdk.run()
        self.assertEqual(baseline.returncode, 0, baseline.stdout + baseline.stderr)
        self.sdk.edit("Mesh.h", "HRESULT CreateCube(float size", "HRESULT CreateCube(double size")
        self.assertFails(self.sdk.run(), "native_classes.Mesh")

    def test_native_unparsed_member_fails_closed(self) -> None:
        original = "unsigned int m_vertexCount{0};"
        for declaration in ("unsigned int m_vertexCount : 24;", "unsigned int m_vertexCount{0}, extra{1};",
                            "unsigned int m_vertexCount = 0, extra = 1;", "void (*m_vertexCount)();",
                            "unsigned int m_vertexCount = GetDefaultCount();", "union { int m_vertexCount; };"):
            with self.subTest(declaration=declaration):
                self.sdk.edit("Mesh.h", original, declaration)
                result = self.sdk.run("print")
                self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
                self.assertIn("Mesh", result.stderr)
                self.assertIn("cannot parse", result.stderr)
                self.sdk.edit("Mesh.h", declaration, original)

    def test_native_missing_required_class_fails_closed(self) -> None:
        (self.sdk.include / "Model.h").unlink()
        result = self.sdk.run("print")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("Model", result.stderr)

    def test_native_surface_records_real_members_without_guessed_layouts(self) -> None:
        result = self.sdk.run("print")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        native = json.loads(result.stdout)["native_classes"]
        self.assertEqual(set(native), {"GameObject", "Model", "CubeObject", "PlaneObject", "SphereObject",
                                      "WallObject", "Mesh", "Vertex", "MeshSubmesh"})
        self.assertEqual(native["CubeObject"]["bases"], "public GameObject")
        self.assertEqual(native["GameObject"]["fields"][:3], [
            {"name": "m_position", "type": "XMFLOAT3"},
            {"name": "m_rotation", "type": "XMFLOAT3"},
            {"name": "m_scale", "type": "XMFLOAT3"}])
        self.assertIn("HRESULT CreateCube(float size = 1.0f)", native["Mesh"]["methods"])
        self.assertIn("~SphereObject() override = default", native["SphereObject"]["methods"])
        self.assertEqual(native["Vertex"]["methods"], [
            "Vertex()", "Vertex(const XMFLOAT3& p, const XMFLOAT3& n, const XMFLOAT2& t)"])
        self.assertNotIn("lp64_", json.dumps(native))

    def test_native_input_signature_is_pinned(self) -> None:
        self.sdk.edit("NativeInput.h", "IsKeyDown(int key)", "IsKeyDown(unsigned key)")
        self.assertFails(self.sdk.run(), "native_records.Spark::NativeInput")

    def test_nested_camera_state_is_pinned(self) -> None:
        self.sdk.edit("SparkEngineCamera.h", "float currentFov;", "double currentFov;")
        self.assertFails(self.sdk.run(), "native_records.SparkEngineCamera")

    def test_sequence_definition_fields_are_pinned(self) -> None:
        self.sdk.edit("ISequenceService.h", "std::vector<EventCue> events;", "std::vector<SubtitleCue> events;")
        self.assertFails(self.sdk.run(), "native_records.Spark::Cinematic::SequenceDefinition")

    def test_v17_record_field_change_requires_version_bump(self) -> None:
        self.sdk.edit("NativeNetwork.h", "bool requiresAuth = false;", "int requiresAuth = 0;")
        self.assertFails(self.sdk.run(), "native_records.Spark::Net::NativeMessageSchema")

    def test_v17_enum_change_requires_version_bump(self) -> None:
        self.sdk.edit("AreaHandoffParticipant.h", "Commit = 3", "Commit = 9")
        self.assertFails(self.sdk.run(), "enums.Spark::Net::HandoffPhase")

    def test_older_sdk_without_native_classes_retains_legacy_schema(self) -> None:
        for name in ("GameObject", "Model", "CubeObject", "PlaneObject", "SphereObject", "WallObject", "Mesh",
                     "MeshTypes", "NativeTypes"):
            (self.sdk.include / f"{name}.h").unlink()
        version = current_sdk_version(self.sdk.include)
        self.sdk.edit("Version.h", f"#define SPARK_SDK_VERSION {version}", "#define SPARK_SDK_VERSION 10")
        result = self.sdk.run("print")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn("native_classes", json.loads(result.stdout))
        self.sdk.golden.unlink()
        result = self.sdk.run("update")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        result = self.sdk.run()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_bump_that_was_not_repinned_fails(self) -> None:
        self.sdk.append_engine_context_virtual()
        self.sdk.set_engine_context_count(GROWN_COUNT)
        self.sdk.bump_sdk_version()
        self.assertFails(self.sdk.run(), "not re-pinned")

    def test_bump_without_abi_change_that_was_not_repinned_fails(self) -> None:
        self.sdk.bump_sdk_version()
        self.assertFails(self.sdk.run(), "not re-pinned")

    def test_repinned_bump_passes(self) -> None:
        self.sdk.append_engine_context_virtual()
        self.sdk.set_engine_context_count(GROWN_COUNT)
        new_version = self.sdk.bump_sdk_version()
        update = self.sdk.run("update")
        self.assertEqual(update.returncode, 0, update.stdout + update.stderr)
        check = self.sdk.run()
        self.assertEqual(check.returncode, 0, check.stdout + check.stderr)
        golden = json.loads(self.sdk.golden.read_text(encoding="utf-8"))
        self.assertEqual(golden["sdk_version"], new_version)
        self.assertEqual(len(golden["surface"]["interfaces"]["Spark::IEngineContext"]["virtuals"]), GROWN_COUNT)

    def test_bump_without_migration_note_fails(self) -> None:
        self.sdk.append_engine_context_virtual()
        self.sdk.set_engine_context_count(GROWN_COUNT)
        new_version = self.sdk.bump_sdk_version(note=False)
        self.assertFails(self.sdk.run("update"), f"// v{new_version}:")
        self.assertFails(self.sdk.run(), f"// v{new_version}:")

    def test_stale_virtual_count_fails(self) -> None:
        self.sdk.set_engine_context_count(GROWN_COUNT)
        self.assertFails(self.sdk.run(), "EngineContextVirtualCount")

    def test_stale_count_after_repinned_bump_fails(self) -> None:
        self.sdk.append_engine_context_virtual()
        self.sdk.bump_sdk_version()
        self.assertFails(self.sdk.run("update"), "EngineContextVirtualCount")

    def test_descriptor_abi_macro_change_fails(self) -> None:
        self.sdk.edit("ModuleABI.h", "#define SPARK_MODULE_RUNTIME_ABI_VERSION 1u",
                      "#define SPARK_MODULE_RUNTIME_ABI_VERSION 2u")
        self.assertFails(self.sdk.run(), "SPARK_MODULE_RUNTIME_ABI_VERSION")

    def test_comment_and_whitespace_edits_are_not_abi_changes(self) -> None:
        self.sdk.edit("IEngineContext.h", "/** @brief Get the input manager */",
                      "/** @brief Get the input manager (reworded) */\n\n")
        self.sdk.edit("IModule.h", "virtual void OnRender() {}", "virtual   void   OnRender()   {}")
        result = self.sdk.run()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
