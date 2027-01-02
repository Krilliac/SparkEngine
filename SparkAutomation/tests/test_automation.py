"""Black-box contract tests for SparkAutomation itself."""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
import uuid
import xml.etree.ElementTree as ET
from pathlib import Path


AUTOMATION = Path(sys.argv.pop(1)).resolve()


def process_exists(pid):
    if os.name == "nt":
        completed = subprocess.run(
            ["tasklist", "/FI", f"PID eq {pid}", "/FO", "CSV", "/NH"],
            capture_output=True,
            text=True,
            check=False,
        )
        return f'"{pid}"' in completed.stdout
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False


class AutomationContractTests(unittest.TestCase):
    def setUp(self):
        explicit_root = os.environ.get("SPARK_AUTOMATION_TEST_ROOT")
        if explicit_root:
            self.root = Path(explicit_root) / uuid.uuid4().hex
            self.root.mkdir(parents=True)
            self.addCleanup(shutil.rmtree, self.root)
        else:
            self.temp = tempfile.TemporaryDirectory()
            self.addCleanup(self.temp.cleanup)
            self.root = Path(self.temp.name)

    def test_success_reports_and_xml_escaping(self):
        log = self.root / "runtime.log"
        report = self.root / "result.json"
        junit = self.root / "result.xml"
        screenshot = self.root / "frame.png"
        screenshot.write_bytes(b"not-empty")
        child_script = "from pathlib import Path; Path('frame.png').write_bytes(b'fresh'); print('ready')"
        name = 'A&B<"runtime">\nnext\tline'
        completed = subprocess.run(
            [
                str(AUTOMATION), "--name", name, "--executable", sys.executable,
                "--working-dir", str(self.root), "--frames", "2", "--timeout-ms", "5000",
                "--captured-log", str(log), "--log-contains", "ready", "--screenshot", str(screenshot),
                "--json", str(report), "--junit", str(junit), "--", "-c", child_script,
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
        self.assertEqual(json.loads(report.read_text(encoding="utf-8"))["frameLimit"], 2)
        case = ET.parse(junit).getroot().find("testcase")
        self.assertIsNotNone(case)
        self.assertEqual(case.attrib["name"], name)
        self.assertEqual(screenshot.read_bytes(), b"fresh")

    def test_stale_screenshot_does_not_satisfy_expectation(self):
        log = self.root / "runtime.log"
        screenshot = self.root / "frame.png"
        screenshot.write_bytes(b"stale")
        completed = subprocess.run(
            [
                str(AUTOMATION), "--executable", sys.executable,
                "--working-dir", str(self.root), "--timeout-ms", "5000",
                "--captured-log", str(log), "--screenshot", str(screenshot),
                "--", "-c", "print('runtime completed')",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(completed.returncode, 1, completed.stdout + completed.stderr)
        self.assertIn("screenshot is missing or empty", completed.stdout)
        self.assertFalse(screenshot.exists())

    def test_failure_surfaces_captured_child_diagnostics(self):
        log = self.root / "failure.log"
        report = self.root / "failure.json"
        junit = self.root / "failure.xml"
        marker = "SPARK_AUTOMATION_CHILD_DIAGNOSTIC"
        child_script = f"import sys; print('{marker}', file=sys.stderr, flush=True); raise SystemExit(7)"
        completed = subprocess.run(
            [
                str(AUTOMATION), "--name", "diagnostic-failure",
                "--executable", sys.executable, "--working-dir", str(self.root),
                "--timeout-ms", "5000", "--expected-exit", "0",
                "--captured-log", str(log), "--json", str(report),
                "--junit", str(junit), "--", "-c", child_script,
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(completed.returncode, 1, completed.stdout + completed.stderr)
        self.assertIn(marker, completed.stderr)
        payload = json.loads(report.read_text(encoding="utf-8"))
        self.assertEqual(payload["exitCode"], 7)
        self.assertIn(marker, payload["capturedLogTail"])
        system_out = ET.parse(junit).getroot().find("testcase/system-out")
        self.assertIsNotNone(system_out)
        self.assertIn(marker, system_out.text or "")

    def test_timeout_kills_descendant_process(self):
        log = self.root / "timeout.log"
        child_script = (
            "import subprocess,sys,time; "
            "p=subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)']); "
            "print(p.pid,flush=True); time.sleep(60)"
        )
        completed = subprocess.run(
            [
                str(AUTOMATION), "--executable", sys.executable, "--working-dir", str(self.root),
                "--timeout-ms", "750", "--captured-log", str(log), "--", "-c", child_script,
            ],
            capture_output=True,
            text=True,
            check=False,
            timeout=10,
        )
        self.assertEqual(completed.returncode, 1, completed.stdout + completed.stderr)
        self.assertTrue(json.loads(completed.stdout)["timedOut"])
        child_pid = int(log.read_text(encoding="utf-8").strip().splitlines()[0])
        for _ in range(20):
            if not process_exists(child_pid):
                break
            time.sleep(0.05)
        self.assertFalse(process_exists(child_pid), f"descendant process {child_pid} survived timeout")

    @unittest.skipIf(os.name == "nt", "POSIX process-group escape regression")
    def test_timeout_kills_descendant_that_creates_new_session(self):
        log = self.root / "escaped-timeout.log"
        child_script = (
            "import subprocess,sys,time; "
            "p=subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)'],start_new_session=True); "
            "print(p.pid,flush=True); time.sleep(60)"
        )
        completed = subprocess.run(
            [
                str(AUTOMATION), "--executable", sys.executable, "--working-dir", str(self.root),
                "--timeout-ms", "750", "--captured-log", str(log), "--", "-c", child_script,
            ],
            capture_output=True,
            text=True,
            check=False,
            timeout=10,
        )
        self.assertEqual(completed.returncode, 1, completed.stdout + completed.stderr)
        self.assertTrue(json.loads(completed.stdout)["timedOut"])
        escaped_pid = int(log.read_text(encoding="utf-8").strip().splitlines()[0])
        for _ in range(40):
            if not process_exists(escaped_pid):
                break
            time.sleep(0.05)
        self.assertFalse(process_exists(escaped_pid), f"escaped descendant {escaped_pid} survived timeout")

    def test_numeric_options_reject_signs_junk_and_overflow(self):
        cases = (
            ("--frames", "-1"),
            ("--frames", "+1"),
            ("--frames", "1junk"),
            ("--frames", "4294967296"),
            ("--timeout-ms", "-1"),
            ("--timeout-ms", "+1"),
            ("--timeout-ms", "10junk"),
            ("--timeout-ms", "4294967296"),
            ("--expected-exit", "+1"),
            ("--expected-exit", "1junk"),
            ("--expected-exit", "2147483648"),
            ("--expected-exit", "-2147483649"),
        )
        for option, value in cases:
            with self.subTest(option=option, value=value):
                completed = subprocess.run(
                    [str(AUTOMATION), "--executable", sys.executable, option, value],
                    capture_output=True,
                    text=True,
                    check=False,
                    timeout=5,
                )
                self.assertEqual(completed.returncode, 2, completed.stdout + completed.stderr)
                self.assertIn(f"Invalid argument: {option} {value}", completed.stderr)

    def test_screenshot_outside_working_directory_is_preserved(self):
        working = self.root / "work"
        working.mkdir()
        victim = self.root / "keep.png"
        victim.write_bytes(b"preserve")
        completed = subprocess.run(
            [str(AUTOMATION), "--executable", sys.executable, "--working-dir", str(working),
             "--captured-log", str(working / "run.log"), "--screenshot", "../keep.png",
             "--", "-c", "print('should not launch')"],
            capture_output=True, text=True, check=False, timeout=5,
        )
        self.assertEqual(completed.returncode, 2, completed.stdout + completed.stderr)
        self.assertEqual(victim.read_bytes(), b"preserve")
        self.assertFalse((working / "run.log").exists())

    def test_colliding_outputs_rejected_before_launch(self):
        shared = self.root / "shared.log"
        shared.write_bytes(b"preserve")
        completed = subprocess.run(
            [str(AUTOMATION), "--executable", sys.executable, "--working-dir", str(self.root),
             "--captured-log", str(shared), "--json", str(shared), "--", "-c", "print('ready')"],
            capture_output=True, text=True, check=False, timeout=5,
        )
        self.assertEqual(completed.returncode, 2, completed.stdout + completed.stderr)
        self.assertEqual(shared.read_bytes(), b"preserve")

    def test_empty_log_expectation_is_invalid(self):
        completed = subprocess.run(
            [str(AUTOMATION), "--executable", sys.executable, "--captured-log", str(self.root / "run.log"),
             "--log-contains", "", "--", "-c", "pass"],
            capture_output=True, text=True, check=False, timeout=5,
        )
        self.assertEqual(completed.returncode, 2, completed.stdout + completed.stderr)

    def test_large_log_streams_to_final_diagnostics(self):
        completed = subprocess.run(
            [str(AUTOMATION), "--executable", sys.executable, "--working-dir", str(self.root),
             "--captured-log", str(self.root / "large.log"), "--timeout-ms", "10000", "--", "-c",
             "import sys; sys.stdout.write('early-marker' + 'x' * (16 * 1024 * 1024 + 1) + 'final-marker')"],
            capture_output=True, text=True, check=False, timeout=15,
        )
        self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
        report = json.loads(completed.stdout)
        self.assertEqual(report["exitCode"], 0)
        self.assertTrue(report["capturedLogTail"].endswith("final-marker"))
        self.assertLessEqual(len(report["capturedLogTail"]), 12000)
        self.assertTrue(report["capturedLogTruncated"])

    def test_log_expectation_across_chunk_boundary_and_after_large_output(self):
        completed = subprocess.run(
            [str(AUTOMATION), "--executable", sys.executable, "--working-dir", str(self.root),
             "--captured-log", str(self.root / "chunks.log"), "--log-contains", "boundary-marker",
             "--log-contains", "final-marker", "--", "-c",
             "import sys; sys.stdout.write('x' * (65536 - 4) + 'boundary-marker' + 'x' * (17 * 1024 * 1024) + 'final-marker')"],
            capture_output=True, text=True, encoding="utf-8", check=False, timeout=15,
        )
        self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
        self.assertEqual(json.loads(completed.stdout)["failures"], [])

    def test_unicode_paths_and_windows_argument_quoting(self):
        working = self.root / "unicode-\u6f22\u5b57-\U0001f680 space"
        working.mkdir()
        executable = working / ("child python.exe" if os.name == "nt" else "child python")
        shutil.copy2(sys.executable, executable)
        arguments = ["", 'embedded " quote', "backslash\\", "spaces and trailing\\", "\u6f22\u5b57"]
        python_dirs = os.pathsep.join(
            [str(Path(sys.executable).resolve().parent), sys.base_prefix, os.environ.get("PATH", "")]
        )
        completed = subprocess.run(
            [str(AUTOMATION), "--executable", str(executable), "--working-dir", str(working),
             "--captured-log", str(working / "\u8a18\u9332.log"), "--json-report", str(working / "\u7d50\u679c.json"),
             "--junit-report", str(working / "\u7d50\u679c.xml"), "--", "-c",
             "import json,sys; print(json.dumps(sys.argv[1:]))", *arguments],
            capture_output=True, text=True, encoding="utf-8", check=False, timeout=10,
            env={**os.environ, "PYTHONHOME": sys.base_prefix, "PATH": python_dirs},
        )
        self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
        report = json.loads(completed.stdout)
        self.assertEqual(json.loads(report["capturedLogTail"]), arguments)
        # Windows TEMP may use an 8.3 alias. The CLI canonicalizes the existing parent.
        expected_log = working.resolve(strict=True) / "\u8a18\u9332.log"
        self.assertEqual(Path(report["capturedLogPath"]), expected_log)
        self.assertEqual(json.loads(expected_log.read_text(encoding="utf-8")), arguments)
        self.assertTrue((working / "\u7d50\u679c.json").exists())
        ET.parse(working / "\u7d50\u679c.xml")

    def test_installed_sdk_rejects_missing_arguments_and_bad_config(self):
        for extra in ([], ["--config", "Shipping"], ["--module", "../Other"],
                      ["--module", "EmptyProject", "--module", "EmptyProject"]):
            with self.subTest(extra=extra):
                completed = subprocess.run(
                    [str(AUTOMATION), "--verify-installed-game-sdk", *extra], capture_output=True,
                    text=True, check=False, timeout=5,
                )
                self.assertEqual(completed.returncode, 2, completed.stdout + completed.stderr)

    def make_installed_sdk_fixture(self, private_headers=False, missing_package=False):
        # Real CMake orchestration fixture. The engine's production modules are verified separately.
        engine = self.root / "engine"
        repo = self.root / "repo-\u6f22\u5b57"
        build = self.root / "engine-build"
        engine.mkdir()
        (engine / "SparkSDK.h").write_text("// fixture public SDK\n", encoding="utf-8")
        (engine / "SparkEngineConfig.cmake").write_text("# fixture package\n", encoding="utf-8")
        install = ('cmake_minimum_required(VERSION 3.25)\nproject(Fixture NONE)\n'
                   'install(FILES SparkSDK.h DESTINATION include/Spark COMPONENT game-sdk)\n'
                   'install(FILES SparkEngineConfig.cmake DESTINATION lib/cmake/SparkEngine COMPONENT game-sdk)\n')
        if private_headers:
            install += 'install(FILES SparkSDK.h DESTINATION include/SparkEngine COMPONENT game-sdk)\n'
        if missing_package:
            install = install.replace(
                'install(FILES SparkEngineConfig.cmake DESTINATION lib/cmake/SparkEngine COMPONENT game-sdk)\n', "")
        (engine / "CMakeLists.txt").write_text(install, encoding="utf-8")
        for parent, module in (("Templates", "EmptyProject"), ("Templates", "Cinematic"),
                               ("GameModules", "SparkGameFPS")):
            source = repo / parent / module
            source.mkdir(parents=True)
            suffix = ".dll" if os.name == "nt" else ".dylib" if sys.platform == "darwin" else ".so"
            (source / "WriteArtifacts.cmake").write_text(
                'file(WRITE "${OUTPUT}" "fixture-module")\n'
                'file(WRITE "${OUTPUT}.sparkabi" "fixture-sidecar")\n', encoding="utf-8")
            (source / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.25)\nproject(FixtureModule NONE)\n'
                'if(NOT EXISTS "${SparkEngine_DIR}/../../../include/Spark/SparkSDK.h")\n'
                'message(FATAL_ERROR "Expected public installed SDK")\nendif()\n'
                f'add_custom_target({module} COMMAND "${{CMAKE_COMMAND}}" '
                f'"-DOUTPUT=${{CMAKE_BINARY_DIR}}/{module}{suffix}" '
                '-P "${CMAKE_SOURCE_DIR}/WriteArtifacts.cmake" VERBATIM)\n', encoding="utf-8")
        configured = subprocess.run(["cmake", "-S", str(engine), "-B", str(build)],
                                    capture_output=True, text=True, check=False, timeout=15)
        self.assertEqual(configured.returncode, 0, configured.stdout + configured.stderr)
        return ["--verify-installed-game-sdk", "--engine-build-dir", str(build), "--repo-root", str(repo),
                "--scratch-dir", str(self.root / "scratch-\u6f22\u5b57"), "--config", "Release"]

    def test_installed_sdk_stages_builds_both_modules_and_reports_unicode_paths(self):
        arguments = self.make_installed_sdk_fixture()
        report = self.root / "result.json"
        junit = self.root / "result.xml"
        completed = subprocess.run([str(AUTOMATION), *arguments, "--json-report", str(report),
                                    "--junit-report", str(junit)], capture_output=True, text=True,
                                   encoding="utf-8", check=False, timeout=25)
        self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
        payload = json.loads(report.read_text(encoding="utf-8"))
        self.assertTrue(payload["passed"])
        self.assertEqual(len(payload["steps"]), 5)
        self.assertEqual(len(payload["artifacts"]), 4)
        self.assertTrue(all(Path(path).is_file() for path in payload["artifacts"]))
        ET.parse(junit)

    def test_installed_sdk_rejects_private_headers_before_module_configure(self):
        arguments = self.make_installed_sdk_fixture(private_headers=True)
        completed = subprocess.run([str(AUTOMATION), *arguments], capture_output=True, text=True,
                                   encoding="utf-8", check=False, timeout=20)
        self.assertEqual(completed.returncode, 1, completed.stdout + completed.stderr)
        payload = json.loads(completed.stdout)
        self.assertEqual(len(payload["steps"]), 1)
        self.assertIn("private engine headers", payload["failures"][0])

    def test_installed_sdk_can_verify_one_requested_module(self):
        arguments = self.make_installed_sdk_fixture()
        completed = subprocess.run([str(AUTOMATION), *arguments, "--module", "EmptyProject"],
                                   capture_output=True, text=True, encoding="utf-8", check=False, timeout=20)
        self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
        payload = json.loads(completed.stdout)
        self.assertEqual(len(payload["steps"]), 3)
        self.assertEqual(len(payload["artifacts"]), 2)

    def test_installed_sdk_cinematic_is_an_independent_template_target(self):
        arguments = self.make_installed_sdk_fixture()
        completed = subprocess.run([str(AUTOMATION), *arguments, "--module", "Cinematic"],
                                   capture_output=True, text=True, encoding="utf-8", check=False, timeout=20)
        self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
        payload = json.loads(completed.stdout)
        self.assertTrue(payload["passed"])
        self.assertEqual([step["name"] for step in payload["steps"]],
                         ["install", "Cinematic-configure", "Cinematic-build"])
        self.assertEqual(len(payload["artifacts"]), 2)
        binary, sidecar = map(Path, payload["artifacts"])
        self.assertEqual(binary.stem, "Cinematic")
        self.assertEqual(sidecar, Path(str(binary) + ".sparkabi"))
        self.assertEqual(binary.read_bytes(), b"fixture-module")
        self.assertEqual(sidecar.read_bytes(), b"fixture-sidecar")

    def test_installed_sdk_rejects_runtime_only_options(self):
        arguments = self.make_installed_sdk_fixture()
        for extra in (["--frames", "2"], ["--captured-log", "ignored"], ["--expected-exit", "1"]):
            completed = subprocess.run([str(AUTOMATION), *arguments, *extra], capture_output=True,
                                       text=True, encoding="utf-8", check=False, timeout=5)
            self.assertEqual(completed.returncode, 2, completed.stdout + completed.stderr)

    def test_installed_sdk_rejects_missing_sidecar(self):
        arguments = self.make_installed_sdk_fixture()
        repo = Path(arguments[arguments.index("--repo-root") + 1])
        script = repo / "Templates/EmptyProject/WriteArtifacts.cmake"
        script.write_text('file(WRITE "${OUTPUT}" "fixture-module")\n', encoding="utf-8")
        completed = subprocess.run([str(AUTOMATION), *arguments, "--module", "EmptyProject"],
                                   capture_output=True, text=True, encoding="utf-8", check=False, timeout=25)
        self.assertEqual(completed.returncode, 1, completed.stdout + completed.stderr)
        self.assertIn(".sparkabi", json.loads(completed.stdout)["failures"][0])

    def test_installed_sdk_missing_package_fails_before_module_configure(self):
        arguments = self.make_installed_sdk_fixture(missing_package=True)
        completed = subprocess.run([str(AUTOMATION), *arguments], capture_output=True, text=True,
                                   encoding="utf-8", check=False, timeout=20)
        self.assertEqual(completed.returncode, 1, completed.stdout + completed.stderr)
        payload = json.loads(completed.stdout)
        self.assertEqual(len(payload["steps"]), 1)
        self.assertIn("SparkEngineConfig.cmake", payload["failures"][0])

    def test_installed_sdk_reports_cannot_overwrite_sources_or_each_other(self):
        arguments = self.make_installed_sdk_fixture()
        repo = Path(arguments[arguments.index("--repo-root") + 1])
        source = repo / "Templates/EmptyProject/CMakeLists.txt"
        original = source.read_bytes()
        for reports in (["--json-report", str(source)],
                        ["--json-report", str(self.root / "same.json"),
                         "--junit-report", str(self.root / "same.json")]):
            with self.subTest(reports=reports):
                completed = subprocess.run([str(AUTOMATION), *arguments, *reports], capture_output=True,
                                           text=True, encoding="utf-8", check=False, timeout=5)
                self.assertEqual(completed.returncode, 2, completed.stdout + completed.stderr)
        self.assertEqual(source.read_bytes(), original)
        self.assertFalse((self.root / "same.json").exists())


if __name__ == "__main__":
    unittest.main()
