"""Fail-closed contract tests for tools/test-windows-wine.py (S5-HIGH-11b).

Verifies that the Windows-under-Wine live test runner never fabricates a green
result when required executables are missing, when --list-tests discovers zero
tests, when SparkTests.exe exits 0 without printing a final test summary, when
0 tests pass, when a crash occurs mid-stream, or when editor/break-it checks
fail or hang.
"""

from __future__ import annotations

import importlib.util
import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
WINE_RUNNER_PATH = ROOT / "tools" / "test-windows-wine.py"


def _load_wine_runner():
    spec = importlib.util.spec_from_file_location("test_windows_wine", WINE_RUNNER_PATH)
    if spec is None or spec.loader is None:
        raise AssertionError(f"Could not load {WINE_RUNNER_PATH}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


class _FakeProc:
    def __init__(
        self,
        returncode: int | None = 0,
        alive_polls: int = 0,
        timeout_on_wait: bool = False,
        stdout: str = "",
    ) -> None:
        self.returncode = returncode
        self._alive_polls = alive_polls
        self._timeout_on_wait = timeout_on_wait
        self.killed = False
        self.stdout = io.StringIO(stdout)

    def poll(self) -> int | None:
        if self._alive_polls > 0:
            self._alive_polls -= 1
            return None
        return self.returncode

    def wait(self, timeout: float | None = None) -> int:
        if self._timeout_on_wait and not self.killed:
            raise __import__("subprocess").TimeoutExpired(cmd=["wine64"], timeout=timeout or 1)
        if self.returncode is None:
            self.returncode = -9
        return self.returncode

    def kill(self) -> None:
        self.killed = True
        self.returncode = -9

    def send_signal(self, _sig: int) -> None:
        pass


class WineRunnerContractTests(unittest.TestCase):
    def setUp(self) -> None:
        self.runner = _load_wine_runner()
        self.runner.results.clear()
        self.runner.HAS_WINE64 = True

    def test_find_exe_returns_none_when_missing_and_path_when_present(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp)
            self.assertIsNone(self.runner.find_exe(build_dir, "SparkTests.exe"))
            exe = build_dir / "bin" / "SparkTests.exe"
            exe.parent.mkdir(parents=True, exist_ok=True)
            exe.write_bytes(b"MZ")
            self.assertEqual(self.runner.find_exe(build_dir, "SparkTests.exe"), exe)

    def test_missing_exe_fails_closed_in_run_spark_tests(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            missing = Path(tmp) / "bin" / "SparkTests.exe"
            with mock.patch.object(self.runner, "run_wine") as run_wine_mock:
                result = self.runner.run_spark_tests(missing)
            run_wine_mock.assert_not_called()
            self.assertFalse(result.ok)
            self.assertEqual(result.rc, -1)
            self.assertIn("not found", result.detail.lower())

            none_result = self.runner.run_spark_tests(None)
            self.assertFalse(none_result.ok)

    def test_missing_exe_fails_closed_across_phases_and_summary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp)
            report_path = build_dir / "report.json"
            with redirect_stdout(io.StringIO()):
                self.runner.phase_unit_tests(build_dir)
                self.runner.phase_engine_live(build_dir)
                self.runner.phase_editor_live(build_dir)
                self.runner.phase_stress_tests(build_dir)
                self.runner.phase_break_it(build_dir)
                summary_ok = self.runner.print_summary(report_path)

            self.assertFalse(summary_ok, "missing executables must never produce a passing summary")
            self.assertGreater(len(self.runner.results), 0)
            self.assertTrue(all(not r.passed for r in self.runner.results))
            report = json.loads(report_path.read_text(encoding="utf-8"))
            self.assertEqual(report["passed"], 0)
            self.assertEqual(report["failed"], report["total"])

    def test_list_tests_empty_or_noise_only_fails_closed(self) -> None:
        ok, count, detail = self.runner.verify_listed_tests(0, "")
        self.assertFalse(ok)
        self.assertEqual(count, 0)
        self.assertIn("0 tests", detail)

        noise_only = (
            "0024:fixme:ntdll:NtQuerySystemInformation info_class SYSTEM_PERFORMANCE_INFORMATION\n"
            "0024:err:vulkan:wine_vk_init failed\n"
            "=== SparkEngine Test Suite ===\n"
            "Running 0 tests...\n"
        )
        ok_noise, count_noise, _ = self.runner.verify_listed_tests(0, noise_only)
        self.assertFalse(ok_noise)
        self.assertEqual(count_noise, 0)

    def test_list_tests_nonzero_rc_or_crash_fails_closed(self) -> None:
        ok_rc, count_rc, _ = self.runner.verify_listed_tests(1, "AlphaTest\nBetaTest\n")
        self.assertFalse(ok_rc)
        self.assertEqual(count_rc, 0)

        crashed_out = "[ RUN    ] AlphaTest\n[ CRASH  ] AlphaTest (ACCESS_VIOLATION)\n"
        ok_crash, count_crash, _ = self.runner.verify_listed_tests(0, crashed_out)
        self.assertFalse(ok_crash)
        self.assertEqual(count_crash, 0)

    def test_list_tests_valid_output_succeeds_and_ignores_wine_noise(self) -> None:
        output = (
            "0024:fixme:win:SetProcessDpiAwareness stub\n"
            "=== SparkEngine Test Suite ===\n"
            "Wave4_Alpha\n"
            "Wave4_Beta\n"
            "[   OK   ] Wave4_Gamma\n"
        )
        ok, count, detail = self.runner.verify_listed_tests(0, output)
        self.assertTrue(ok, detail)
        self.assertEqual(count, 3)

    def test_list_spark_tests_missing_exe_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            missing = Path(tmp) / "bin" / "SparkTests.exe"
            with mock.patch.object(self.runner, "run_wine") as run_wine_mock:
                ok, count, detail = self.runner.list_spark_tests(missing)
            run_wine_mock.assert_not_called()
            self.assertFalse(ok)
            self.assertEqual(count, 0)
            self.assertIn("not found", detail.lower())

    def test_run_spark_tests_exit_zero_without_summary_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "bin" / "SparkTests.exe"
            exe.parent.mkdir(parents=True, exist_ok=True)
            exe.write_bytes(b"MZ")
            # Mid-stream progress + assertion counts, but NO final Tests: summary line.
            partial_stdout = (
                "=== SparkEngine Test Suite ===\n"
                "Running 50 tests...\n"
                "[   OK   ] FirstTest (12 assertions)\n"
                "Assertions: 12 passed, 0 failed\n"
            )
            with mock.patch.object(self.runner, "run_wine", return_value=(0, partial_stdout, "")):
                result = self.runner.run_spark_tests(exe)
            self.assertFalse(result.ok)
            self.assertFalse(result.has_summary)
            self.assertIn("missing final test summary", result.detail)

    def test_run_spark_tests_zero_passed_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "bin" / "SparkTests.exe"
            exe.parent.mkdir(parents=True, exist_ok=True)
            exe.write_bytes(b"MZ")
            zero_stdout = (
                "=== Results ===\n"
                "Tests:      0 passed, 0 failed, 0 total\n"
                "Assertions: 0 passed, 0 failed\n"
            )
            with mock.patch.object(self.runner, "run_wine", return_value=(0, zero_stdout, "")):
                result = self.runner.run_spark_tests(exe)
            self.assertFalse(result.ok)
            self.assertTrue(result.has_summary)
            self.assertEqual(result.passed, 0)
            self.assertEqual(result.failed, 0)

    def test_run_spark_tests_partial_crash_mid_stream_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "bin" / "SparkTests.exe"
            exe.parent.mkdir(parents=True, exist_ok=True)
            exe.write_bytes(b"MZ")
            crash_stdout = (
                "[   OK   ] GoodTest\n"
                "[ CRASH  ] FaultingTest (ACCESS_VIOLATION)\n"
                "=== Results ===\n"
                "Tests:      1 passed, 0 failed, 1 total\n"
            )
            with mock.patch.object(self.runner, "run_wine", return_value=(0, crash_stdout, "")):
                result = self.runner.run_spark_tests(exe)
            self.assertFalse(result.ok)
            self.assertTrue(result.crashed)
            self.assertIn("crash", result.detail.lower())

    def test_run_spark_tests_earlier_failure_not_masked_by_later_zero(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "bin" / "SparkTests.exe"
            exe.parent.mkdir(parents=True, exist_ok=True)
            exe.write_bytes(b"MZ")
            two_summaries = (
                "Tests:      10 passed, 2 failed, 12 total\n"
                "Tests:      10 passed, 0 failed, 10 total\n"
            )
            with mock.patch.object(self.runner, "run_wine", return_value=(0, two_summaries, "")):
                result = self.runner.run_spark_tests(exe)
            self.assertFalse(result.ok)
            self.assertEqual(result.failed, 2)

    def test_run_spark_tests_valid_summary_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "bin" / "SparkTests.exe"
            exe.parent.mkdir(parents=True, exist_ok=True)
            exe.write_bytes(b"MZ")
            good_stdout = (
                "=== SparkEngine Test Suite ===\n"
                "Running 42 tests...\n"
                "=== Results ===\n"
                "Tests:      42 passed, 0 failed, 42 total\n"
                "Assertions: 310 passed, 0 failed\n"
            )
            with mock.patch.object(self.runner, "run_wine", return_value=(0, good_stdout, "")):
                result = self.runner.run_spark_tests(exe)
            self.assertTrue(result.ok, result.detail)
            self.assertTrue(result.has_summary)
            self.assertFalse(result.crashed)
            self.assertEqual(result.passed, 42)
            self.assertEqual(result.failed, 0)

    def test_phase_editor_live_fails_closed_on_nonzero_exit(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp)
            editor = build_dir / "bin" / "SparkEditor.exe"
            editor.parent.mkdir(parents=True, exist_ok=True)
            editor.write_bytes(b"MZ")
            crashed_proc = _FakeProc(returncode=139, alive_polls=0)
            with (
                mock.patch.object(self.runner, "run_wine_process", return_value=crashed_proc),
                redirect_stdout(io.StringIO()),
            ):
                self.runner.phase_editor_live(build_dir)

            by_name = {r.name: r for r in self.runner.results}
            self.assertIn("Editor launches under Wine", by_name)
            self.assertFalse(by_name["Editor launches under Wine"].passed)
            self.assertFalse(by_name["Editor initializes D3D11 + ImGui"].passed)

    def test_phase_break_it_fails_closed_when_editor_missing_instead_of_skipping_or_passing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp)
            engine = build_dir / "bin" / "SparkEngine.exe"
            engine.parent.mkdir(parents=True, exist_ok=True)
            engine.write_bytes(b"MZ")
            procs = [
                _FakeProc(returncode=0, alive_polls=1),
                _FakeProc(returncode=0, alive_polls=0),
            ]
            with (
                mock.patch.object(self.runner, "run_wine_process", side_effect=procs),
                mock.patch.object(self.runner, "run_wine", return_value=(0, "", "")),
                mock.patch.object(self.runner.time, "sleep", return_value=None),
                redirect_stdout(io.StringIO()),
            ):
                self.runner.phase_break_it(build_dir)

            by_name = {r.name: r for r in self.runner.results}
            self.assertIn("Editor survives rapid start/kill cycles (5x)", by_name)
            self.assertFalse(by_name["Editor survives rapid start/kill cycles (5x)"].passed)
            self.assertIn("Simultaneous engine+editor", by_name)
            self.assertFalse(by_name["Simultaneous engine+editor"].passed)

    def test_phase_editor_live_fails_closed_on_init_failure_stdout_despite_zero_exit(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp)
            editor = build_dir / "bin" / "SparkEditor.exe"
            editor.parent.mkdir(parents=True, exist_ok=True)
            editor.write_bytes(b"MZ")
            fake_proc = _FakeProc(returncode=0, stdout="Failed to initialize D3D11 device\n", alive_polls=0)
            with (
                mock.patch.object(self.runner, "run_wine_process", return_value=fake_proc),
                redirect_stdout(io.StringIO()),
            ):
                self.runner.phase_editor_live(build_dir)

            by_name = {r.name: r for r in self.runner.results}
            self.assertFalse(by_name["Editor initializes D3D11 + ImGui"].passed)
            self.assertFalse(by_name["Editor completes 30 frames"].passed)

    def test_print_summary_with_zero_recorded_results_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            report_path = Path(tmp) / "empty-report.json"
            with redirect_stdout(io.StringIO()):
                ok = self.runner.print_summary(report_path)
            self.assertFalse(ok)


if __name__ == "__main__":
    unittest.main(verbosity=2)
