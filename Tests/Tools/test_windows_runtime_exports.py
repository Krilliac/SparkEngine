"""Keep the Windows shared player runtime export set narrow and deterministic."""
import importlib.util
from pathlib import Path
import struct
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("runtime_exports", ROOT / "cmake/spark_runtime_exports.py")
exports = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(exports)


class TestRuntimeExports(unittest.TestCase):
    def test_qualified_exports_preserve_overloads_and_exclude_data(self):
        expected = ["??0Camera@Game@@QEAA@XZ", "??1Camera@Game@@QEAA@XZ",
                    "?Frame@Camera@Game@@QEAAXM@Z", "?Frame@Camera@Game@@QEAAXXZ"]
        others = ["?Frame@Other@@QEAAXXZ", "?Internal@Camera@Game@@QEAAXXZ",
                  "?State@Camera@Game@@0HA", "??_7Camera@Game@@6B@", "__imp_Trace"]
        api = {"Game::Camera": {"Camera", "~Camera", "Frame"}}
        self.assertEqual(exports.select_exports(others + expected + expected, api), sorted(expected))

    def test_mingw_ordinary_methods(self):
        expected = ["_ZN4Game6CameraC1Ev", "_ZN4Game6CameraD1Ev", "_ZNK4Game6Camera5FrameEf",
                    "_ZN4Game6CameraaSERKS0_", "_ZNK4Game6Camera4NameB5cxx11Ev", "_ZTVN4Game6CameraE",
                    "_ZTIN4Game6CameraE"]
        others = ["_ZN4Game6Camera5StateE", "_ZN4Game5Other5FrameEf"]
        self.assertEqual(exports.select_exports(others + expected, {"Game::Camera": {"*"}}), sorted(expected))

    def test_msvc_assignment_and_cxx11_abi_tags(self):
        symbols = [
            "??4NetworkMessage@Net@Spark@@QEAAAEAU012@AEBU012@@Z",
            "_ZN5Spark16GetFieldAsStringB5cxx11EPKvRKNS_9FieldInfoE",
            "_ZTI10GameObject",
            "_ZTV10GameObject",
        ]
        api = {
            "Spark::Net::NetworkMessage": {"*"},
            "Spark": {"GetFieldAsString"},
            "GameObject": {"*"},
        }
        self.assertEqual(exports.select_exports(symbols, api), sorted(symbols))

    def test_archive_member_is_bounded(self):
        symbols = [b"?Frame@Camera@@QEAAXXZ", b"_ZN6Camera5FrameEv"]
        body = struct.pack(">III", 2, 100, 200) + b"\0".join(symbols) + b"\0"
        header = b"!<arch>\n" + b"/".ljust(48) + str(len(body)).encode().ljust(10) + b"`\n"
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "core.lib"
            path.write_bytes(header + body)
            self.assertEqual(list(exports.archive_symbols(path)), [s.decode() for s in symbols])
            for invalid in (b"", header + body[:-1], header + body[:-1] + b"x",
                            header + struct.pack(">I", 0xffffffff) + body[4:]):
                path.write_bytes(invalid)
                with self.assertRaises(ValueError):
                    list(exports.archive_symbols(path))

    def test_empty_and_invalid_exports_fail(self):
        with self.assertRaises(ValueError):
            exports.select_exports([], {"Game": {"*"}})
        with self.assertRaises(ValueError):
            exports.select_exports(["?Frame@Game@@QEAAXXZ\nextra"], {"Game": {"*"}})

    def test_runtime_api_covers_public_native_views(self):
        api = exports.load_api(ROOT / "cmake/SparkRuntimeExports.txt")
        for name in ("Spark::NativeInput", "Spark::NativeGraphics", "Spark::NativePhysics",
                     "Spark::NativeDiagnostics", "Spark::Net::NativeNetwork", "SceneManager"):
            self.assertEqual(api[name], {"*"})
        self.assertNotIn("*", api["::"])
        self.assertIn("SetQualityPreset", api["GraphicsEngine"])


if __name__ == "__main__":
    unittest.main()
